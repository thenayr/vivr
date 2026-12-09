// replay_vrstereo.cpp - run VIVR's eye-pair pass (native/m3b3/vrstereo.comp) on the PC, on one real frame of a VR
// capture (vrcap.inc, replay.py capture) or a synthetic set (synth.py), with Mesa's CPU Vulkan driver (lavapipe).
// The Vulkan scaffolding is upstream's replay_mvfg.cpp (Swordpdf/ps5-mvfg PR #215, idarius).
//
// As vr.inc's vr_record_pair records a real frame's pair (gen < 0, tg = 1), with vr_stereo_init's bindings:
//   phase 2 (clear the marks: the buffer starts from nothing), 0 (marks + dmap), 1 (the eye pair), 3 (periphery)
//   0 src     the 4K frame (RGBA8, the generator's sampler: linear, clamped)
//   1 dep     the VR generator's dilated depth g_fg_dil (rgba16f, 2560x1440, the render size used)
//   2 eye     one eye texture (slot 0: tex_w x eye_h words; the guard bands stay 0)
//   3 tags    tag[3] the generator's HUD answer (push.txt "hud"; the boxes need flags bit 1 too)
//   4 land    the marks, (2 x eye_w x eye_h + 64 + 2 x eye_w x eye_h / 32) words (+ the fovea word, the gap marks), 0
//   5 stabz   the steadied depth g_fg_stab_z (r32f, 2560x1440)
//   6 dmap    phase 0's disparity per texel (r32f, 2560x1440)
//   7 say     the banner: nothing shown; word 7 the fovea word (0 = off), which phase 0 copies into land
//   8 panel   the menu panel: nothing shown
//   9 ui      the game's UI layer: transparent (3840x2160 RGBA8 of 0)
//  10 hands   the controllers: none drawn
//  11 hist    the history fill's history (rg32ui, rw x 2 rh; without it 8x8, never read)
//  12 hstate  its state words (vrhist.comp's header), 0 to start
// With a probe module (replay.py: vrstereo.comp with a binding 13 that marks the eye pixels taking the hole branch),
// the same dispatches run again on fresh marks, its eye texture compared word for word with the console module's.
// With "prep 1" in push.txt, dep and stabz are first made by mvfg_classic.comp PASS 1 (prep) from B's snapshot, with
// that pass's push constants (its history images start at 0).
// With phase1 bit 2 (the history fill, vr.inc vrhist.inc, docs/vr-gapfill.md): vrhist.comp (vrhist.spv) first, as
// vrhist_record runs it, from B's snapshot (snap.bin) in ring slot seq % 3, the frame and the last block's history
// ("hist <prev prefix>" in push.txt: <prev>.hist + <prev>.hstate; none or "-": from nothing, a reset), into <out>.hist
// (rw x 2 rh, 8 bytes a texel) and <out>.hstate (the 8 state words after the pair); phase1 bit 3 = seq & 1 (its half).
// B's snapshot tag (tags[seq % 3]) is set to seq: the captures hold no camera cuts' tags.
// With eye_geom bits 27-28 (Gap AA / Gap rows, vr.inc vrgapaa.inc): vrgapaa.comp (vrgapaa.spv) after phases 1 and 3,
// as vrgapaa_end runs it: the gaps' ends smoothed, then its marks cleared.
//
// usage: replay_vrstereo <in-dir> <push.txt> <spv-dir> <out-prefix> [probe]
//   in-dir:  frame.words (3840x2160 uint32); dil.bin (rw x rh half4) + stabz.bin (rw x rh float), or with prep:
//            snap.bin (rw x rh x (half2 motion, depth float bits))
//   push.txt "rw <rw> rh <rh>", "src <w> <h>" (the frame image's size: its rows past 2160 are 0), "vr <32 hex words>"
//            (vr_stereo_push), "phase0 <hex>", "phase1 <hex>", "fovea <hex>", "hud <hex>",
//            "prep <0|1> [<26 hex words> (fg_push_c)]"
//   spv-dir: vrstereo.spv, with probe vrstereo_probe.spv, with prep mvfgc1.spv, with the history vrhist.spv, with
//            Gap AA / Gap rows vrgapaa.spv
//   writes:  <out>.eye (the eye texture), with probe <out>.holes (2 eye_w x eye_h words, both eyes side by side: 0, or
//            for a pixel that took the hole branch 0x80000000 | y << 16 | x, where it looks into the frame, 4K px),
//            with prep <out>.dil, <out>.stabz (what PASS 1 made, rw x rh), with the history <out>.hist, <out>.hstate
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <string>
#include <vector>

#define CK(x)                                                                         \
    do                                                                                \
    {                                                                                 \
        VkResult r_ = (x);                                                            \
        if (r_ != VK_SUCCESS)                                                         \
        {                                                                             \
            fprintf(stderr, "%s:%d: %s -> %d\n", __FILE__, __LINE__, #x, (int)r_);    \
            exit(1);                                                                  \
        }                                                                             \
    } while (0)

/* vrstereo.comp's source frame, mvfg.inc's FG_RW x FG_RH images and its ring of three snapshots */
static const uint32_t W4 = 3840, H4 = 2160, RW = 2560, RH = 1440, RN = RW * RH;

static VkDevice dev;
static VkPhysicalDevice pd;
static VkQueue queue;
static uint32_t qfam;
static VkCommandPool pool;

static std::vector<char> read_file(const std::string &p, size_t want = 0)
{
    FILE *f = fopen(p.c_str(), "rb");
    if (!f)
    {
        fprintf(stderr, "cannot open %s\n", p.c_str());
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<char> d(n);
    if (n && fread(d.data(), 1, n, f) != n)
    {
        fprintf(stderr, "short read %s\n", p.c_str());
        exit(1);
    }
    fclose(f);
    if (want && n != want)
    {
        fprintf(stderr, "%s: %zu bytes, expected %zu\n", p.c_str(), n, want);
        exit(1);
    }
    return d;
}
static void write_file(const std::string &p, const void *d, size_t n)
{
    FILE *f = fopen(p.c_str(), "wb");
    if (!f || fwrite(d, 1, n, f) != n)
    {
        fprintf(stderr, "cannot write %s\n", p.c_str());
        exit(1);
    }
    fclose(f);
}

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}

struct Buf
{
    VkBuffer b;
    VkDeviceMemory m;
    void *p;
    size_t n;
};
static Buf make_buf(size_t n)
{
    Buf r{};
    r.n = n;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = n;
    ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    CK(vkCreateBuffer(dev, &ci, nullptr, &r.b));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, r.b, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CK(vkAllocateMemory(dev, &ai, nullptr, &r.m));
    CK(vkBindBufferMemory(dev, r.b, r.m, 0));
    CK(vkMapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, &r.p));
    memset(r.p, 0, n);
    return r;
}
static void free_buf(Buf &b)
{
    vkDestroyBuffer(dev, b.b, nullptr);
    vkFreeMemory(dev, b.m, nullptr);
}

struct Img
{
    VkImage i;
    VkDeviceMemory m;
    VkImageView v;
    uint32_t w, h, bpp;
};
static Img make_img(VkFormat f, uint32_t w, uint32_t h, uint32_t bpp)
{
    Img r{};
    r.w = w;
    r.h = h;
    r.bpp = bpp;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = f;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    CK(vkCreateImage(dev, &ci, nullptr, &r.i));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev, r.i, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = mem_type(mr.memoryTypeBits, 0);
    CK(vkAllocateMemory(dev, &ai, nullptr, &r.m));
    CK(vkBindImageMemory(dev, r.i, r.m, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = r.i;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = f;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CK(vkCreateImageView(dev, &vi, nullptr, &r.v));
    return r;
}

static VkCommandBuffer begin()
{
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    CK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CK(vkBeginCommandBuffer(cb, &bi));
    return cb;
}
static void submit(VkCommandBuffer cb)
{
    CK(vkEndCommandBuffer(cb));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    CK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    CK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(dev, pool, 1, &cb);
}
static void barrier(VkCommandBuffer cb)
{
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr,
                         0, nullptr);
}
/* to GENERAL, zeroed */
static void to_general(Img &im)
{
    VkCommandBuffer cb = begin();
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = im.i;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &ib);
    VkClearColorValue z{};
    VkImageSubresourceRange rr{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, im.i, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rr);
    submit(cb);
}
/* w x h texels at the image's top left (the render size used of an FG_RW x FG_RH image) */
static void upload(Img &im, const void *data, uint32_t w, uint32_t h)
{
    const size_t n = (size_t)w * h * im.bpp;
    Buf s = make_buf(n);
    memcpy(s.p, data, n);
    VkCommandBuffer cb = begin();
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cb, s.b, im.i, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    submit(cb);
    free_buf(s);
}
static std::vector<char> download(Img &im, uint32_t w, uint32_t h)
{
    const size_t n = (size_t)w * h * im.bpp;
    Buf s = make_buf(n);
    VkCommandBuffer cb = begin();
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cb, im.i, VK_IMAGE_LAYOUT_GENERAL, s.b, 1, &c);
    submit(cb);
    std::vector<char> d(n);
    memcpy(d.data(), s.p, n);
    free_buf(s);
    return d;
}

struct Pass
{
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pl;
    VkPipeline p;
    std::vector<VkDescriptorType> types;
};
static Pass make_pass(const std::string &spv, std::vector<VkDescriptorType> types, uint32_t push_bytes)
{
    Pass r{};
    r.types = types;
    std::vector<VkDescriptorSetLayoutBinding> b(types.size());
    for (size_t i = 0; i < types.size(); i++)
        b[i] = {(uint32_t)i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = (uint32_t)b.size();
    dci.pBindings = b.data();
    CK(vkCreateDescriptorSetLayout(dev, &dci, nullptr, &r.dsl));
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes};
    VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &r.dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &pr;
    CK(vkCreatePipelineLayout(dev, &pci, nullptr, &r.pl));
    std::vector<char> code = read_file(spv);
    VkShaderModuleCreateInfo sci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    sci.codeSize = code.size();
    sci.pCode = (const uint32_t *)code.data();
    VkShaderModule sm;
    CK(vkCreateShaderModule(dev, &sci, nullptr, &sm));
    VkComputePipelineCreateInfo cci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = sm;
    cci.stage.pName = "main";
    cci.layout = r.pl;
    CK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &r.p));
    return r;
}

static VkDescriptorPool dpool;
static VkSampler sampler;
struct Bind
{
    Img *img;
    Buf *buf;
};
static VkDescriptorSet make_set(Pass &ps, std::vector<Bind> bs)
{
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &ps.dsl;
    VkDescriptorSet s;
    CK(vkAllocateDescriptorSets(dev, &ai, &s));
    std::vector<VkDescriptorImageInfo> ii(bs.size());
    std::vector<VkDescriptorBufferInfo> bi(bs.size());
    std::vector<VkWriteDescriptorSet> w(bs.size());
    for (size_t i = 0; i < bs.size(); i++)
    {
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[i].dstSet = s;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = ps.types[i];
        if (ps.types[i] == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
        {
            bi[i] = {bs[i].buf->b, 0, VK_WHOLE_SIZE};
            w[i].pBufferInfo = &bi[i];
        }
        else
        {
            ii[i] = {ps.types[i] == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ? sampler : VK_NULL_HANDLE, bs[i].img->v,
                     VK_IMAGE_LAYOUT_GENERAL};
            w[i].pImageInfo = &ii[i];
        }
    }
    vkUpdateDescriptorSets(dev, (uint32_t)w.size(), w.data(), 0, nullptr);
    return s;
}
static void run(VkCommandBuffer cb, Pass &ps, VkDescriptorSet s, const void *pc, uint32_t pc_bytes, uint32_t gx,
                uint32_t gy)
{
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, ps.p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, ps.pl, 0, 1, &s, 0, nullptr);
    vkCmdPushConstants(cb, ps.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, pc_bytes, pc);
    vkCmdDispatch(cb, gx, gy, 1);
    barrier(cb);
}

/* push.txt: "<key> <values...>" lines */
static bool key_words(const std::string &text, const char *key, uint32_t *out, int n)
{
    const std::string k = std::string("\n") + key + " ";
    const size_t at = ("\n" + text).find(k);
    if (at == std::string::npos)
        return false;
    const char *p = text.c_str() + at + strlen(key) + 1;
    for (int i = 0; i < n; i++)
    {
        char *e;
        out[i] = (uint32_t)strtoul(p, &e, 16);
        if (e == p)
            return false;
        p = e;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 4)
    {
        fprintf(stderr, "usage: replay_vrstereo <in-dir> <push.txt> <spv-dir> <out-prefix> [probe]\n");
        return 2;
    }
    const std::string in = argv[1], spv = argv[3], outp = argv[4];
    const bool probe = argc > 5 && strcmp(argv[5], "probe") == 0;
    std::string text;
    {
        std::vector<char> p = read_file(argv[2]);
        text.assign(p.begin(), p.end());
    }
    uint32_t size[2], src_wh[2], vr[32], phase0, phase1, fovea, hud, prep_on, prep[26] = {};
    {
        uint32_t rw = 0, rh = 0;
        const size_t at = text.find("\nsrc ");
        if (sscanf(text.c_str(), "rw %u rh %u", &rw, &rh) != 2 || at == std::string::npos ||
            sscanf(text.c_str() + at, "\nsrc %u %u", &src_wh[0], &src_wh[1]) != 2 || !key_words(text, "vr", vr, 32) ||
            !key_words(text, "phase0", &phase0, 1) || !key_words(text, "phase1", &phase1, 1) ||
            !key_words(text, "fovea", &fovea, 1) || !key_words(text, "hud", &hud, 1) ||
            !key_words(text, "prep", &prep_on, 1))
        {
            fprintf(stderr, "push.txt: rw rh, src, vr (32 words), phase0, phase1, fovea, hud, prep\n");
            return 1;
        }
        size[0] = rw, size[1] = rh;
        if (prep_on)
        { /* "prep 1 <26 words>": the words after the flag */
            uint32_t all[27];
            if (!key_words(text, "prep", all, 27))
            {
                fprintf(stderr, "push.txt: prep 1 needs fg_push_c's 26 words\n");
                return 1;
            }
            memcpy(prep, all + 1, sizeof(prep));
        }
    }
    const uint32_t rw = size[0], rh = size[1];
    /* the history fill (phase1 bit 2): "hist <prev prefix | ->" */
    const bool hist_on = (phase1 & 4u) != 0u;
    std::string hist_prev = "-";
    {
        const size_t at = ("\n" + text).find("\nhist ");
        char prevp[1024] = {};
        if (at != std::string::npos && sscanf(text.c_str() + at, "hist %1023s", prevp) != 1)
        {
            fprintf(stderr, "push.txt: hist <prev prefix | ->\n");
            return 1;
        }
        if (at != std::string::npos)
            hist_prev = prevp;
    }
    if (src_wh[0] != W4 || src_wh[1] < H4 || src_wh[1] > 4096)
    {
        fprintf(stderr, "frame image %ux%u: the eye pass reads a 3840-wide frame of 2160 rows or more\n", src_wh[0], src_wh[1]);
        return 1;
    }
    if (rw < 64 || rh < 36 || rw > RW || rh > RH)
    {
        fprintf(stderr, "render size %ux%u: outside the generator's 2560x1440 images\n", rw, rh);
        return 1;
    }
    /* vr_stereo_push: [0] seq [1] slot [2] rw [3] rh ... [31] eye_geom (bits 0-9 eye_w/32, 10-19 eye_h/8, 20-26 guard/32) */
    vr[1] = 0; /* one eye texture here: slot 0 */
    const uint32_t eg = vr[31], ew = (eg & 0x3ffu) * 32u, eh = ((eg >> 10) & 0x3ffu) * 8u, gw = ((eg >> 20) & 0x7fu) * 32u;
    const uint32_t tex_w = 2u * ew + 3u * gw;
    if (!ew || !eh || vr[2] != rw || vr[3] != rh)
    {
        fprintf(stderr, "push: eye geometry %ux%u, render %ux%u (push.txt %ux%u)\n", ew, eh, vr[2], vr[3], rw, rh);
        return 1;
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VkInstance inst;
    CK(vkCreateInstance(&ici, nullptr, &inst));
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst, &n, nullptr);
    if (!n)
    {
        fprintf(stderr, "no Vulkan device (lavapipe: VK_ICD_FILENAMES / VK_DRIVER_FILES)\n");
        return 1;
    }
    std::vector<VkPhysicalDevice> pds(n);
    vkEnumeratePhysicalDevices(inst, &n, pds.data());
    pd = pds[0];
    VkPhysicalDeviceProperties props;
    if (const char *want = getenv("REPLAY_DEVICE"))
        for (VkPhysicalDevice d : pds)
        {
            vkGetPhysicalDeviceProperties(d, &props);
            if (strstr(props.deviceName, want))
                pd = d;
        }
    vkGetPhysicalDeviceProperties(pd, &props);
    fprintf(stderr, "device: %s\n", props.deviceName);
    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf.data());
    for (qfam = 0; qfam < qn && !(qf[qfam].queueFlags & VK_QUEUE_COMPUTE_BIT); qfam++)
        ;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = qfam;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkPhysicalDeviceFeatures feats{};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.pEnabledFeatures = &feats;
    CK(vkCreateDevice(pd, &dci, nullptr, &dev));
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = qfam;
    CK(vkCreateCommandPool(dev, &cpi, nullptr, &pool));
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 32},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 48}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 8;
    dpi.poolSizeCount = 3;
    dpi.pPoolSizes = ps;
    CK(vkCreateDescriptorPool(dev, &dpi, nullptr, &dpool));
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; /* mvfg.inc g_fg_sampler */
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    CK(vkCreateSampler(dev, &sci, nullptr, &sampler));

    const VkDescriptorType ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                           CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    /* vr_stereo_init's layout; the probe's binding 13 (its hole marks) after */
    const std::vector<VkDescriptorType> stereo_types = {CS, ST, SB, SB, SB, ST, ST, SB, SB, CS, SB, ST, SB};
    std::vector<VkDescriptorType> probe_types = stereo_types;
    probe_types.push_back(SB);

    Img src = make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, src_wh[1], 4), ui = make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, H4, 4);
    Img dep = make_img(VK_FORMAT_R16G16B16A16_SFLOAT, RW, RH, 8), stabz = make_img(VK_FORMAT_R32_SFLOAT, RW, RH, 4);
    Img dmap = make_img(VK_FORMAT_R32_SFLOAT, RW, RH, 4);
    for (Img *im : {&src, &ui, &dep, &stabz, &dmap})
        to_general(*im);
    upload(src, read_file(in + "/frame.words", (size_t)W4 * H4 * 4).data(), W4, H4);

    if (prep_on)
    {
        /* mvfg_classic.comp PASS 1 as mvfg_record runs it: B's snapshot in ring slot seq % 3 (2560 texels a row), the
         * dilated depth into dep, the steadied into stabz; keys, level 0 and the history images as scratch */
        Pass p1 = make_pass(spv + "/mvfgc1.spv", {SB, ST, SB, ST, ST, ST, ST, ST}, 104);
        Buf snap = make_buf((size_t)RN * 8 * 3), keys = make_buf((size_t)RN * 4 * 2);
        Img l0a = make_img(VK_FORMAT_R16G16B16A16_SFLOAT, RW, RH, 8), l0b = make_img(VK_FORMAT_R16G16B16A16_SFLOAT, RW, RH, 8);
        Img h0 = make_img(VK_FORMAT_R32G32_SFLOAT, RW, RH, 8), h1 = make_img(VK_FORMAT_R32G32_SFLOAT, RW, RH, 8);
        for (Img *im : {&l0a, &l0b, &h0, &h1})
            to_general(*im);
        const std::vector<char> sn = read_file(in + "/snap.bin", (size_t)rw * rh * 8);
        const uint32_t slot = prep[0] % 3u; /* fg_push_c.seq: slot_of(pc.seq) */
        for (uint32_t y = 0; y < rh; y++)
            memcpy((char *)snap.p + ((size_t)slot * RN + (size_t)y * RW) * 8, sn.data() + (size_t)y * rw * 8, (size_t)rw * 8);
        VkDescriptorSet s1 = make_set(p1, {{nullptr, &snap}, {&dep}, {nullptr, &keys}, {&l0a}, {&l0b}, {&h0}, {&h1}, {&stabz}});
        VkCommandBuffer cb = begin();
        run(cb, p1, s1, prep, sizeof(prep), (rw + 7u) / 8u, (rh + 7u) / 8u);
        submit(cb);
        const std::vector<char> d = download(dep, rw, rh), z = download(stabz, rw, rh);
        write_file(outp + ".dil", d.data(), d.size());
        write_file(outp + ".stabz", z.data(), z.size());
    }
    else
    {
        upload(dep, read_file(in + "/dil.bin", (size_t)rw * rh * 8).data(), rw, rh);
        upload(stabz, read_file(in + "/stabz.bin", (size_t)rw * rh * 4).data(), rw, rh);
    }

    const size_t eye_words = (size_t)tex_w * eh, cells = 2u * (size_t)ew * eh, land_words = cells + 64u + cells / 32u;
    Buf eye = make_buf(eye_words * 4), tags = make_buf(64), land = make_buf(land_words * 4);
    Buf say = make_buf(4096), panel = make_buf(4096), hands = make_buf(4096), holes = make_buf(cells * 4);
    /* Gap AA / Gap rows (eye_geom bits 27-28): vrgapaa.comp after the pair (vrgapaa_end) */
    const uint32_t eye_geom = vr[31];
    const bool gapaa = (eye_geom & 0x18000000u) != 0u;
    Pass aa_pass = gapaa ? make_pass(spv + "/vrgapaa.spv", {SB, SB}, 12) : Pass{};
    VkDescriptorSet aa_set = gapaa ? make_set(aa_pass, {{nullptr, &eye}, {nullptr, &land}}) : VK_NULL_HANDLE;
    ((uint32_t *)say.p)[7] = fovea; /* vr_gaze_poll's word: phase 0 copies it for the pair */
    ((uint32_t *)tags.p)[3] = hud;  /* mvfg_classic.comp PASS 7's answer: the minimap / compass boxes up */

    /* vr_record_pair's dispatches for one pair; returns the eye texture */
    auto pair = [&](Pass &ps, VkDescriptorSet set) {
        memset(land.p, 0, land_words * 4);
        memset(eye.p, 0, eye_words * 4);
        memset(holes.p, 0, holes.n);
        uint32_t pc[32];
        memcpy(pc, vr, sizeof(pc));
        const uint32_t tag = phase1 & 0xffff0000u, eye_gx = (2u * ew) / 8u, eye_gy = eh / 8u;
        VkCommandBuffer cb = begin();
        pc[10] = tag | 2u; /* the marks from nothing, as for the first frames (frame < VR_LAND_CLEAR_RUN) */
        run(cb, ps, set, pc, sizeof(pc), eye_gx, eye_gy);
        pc[10] = (phase0 & ~3u) | 0u;
        run(cb, ps, set, pc, sizeof(pc), (rw + 7u) / 8u, (rh + 7u) / 8u);
        pc[10] = (phase1 & ~3u) | 1u;
        run(cb, ps, set, pc, sizeof(pc), eye_gx, eye_gy);
        pc[10] = (phase1 & ~3u) | 3u;
        run(cb, ps, set, pc, sizeof(pc), (ew + 7u) / 8u, ((eh + 1u) / 2u + 7u) / 8u);
        if (gapaa)
        {
            uint32_t apc[3] = {pc[1], eye_geom, vr[9] & 4u}; /* slot, eye_geom, flags: smooth (the layer's format) */
            run(cb, aa_pass, aa_set, apc, sizeof(apc), (ew / 16u + 7u) / 8u, (eh + 7u) / 8u);
            apc[2] = 1u; /* then clear the marks */
            run(cb, aa_pass, aa_set, apc, sizeof(apc), (ew / 16u + 7u) / 8u, (eh + 7u) / 8u);
        }
        submit(cb);
        return std::vector<uint32_t>((uint32_t *)eye.p, (uint32_t *)eye.p + eye_words);
    };
    /* the history fill: its image (rw x 2 rh: two halves, vrhist.inc), state words, and pass (vrhist_record) */
    const uint32_t seq = vr[0];
    Img hist = hist_on ? make_img(VK_FORMAT_R32G32_UINT, rw, 2u * rh, 8) : make_img(VK_FORMAT_R32G32_UINT, 8, 8, 8);
    to_general(hist);
    Buf hstate = make_buf(64);
    memset(hstate.p, 0, 64);
    std::vector<Bind> binds = {{&src}, {&dep}, {nullptr, &eye}, {nullptr, &tags}, {nullptr, &land}, {&stabz}, {&dmap},
                               {nullptr, &say}, {nullptr, &panel}, {&ui}, {nullptr, &hands}, {&hist}, {nullptr, &hstate}};
    if (hist_on)
    {
        bool reset = hist_prev == "-";
        if (!reset)
        {
            const std::vector<char> hp = read_file(hist_prev + ".hist"), st = read_file(hist_prev + ".hstate", 64);
            reset = hp.size() != (size_t)rw * rh * 16u; /* another render size */
            if (!reset)
            {
                upload(hist, hp.data(), rw, 2u * rh);
                memcpy(hstate.p, st.data(), 64);
            }
        }
        Buf snapb = make_buf((size_t)RN * 8 * 3);
        const std::vector<char> sn = read_file(in + "/snap.bin", (size_t)rw * rh * 8);
        for (uint32_t y = 0; y < rh; y++)
            memcpy((char *)snapb.p + ((size_t)(seq % 3u) * RN + (size_t)y * RW) * 8, sn.data() + (size_t)y * rw * 8,
                   (size_t)rw * 8);
        ((uint32_t *)tags.p)[seq % 3u] = seq; /* B's snapshot, clean (no cut, no menu) */
        Pass hpass = make_pass(spv + "/vrhist.spv", {CS, SB, SB, SB, ST, ST, ST}, 11 * 4);
        uint32_t hpc[11];
        const float e2s = (float)W4 / (float)ew;
        hpc[0] = seq, hpc[1] = rw, hpc[2] = rh, hpc[3] = rh;
        memcpy(&hpc[4], &vr[4], 5 * 4); /* sx sy near_z k cap */
        memcpy(&hpc[9], &e2s, 4);
        hpc[10] = (vr[9] & 1u) | ((vr[29] & 1u) << 1) | (reset ? 4u : 0u); /* HDR, steadied depth, start again */
        VkDescriptorSet hs = make_set(hpass, {{&src}, {nullptr, &snapb}, {nullptr, &tags}, {nullptr, &hstate}, {&hist},
                                              {&dep}, {&stabz}});
        const uint32_t resets0 = ((uint32_t *)hstate.p)[4];
        const auto t0 = std::chrono::steady_clock::now();
        VkCommandBuffer cb = begin();
        run(cb, hpass, hs, hpc, sizeof(hpc), (rw + 7u) / 8u, (rh + 7u) / 8u);
        submit(cb);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const std::vector<char> hc = download(hist, rw, 2u * rh);
        write_file(outp + ".hist", hc.data(), hc.size());
        fprintf(stderr, "history: %s (%u resets); pass %.1f ms (lavapipe)\n",
                ((uint32_t *)hstate.p)[4] != resets0 ? "started again" : "from the last block", ((uint32_t *)hstate.p)[4],
                ms);
        phase1 = (phase1 & ~8u) | ((seq & 1u) << 3); /* vrhist_record's g_vrhist_phase: the half it wrote */
    }
    Pass st = make_pass(spv + "/vrstereo.spv", stereo_types, sizeof(vr));
    const auto tp0 = std::chrono::steady_clock::now();
    const std::vector<uint32_t> out = pair(st, make_set(st, binds));
    fprintf(stderr, "pair: %.1f ms (lavapipe)\n",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tp0).count());
    write_file(outp + ".eye", out.data(), out.size() * 4);
    if (hist_on)
    {
        const uint32_t *w = (const uint32_t *)hstate.p;
        write_file(outp + ".hstate", w, 64);
        fprintf(stderr, "history: covered %.1f %% of the sampled hole pixels (%u of %u, every 64th of phase 1)\n",
                w[5] ? 100.0 * (double)w[6] / (double)w[5] : 0.0, w[6], w[5]);
    }
    fprintf(stderr, "eye pair %ux%u per eye (texture %ux%u), render %ux%u, flags %08x, phase0 %08x, phase1 %08x, stab %08x, "
                    "fovea %08x%s\n",
            ew, eh, tex_w, eh, rw, rh, vr[9], phase0, phase1, vr[29], fovea, prep_on ? ", depth made by PASS 1" : "");
    if (probe)
    {
        binds.push_back({nullptr, &holes});
        Pass pr = make_pass(spv + "/vrstereo_probe.spv", probe_types, sizeof(vr));
        const std::vector<uint32_t> again = pair(pr, make_set(pr, binds));
        size_t differ = 0, marked = 0;
        for (size_t i = 0; i < eye_words; i++)
            differ += again[i] != out[i];
        const uint32_t *h = (const uint32_t *)holes.p;
        const size_t hn = cells;
        for (size_t i = 0; i < hn; i++)
            marked += h[i] != 0u;
        write_file(outp + ".holes", h, hn * 4);
        fprintf(stderr, "probe: %zu hole pixels (%.2f %%); its eye texture %s\n", marked, 100.0 * (double)marked / (double)hn,
                differ ? "DIFFERS from the module's" : "is the module's, word for word");
        if (differ)
            fprintf(stderr, "probe: %zu words differ\n", differ);
    }
    return 0;
}
