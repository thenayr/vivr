/* vrcap.inc - the VR stereo replay capture (native/tools/replay/README.md "VR stereo"; 2026-12-08, AI-assisted).
 * Included by vr.inc before vr_record_pair.
 *
 * The switch VRCAP_FLAG (a file or a folder; `replay.py capture` makes and removes it) takes the next VRCAP_N
 * consecutive blocks' real-frame eye pairs, each with everything its eye pass (vrstereo.comp) read: the 4K frame, the
 * VR generator's dilated depth and steadied depth at the live render size, B's snapshot (the game's motion + depth:
 * the pass-1 input, and the motion the replay's flicker score compensates), and the push constants (the pair's, and
 * the generator's pass 1 as fg_run sends them) - plus the last block's eye texture as the console drew it, to check
 * the replay against. One dispatch of vrcap.comp right after the pair copies them bit for bit into host-visible
 * buffers, allocated at the arm for the live render size (at PSSR 45 % on a Pro, 1728x972: 3 x 66.8 MB + 86 MB at
 * eye scale 1.40, ~286 MB) and freed after the save, once the last recorded block has run on the GPU. The writer thread (mvview.inc mv_writer) saves VIVR_DIR ps5-vrcap-<i>.bin,
 * ps5-vrcap-eye.bin and ps5-vrcap-index.txt and logs "vrcap: saved" in ps5-vr.txt.
 * Off (no switch): one cached switch look per worker poll (0.5 s) and one atomic load per real pair.
 *
 * The CPU never writes the capture buffers (2026-12-08, console): they are allocated late, after VR's eye buffer has
 * taken the driver's pool, so they come from the kernel - and the worker's first CPU store into them, the header word
 * this file used to clear before each dispatch, died with SIGSEGV inside vr_record_pair (both attempts on a Pro: exit
 * 0x8b = 128 + 11, the backtrace through the signal trampoline into worker_frame's call of vr_record_pair(-1); the
 * GPU then stalled on the dead worker's copy flag, which looked like a GPU hang). The dispatch writes the header's seq
 * and the check compares it with the block's (seqs only grow, so a word left from before never matches); the arm
 * logs each buffer's mapping and protection (sceKernelQueryMemoryProtection), and no capture starts on memory the
 * CPU cannot read or the GPU cannot write.
 * Bisecting: words in the switch file limit the copy - frame, depth, snap, eye (any of them; none = all), or
 * nodispatch (arm and record with no copy at all, nothing saved): `replay.py capture <name> --parts <words>`. */
#include "vrcap_spv.h"
#define VRCAP_FLAG VIVR_DIR "ps5-fg-vr-capture"
#define VRCAP_N 3u
#define VRCAP_TRIES 8u
#define VRCAP_HDR 64u   /* header words before the frame (vrcap.comp) */
#define VRCAP_GRID 4096u /* vrcap.comp's grid width in threads */
enum
{
    VRCAP_OFF = 0,
    VRCAP_ARMED = 1,
    VRCAP_RECORDED = 2,
    VRCAP_SAVING = 3
};
static volatile int g_vrcap_state = VRCAP_OFF;
static bool g_vrcap_seen = false; /* the switch at the last poll: a capture per appearance */
static VkPipeline g_vrcap_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_vrcap_layout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_vrcap_dsl = VK_NULL_HANDLE;
static VkDescriptorPool g_vrcap_pool = VK_NULL_HANDLE;
static VkDevice g_vrcap_dev = VK_NULL_HANDLE;
static VmaAllocator g_vrcap_vma = VK_NULL_HANDLE;
struct vrcap_push /* vrcap.comp's push constants */
{
    uint32_t seq, rw, rh, snap_base, land_last, eye_base, eye_n, parts;
};
enum /* vrcap.comp pc.parts */
{
    VRCAP_FRAME = 1,
    VRCAP_DEPTH = 2,
    VRCAP_SNAP = 4,
    VRCAP_EYE = 8,
    VRCAP_ALL = 15
};
struct vrcap_slot
{
    VkBuffer buf;
    VmaAllocation alloc;
    uint32_t *map;
    VkDescriptorSet set[3]; /* by the block's frame ring image (g_fg_block_count % 3) */
    uint64_t seq;
    uint32_t ring, phase0, phase1;
    bool classic;
    vr_stereo_push pc; /* the pair's, as vr_record_pair dispatched it (pc.phase: see phase0 / phase1) */
    fg_push_c prep;    /* the generator's pass 1 this block, as fg_run sent it (classic) */
};
static vrcap_slot g_vrcap[VRCAP_N] = {};
static VkBuffer g_vrcap_eye = VK_NULL_HANDLE;
static VmaAllocation g_vrcap_eye_alloc = VK_NULL_HANDLE;
static uint32_t *g_vrcap_eye_map = nullptr;
static uint32_t g_vrcap_n = 0, g_vrcap_rw = 0, g_vrcap_rh = 0, g_vrcap_tries = 0;
static size_t g_vrcap_bytes = 0;
static uint64_t g_vrcap_armed_tsc = 0;
static uint32_t g_vrcap_parts = VRCAP_ALL; /* the switch file's words (vrcap_mode) */
static bool g_vrcap_nodispatch = false;
static uint64_t g_vrcap_last = ~0ull; /* the last block whose chain uses the buffers (~0: none since the arm) */
static bool marker_reached(uint64_t seq); /* loop_label_inline.inc: block seq's chain has run on the GPU */

static void vrcap_init(VkDevice device, VmaAllocator allocator) /* vr_stereo_init: what the arm will need */
{
    g_vrcap_dev = device;
    g_vrcap_vma = allocator;
}

static void vrcap_free(void)
{
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        if (g_vrcap[i].buf)
            vmaDestroyBuffer(g_vrcap_vma, g_vrcap[i].buf, g_vrcap[i].alloc);
        g_vrcap[i] = {};
    }
    if (g_vrcap_eye)
        vmaDestroyBuffer(g_vrcap_vma, g_vrcap_eye, g_vrcap_eye_alloc);
    g_vrcap_eye = VK_NULL_HANDLE;
    g_vrcap_eye_alloc = VK_NULL_HANDLE;
    g_vrcap_eye_map = nullptr;
    if (g_vrcap_pool)
        vkResetDescriptorPool(g_vrcap_dev, g_vrcap_pool, 0);
}

/* the pipeline (once) and the descriptor pool; the compiler's blocks from our arena, as vr_stereo_init's */
static bool vrcap_pipeline(void)
{
    if (g_vrcap_pipe)
        return true;
    const VkDescriptorType CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const VkDescriptorType types[9] = {CS, ST, ST, SB, SB, SB, SB, SB, SB};
    VkDescriptorSetLayoutBinding b[9] = {};
    FG_LAYOUT_FITS(b);
    for (uint32_t i = 0; i < 9; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 9;
    lci.pBindings = b;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(vrcap_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_vrcap_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_vrcap_spv_words * 4u;
    smi.pCode = g_vrcap_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    VkDescriptorPoolSize ps[3] = {{CS, VRCAP_N * 3u}, {ST, VRCAP_N * 6u}, {SB, VRCAP_N * 18u}};
    VkDescriptorPoolCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dci.maxSets = VRCAP_N * 3u;
    dci.poolSizeCount = 3;
    dci.pPoolSizes = ps;
    lsfg_heap_scope(1);
    bool ok = vkCreateDescriptorSetLayout(g_vrcap_dev, &lci, nullptr, &g_vrcap_dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(g_vrcap_dev, &pci, nullptr, &g_vrcap_layout) == VK_SUCCESS &&
              vkCreateShaderModule(g_vrcap_dev, &smi, nullptr, &module) == VK_SUCCESS &&
              vkCreateDescriptorPool(g_vrcap_dev, &dci, nullptr, &g_vrcap_pool) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_vrcap_layout;
        ok = vkCreateComputePipelines(g_vrcap_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &g_vrcap_pipe) == VK_SUCCESS;
    }
    if (module)
        vkDestroyShaderModule(g_vrcap_dev, module, nullptr); /* the pipeline keeps what it needs */
    if (!ok)
    { /* what was made, so the next arm starts over */
        if (g_vrcap_pipe)
            vkDestroyPipeline(g_vrcap_dev, g_vrcap_pipe, nullptr);
        if (g_vrcap_pool)
            vkDestroyDescriptorPool(g_vrcap_dev, g_vrcap_pool, nullptr);
        if (g_vrcap_layout)
            vkDestroyPipelineLayout(g_vrcap_dev, g_vrcap_layout, nullptr);
        if (g_vrcap_dsl)
            vkDestroyDescriptorSetLayout(g_vrcap_dev, g_vrcap_dsl, nullptr);
        g_vrcap_pipe = VK_NULL_HANDLE;
        g_vrcap_pool = VK_NULL_HANDLE;
        g_vrcap_layout = VK_NULL_HANDLE;
        g_vrcap_dsl = VK_NULL_HANDLE;
    }
    lsfg_heap_scope(-1);
    return ok;
}

/* a host-visible buffer the GPU writes (its CPU lines cleaned by vrcap_arm once vrcap_probe passed it, as
 * mvcalib.inc's) */
static uint32_t *vrcap_buffer(size_t bytes, VkBuffer *buf, VmaAllocation *alloc)
{
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(g_vrcap_vma, &bci, &aci, buf, alloc, &info) != VK_SUCCESS || !info.pMappedData)
        return nullptr;
    return (uint32_t *)info.pMappedData;
}

/* the switch file's words: what the dispatch copies (none = all), or nodispatch; a folder or an empty file = all */
static void vrcap_mode(void)
{
    char text[128];
    g_vrcap_parts = 0;
    g_vrcap_nodispatch = false;
    if (sw_read_file(VRCAP_FLAG, text, sizeof(text)) > 0)
        for (char *t = strtok(text, " ,\t\r\n"); t; t = strtok(nullptr, " ,\t\r\n"))
        {
            if (!strcmp(t, "frame"))
                g_vrcap_parts |= VRCAP_FRAME;
            else if (!strcmp(t, "depth"))
                g_vrcap_parts |= VRCAP_DEPTH;
            else if (!strcmp(t, "snap"))
                g_vrcap_parts |= VRCAP_SNAP;
            else if (!strcmp(t, "eye"))
                g_vrcap_parts |= VRCAP_EYE;
            else if (!strcmp(t, "nodispatch"))
                g_vrcap_nodispatch = true;
            else if (strcmp(t, "all"))
                flog(VR_LOG, "vrcap: '%s' in the switch file is not frame, depth, snap, eye, all or nodispatch - "
                             "left out\n", t);
        }
    if (!g_vrcap_parts)
        g_vrcap_parts = VRCAP_ALL;
}

/* where a capture buffer is mapped and how (sceKernelQueryMemoryProtection, dcbprobe.inc): false when the CPU cannot
 * read it all or the GPU cannot write it; logged when `what` is given */
static bool vrcap_probe(const void *p, size_t bytes, const char *what)
{
    if (!sceKernelQueryMemoryProtection)
    {
        if (what)
            flog(VR_LOG, "vrcap: %s at %p, %zu bytes: protection unknown (no sceKernelQueryMemoryProtection)\n", what,
                 p, bytes);
        return true;
    }
    void *start = nullptr, *end = nullptr;
    uint32_t prot = 0;
    const int rc = sceKernelQueryMemoryProtection(const_cast<void *>(p), &start, &end, &prot);
    const bool whole = rc == 0 && (uintptr_t)start <= (uintptr_t)p && (uintptr_t)p + bytes <= (uintptr_t)end;
    const bool ok = whole && (prot & 1u) != 0 && (prot & 0x20u) != 0; /* CPU read, GPU write */
    if (what || !ok)
        flog(VR_LOG, "vrcap: %s at %p, %zu bytes: mapping %p..%p, rc 0x%x, protection 0x%x (CPU %s%s, GPU %s%s)%s\n",
             what ? what : "buffer", p, bytes, start, end, (unsigned)rc, prot, (prot & 1u) ? "r" : "-",
             (prot & 2u) ? "w" : "-", (prot & 0x10u) ? "r" : "-", (prot & 0x20u) ? "w" : "-",
             ok ? "" : whole ? " - NOT usable (the CPU reads it, the GPU writes it)" : " - NOT one mapping");
    return ok;
}

/* the switch appeared: buffers for the live render size, their sets, and armed */
static void vrcap_arm(void)
{
    const uint32_t rw = g_fg_round.rw, rh = g_fg_round.rh;
    if (!g_vr_eye || !g_vr_eye_buf || !g_vr_land || !g_fg_dil || !g_fg_stab_z || !g_fg_snap || !g_backend ||
        g_fg_round.seq == ~0ull)
    {
        flog(VR_LOG, "vrcap: no eye pairs to capture (VR and its generator not running)\n");
        return;
    }
    if (!g_mv_writer_ok)
    { /* the writer thread saves the set (vrcap_save): without it the state would stay SAVING with the buffers held */
        flog(VR_LOG, "vrcap: no writer thread (ps5-worker.txt 'mvview: writer thread') - no capture\n");
        return;
    }
    if (!vrcap_pipeline())
    {
        flog(VR_LOG, "vrcap: pipeline FAILED\n");
        return;
    }
    const uint64_t t0 = tsc();
    vrcap_mode();
    g_vrcap_bytes = ((size_t)VRCAP_HDR + (size_t)FG_OW * FG_OH + (size_t)rw * rh * 5u) * 4u;
    bool ok = true;
    for (uint32_t i = 0; ok && i < VRCAP_N; i++)
        ok = (g_vrcap[i].map = vrcap_buffer(g_vrcap_bytes, &g_vrcap[i].buf, &g_vrcap[i].alloc)) != nullptr;
    ok = ok && (g_vrcap_eye_map = vrcap_buffer(g_vr_eye_bytes, &g_vrcap_eye, &g_vrcap_eye_alloc)) != nullptr;
    VkDescriptorSetLayout layouts[3] = {g_vrcap_dsl, g_vrcap_dsl, g_vrcap_dsl};
    for (uint32_t i = 0; ok && i < VRCAP_N; i++)
    {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_vrcap_pool;
        ai.descriptorSetCount = 3;
        ai.pSetLayouts = layouts;
        ok = vkAllocateDescriptorSets(g_vrcap_dev, &ai, g_vrcap[i].set) == VK_SUCCESS;
        for (uint32_t r = 0; ok && r < 3; r++)
        {
            const VkImageView src = g_backend->FrameView((uint64_t)r);
            ok = src != VK_NULL_HANDLE;
            fg_writer w;
            w.begin(g_vrcap[i].set[r]);
            w.image(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, src, g_fg_sampler);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_dil);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_stab_z);
            w.buffer(g_fg_snap, (VkDeviceSize)FG_RW * FG_RH * 8u * 3u);
            w.buffer(g_vr_land, g_vr_land_bytes);
            w.buffer(g_vr_eye_buf, (VkDeviceSize)g_vr_eye_bytes * VR_EYES);
            w.buffer(g_vrcap[i].buf, g_vrcap_bytes);
            w.buffer(g_vrcap_eye, g_vr_eye_bytes);
            w.buffer(g_fg_tags, 64);
            if (ok)
                w.commit(g_vrcap_dev);
        }
    }
    if (!ok)
    {
        flog(VR_LOG, "vrcap: %u x %zu + %zu bytes (render %ux%u): allocation FAILED, no capture\n", VRCAP_N,
             g_vrcap_bytes, g_vr_eye_bytes, rw, rh);
        vrcap_free();
        return;
    }
    for (uint32_t i = 0; ok && i <= VRCAP_N; i++)
    {
        char what[24];
        if (i < VRCAP_N)
            snprintf(what, sizeof(what), "buffer %u", i);
        else
            snprintf(what, sizeof(what), "eye buffer");
        ok = vrcap_probe(i < VRCAP_N ? (const void *)g_vrcap[i].map : (const void *)g_vrcap_eye_map,
                         i < VRCAP_N ? g_vrcap_bytes : g_vr_eye_bytes, what);
    }
    if (!ok)
    {
        flog(VR_LOG, "vrcap: buffers the CPU cannot read or the GPU cannot write - FAILED, no capture\n");
        vrcap_free();
        return;
    }
    for (uint32_t i = 0; i < VRCAP_N; i++) /* only now: the flush touches every line, so after the probe */
        ps5vk_flush_cpu_cache(g_vrcap[i].map, g_vrcap_bytes);
    ps5vk_flush_cpu_cache(g_vrcap_eye_map, g_vr_eye_bytes);
    g_vrcap_rw = rw;
    g_vrcap_rh = rh;
    g_vrcap_n = 0;
    g_vrcap_tries = 0;
    g_vrcap_last = ~0ull;
    g_vrcap_armed_tsc = tsc();
    __atomic_store_n(&g_vrcap_state, VRCAP_ARMED, __ATOMIC_RELEASE);
    flog(VR_LOG, "vrcap: armed - %u real frames in a row at render %ux%u (%u x %zu + %zu bytes, %llu ms), copying%s%s%s%s%s\n",
         VRCAP_N, rw, rh, VRCAP_N, g_vrcap_bytes, g_vr_eye_bytes, (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull),
         g_vrcap_nodispatch ? " nothing (nodispatch)" : "", !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_FRAME) ? " frame" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_DEPTH) ? " depth" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_SNAP) ? " snap" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_EYE) ? " eye" : "");
}

/* vr_record_pair, the real frame's pair just recorded (the worker): this block into the next slot */
static void vrcap_record(VkCommandBuffer cmd, const vr_stereo_push &pc, uint32_t phase0, uint32_t phase1)
{
    if (__atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) != VRCAP_ARMED)
        return;
    uint32_t c = g_vrcap_n;
    if ((uint32_t)g_fg_round.seq != pc.seq || g_fg_round.rw != g_vrcap_rw || g_fg_round.rh != g_vrcap_rh)
        return; /* not this block's round, or another render size: a gap, the sequence starts over below */
    if (c > 0 && g_fg_round.seq != g_vrcap[c - 1].seq + 1u)
        c = 0;
    vrcap_slot &s = g_vrcap[c];
    s.seq = g_fg_round.seq;
    s.ring = (uint32_t)(g_fg_block_count % 3u);
    s.classic = g_fg_round.classic;
    s.pc = pc;
    s.phase0 = phase0;
    s.phase1 = phase1;
    { /* pass 1's push constants as fg_run makes them for the VR generator (mvfg.inc), from the round's */
        const fg_push &g = g_fg_round.pc;
        fg_push_c &p = s.prep;
        p = {};
        p.seq = g.seq;
        p.ntimes = g.ntimes;
        p.t0 = g.t0;
        p.t1 = g.t1;
        p.t = g.t;
        p.half_ = g.half_;
        p.hud_mask = (g.hud_mask & 3u) | ((g.hud_mask & 32u) != 0u ? 4u : 0u);
        p.stale = g.stale;
        p.rw = g_vrcap_rw;
        p.rh = g_vrcap_rh;
        p.sx = (float)FG_OW / (float)g_vrcap_rw;
        p.sy = (float)FG_OH / (float)g_vrcap_rh;
        p.near_z = g_fg_block_near;
        p.stab = g.stab;
        memcpy(p.q_ab, g.q_ab, sizeof(p.q_ab));
        memcpy(p.q_prev, g_fg_head.q_prev, sizeof(p.q_prev));
        p.tan_[1] = g.tan_[1];
        p.tan_[0] = g.tan_[1] * (float)g_vrcap_rw / (float)g_vrcap_rh;
    }
    const bool last = c + 1u == VRCAP_N;
    vrcap_push cp = {};
    cp.seq = pc.seq;
    cp.rw = g_vrcap_rw;
    cp.rh = g_vrcap_rh;
    cp.snap_base = (pc.seq % 3u) * FG_RW * FG_RH; /* mvfg_classic.comp PASS 1: slot_of(pc.seq) */
    cp.land_last = 2u * g_vr_eye_w * g_vr_eye_h;
    cp.eye_base = pc.slot * (uint32_t)(g_vr_eye_bytes / 4u);
    cp.eye_n = last && (g_vrcap_parts & VRCAP_EYE) ? (uint32_t)(g_vr_eye_bytes / 4u) : 0u;
    cp.parts = g_vrcap_parts;
    size_t n = (g_vrcap_parts & VRCAP_FRAME) ? (size_t)FG_OW * FG_OH : (size_t)g_vrcap_rw * g_vrcap_rh;
    if (cp.eye_n > n)
        n = cp.eye_n;
    /* no CPU store into s.map here (the header of this file): the dispatch writes the seq the check looks for */
    if (!g_vrcap_nodispatch)
    {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_layout, 0, 1, &s.set[s.ring], 0, nullptr);
        vkCmdPushConstants(cmd, g_vrcap_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cp), &cp);
        vkCmdDispatch(cmd, VRCAP_GRID / 8u, (uint32_t)((n + VRCAP_GRID * 8u - 1u) / (VRCAP_GRID * 8u)), 1);
        g_blk_dispatches++;
    }
    g_vrcap_last = s.seq; /* recorded with nodispatch too: the sets are bound to the block either way */
    g_vrcap_n = c + 1u;
    if (last)
        __atomic_store_n(&g_vrcap_state, VRCAP_RECORDED, __ATOMIC_RELEASE);
}

/* recorded: once the last block's chain has run, did every block's? (each dispatch wrote its seq) */
static void vrcap_check(void)
{
    if (!marker_reached(g_vrcap[VRCAP_N - 1u].seq))
        return;
    if (g_vrcap_nodispatch)
    {
        flog(VR_LOG, "vrcap: saved nothing (nodispatch) - blocks %llu..%llu recorded and ran without the copy\n",
             (unsigned long long)g_vrcap[0].seq, (unsigned long long)g_vrcap[VRCAP_N - 1u].seq);
        __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
        return;
    }
    uint32_t bad = 0;
    for (uint32_t i = 0; i < VRCAP_N; i++)
        if (!vrcap_probe(g_vrcap[i].map, 64, nullptr))
        {
            flog(VR_LOG, "vrcap: buffer %u no longer readable - giving up\n", i);
            __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
            return;
        }
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        ps5vk_flush_cpu_cache(g_vrcap[i].map, 64);
        if (g_vrcap[i].map[0] != (uint32_t)g_vrcap[i].seq)
            bad |= 1u << i;
    }
    if (!bad)
    {
        __atomic_store_n(&g_vrcap_state, VRCAP_SAVING, __ATOMIC_RELEASE);
        return;
    }
    g_vrcap_tries++;
    flog(VR_LOG, "vrcap: try %u - blocks 0x%x of %llu.. did not run - %s\n", g_vrcap_tries, bad,
         (unsigned long long)g_vrcap[0].seq, g_vrcap_tries >= VRCAP_TRIES ? "giving up" : "again");
    g_vrcap_n = 0;
    __atomic_store_n(&g_vrcap_state, g_vrcap_tries >= VRCAP_TRIES ? VRCAP_OFF : VRCAP_ARMED, __ATOMIC_RELEASE);
}

/* off with buffers held: free them once no recorded block can still write them on the GPU (the last recorded one's
 * chain has run). True when nothing is held any more */
static bool vrcap_release(void)
{
    if (!g_vrcap[0].buf && !g_vrcap_eye)
        return true;
    if (g_vrcap_last != ~0ull && !marker_reached(g_vrcap_last))
        return false;
    vrcap_free();
    g_vrcap_last = ~0ull;
    return true;
}

/* the worker's switches poll (mvview.inc mvview_poll) */
static void vrcap_poll(void)
{
    static bool s_first = true;
    if (s_first)
    { /* a switch left behind (a crash, or replay.py stopped) would be taken by this first poll, while VR is not
       * running yet, and then block the next capture: it belongs to an earlier session */
        s_first = false;
        if (unlink(VRCAP_FLAG) == 0 || rmdir(VRCAP_FLAG) == 0)
            flog(VR_LOG, "vrcap: an earlier session's switch removed (%s)\n", VRCAP_FLAG);
    }
    const bool want = sw_on(VRCAP_FLAG);
    int st = __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE);
    if (want && !g_vrcap_seen && st == VRCAP_OFF)
    { /* st is from before the arm: going on with it would free the buffers just made (the OFF branch below) */
        if (!vrcap_release())
            return; /* the last capture's buffers still in use on the GPU: armed at a later poll (seen stays off) */
        vrcap_arm();
        g_vrcap_seen = want;
        return;
    }
    g_vrcap_seen = want;
    if ((st == VRCAP_ARMED || st == VRCAP_RECORDED) && TSC_NS(g_vrcap_armed_tsc, tsc()) > 30000000000ull)
    { /* off now; the buffers go once the last recorded block has run (vrcap_release) */
        flog(VR_LOG, "vrcap: no %u real frames in a row that ran, in 30 s (VR eye pairs running? the render size "
                     "steady?) - giving up\n", VRCAP_N);
        __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
        st = VRCAP_OFF;
    }
    if (st == VRCAP_RECORDED)
        vrcap_check();
    else if (st == VRCAP_OFF)
        (void)vrcap_release();
}

static bool vrcap_saving(void)
{
    return __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) == VRCAP_SAVING;
}

/* the writer thread (mvview.inc mv_writer): the set to /data, then off (the worker's next poll frees the buffers) */
static void vrcap_save(void)
{
    const uint64_t t0 = tsc();
    static char text[16384];
    int n = snprintf(text, sizeof(text), "vrcap 1 blocks %u hdr_words %u eye_w %u eye_h %u guard %u tex_w %u\n", VRCAP_N,
                     VRCAP_HDR, g_vr_eye_w, g_vr_eye_h, g_vr_guard, g_vr_tex_w);
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        const vrcap_slot &s = g_vrcap[i];
        ps5vk_flush_cpu_cache(s.map, g_vrcap_bytes); /* the GPU wrote it; its lines were clean */
        char path[96];
        snprintf(path, sizeof(path), VIVR_DIR "ps5-vrcap-%u.bin", i);
        cal_write_file(path, s.map, g_vrcap_bytes);
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "%u seq %llu ring %u rw %u rh %u classic %d tex %ux%u fovea %08x hud %08x eye %d | phase0 %08x phase1 %08x "
                      "| vr",
                      i, (unsigned long long)s.seq, s.ring, g_vrcap_rw, g_vrcap_rh, (int)s.classic, s.map[1], s.map[2],
                      s.map[3], s.map[4], i + 1u == VRCAP_N ? 1 : 0, s.phase0, s.phase1);
        uint32_t w[32];
        static_assert(sizeof(vr_stereo_push) == sizeof(w), "vr_stereo_push is 32 words (vrstereo.comp)");
        memcpy(w, &s.pc, sizeof(w));
        for (uint32_t k = 0; k < 32u; k++)
            n += snprintf(text + n, sizeof(text) - (size_t)n, " %08x", w[k]);
        n += snprintf(text + n, sizeof(text) - (size_t)n, " | prep");
        uint32_t p[26];
        static_assert(sizeof(fg_push_c) == sizeof(p), "fg_push_c is 26 words (mvfg_classic.comp)");
        memcpy(p, &s.prep, sizeof(p));
        for (uint32_t k = 0; k < 26u; k++)
            n += snprintf(text + n, sizeof(text) - (size_t)n, " %08x", p[k]);
        n += snprintf(text + n, sizeof(text) - (size_t)n, "\n");
    }
    ps5vk_flush_cpu_cache(g_vrcap_eye_map, g_vr_eye_bytes);
    cal_write_file(VIVR_DIR "ps5-vrcap-eye.bin", g_vrcap_eye_map, g_vr_eye_bytes);
    cal_write_file(VIVR_DIR "ps5-vrcap-index.txt", text, (size_t)n);
    flog(VR_LOG, "vrcap: saved %u blocks (%llu..%llu, render %ux%u) in %llu ms\n", VRCAP_N,
         (unsigned long long)g_vrcap[0].seq, (unsigned long long)g_vrcap[VRCAP_N - 1u].seq, g_vrcap_rw, g_vrcap_rh,
         (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull));
    __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
}
