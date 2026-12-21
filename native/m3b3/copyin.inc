/* copyin.inc - the game's frame copied into LSFG's ring image by the GPU, as the first work of the inline block that
 * reads it (included by loop_label_inline.inc). It replaces the worker's CPU copy (frame_copy, ~5 ms of streaming
 * stores plus a source cache flush per frame; on the owner's PS5 Pro 13.60 in VR the copyin stage measured a 4.6 ms
 * median, 7.4 ms max, a real frame). Ported from upstream ps5-mvfg a788fb3 ('Latency: the frame copy-in on the GPU'),
 * stripped to the copy itself - NOT upstream's early timing (early.inc) nor its three-core CPU copies.
 *
 * ON by default since c117 (2026-12-07, owner's choice after the console A/B below); /data/vivr/ps5-fg-gpucopy-off
 * (present) = the worker's CPU copy, as before c116. Read live (copyin_poll) and each block decides on its own, so the
 * switch is safe to flip between blocks - the first thing to try if a picture or timing regression appears.
 *
 * The A/B (c116, PS5 Pro 13.60, VR, BALANCED / PSSR 45 %, docs/vr-tests.md 2026-12-07): the copy costs 0.13-0.14 ms
 * of GPU a block and frees the worker's ~4.6 ms of CPU a real frame. Headset flips taken > 5 ms late: club 0.89 %
 * (GPU) vs 1.43 % (CPU), driving 1.30 % vs 2.42 %; our block due while the game's frame was still on the GPU: club
 * 13.5 % vs 36.2 %, driving 2.5 % vs 0.8 % (both small); no game frame ran long on either path.
 *
 * Both sides are wrapped as storage buffers over their existing mappings with the driver's ps5vk_ps5_memory_at
 * (borrowed memory: nothing is allocated or unmapped; the same entry point the zero-copy build uses). The game's
 * display buffer and the ring image have the same tiled 4K layout, which is why the CPU copy is a plain memcpy, so the
 * shader copies raw 16-byte words - 10-bit (HDR) 2:10:10:10 words included, with no conversion.
 *
 * Ordering (VIVR keeps its existing late-timing copy flag; this does not touch it): the copyin is recorded first in
 * the block's command buffer, so ps5vk_ps5_build_inline wraps the whole block - the copyin included - behind the wait
 * for copy_flag >= seq. The worker raises that flag (raise_copy_flag) only after the ring image's last reader is done
 * (present seq-3) and its output set is free (present seq-2), exactly as it gated the CPU copy. The chain runs in the
 * game's DCB after the game's NEXT frame label, so src (frame seq's display buffer, reused only by seq+2, which comes
 * after the block on the GPU) is intact. A memory barrier orders the copy before the generator and the eye pairs read
 * the ring image. A block that never ran (missed, or its marker timed out) leaves the ring image stale, so the present
 * thread copies that frame in on the CPU before it is shown or the next block reads it (present_frame_job). */

#include "copyin_spv.h"

#define CI_CACHE 8 /* the game's 2 display buffers, 3 ring images, and room for a re-registration */
#define CI_LOG VIVR_DIR "ps5-worker.txt"

struct ci_buf
{
    uintptr_t addr;
    VkBuffer buffer;
    VkDeviceMemory memory;
};

static bool g_ci_ready = false;
static volatile bool g_ci_on = true; /* default ON (c117): the CPU copy only with /data/vivr/ps5-fg-gpucopy-off */
#define CI_OFF_FLAG VIVR_DIR "ps5-fg-gpucopy-off"
static VkDevice g_ci_device = VK_NULL_HANDLE;
static VkPipeline g_ci_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_ci_playout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_ci_dsl = VK_NULL_HANDLE;
static VkDescriptorPool g_ci_pool = VK_NULL_HANDLE;
static VkDescriptorSet g_ci_set = VK_NULL_HANDLE;
static ci_buf g_ci_bufs[CI_CACHE] = {};
static uint32_t g_ci_next = 0;
static uint64_t g_ci_blocks = 0, g_ci_fallbacks = 0, g_ci_buffers_made = 0, g_ci_failures = 0, g_ci_switches = 0;

/* the driver's borrowed-memory entry point (patch_driver_memory_at.py). Weak: VIVR's default (non-zero-copy) build
 * never referenced it before, and a driver without it must still link - then the symbol is null and the CPU copies. */
extern "C" VkResult ps5vk_ps5_memory_at(VkDevice device, void *address, uint64_t bytes, VkDeviceMemory *out)
    __attribute__((weak));

static void copyin_init(VkDevice device)
{
    g_ci_device = device;
    g_ci_on = !sw_on(CI_OFF_FLAG); /* default ON; read once here, then live (copyin_poll) */
    if (!ps5vk_ps5_memory_at) /* the driver has no borrowed-memory entry point: the CPU copies the frames */
    {
        g_ci_ready = false;
        flog(CI_LOG, "copyin: GPU copy-in UNAVAILABLE - the driver has no ps5vk_ps5_memory_at; the CPU copies\n");
        return;
    }
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_copyin_spv_words * 4;
    smi.pCode = g_copyin_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(device, &smi, nullptr, &module);
    VkDescriptorSetLayoutBinding b[2] = {};
    for (uint32_t i = 0; i < 2; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    if (r == VK_SUCCESS)
        r = vkCreateDescriptorSetLayout(device, &lci, nullptr, &g_ci_dsl);
    VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_ci_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &pcr;
    if (r == VK_SUCCESS)
        r = vkCreatePipelineLayout(device, &pci, nullptr, &g_ci_playout);
    VkComputePipelineCreateInfo cpi = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = module;
    cpi.stage.pName = "main";
    cpi.layout = g_ci_playout;
    cpi.basePipelineIndex = -1;
    if (r == VK_SUCCESS)
    {
        lsfg_heap_scope(1); /* the compiler's small blocks from our own arena, not the game's heap (heap.cpp; arena 2's finding 1) */
        r = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpi, nullptr, &g_ci_pipe);
        lsfg_heap_scope(-1);
    }
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (r == VK_SUCCESS)
        r = vkCreateDescriptorPool(device, &dpi, nullptr, &g_ci_pool);
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = g_ci_pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g_ci_dsl;
    if (r == VK_SUCCESS)
        r = vkAllocateDescriptorSets(device, &ai, &g_ci_set);
    if (module != VK_NULL_HANDLE)
        vkDestroyShaderModule(device, module, nullptr);
    g_ci_ready = r == VK_SUCCESS;
    /* not ready: copyin_record returns false and the CPU copy runs - the switch has no effect */
    flog(CI_LOG, "copyin: GPU copy-in pipeline %s (%d); frame copy-in on the %s (ps5-fg-gpucopy-off %s)\n",
         g_ci_ready ? "ready" : "UNAVAILABLE - the CPU copies the frames", (int)r,
         (g_ci_ready && g_ci_on) ? "GPU" : "CPU", g_ci_on ? "absent" : "present");
}

/* a storage buffer over the g_buf_bytes at addr (a display buffer or a ring image), made once and kept. Descriptors
 * are written into the command buffer when a dispatch is recorded, so a buffer replaced here after its last recording
 * is no longer referenced. */
static VkBuffer copyin_buffer(uintptr_t addr)
{
    for (const ci_buf &c : g_ci_bufs)
        if (c.addr == addr && c.buffer != VK_NULL_HANDLE)
            return c.buffer;
    ci_buf &c = g_ci_bufs[g_ci_next];
    g_ci_next = (g_ci_next + 1) % CI_CACHE;
    if (c.buffer != VK_NULL_HANDLE)
        vkDestroyBuffer(g_ci_device, c.buffer, nullptr);
    if (c.memory != VK_NULL_HANDLE)
        vkFreeMemory(g_ci_device, c.memory, nullptr);
    c = ci_buf{};
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = (VkDeviceSize)g_buf_bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = ps5vk_ps5_memory_at(g_ci_device, (void *)addr, (uint64_t)g_buf_bytes, &c.memory);
    if (r == VK_SUCCESS)
        r = vkCreateBuffer(g_ci_device, &bci, nullptr, &c.buffer);
    if (r == VK_SUCCESS)
        r = vkBindBufferMemory(g_ci_device, c.buffer, c.memory, 0);
    g_ci_buffers_made++;
    flog(CI_LOG, "copyin: buffer at %p (%llu bytes) -> %d\n", (void *)addr, (unsigned long long)g_buf_bytes, (int)r);
    if (r != VK_SUCCESS)
    {
        if (c.buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(g_ci_device, c.buffer, nullptr);
        if (c.memory != VK_NULL_HANDLE)
            vkFreeMemory(g_ci_device, c.memory, nullptr);
        c = ci_buf{};
        return VK_NULL_HANDLE;
    }
    c.addr = addr;
    return c.buffer;
}

/* one g_buf_bytes copy from src to dst on the GPU, then a barrier; false (nothing recorded) when it cannot be made.
 * The dispatch is counted (g_blk_dispatches) and ends the BLK_COPYIN stage, so vr.inc's GPU clock (while
 * /data/vivr/ps5-fg-vr-timing exists) times it as the block's first stage, like every other. */
static bool ci_copy(VkCommandBuffer cmd, const void *src, void *dst)
{
    if (!g_ci_ready || !src || !dst || (g_buf_bytes & 15u) != 0)
        return false;
    const VkBuffer s = copyin_buffer((uintptr_t)src), d = copyin_buffer((uintptr_t)dst);
    if (s == VK_NULL_HANDLE || d == VK_NULL_HANDLE)
    {
        g_ci_failures++;
        return false;
    }
    const VkDescriptorBufferInfo bi[2] = {{s, 0, VK_WHOLE_SIZE}, {d, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[2] = {};
    for (uint32_t i = 0; i < 2; i++)
    {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = g_ci_set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(g_ci_device, 2, w, 0, nullptr);
    const uint32_t n = (uint32_t)(g_buf_bytes / 16u);
    const uint32_t groups = (n + 63u) / 64u;
    const uint32_t pc[2] = {n, groups * 64u};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_ci_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_ci_playout, 0, 1, &g_ci_set, 0, nullptr);
    vkCmdPushConstants(cmd, g_ci_playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
    vkCmdDispatch(cmd, groups, 1, 1);
    g_blk_dispatches++;
    /* what follows (the generator, the eye pairs) reads the copy */
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
    blk_stage(BLK_COPYIN);
    return true;
}

/* the copy-in, first in the block; true when it was recorded (the worker then skips its CPU copy) */
static bool copyin_record(VkCommandBuffer cmd, const void *src, void *dst)
{
    if (!g_ci_on || !ci_copy(cmd, src, dst))
        return false;
    g_ci_blocks++;
    return true;
}

static void copyin_poll(void)
{
    const bool on = !sw_on(CI_OFF_FLAG);
    if (on != g_ci_on)
    {
        g_ci_on = on;
        g_ci_switches++;
        flog(CI_LOG, "live: frame copy-in on the %s (" CI_OFF_FLAG " %s%s)\n", (g_ci_ready && on) ? "GPU" : "CPU",
             on ? "absent" : "present", (on && !g_ci_ready) ? "; pipeline UNAVAILABLE, the CPU still copies" : "");
    }
}

static void copyin_counters_append(void)
{
    flog(VIVR_DIR "ps5-lsfg-run.txt",
         "copyin: %s %s | gpu blocks %llu cpu fallbacks %llu failures %llu buffers %llu switches %llu\n",
         g_ci_ready ? "ready" : "UNAVAILABLE", g_ci_on ? "GPU" : "CPU",
         (unsigned long long)g_ci_blocks, (unsigned long long)g_ci_fallbacks, (unsigned long long)g_ci_failures,
         (unsigned long long)g_ci_buffers_made, (unsigned long long)g_ci_switches);
}
