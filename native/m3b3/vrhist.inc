/* vrhist.inc - the history gap fill (docs/vr-gapfill.md "History fill"; prototyped on the replay 2026-12-08,
 * AI-assisted). Included by vr.inc before vr_stereo_init.
 *
 * While VR_FILL_HISTORY_FLAG exists, each headset block runs vrhist.comp before its eye pairs: a history of the
 * background in the game frame's space, moved with the game's motion, and the pairs (pc.phase bit 2, bit 3 the half)
 * fill a gap from it where it has the background the frame showed there earlier, over the Gaps row's fill.
 *  - Off (no switch, the default): one cached switch look per VR poll (0.5 s) and one bool per block; no dispatch,
 *    no history memory. The stereo sets' binding 11 holds an 8x8 stand-in image (never read) and binding 12 a 64-byte
 *    state buffer, both made at VR start. If either can't be made, the history fill is off for the session and the
 *    stereo sets get other valid objects there (never read either: pc.phase bit 2 stays clear), so the eye pairs run.
 *  - The first switch-on allocates the history for the live render size: one RG32UI image, render width x 2 render
 *    heights (8 bytes a texel and half: 2 x 13.4 MB at PSSR 45 % on a Pro, 1728x972; at most 2 x 29.5 MB at 2560x1440),
 *    its pipeline and 3 descriptor sets, on the worker (the thread that records the blocks), and points the stereo
 *    sets' binding 11 at it. Kept until the game closes: switching off stops the dispatch, not the memory (freeing
 *    memory a block in flight may still read needs the blocks' markers; not worth it for a trial switch).
 *  - A render size larger than the one allocated (the live PSSR switch only goes down) skips the history: logged once,
 *    and the per-second line says "skipped" while it is.
 *  - Starting again (vrhist.comp's header): on the GPU from the snapshot tags (CUT / STALE: camera cuts, menus) and
 *    the state words (a block skipped or not run, another render size); from here with pc.flags bit 2 on the first
 *    block after switching on and while paused (vr_record_begin's g_vr_paused: wheels, the pause menu).
 *  - The log (ps5-vr.txt): "history: on" / "off" on each change, and while on, every second, the resets and the
 *    share of gap pixels the history covered (every 64th gap pixel of the eye images counted on the GPU). */
#include "vrhist_spv.h"
#define VR_FILL_HISTORY_FLAG VIVR_DIR "ps5-fg-vr-fill-history" /* exists: the history gap fill on, live */
struct vrhist_push /* vrhist.comp's push constants */
{
    uint32_t seq, rw, rh, half_h;
    float sx, sy, near_z, k, cap, e2s;
    uint32_t flags;
};
static volatile bool g_vrhist_want = false;  /* the switch (vr_poll_flag, the VR thread) */
static volatile bool g_vrhist_ready = false; /* the history and its pass made (the worker) */
static bool g_vrhist_failed = false, g_vrhist_was_on = false, g_vrhist_big_logged = false;
static volatile uint32_t g_vrhist_skips = 0u; /* blocks skipped for a render larger than the history (the worker) */
static uint32_t g_vrhist_phase = 0u; /* this block's pc.phase bits for its pairs: 4 | half << 3, or 0 */
static uint32_t g_vrhist_w = 0u, g_vrhist_h = 0u;
static VkDevice g_vrhist_dev = VK_NULL_HANDLE;
static VmaAllocator g_vrhist_vma = VK_NULL_HANDLE;
static VkBuffer g_vrhist_state = VK_NULL_HANDLE;
static uint32_t *g_vrhist_state_map = nullptr;
static VkImageView g_vrhist_img = VK_NULL_HANDLE;
static VkImageView g_vrhist_stand_in = VK_NULL_HANDLE; /* binding 11 until the history exists: 8x8, never read */
static VkPipeline g_vrhist_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_vrhist_layout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_vrhist_dsl = VK_NULL_HANDLE;
static VkDescriptorSet g_vrhist_set[3] = {}; /* by the block's frame ring image (g_fg_block_count % 3) */

/* vr_stereo_init, before its sets: the state buffer (binding 12; the GPU writes it, the CPU only reads) and binding
 * 11's stand-in (the format the shader declares). Every binding the eye pass declares must be written (an unwritten
 * one made the driver refuse every headset block, 2026-12-08), so a failure here only turns the history fill off: the
 * sets then get stand_img / stand_buf (other valid objects, never read while pc.phase bit 2 is clear) */
static void vrhist_init(VkDevice device, VmaAllocator allocator, VkImageView stand_img, VkBuffer stand_buf)
{
    g_vrhist_dev = device;
    g_vrhist_vma = allocator;
    void *map = nullptr;
    g_vrhist_state = fg_buffer(allocator, 64, true, &map);
    g_vrhist_state_map = (uint32_t *)map;
    g_vrhist_stand_in = fg_image(device, allocator, 8, 8, VK_FORMAT_R32G32_UINT);
    if (g_vrhist_state && map && g_vrhist_stand_in)
        return;
    flog(VR_LOG, "history: no state buffer (%d) or stand-in image (%d) - the history fill stays off, the eye pairs "
                 "run without it\n",
         g_vrhist_state && map ? 1 : 0, g_vrhist_stand_in ? 1 : 0);
    g_vrhist_failed = true;
    g_vrhist_state_map = nullptr;
    if (!g_vrhist_state)
        g_vrhist_state = stand_buf;
    if (!g_vrhist_stand_in)
        g_vrhist_stand_in = stand_img;
}

/* the first switch-on (the worker): the history for render rw x rh, the pass, its sets; binding 11 of the stereo
 * sets pointed at it */
static bool vrhist_setup(uint32_t rw, uint32_t rh)
{
    const uint64_t t0 = tsc();
    const VkDescriptorType CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const VkDescriptorType types[7] = {CS, SB, SB, SB, ST, ST, ST};
    VkDescriptorSetLayoutBinding b[7] = {};
    FG_LAYOUT_FITS(b);
    for (uint32_t i = 0; i < 7; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 7;
    lci.pBindings = b;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(vrhist_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_vrhist_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_vrhist_spv_words * 4u;
    smi.pCode = g_vrhist_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorPoolSize ps[3] = {{CS, 3}, {ST, 9}, {SB, 9}};
    VkDescriptorPoolCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dci.maxSets = 3;
    dci.poolSizeCount = 3;
    dci.pPoolSizes = ps;
    lsfg_heap_scope(1); /* the compiler's blocks from our arena, as vr_stereo_init's */
    bool ok = vkCreateDescriptorSetLayout(g_vrhist_dev, &lci, nullptr, &g_vrhist_dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(g_vrhist_dev, &pci, nullptr, &g_vrhist_layout) == VK_SUCCESS &&
              vkCreateShaderModule(g_vrhist_dev, &smi, nullptr, &module) == VK_SUCCESS &&
              vkCreateDescriptorPool(g_vrhist_dev, &dci, nullptr, &pool) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_vrhist_layout;
        ok = vkCreateComputePipelines(g_vrhist_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &g_vrhist_pipe) == VK_SUCCESS;
    }
    lsfg_heap_scope(-1);
    if (module)
        vkDestroyShaderModule(g_vrhist_dev, module, nullptr); /* the pipeline holds what it needs */
    VkImage img_image = VK_NULL_HANDLE;
    VmaAllocation img_alloc = VK_NULL_HANDLE;
    VkImageView img = ok ? fg_image(g_vrhist_dev, g_vrhist_vma, rw, 2u * rh, VK_FORMAT_R32G32_UINT, &img_image, &img_alloc)
                         : VK_NULL_HANDLE;
    ok = ok && img != VK_NULL_HANDLE;
    VkDescriptorSetLayout layouts[3] = {g_vrhist_dsl, g_vrhist_dsl, g_vrhist_dsl};
    if (ok)
    {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 3;
        ai.pSetLayouts = layouts;
        ok = vkAllocateDescriptorSets(g_vrhist_dev, &ai, g_vrhist_set) == VK_SUCCESS;
    }
    for (uint32_t r = 0; ok && r < 3; r++)
    {
        const VkImageView src = g_backend->FrameView((uint64_t)r);
        ok = src != VK_NULL_HANDLE;
        fg_writer w;
        w.begin(g_vrhist_set[r]);
        w.image(CS, src, g_fg_sampler);
        w.buffer(g_fg_snap, (VkDeviceSize)FG_RW * FG_RH * 8u * 3u);
        w.buffer(g_fg_tags, 64);
        w.buffer(g_vrhist_state, 64);
        w.image(ST, img);
        w.image(ST, g_fg_dil);
        w.image(ST, g_fg_stab_z);
        if (ok)
            w.commit(g_vrhist_dev);
    }
    if (ok)
    { /* the stereo sets' binding 11: the blocks in flight never read it (their pc.phase bit 2 is clear) */
        VkDescriptorSet sets[7] = {g_vr_st_gen[0][0], g_vr_st_gen[0][1], g_vr_st_gen[1][0], g_vr_st_gen[1][1],
                                   g_vr_st_real[0], g_vr_st_real[1], g_vr_st_real[2]};
        VkDescriptorImageInfo ii = {VK_NULL_HANDLE, img, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr[7] = {};
        for (uint32_t i = 0; i < 7; i++)
        {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = sets[i];
            wr[i].dstBinding = 11;
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = ST;
            wr[i].pImageInfo = &ii;
        }
        vkUpdateDescriptorSets(g_vrhist_dev, 7, wr, 0, nullptr);
        g_vrhist_img = img;
        g_vrhist_w = rw;
        g_vrhist_h = rh;
    }
    else
    { /* a partial setup: nothing of it was recorded or bound to the stereo sets yet, so all of it goes */
        if (img)
            vkDestroyImageView(g_vrhist_dev, img, nullptr);
        if (img_image)
            vmaDestroyImage(g_vrhist_vma, img_image, img_alloc);
        if (g_vrhist_pipe)
            vkDestroyPipeline(g_vrhist_dev, g_vrhist_pipe, nullptr);
        if (pool)
            vkDestroyDescriptorPool(g_vrhist_dev, pool, nullptr); /* its sets with it */
        if (g_vrhist_layout)
            vkDestroyPipelineLayout(g_vrhist_dev, g_vrhist_layout, nullptr);
        if (g_vrhist_dsl)
            vkDestroyDescriptorSetLayout(g_vrhist_dev, g_vrhist_dsl, nullptr);
        g_vrhist_pipe = VK_NULL_HANDLE;
        g_vrhist_layout = VK_NULL_HANDLE;
        g_vrhist_dsl = VK_NULL_HANDLE;
        memset(g_vrhist_set, 0, sizeof(g_vrhist_set));
    }
    flog(VR_LOG, "history: buffers for render %ux%u (%llu KiB), pass and sets in %llu ms -> %s\n", rw, rh,
         (unsigned long long)((uint64_t)rw * rh * 16u >> 10), (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull),
         ok ? "ready" : "FAILED: the history fill stays off");
    return ok;
}

/* the worker, a headset block after vr_record_begin, before its pairs: the history pass while the switch is on, and
 * the pairs' pc.phase bits (g_vrhist_phase) */
static void vrhist_record(VkCommandBuffer cmd, uint64_t seq)
{
    g_vrhist_phase = 0u;
    if (!g_vrhist_want || g_vrhist_failed)
    {
        g_vrhist_was_on = false;
        return;
    }
    const vr_stereo_push &bp = g_vr_block_pc;
    if (!g_vrhist_img && !vrhist_setup(bp.rw, bp.rh))
    {
        g_vrhist_failed = true;
        return;
    }
    g_vrhist_ready = true;
    if (bp.rw > g_vrhist_w || bp.rh > g_vrhist_h)
    {
        if (!g_vrhist_big_logged)
            flog(VR_LOG, "history: render %ux%u is larger than its buffers' %ux%u - skipped while it is\n", bp.rw, bp.rh,
                 g_vrhist_w, g_vrhist_h);
        g_vrhist_big_logged = true;
        g_vrhist_was_on = false;
        g_vrhist_skips = g_vrhist_skips + 1u;
        return;
    }
    vrhist_push hp = {};
    hp.seq = (uint32_t)seq;
    hp.rw = bp.rw;
    hp.rh = bp.rh;
    hp.half_h = g_vrhist_h;
    hp.sx = bp.sx;
    hp.sy = bp.sy;
    hp.near_z = bp.near_z;
    hp.k = bp.k;
    hp.cap = bp.cap;
    hp.e2s = (float)FG_OW / (float)g_vr_eye_w;
    hp.flags = (bp.flags & 1u) | ((bp.stab & 1u) << 1) | (!g_vrhist_was_on || g_vr_paused ? 4u : 0u);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrhist_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrhist_layout, 0, 1,
                            &g_vrhist_set[g_fg_block_count % 3], 0, nullptr);
    vkCmdPushConstants(cmd, g_vrhist_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(hp), &hp);
    vkCmdDispatch(cmd, (bp.rw + 7u) / 8u, (bp.rh + 7u) / 8u, 1);
    g_blk_dispatches++;
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER}; /* the pairs read it */
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
    blk_stage(BLK_MARK); /* the profile counts it with the marks */
    g_vrhist_was_on = true;
    g_vrhist_phase = 4u | ((uint32_t)(seq & 1u) << 3);
}

/* vr_poll_flag (the VR thread, every 0.5 s): the switch, and while on, the log every second */
static void vrhist_poll(void)
{
    const bool want = !g_vrhist_failed && sw_on(VR_FILL_HISTORY_FLAG);
    static uint32_t s_last[3] = {}, s_ticks = 0, s_skips = 0;
    static bool s_base = false;
    if (want != g_vrhist_want)
    {
        g_vrhist_want = want;
        s_base = false;
        flog(VR_LOG, "history: %s\n", want ? "on (the history gap fill over the Gaps row's fill)"
                                           : g_vrhist_ready ? "off (its buffers stay until the game closes)" : "off");
    }
    if (!want || !g_vrhist_ready || !g_vrhist_state_map || (++s_ticks & 1u) != 0u)
        return;
    ps5vk_flush_cpu_cache(g_vrhist_state_map, 64); /* the GPU wrote it */
    const uint32_t now[3] = {g_vrhist_state_map[4], g_vrhist_state_map[5], g_vrhist_state_map[6]};
    const uint32_t skips = g_vrhist_skips;
    if (s_base)
    {
        const uint32_t resets = now[0] - s_last[0], holes = now[1] - s_last[1], covered = now[2] - s_last[2];
        if (skips != s_skips)
            flog(VR_LOG, "history: on but skipped in %u blocks of the last second (the render is larger than its "
                         "buffers' %ux%u)\n",
                 skips - s_skips, g_vrhist_w, g_vrhist_h);
        else
            flog(VR_LOG, "history: on, %u resets, covered %.1f %% of hole pixels (%u sampled) in the last second\n",
                 resets, holes ? 100.0 * (double)covered / (double)holes : 0.0, holes);
    }
    s_skips = skips;
    memcpy(s_last, now, sizeof(s_last));
    s_base = true;
}
