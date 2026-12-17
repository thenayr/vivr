/* mvfg.inc - the game MOTION-VECTOR FRAME GENERATION (G6_MVFG=1; 2026-11-28, AI-assisted; MVFG-DESIGN.md phase 3,
 * HANDOFF item 51). Included by loop_label_inline.inc after mvview.inc (it uses mvview's upscaler hook, its
 * descriptor snapshot mv_snapshot and its two dummy views for the game's motion and depth).
 *
 * This generator is the default (since v0.5); /data/vivr/ps5-fg-lsfg (live, or the menu's Generator row) switches the chain
 * to LSFG, removing it switches back (LSFG's history restarts when it comes on). Everything else stays: the inline block, the frame ring, the output images the present thread
 * shows, the pacing. Per block j (recorded at frame j's publish, run at frame j+1's flip - item 50's command-buffer
 * ring keeps its tables and push constants alive until then):
 *   pass 0  snapshot the live motion + depth (frame j+1's, items 48/50) into ring slot (j+1) % 3, tagged j+1;
 *   then, if the previous block snapshotted frame j:
 *   pass 1  dilate frame j's motion (nearest depth in 3x3); clear the scatter keys and level 0
 *   pass 2,3 scatter B's texels to t (2x2, nearest depth wins: atomicMax), then their motion
 *   pass 4,5 pyramid down (farthest valid) and up (holes take the parent), per generated frame
 *   pass 7  (HUD rectangles on) is the minimap / compass up? once per block, for both resolves
 *   pass 6  resolve each generated frame at 4K into LSFG's output image (mvfg.comp has the details).
 * The GPU checks the tags itself: a frame whose snapshot never ran is shown as itself, not guessed. */

#include "mvfg_spv.h"
#if G6_VR
#include "mvfg_classic_spv.h" /* the VR generator (mvfg_classic.comp) */
#endif

#define FG_RW 2560u
#define FG_RH 1440u
#define FG_OW 3840u
#define FG_OH 2160u
/* build 23: 9 levels (down to 5x3), was 6 (down to 40x23). A hole wider than the coarsest cell (64 texels) found no
 * valid parent and kept motion 0: at the screen's edge in a pan faster than ~145 px a frame (and beside near objects)
 * the generated frame showed A and B unwarped, blended - a band of double image (real frames, 11.60, 219 px/frame:
 * the band matched A unwarped). With 9 levels every hole gets the farthest motion around it. */
#define FG_LEVELS 9
#define FG_PASSES 10 /* 8 = the Guard (mvfg.comp, guard_dispatch below), 9 = the hybrid's UI save / restore */
/* pass 7 half_ 1 (the HUD elements' votes): work groups of 64, one grid point per invocation (mvfg.comp, which has the
 * same number as its own FG_HUD_GROUPS: keep the two equal) - the boxes
 * hold 7233 points today (114 groups); more points than invocations are still all taken, a few per invocation */
#define FG_HUD_GROUPS 128u

struct fg_push
{
    uint32_t seq, ntimes;
    float t0, t1, t;
    uint32_t half_, hud_mask, stale; /* stale: bit 0 = no new motion (a menu), bit 1 = this frame starts a camera cut */
    float q_ab[4]; /* hud_mask bit 5 (VR step 3): the head's turn B -> A (mvfg.comp head_map) */
    float tan_[2]; /* the image's half-width and half-height tangents */
    uint32_t stab; /* PASS 1, VR: FG_STAB_* */
};
static_assert(sizeof(fg_push) == 60 && __builtin_offsetof(fg_push, q_ab) == 32,
              "fg_push must match mvfg.comp's push constants (vec4 q_ab 16-aligned)");
#if G6_VR
/* the VR generator's push constants (mvfg_classic.comp): the size of the pass's render / pyramid level per dispatch,
 * and hud_mask bit 0 HUD rectangles, bit 1 10-bit, bit 2 HEAD (fg_run maps upstream's bits) */
struct fg_push_c
{
    uint32_t seq, ntimes;
    float t0, t1, t;
    uint32_t half_, hud_mask, stale;
    uint32_t rw, rh, dw, dh;
    float sx, sy, near_z;
    uint32_t stab;
    float q_ab[4], q_prev[4];
    float tan_[2];
};
static_assert(sizeof(fg_push_c) == 104 && __builtin_offsetof(fg_push_c, q_ab) == 64,
              "fg_push_c must match mvfg_classic.comp's push constants (vec4 q_ab 16-aligned)");
#endif
/* VR's stereo depth (mvfg.comp PASS 1): the game jitters its raster for its TAA, the depth's edges with it; each block
 * steadies B's depth against the last block's (TAA-style, a depth step's texels kept on one side with hysteresis): its
 * history into one of two images, the depth vr.inc's eye pairs read into g_fg_stab_z */
#define FG_STAB_ON 1u   /* write this block's */
#define FG_STAB_HIST 2u /* the last block's is the frame before's, with no camera cut between */
#define FG_STAB_CUR1 4u /* this block's history is g_fg_stab[1] (the last block's [0]); bits 8..15: this frame's share x 255;
                         * bits 16..23: the frames a thin line's depth is held (g_fg_stab_hold) */
/* VR step 3 (vr.inc vr_block_head, each block before mvfg_record): the head's turn between the block's real frames,
 * which the generator takes out of the motion so its frames keep frame B's head orientation (mvfg.comp head_map).
 * applied: this block's round did (its frames' render pose is B's). */
struct fg_head
{
    bool on, applied;
    float q_ab[4], q_prev[4]; /* q_prev: A's turn from the frame before it (the VR generator maps A's motion by it) */
};
static fg_head g_fg_head = {};
/* the fixed HUD rectangles (minimap, compass) shown from the nearer real frame while the shader sees that overlay up;
 * /data/vivr/ps5-fg-nohudmask turns it off */
static volatile bool g_fg_hud_mask = true;
/* The HUD boxes only while the minimap / compass is seen on screen (#27's check): the default again since the owner's
 * test of main with #92 (2026-11-30, Pro 13.00 SDR: DETECT judged best). /data/vivr/ps5-fg-hudalways (live) keeps them always
 * on with the minimap's full rectangle (the earlier default: one test saw #27's check miss the minimap in a moving
 * scene). The old opt-in /data/vivr/ps5-fg-huddetect now means the default. */
static volatile bool g_fg_hud_always = false;
/* the extra HUD rectangles (mvfg.comp, hud_mask bit 2): status bars, money, vehicle-name popup. On unless
 * /data/vivr/ps5-fg-nohudextra exists (live, for A/B). */
static volatile bool g_fg_hud_extra = true;
/* the early snapshot (below, es_*): on unless /data/vivr/ps5-fg-noearlysnap exists (live) */
static volatile bool g_es_on = true;
/* the LSFG Guard (2026-12-02, mvfg.comp pass 8): with LSFG generating, the player is taken from the real frame inside
 * her outline (the game's depth and motion). On by default in SDR; /data/vivr/ps5-fg-noguard turns it off (live, for A/B) */
static volatile bool g_fg_guard_on = true;
static uint64_t g_fg_guard_blocks = 0;
/* the hybrid (2026-12-02, mvfg.comp pass 9): with Generator FSR3 and /data/vivr/ps5-fg-hybrid (live), LSFG generates first
 * and its UI pixels are kept over FSR3's frame. g_hybrid_noadv: FSR3 takes the frame count LSFG's Record used instead
 * of advancing it again (fsr3_record). SDR only. */
static volatile bool g_hybrid_on = false;
static bool g_hybrid_noadv = false;
static uint64_t g_hybrid_blocks = 0;
/* HDR output: the game's display buffers are 2:10:10:10 words instead of four bytes, and the resolve pass unpacks
 * them itself (mvfg.comp px(); the images stay R8G8B8A8 - the same 32 bits). Found from the game's own buffer
 * (mvfg_detect_hdr); /data/vivr/ps5-fg-hdr and /data/vivr/ps5-fg-sdr force it either way. LSFG's passes do not know the
 * layout - lsfg_hdr.inc reads and writes them as 2_10_10_10 for it (below; opt-in: /data/vivr/ps5-fg-lsfg-hdr). */
static volatile bool g_fg_hdr = false;
static int g_fg_hdr_votes = 0;
static uint32_t g_fg_hdr_ge_c0 = 0, g_fg_hdr_ff = 0; /* mvfg_detect_hdr's last sample counts (of 4096), for the log */
/* LSFG with 10-bit buffers (OPT-IN: /data/vivr/ps5-fg-lsfg-hdr, live, turns it on): its frame and output views are read
 * and written as 2_10_10_10 (lsfg_hdr.inc), so HDR no longer selects mvfg by itself - the mvfg flag decides, as in
 * SDR. Off (the default), or when that path cannot work here (lsfg_hdr_unavailable), HDR selects mvfg. Tested only
 * on a base PS5 at 13.60 with the unmodified game, 30 -> 60; 40 -> 120 (all 5 raw-view slots) and the Pro are not. */
static volatile bool g_fg_lsfg_hdr = false;
static bool lsfg_hdr_unavailable(void); /* lsfg_hdr.inc: the 10-bit path cannot work here -> HDR selects mvfg */

/* 1 = 10-bit, 0 = 8-bit, -1 = cannot tell. The top byte of a pixel: 8-bit buffers carry alpha there (0xff, or 0x00,
 * or anything if the game left a value in alpha); a 10-bit pixel has its 2-bit alpha in the top two bits (opaque:
 * the byte is >= 0xc0) over six bits of a colour channel, so it varies with the picture. Opaque 10-bit: nearly every
 * sampled byte >= 0xc0 and not nearly all 0xff. Read-only, 4096 pixels spread over the buffer. */
static int mvfg_detect_hdr(void)
{
    const volatile uint8_t *b = (const volatile uint8_t *)(uintptr_t)game_buf(0);
    if (!b)
        return -1;
    const uint32_t npx = 3840u * 2176u, n = 4096u;
    uint32_t ge_c0 = 0, ff = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t px = (uint32_t)(((uint64_t)i * 2654435761ull + 12345ull) % npx);
        const uint8_t top = b[(size_t)px * 4u + 3u];
        ge_c0 += top >= 0xc0u;
        ff += top == 0xffu;
    }
    g_fg_hdr_ge_c0 = ge_c0;
    g_fg_hdr_ff = ff;
    /* not every pixel: the buffer is 2176 rows for a 2160-row picture, and the 16 spare rows stay zero (the first
     * version asked for all of them and never saw a 10-bit buffer) */
    if (ge_c0 >= n * 19u / 20u && ff < n * 9u / 10u)
        return 1;
    if (ff >= n * 19u / 20u || ge_c0 < n / 2u)
        return 0;
    return -1;
}
/* menus (HANDOFF item 53): the game does not call its upscaler there, so the motion stays the last world frame's.
 * FG_STALE_RUN blocks in a row without a new apply call -> the snapshot is tagged STALE and the generated frames are the
 * nearer real frame. Two, not one: a single block without a call may be timing (the call landing a block late).
 * /data/vivr/ps5-fg-nostale turns it off. */
#define FG_STALE_RUN 2u
static volatile bool g_fg_stale_on = true;
static uint64_t g_fg_calls_seen = 0, g_fg_stale_blocks = 0, g_fg_call_hist[4] = {};
static uint32_t g_fg_zero_run = 0;
/* camera cuts (HANDOFF item 55): a real frame for which the game reset its upscaler's history (mvview's g_mv_cuts) is
 * tagged CUT; the frames generated between it and the frame before are the nearer real frame (the motion across a cut
 * is meaningless). /data/vivr/ps5-fg-nocut turns it off. */
static volatile bool g_fg_cut_on = true;
static uint64_t g_fg_cuts_seen = 0, g_fg_cut_blocks = 0;

static bool g_fg_ready = false;
static volatile bool g_fg_on = false;
static volatile bool g_fg_vr_wants = false; /* the VR flag is up (vr.inc's thread): the headset needs this generator */
static volatile bool g_fg_test_noresolve = false;
/* dev builds only (G6_PROF=1 in front of build-m3b3c.sh): /data/vivr/ps5-fg-prof-<name> leaves one part of the block out,
 * live, so its GPU time shows in the counters (real fps, marker wait). The picture is wrong while one is on. */
#ifndef G6_PROF
#define G6_PROF 0
#endif
#if G6_PROF
static const char *const FG_PROF_NAMES[] = {"guard-noapply", "guard-norec", "guard-nomask", "nopyr",     "noscatter",
                                            "noprep",        "post-nogen",  "post-nocopy",  "nohudchk",  "guard-apply1",
                                            "post-legacy"};
#define FG_PROF_N ((int)(sizeof(FG_PROF_NAMES) / sizeof(FG_PROF_NAMES[0])))
static volatile uint32_t g_fg_prof = 0;
#define FG_PROF(bit) (((g_fg_prof) >> (bit)) & 1u)
#else
#define FG_PROF(bit) 0u
#endif
static volatile bool g_fg_copy = false;    /* copy the real frame into our display buffers (generation off) */
static volatile bool g_fg_hdr_voted = false; /* the 10-bit detector has given a definite answer (or a flag forced it) */
/* Our 4 display buffers keep the pixel format of the registration they were appended to (the reghook passes the
 * game's attribute of that call). The game can switch HDR in its own settings without registering again (owner,
 * 2026-11-30: HDR -> SDR in-game, the detector voted 8-bit, our buffers still showed as 10-bit - a broken picture
 * until a restart). So the format ours were registered with is learned from the settled detector after each combined
 * registration, and while the game's buffers are in the other format ours are not presented: fg_wanted() is false,
 * the loop pauses and the game's own flips reach the screen. Back to the registered format, or a new combined
 * registration in the new one, and it re-arms. */
static int g_fg_reg_fmt = -1;               /* our buffers as registered: 1 = 10-bit, 0 = 8-bit, -1 = not known yet */
static uint64_t g_fg_reg_expands = ~0ull;   /* the reghook's expand_count g_fg_reg_fmt belongs to */
static uint64_t g_fg_reg_change_tsc = 0;    /* when expand_count last changed after the load (0 = not since) */
static volatile bool g_fg_fmt_block = false; /* the game's format differs from ours: do not present ours */
static uint64_t g_fg_fmt_blocks = 0;        /* times it blocked */
static uint64_t g_fg_last_seq = ~0ull; /* the last block that recorded a snapshot (seq) */
static uint64_t g_fg_blocks = 0, g_fg_gen_blocks = 0, g_fg_switches = 0;
static VkPipeline g_fg_pipe[FG_PASSES] = {};
static VkPipelineLayout g_fg_playout[FG_PASSES] = {};
static VkDescriptorSetLayout g_fg_dsl[FG_PASSES] = {};
#if G6_VR
/* the VR generator (mvfg_classic.comp): its pipelines on the same set layouts, recorded while VR is wanted unless
 * /data/vivr/ps5-fg-vr-gen92 (live) asks for upstream's; this block's round ran it (vr.inc: its HUD tag's layout) */
static VkPipeline g_fgc_pipe[FG_PASSES] = {};
static VkPipelineLayout g_fgc_playout[FG_PASSES] = {};
static bool g_fgc_ok = false;
/* its passes: upstream's 0..7 (8, the Guard, and 9, the hybrid's UI, are upstream's alone) */
#define FGC_PASSES ((int)(sizeof(g_mvfgc_spv) / sizeof(g_mvfgc_spv[0])))
static_assert(FGC_PASSES <= FG_PASSES, "the VR generator has more passes than upstream's layouts");
static volatile bool g_fg_vr_gen92 = false;
static bool g_fg_block_classic = false;
#endif
static VkDescriptorPool g_fg_pool = VK_NULL_HANDLE;
static VkDescriptorSet g_fg_set_snap, g_fg_set_prep, g_fg_set_scatter, g_fg_set_scatter2;
static VkDescriptorSet g_fg_set_down[2][FG_LEVELS], g_fg_set_up[2][FG_LEVELS];
static VkDescriptorSet g_fg_set_resolve[3][2][2]; /* [frame count % 3][generation][output set] */
/* the same sets with the sharpened real frames in place of the ring's (post_rcas.inc, "sharpened once"): made with
 * the sharpening pass; the resolves and the Guard's last step read them in the blocks that pass says so */
static VkDescriptorSet g_fg_set_resolve_post[3][2][2];
static bool g_fg_post_sets = false; /* they exist */
static bool g_fg_post_pre = false;  /* this block reads them */
static inline VkDescriptorSet fg_resolve_set(uint32_t r, uint32_t g, uint32_t t)
{
    return g_fg_post_pre ? g_fg_set_resolve_post[r][g][t] : g_fg_set_resolve[r][g][t];
}
static VkImageView g_fg_dil = VK_NULL_HANDLE;
static VkImageView g_fg_stab[2] = {}, g_fg_stab_z = VK_NULL_HANDLE; /* the history (by block, in turn); the eye pairs' depth */
static bool g_fg_stab_on = false;      /* this block: the VR path's eye pairs read it (loop_label_inline) */
static float g_fg_stab_new = 0.25f;    /* this frame's share (the VR path's /data/vivr/ps5-fg-vr-steady) */
static uint32_t g_fg_stab_hold = 0;    /* frames a thin line's depth is held (/data/vivr/ps5-fg-vr-hold), 0 .. 8 */
static uint64_t g_fg_stab_seq = ~0ull; /* the last block that wrote one; its image */
static uint32_t g_fg_stab_cur = 0;
static uint64_t g_fg_stab_blocks = 0, g_fg_stab_fresh = 0; /* steadied; of them, with no history */
static VkImageView g_fg_lvl[2][FG_LEVELS + 1] = {};
static uint32_t g_fg_lvl_w[FG_LEVELS + 1], g_fg_lvl_h[FG_LEVELS + 1];
/* THE RING'S SIZE (upstream #250, bsk193: 3898674; ported 2026-12-09). The snapshot slots, the keys, the dilated
 * motion, the steadied depth (both histories and the eye pairs' copy), the pyramid's level 0 and vr.inc's disparity
 * map were all allocated for a 2560x1440 render (~280 MB of the driver's bump-allocated pool, never given back) whatever
 * the game renders at. mvfg_init now sizes them for the render it finds at bring-up (the motion texture's descriptor;
 * PSSR 45 % on a Pro: 1728x972, ~134 MB). Both generators take the size as specialization constants 0 / 1 (mvfg.comp
 * RW / RH, mvfg_classic.comp MAX_RW / MAX_RH: the ring's stride) with 2560x1440 as their default; fg_spv_sized writes it
 * over the defaults in a copy of each module (no VkSpecializationInfo needed). A render later larger than the ring is
 * refused (mvfg_record: logged, real frames until the game restarts); nothing is ever written past it.
 * /data/vivr/ps5-fg-fullring at bring-up keeps the full size. Levels 1..9 keep their 2560x1440 sizes (FSR3 uses level
 * 1 as its 1280x720 image), grown only for a ring taller than 16:9. */
static uint32_t g_fg_cap_w = FG_RW, g_fg_cap_h = FG_RH;
static uint64_t g_fg_ring_refused = 0; /* blocks refused: the render larger than the ring */
static VkDeviceSize g_fg_snap_bytes = (VkDeviceSize)FG_RW * FG_RH * 8u * 3u, g_fg_keys_bytes = (VkDeviceSize)FG_RW * FG_RH * 4u * 2u;
/* the hybrid (pass 9) keeps two 4K frames of words in the snapshot buffer: refused while that is smaller (mvfg_poll) */
#define FG_HYBRID_BYTES ((VkDeviceSize)2u * FG_OW * 2176u * 4u)
/* fg-spv-sized-begin (native/m3b3/tests/run_ring_spv_test.sh compiles this on the host)
 * a module with the default values of its specialization constants 0 and 1 set to w and h: src itself when there is
 * nothing to change (w x h = 2560x1440, or a module without them - one no code uses may be dropped), else *copy
 * (malloc'd: the caller frees it after vkCreateShaderModule). nullptr: a malformed module, or one whose SpecId 0 / 1 is
 * not a 32-bit OpSpecConstant - not built at this size. (upstream's, as in 3898674) */
static const uint32_t *fg_spv_sized(const uint32_t *src, uint32_t words, uint32_t w, uint32_t h, uint32_t **copy)
{
    *copy = nullptr;
    if (w == 2560u && h == 1440u)
        return src;
    if (words < 5u || src[0] != 0x07230203u)
        return nullptr;
    uint32_t id[2] = {0u, 0u}, set[2] = {0u, 0u};
    for (int scan = 0; scan < 2; scan++)
    {
        for (uint32_t i = 5u; i < words;)
        {
            const uint32_t op = src[i] & 0xffffu, n = src[i] >> 16;
            if (n == 0u || n > words - i)
                return nullptr;
            if (scan == 0 && op == 71u /* OpDecorate */ && n == 4u && src[i + 2] == 1u /* SpecId */ && src[i + 3] < 2u)
                id[src[i + 3]] = src[i + 1];
            else if (scan == 1 && op == 50u /* OpSpecConstant */)
                for (int k = 0; k < 2; k++)
                    if (id[k] && src[i + 2] == id[k])
                    {
                        if (n != 4u)
                            return nullptr; /* not a 32-bit value */
                        if (!*copy)
                        {
                            *copy = (uint32_t *)malloc((size_t)words * 4u);
                            if (!*copy)
                                return nullptr;
                            memcpy(*copy, src, (size_t)words * 4u);
                        }
                        (*copy)[i + 3] = k == 0 ? w : h;
                        set[k]++;
                    }
            i += n;
        }
    }
    for (int k = 0; k < 2; k++)
        if ((id[k] != 0u) != (set[k] == 1u))
        {
            free(*copy);
            *copy = nullptr;
            return nullptr;
        }
    return *copy ? *copy : src;
}
/* fg-spv-sized-end */
static VkBuffer g_fg_snap = VK_NULL_HANDLE, g_fg_keys = VK_NULL_HANDLE, g_fg_tags = VK_NULL_HANDLE;
static VkSampler g_fg_sampler = VK_NULL_HANDLE;
/* the last recorded block's frame count, near plane and vertical field of view (radians: the upscaler's input +0x48,
 * FSR2's cameraFovAngleVertical; 0 if implausible) for vr.inc's eye pairs, recorded after it */
static uint64_t g_fg_block_count = 0;
static float g_fg_block_near = 0.05f, g_fg_block_vfov = 0.0f;

static VkImageView fg_image(VkDevice device, VmaAllocator allocator, uint32_t w, uint32_t h,
                            VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT)
{
    VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    if (vmaCreateImage(allocator, &ici, &aci, &image, &alloc, nullptr) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = ici.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    return vkCreateImageView(device, &vci, nullptr, &view) == VK_SUCCESS ? view : VK_NULL_HANDLE;
}

static VkBuffer fg_buffer(VmaAllocator allocator, VkDeviceSize bytes, bool mapped, void **out_mapped)
{
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = mapped ? VMA_MEMORY_USAGE_CPU_TO_GPU : VMA_MEMORY_USAGE_GPU_ONLY;
    if (mapped)
        aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(allocator, &bci, &aci, &buffer, &alloc, &info) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    if (out_mapped)
        *out_mapped = info.pMappedData;
    return buffer;
}

/* a pass: its set layout (the given descriptor types at bindings 0..n-1), the shared push-constant range, the pipeline */
static bool fg_pass(VkDevice device, int pass, const VkDescriptorType *types, uint32_t n)
{
    VkDescriptorSetLayoutBinding b[8] = {};
    for (uint32_t i = 0; i < n; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = n;
    lci.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &lci, nullptr, &g_fg_dsl[pass]) != VK_SUCCESS)
        return false;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fg_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_fg_dsl[pass];
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device, &pci, nullptr, &g_fg_playout[pass]) != VK_SUCCESS)
        return false;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_mvfg_spv_words[pass] * 4;
    uint32_t *sized = nullptr; /* the ring's size in the module (fg_spv_sized) */
    smi.pCode = fg_spv_sized(g_mvfg_spv[pass], g_mvfg_spv_words[pass], g_fg_cap_w, g_fg_cap_h, &sized);
    VkShaderModule module = VK_NULL_HANDLE;
    const bool made = smi.pCode && vkCreateShaderModule(device, &smi, nullptr, &module) == VK_SUCCESS;
    free(sized);
    if (!made)
        return false;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = module;
    ci.stage.pName = "main";
    ci.layout = g_fg_playout[pass];
    return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &g_fg_pipe[pass]) == VK_SUCCESS;
}
#if G6_VR
/* the VR generator's pipeline for a pass, on upstream's set layout for it (the bindings are the same) */
static bool fgc_pass(VkDevice device, int pass)
{
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fg_push_c)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_fg_dsl[pass];
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device, &pci, nullptr, &g_fgc_playout[pass]) != VK_SUCCESS)
        return false;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_mvfgc_spv_words[pass] * 4;
    uint32_t *sized = nullptr; /* the ring's size in the module (fg_spv_sized) */
    smi.pCode = fg_spv_sized(g_mvfgc_spv[pass], g_mvfgc_spv_words[pass], g_fg_cap_w, g_fg_cap_h, &sized);
    VkShaderModule module = VK_NULL_HANDLE;
    const bool made = smi.pCode && vkCreateShaderModule(device, &smi, nullptr, &module) == VK_SUCCESS;
    free(sized);
    if (!made)
        return false;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = module;
    ci.stage.pName = "main";
    ci.layout = g_fgc_playout[pass];
    return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &g_fgc_pipe[pass]) == VK_SUCCESS;
}
#endif

/* descriptor writing: up to FG_WRITER_MAX bindings of one set (more are dropped: the arrays never overflow) */
#define FG_WRITER_MAX 12u
struct fg_writer
{
    VkWriteDescriptorSet w[FG_WRITER_MAX];
    VkDescriptorImageInfo ii[FG_WRITER_MAX];
    VkDescriptorBufferInfo bi[FG_WRITER_MAX];
    uint32_t n;
    VkDescriptorSet set;
    void begin(VkDescriptorSet s)
    {
        memset(this, 0, sizeof(*this));
        set = s;
    }
    void image(VkDescriptorType type, VkImageView view, VkSampler sampler = VK_NULL_HANDLE)
    {
        if (n >= FG_WRITER_MAX)
            return;
        ii[n] = {sampler, view, VK_IMAGE_LAYOUT_GENERAL};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstSet = set;
        w[n].dstBinding = n;
        w[n].descriptorCount = 1;
        w[n].descriptorType = type;
        w[n].pImageInfo = &ii[n];
        n++;
    }
    void buffer(VkBuffer b, VkDeviceSize bytes, VkDeviceSize offset = 0)
    {
        if (n >= FG_WRITER_MAX)
            return;
        bi[n] = {b, offset, bytes};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstSet = set;
        w[n].dstBinding = n;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[n].pBufferInfo = &bi[n];
        n++;
    }
    void commit(VkDevice device) { vkUpdateDescriptorSets(device, n, w, 0, nullptr); }
};

extern "C" void lsfg_heap_dump(const char *title); /* heap.cpp: the chunks and blocks into /data/vivr/ps5-heap.txt */
extern "C" void lsfg_heap_scope(int delta);        /* heap.cpp: +1 / -1 around building pipelines (its arena) */
/* the ring's size (above) for mvfg_init: the render the game has now, from its motion texture's descriptor. Logged, so
 * that each mode's size is known. The full 2560x1440 when the render is not seen in 2 s, is outside mvfg_record's
 * 640..2560 x 360.. range or larger than 2560x1440's area, or with /data/vivr/ps5-fg-fullring. */
static void fg_ring_size(const char *L)
{
#if G6_VR
    const bool full = sw_on(VIVR_DIR "ps5-fg-fullring");
#else
    const bool full = true; /* upstream's generator alone is right at 2560x1440 only (S = 1.5) */
#endif
    uint32_t words[3][8], w = 0, h = 0;
    uint64_t in[22];
    /* mvview's hook went in just before this (lsfg_test.cpp) and the loader starts us once the game world draws (its
     * upscaler is called): the next call (a frame or two) gives the size; up to 2 s for it (a paused game does not
     * call it), then the full size */
    bool seen = mv_snapshot(words, in);
    for (int i = 0; !seen && !full && i < 200; i++)
    {
        usleep(10000);
        seen = mv_snapshot(words, in);
    }
    if (seen)
        mv_desc_size(words[0][1], words[0][2], &w, &h);
#if G6_VR
    const char *why = full ? " (" VIVR_DIR "ps5-fg-fullring)" : !seen ? " (the render not seen in 2 s)" : "";
#else
    const char *why = " (no VR generator in this build)";
#endif
    /* taller than 16:9 too, as long as the ring is no larger than 2560x1440's (w x h >= 2 x 65536 here: mvfg.comp's
     * Guard keeps its second mask at keys word 65536, below its records at word RN, as at 2560x1440) */
    if (!full && seen)
    {
        if (w >= 640u && w <= FG_RW && h >= 360u && (uint64_t)((w + 7u) & ~7u) * h <= (uint64_t)FG_RW * FG_RH)
        {
            uint32_t cw = (w + 7u) & ~7u; /* mvfg.comp's Guard: RW / 8 blocks a row (GUARD_BW) */
            /* mvfg.comp's PASS 5 knows level 0 by its width (RW): not one of levels 1..9's (1280 at a 720p render) */
            uint32_t lw = FG_RW;
            for (int l = 1; l <= FG_LEVELS; l++)
            {
                lw = (lw + 1u) / 2u;
                if (cw == lw)
                    cw += 8u;
            }
            g_fg_cap_w = cw;
            g_fg_cap_h = h;
        }
        else
            why = " (outside 640..2560 wide, 360.. tall, 2560x1440's area)";
    }
    flog(L, "mvfg: render size at bring-up %ux%u -> the ring %ux%u%s%s\n", w, h, g_fg_cap_w, g_fg_cap_h,
         g_fg_cap_w == FG_RW && g_fg_cap_h == FG_RH ? ", the full size" : "", why);
}
static void mvfg_init(VkDevice device, VmaAllocator allocator)
{
    const char *const L = VIVR_DIR "ps5-worker.txt";
    if (!g_mv_ready || !g_backend)
    {
        flog(L, "mvfg: needs mvview's hook (ready %d) and the backend\n", (int)g_mv_ready);
        return;
    }
    const VkDescriptorType SI = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                           ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkDescriptorType t0[] = {SI, SI, SB, SB}, t1[] = {SB, ST, SB, ST, ST, ST, ST, ST}, t2[] = {ST, SB}, t3[] = {ST, SB, ST, ST},
                           t4[] = {ST, ST}, t6[] = {CS, CS, ST, SB, SB, SB, ST};
    fg_ring_size(L);
    /* the pipelines at the ring's size (both generators: the VR one's on upstream's set layouts) */
    auto build = [&]() -> bool {
#if G6_PROF
        lsfg_heap_dump("before MOTION's pipelines");
        bool ok = fg_pass(device, 0, t0, 4) && fg_pass(device, 1, t1, 8) && fg_pass(device, 2, t2, 2) &&
                  fg_pass(device, 3, t3, 4) && fg_pass(device, 4, t4, 2) && fg_pass(device, 5, t4, 2);
        lsfg_heap_dump("before MOTION's pass 6");
        ok = ok && fg_pass(device, 6, t6, 7);
        lsfg_heap_dump("after MOTION's pass 6");
        return ok && fg_pass(device, 7, t6, 7) && fg_pass(device, 8, t6, 7) && fg_pass(device, 9, t6, 7);
#else
        return fg_pass(device, 0, t0, 4) && fg_pass(device, 1, t1, 8) && fg_pass(device, 2, t2, 2) &&
               fg_pass(device, 3, t3, 4) && fg_pass(device, 4, t4, 2) && fg_pass(device, 5, t4, 2) &&
               fg_pass(device, 6, t6, 7) && fg_pass(device, 7, t6, 7) && fg_pass(device, 8, t6, 7) &&
               fg_pass(device, 9, t6, 7);
#endif
    };
#if G6_VR
    auto build_classic = [&]() -> bool {
        bool ok = true;
        for (int p = 0; p < FGC_PASSES && ok; p++)
            ok = fgc_pass(device, p);
        return ok;
    };
#endif
    for (int round = 0; round < 2; round++)
    {
        const uint64_t c0 = tsc();
        const bool ok = build();
        flog(L, "mvfg: 10 pipelines (ring %ux%u) -> %s (%llu ms)\n", g_fg_cap_w, g_fg_cap_h, ok ? "ok" : "FAILED",
             (unsigned long long)(TSC_NS(c0, tsc()) / 1000000ull));
#if G6_VR
        if (ok)
        {
            const uint64_t c1 = tsc();
            g_fgc_ok = build_classic();
            flog(L, "mvfg: the VR generator's %d pipelines (mvfg_classic.comp) -> %s (%llu ms)\n", FGC_PASSES,
                 g_fgc_ok ? "ok" : "FAILED: VR records upstream's", (unsigned long long)(TSC_NS(c1, tsc()) / 1000000ull));
        }
        const bool all = ok && g_fgc_ok;
#else
        const bool all = ok;
#endif
        if (all || (g_fg_cap_w == FG_RW && g_fg_cap_h == FG_RH))
        {
            if (!ok)
                return;
            break;
        }
        /* the pipelines at the ring's size did not build: the full size, the modules unchanged, as before */
        flog(L, "mvfg: pipelines for the %ux%u ring FAILED - building them for %ux%u\n", g_fg_cap_w, g_fg_cap_h, FG_RW, FG_RH);
        g_fg_cap_w = FG_RW;
        g_fg_cap_h = FG_RH;
    }

    /* resources: the ring at g_fg_cap_w x g_fg_cap_h (~280 MB from the pool at 2560x1440) */
    const size_t rn = (size_t)g_fg_cap_w * g_fg_cap_h;
    g_fg_snap_bytes = (VkDeviceSize)rn * 8u * 3u;
    /* (FSR3 keeps its 1280x720 keys in this buffer too: at least that much) */
    g_fg_keys_bytes = (VkDeviceSize)(rn * 4u * 2u > 1280u * 720u * 4u * 2u ? rn * 4u * 2u : 1280u * 720u * 4u * 2u);
    void *tags_mapped = nullptr;
    g_fg_snap = fg_buffer(allocator, g_fg_snap_bytes, false, nullptr);
    g_fg_keys = fg_buffer(allocator, g_fg_keys_bytes, false, nullptr);
    g_fg_tags = fg_buffer(allocator, 64, true, &tags_mapped);
    g_fg_dil = fg_image(device, allocator, g_fg_cap_w, g_fg_cap_h);
    for (int h = 0; h < 2; h++) /* .x the smoothed depth (signed: the side), .y the held nearer depth (mvfg.comp PASS 1) */
        g_fg_stab[h] = fg_image(device, allocator, g_fg_cap_w, g_fg_cap_h, VK_FORMAT_R32G32_SFLOAT);
    g_fg_stab_z = fg_image(device, allocator, g_fg_cap_w, g_fg_cap_h, VK_FORMAT_R32_SFLOAT);
    bool res = g_fg_snap && g_fg_keys && g_fg_tags && tags_mapped && g_fg_dil && g_fg_stab[0] && g_fg_stab[1] && g_fg_stab_z;
    /* level 0 at the ring's size; 1..9 at 2560x1440's halvings (FSR3's), or the ring's where those are larger (a ring
     * taller than 16:9) */
    size_t lv = 0;
    for (int l = 0, fw = FG_RW, fh = FG_RH, cw = g_fg_cap_w, ch = g_fg_cap_h; l <= FG_LEVELS; l++)
    {
        if (l > 0)
        {
            fw = (fw + 1) / 2, fh = (fh + 1) / 2;
            cw = (cw + 1) / 2, ch = (ch + 1) / 2;
        }
        g_fg_lvl_w[l] = l == 0 ? g_fg_cap_w : (uint32_t)(fw > cw ? fw : cw);
        g_fg_lvl_h[l] = l == 0 ? g_fg_cap_h : (uint32_t)(fh > ch ? fh : ch);
        lv += 2u * (size_t)g_fg_lvl_w[l] * g_fg_lvl_h[l] * 8u;
        for (int h = 0; h < 2; h++)
        {
            g_fg_lvl[h][l] = fg_image(device, allocator, g_fg_lvl_w[l], g_fg_lvl_h[l]);
            res = res && g_fg_lvl[h][l];
        }
    }
    if (tags_mapped)
    {
        memset(tags_mapped, 0xff, 64); /* no frame has a snapshot yet */
        ps5vk_flush_cpu_cache(tags_mapped, 64);
    }
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    res = res && vkCreateSampler(device, &sci, nullptr, &g_fg_sampler) == VK_SUCCESS;
    flog(L, "mvfg: buffers + images (ring %ux%u: snapshot %zu + keys %zu + dilated %zu + steadied depth %zu + pyramid %zu = "
            "%zu MB) + sampler -> %s\n",
         g_fg_cap_w, g_fg_cap_h, (size_t)g_fg_snap_bytes >> 20, (size_t)g_fg_keys_bytes >> 20, (rn * 8u) >> 20,
         (rn * 20u) >> 20, lv >> 20, ((size_t)g_fg_snap_bytes + (size_t)g_fg_keys_bytes + rn * 8u + rn * 20u + lv) >> 20,
         res ? "ok" : "FAILED");
    if (!res)
        return;

    /* descriptor sets */
    {
        VkDescriptorPoolSize ps[4] = {{SI, 4}, {SB, 64}, {ST, 128}, {CS, 32}};
        VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ci.maxSets = 64;
        ci.poolSizeCount = 4;
        ci.pPoolSizes = ps;
        if (vkCreateDescriptorPool(device, &ci, nullptr, &g_fg_pool) != VK_SUCCESS)
        {
            flog(L, "mvfg: descriptor pool FAILED\n");
            return;
        }
    }
    auto alloc_set = [&](int pass) {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_fg_pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g_fg_dsl[pass];
        VkDescriptorSet s = VK_NULL_HANDLE;
        return vkAllocateDescriptorSets(device, &ai, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
    };
    const VkDeviceSize snap_bytes = g_fg_snap_bytes, keys_bytes = g_fg_keys_bytes; /* the ring's */
    fg_writer w;
    bool sets = true;
    g_fg_set_snap = alloc_set(0);
    w.begin(g_fg_set_snap);
    w.image(SI, g_mv_views[0]); /* the game's motion (raw words installed per block) */
    w.image(SI, g_mv_views[1]); /* the game's depth */
    w.buffer(g_fg_snap, snap_bytes);
    w.buffer(g_fg_tags, 64);
    w.commit(device);
    g_fg_set_prep = alloc_set(1);
    w.begin(g_fg_set_prep);
    w.buffer(g_fg_snap, snap_bytes);
    w.image(ST, g_fg_dil);
    w.buffer(g_fg_keys, keys_bytes);
    w.image(ST, g_fg_lvl[0][0]);
    w.image(ST, g_fg_lvl[1][0]);
    w.image(ST, g_fg_stab[0]);
    w.image(ST, g_fg_stab[1]);
    w.image(ST, g_fg_stab_z);
    w.commit(device);
    g_fg_set_scatter = alloc_set(2);
    w.begin(g_fg_set_scatter);
    w.image(ST, g_fg_dil);
    w.buffer(g_fg_keys, keys_bytes);
    w.commit(device);
    g_fg_set_scatter2 = alloc_set(3);
    w.begin(g_fg_set_scatter2);
    w.image(ST, g_fg_dil);
    w.buffer(g_fg_keys, keys_bytes);
    w.image(ST, g_fg_lvl[0][0]);
    w.image(ST, g_fg_lvl[1][0]);
    w.commit(device);
    sets = g_fg_set_snap && g_fg_set_prep && g_fg_set_scatter && g_fg_set_scatter2;
    for (int h = 0; h < 2; h++)
        for (int l = 0; l < FG_LEVELS; l++)
        {
            g_fg_set_down[h][l] = alloc_set(4);
            w.begin(g_fg_set_down[h][l]);
            w.image(ST, g_fg_lvl[h][l]);
            w.image(ST, g_fg_lvl[h][l + 1]);
            w.commit(device);
            g_fg_set_up[h][l] = alloc_set(5);
            w.begin(g_fg_set_up[h][l]);
            w.image(ST, g_fg_lvl[h][l]);
            w.image(ST, g_fg_lvl[h][l + 1]);
            w.commit(device);
            sets = sets && g_fg_set_down[h][l] && g_fg_set_up[h][l];
        }
    for (int r = 0; r < 3; r++)
        for (int g = 0; g < 2; g++)
            for (int target = 0; target < 2; target++)
            {
                const VkImageView a = g_backend->FrameView((uint64_t)((r + 2) % 3)); /* frame count - 1 */
                const VkImageView b = g_backend->FrameView((uint64_t)r);             /* frame count */
                const VkImageView out = g_backend->OutputView((uint32_t)g, (uint32_t)target);
                if (!a || !b || !out)
                {
                    sets = false;
                    continue;
                }
                g_fg_set_resolve[r][g][target] = alloc_set(6);
                w.begin(g_fg_set_resolve[r][g][target]);
                w.image(CS, a, g_fg_sampler);
                w.image(CS, b, g_fg_sampler);
                w.image(ST, g_fg_lvl[g][0]);
                w.buffer(g_fg_keys, keys_bytes);
                w.buffer(g_fg_snap, snap_bytes);
                w.buffer(g_fg_tags, 64);
                w.image(ST, out);
                w.commit(device);
                sets = sets && g_fg_set_resolve[r][g][target];
            }
    g_fg_ready = sets;
    flog(L, "mvfg: descriptor sets -> %s; %s (the default generator; " VIVR_DIR "ps5-fg-lsfg or the menu picks LSFG)\n",
         sets ? "ok" : "FAILED",
         sets ? "READY" : "not available");
}

/* the resolve sets over the sharpening pass's three pictures (post_rcas.inc calls this once they exist) */
static bool mvfg_post_sets(VkDevice device, VkDescriptorPool pool, const VkImageView post_view[3])
{
    if (!g_fg_ready || !g_backend)
        return false;
    const VkDescriptorType ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkDeviceSize snap_bytes = g_fg_snap_bytes, keys_bytes = g_fg_keys_bytes; /* the ring's */
    fg_writer w;
    bool ok = true;
    for (int r = 0; r < 3; r++)
        for (int g = 0; g < 2; g++)
            for (int target = 0; target < 2; target++)
            {
                const VkImageView out = g_backend->OutputView((uint32_t)g, (uint32_t)target);
                VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                ai.descriptorPool = pool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts = &g_fg_dsl[6];
                VkDescriptorSet set = VK_NULL_HANDLE;
                if (!out || vkAllocateDescriptorSets(device, &ai, &set) != VK_SUCCESS || !set)
                {
                    ok = false;
                    continue;
                }
                g_fg_set_resolve_post[r][g][target] = set;
                w.begin(set);
                w.image(CS, post_view[(r + 2) % 3], g_fg_sampler); /* frame count - 1, sharpened */
                w.image(CS, post_view[r], g_fg_sampler);           /* frame count, sharpened */
                w.image(ST, g_fg_lvl[g][0]);
                w.buffer(g_fg_keys, keys_bytes);
                w.buffer(g_fg_snap, snap_bytes);
                w.buffer(g_fg_tags, 64);
                w.image(ST, out);
                w.commit(device);
            }
    g_fg_post_sets = ok;
    return ok;
}

/* with the live switches (the worker thread) */
/* the reghook's view of the registrations, for the worker log at every format event (what the game did, if anything) */
static void mvfg_log_reg(const char *why)
{
    const volatile struct reg_shared *r = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
    if (r->magic != REG_MAGIC)
    {
        flog(VIVR_DIR "ps5-worker.txt", "reg: %s (no reghook struct)\n", why);
        return;
    }
    flog(VIVR_DIR "ps5-worker.txt",
         "reg: %s | game calls %llu, combined %llu (last rc %lld), expanded %llu, total %llu | last handle %#llx set %llu "
         "start %llu count %llu attr %#llx | game buffers (latest registration) %#llx %#llx | attr1 %016llx %016llx "
         "%016llx %016llx %016llx %016llx %016llx %016llx\n",
         why, (unsigned long long)r->seen_calls, (unsigned long long)r->expand_count, (long long)r->expand_rc,
         (unsigned long long)r->expanded, (unsigned long long)r->final_count, (unsigned long long)r->last[0],
         (unsigned long long)r->last[1], (unsigned long long)r->last[2], (unsigned long long)r->last[3],
         (unsigned long long)r->last[4], (unsigned long long)r->game_bufs[0], (unsigned long long)r->game_bufs[1],
         (unsigned long long)r->attr1[0],
         (unsigned long long)r->attr1[1], (unsigned long long)r->attr1[2], (unsigned long long)r->attr1[3],
         (unsigned long long)r->attr1[4], (unsigned long long)r->attr1[5], (unsigned long long)r->attr1[6],
         (unsigned long long)r->attr1[7]);
}

/* after the detector, every poll: the format our buffers were registered with vs the game's now (g_fg_fmt_block) */
static void mvfg_check_reg_format(void)
{
    const volatile struct reg_shared *r = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
    const uint64_t ex = r->magic == REG_MAGIC ? r->expand_count : 0;
    const uint64_t now = tsc();
    if (ex != g_fg_reg_expands)
    {
        if (g_fg_reg_expands != ~0ull)
        {
            g_fg_reg_change_tsc = now | 1u; /* never 0 */
            mvfg_log_reg("our buffers were registered again");
        }
        g_fg_reg_expands = ex;
        g_fg_reg_fmt = -1;
    }
    /* learned only from a settled answer: the detector has voted and has no change pending, and a new registration is
     * at least 2 s old (the game may still present the old format right after it) */
    if (g_fg_reg_fmt < 0 && g_fg_hdr_voted && g_fg_hdr_votes == 0 &&
        (g_fg_reg_change_tsc == 0 || TSC_NS(g_fg_reg_change_tsc, now) > 2000000000ull))
    {
        g_fg_reg_fmt = g_fg_hdr ? 1 : 0;
        flog(VIVR_DIR "ps5-worker.txt", "live: our display buffers are registered as %s\n",
             g_fg_reg_fmt ? "10-bit (HDR)" : "8-bit (SDR)");
    }
    const bool block = g_fg_reg_fmt >= 0 && (g_fg_hdr ? 1 : 0) != g_fg_reg_fmt;
    if (block == g_fg_fmt_block)
        return;
    g_fg_fmt_block = block;
    g_fg_fmt_blocks += block ? 1u : 0u;
    flog(VIVR_DIR "ps5-worker.txt", "live: %s\n",
         block ? "the game's display buffers changed format (HDR switched in-game?) but ours are still registered "
                 "with the old one: frame generation PAUSED, the game's own frames are shown"
               : "the game's display buffers match ours again: frame generation can re-arm");
    mvfg_log_reg(block ? "format changed" : "format matches");
}

#if G6_FSR3
static bool fsr3_active(void); /* fsr3.inc (included after this file): FSR3 selected and running */
#endif
static void mvfg_poll(void)
{
#if G6_PROF
    {
        uint32_t p = 0;
        for (int i = 0; i < FG_PROF_N; i++)
        {
            char path[64];
            snprintf(path, sizeof(path), VIVR_DIR "ps5-fg-prof-%s", FG_PROF_NAMES[i]);
            if (sw_on(path))
                p |= 1u << i;
        }
        if (p != g_fg_prof)
        {
            g_fg_prof = p;
            flog(VIVR_DIR "ps5-worker.txt", "live: PROFILING switches %#x (parts of the block left out; the picture is wrong)\n",
                 (unsigned)p);
        }
    }
#endif
    const bool mask = !sw_on(VIVR_DIR "ps5-fg-nohudmask");
    if (mask != g_fg_hud_mask)
    {
        g_fg_hud_mask = mask;
        flog(VIVR_DIR "ps5-worker.txt", "live: mvfg HUD rectangles (minimap, compass) %s\n",
             mask ? "shown from the nearer real frame while up" : "interpolated like the rest");
    }
#if G6_VR
    const bool gen92 = sw_on(VIVR_DIR "ps5-fg-vr-gen92");
    if (gen92 != g_fg_vr_gen92)
    {
        g_fg_vr_gen92 = gen92;
        flog(VIVR_DIR "ps5-worker.txt", "live: VR generator %s\n",
             gen92 ? "upstream's (" VIVR_DIR "ps5-fg-vr-gen92)" : "the VR one (mvfg_classic.comp)");
    }
#endif
    const bool always = sw_on(VIVR_DIR "ps5-fg-hudalways");
    static bool hud_logged = false;
    if (always != g_fg_hud_always || !hud_logged)
    {
        g_fg_hud_always = always;
        hud_logged = true;
        flog(VIVR_DIR "ps5-worker.txt", "live: mvfg HUD boxes %s\n",
             always ? "always on, the minimap's full rectangle (" VIVR_DIR "ps5-fg-hudalways)"
                    : "only while the minimap / compass is seen on screen (the default)");
    }
    {
        const bool extra = !sw_on(VIVR_DIR "ps5-fg-nohudextra");
        static bool logged = false;
        if (extra != g_fg_hud_extra || !logged)
        {
            g_fg_hud_extra = extra;
            logged = true;
            flog(VIVR_DIR "ps5-worker.txt", "live: mvfg money / status bars / vehicle popup [pr-1160-quality r1] %s\n",
                 extra ? "each held by its own pixels while it is seen on screen"
                       : "interpolated like the rest");
        }
    }
    {
        const bool es = !sw_on(VIVR_DIR "ps5-fg-noearlysnap");
        static bool logged = false;
        if (es != g_es_on || !logged)
        {
            g_es_on = es;
            logged = true;
            flog(VIVR_DIR "ps5-worker.txt", "live: early snapshot %s\n",
                 es ? "on (motion + depth copied right before PSSR)" : "OFF (" VIVR_DIR "ps5-fg-noearlysnap)");
        }
    }
    {
        const bool guard = !sw_on(VIVR_DIR "ps5-fg-noguard");
        static bool logged = false;
        if (guard != g_fg_guard_on || !logged)
        {
            g_fg_guard_on = guard;
            logged = true;
            flog(VIVR_DIR "ps5-worker.txt", "live: Guard %s\n",
                 guard ? "on (LSFG and MOTION: the player from the real frame inside her outline; SDR)" : "off (" VIVR_DIR "ps5-fg-noguard)");
        }
    }
    {
        const bool asked = sw_on(VIVR_DIR "ps5-fg-hybrid");
        /* its saved UI (pass 9: two 4K frames of words) lives in the snapshot buffer: not with a ring smaller than that */
        const bool hybrid = asked && g_fg_snap_bytes >= FG_HYBRID_BYTES;
        static bool logged = false, refused = false;
        if (hybrid != g_hybrid_on || !logged || (asked && !hybrid) != refused)
        {
            if (hybrid && !g_hybrid_on && g_backend)
                g_backend->Reset(); /* LSFG's history is stale after the frames it did not see */
            g_hybrid_on = hybrid;
            logged = true;
            refused = asked && !hybrid;
            flog(VIVR_DIR "ps5-worker.txt", "live: hybrid %s\n",
                 hybrid    ? "ON (with Generator FSR3: LSFG generates too, its UI pixels kept over FSR3's frame; SDR)"
                 : refused ? "refused: the ring (sized for the render at bring-up) is too small for its saved UI - "
                             "restart with " VIVR_DIR "ps5-fg-fullring"
                           : "off");
        }
    }
    {
        bool hdr = g_fg_hdr;
        const char *how = "found from the game's buffer";
        const bool forced_hdr = sw_on(VIVR_DIR "ps5-fg-hdr");
        if (forced_hdr)
            hdr = true, how = "forced by " VIVR_DIR "ps5-fg-hdr", g_fg_hdr_voted = true;
        else if (sw_on(VIVR_DIR "ps5-fg-sdr"))
            hdr = false, how = "forced by " VIVR_DIR "ps5-fg-sdr", g_fg_hdr_voted = true;
        else
        {
            /* three polls in a row must agree before it changes (a black or a white screen says nothing). Until the
             * detector says something definite, generation stays in copy mode - a guess here writes garbage into our
             * display buffers and the game keeps presenting them. */
            const int d = mvfg_detect_hdr();
            if (d >= 0)
                g_fg_hdr_voted = true;
            if (d < 0 || (d == 1) == g_fg_hdr)
                g_fg_hdr_votes = 0;
            else if (++g_fg_hdr_votes >= 3)
                hdr = d == 1, g_fg_hdr_votes = 0;
            /* each change of answer, at most one line every 5 s: the only record of why it decided (issue #1, 2026-12-07:
             * a rainbow headset picture with HDR on, gone with HDR off - the detector's answer was never logged) */
            static int s_said = -2;
            static time_t s_said_t = 0;
            const time_t t = time(nullptr);
            if (d != s_said && t - s_said_t >= 5)
            {
                s_said = d;
                s_said_t = t;
                flog(VIVR_DIR "ps5-worker.txt",
                     "live: HDR detector says %s (top byte >= 0xc0 in %u, 0xff in %u of 4096 samples)%s\n",
                     d == 1 ? "10-bit" : d == 0 ? "8-bit" : "cannot tell", g_fg_hdr_ge_c0, g_fg_hdr_ff,
                     g_fg_hdr_voted ? "" : " - no answer yet");
            }
        }
        if (hdr != g_fg_hdr)
        {
            g_fg_hdr = hdr;
            flog(VIVR_DIR "ps5-worker.txt", "live: mvfg display buffers are %s (%s)\n",
                 hdr ? "10-bit (HDR output): unpacked in the resolve pass" : "8-bit (SDR output)", how);
        }
    }
    mvfg_check_reg_format();
    const bool stale_on = !sw_on(VIVR_DIR "ps5-fg-nostale");
    if (stale_on != g_fg_stale_on)
    {
        g_fg_stale_on = stale_on;
        flog(VIVR_DIR "ps5-worker.txt", "live: mvfg without new motion (menus) %s\n",
             stale_on ? "shows the nearer real frame" : "warps with the old motion");
    }
    const bool cut_on = !sw_on(VIVR_DIR "ps5-fg-nocut");
    if (cut_on != g_fg_cut_on)
    {
        g_fg_cut_on = cut_on;
        flog(VIVR_DIR "ps5-worker.txt", "live: mvfg camera cuts %s\n",
             cut_on ? "show the nearer real frame" : "are interpolated like the rest");
    }
    /* 10-bit (HDR) display buffers: the input images hold packed 2:10:10:10 words, so the resolve unpacks them and
     * packs its output back the same way (mvfg.comp bytes(); nothing converts our buffers on present). LSFG's chain
     * blends the packed words as four bytes, so HDR selects mvfg by itself - unless the opt-in /data/vivr/ps5-fg-lsfg-hdr
     * (lsfg_hdr.inc: LSFG's views read/written as 2_10_10_10) is set and that path works here.
     * Until the detector has voted, our display buffers get the real frame copied through instead of a guess. */
    /* the generator: MOTION by default (2026-11-30: testers without the old opt-in flag were all on LSFG in SDR);
     * /data/vivr/ps5-fg-lsfg picks LSFG (the menu's Generator row writes it). The old /data/vivr/ps5-fg-mvfg flag only ever meant
     * MOTION, which is now the default anyway. */
    const bool mvfg_flag = !sw_on(VIVR_DIR "ps5-fg-lsfg");
#if G6_FSR3
    /* MOTION is off only while FSR3 actually runs: selected but not built (yet), or failed to build, MOTION stays on -
     * falling through to LSFG instead brought back its green frames in HDR (fsr3.inc polls first, fsr3_active) */
    const bool fsr3_on = fsr3_active();
#endif
    const bool lsfg_hdr = sw_on(VIVR_DIR "ps5-fg-lsfg-hdr"); /* opt-in */
    if (lsfg_hdr != g_fg_lsfg_hdr)
    {
        g_fg_lsfg_hdr = lsfg_hdr;
        flog(VIVR_DIR "ps5-worker.txt", "live: LSFG with 10-bit buffers %s\n",
             lsfg_hdr ? "on (" VIVR_DIR "ps5-fg-lsfg-hdr: its views read/written as 2_10_10_10, lsfg_hdr.inc)"
                      : "off (HDR selects mvfg by itself)");
    }
    /* the headset needs this generator's depth (LSFG's flat frames went to it as the TV buffers: the world repeated
     * past the window, console 2026-12-02): the VR flag selects it too. A backend without LSFG's passes (no
     * Lossless.dll, or VR on at start: patch_lsfg_framesonly.py) keeps it whatever is asked */
    const bool no_lsfg = g_backend && !g_backend->LsfgReady();
    if (no_lsfg && !mvfg_flag)
    {
        static bool said = false;
        if (!said)
            flog(VIVR_DIR "ps5-worker.txt", "live: LSFG asked for, but this start loaded none of its passes (no Lossless.dll, "
                                         "or VR on at start) - motion-vector generation stays\n");
        said = true;
    }
    /* FSR3 (v0.7) takes over from this generator on the TV, never on the headset */
#if G6_FSR3
    const bool want = g_fg_ready && (g_fg_vr_wants || (!fsr3_on && (mvfg_flag || no_lsfg ||
                                                                      (g_fg_hdr && (!g_fg_lsfg_hdr || lsfg_hdr_unavailable())))));
#else
    const bool want = g_fg_ready && (mvfg_flag || no_lsfg || g_fg_vr_wants ||
                                     (g_fg_hdr && (!g_fg_lsfg_hdr || lsfg_hdr_unavailable())));
#endif
    /* diagnostic (final-1160 build 10): /data/vivr/ps5-fg-test-copy forces copy mode live - the generated frames become
     * copies of the real one and passes 1-5 and 7 are skipped, so the game's frame time with and without it is what
     * the generation costs on the GPU */
    {
        const bool test_copy = sw_on(VIVR_DIR "ps5-fg-test-copy");
        static bool was = false;
        if (test_copy != was)
        {
            was = test_copy;
            flog(VIVR_DIR "ps5-worker.txt", "live: test copy mode %s\n", test_copy ? "ON (no generation)" : "off");
        }
        g_fg_copy = !g_fg_hdr_voted || test_copy;
        /* diagnostic (build 13): /data/vivr/ps5-fg-test-noresolve - everything runs but the two 4K resolves only copy the
         * real frame: against the normal run that is the resolves' GPU cost, against test-copy the other passes' */
        g_fg_test_noresolve = sw_on(VIVR_DIR "ps5-fg-test-noresolve");
    }
    if (want == g_fg_on)
        return;
    g_fg_on = want;
    g_fg_switches++;
    g_fg_last_seq = ~0ull;
    if (!want && g_backend)
        g_backend->Reset(); /* LSFG's history is stale after frames it did not see */
#if G6_FSR3
    flog(VIVR_DIR "ps5-worker.txt", "live: %s\n",
         want      ? "MOTION-VECTOR frame generation (mvfg)"
         : fsr3_on ? "mvfg off (FSR3 on)"
                     : "LSFG frame generation (mvfg off; LSFG restarts its history)");
#else
    flog(VIVR_DIR "ps5-worker.txt", "live: %s\n",
         want ? "MOTION-VECTOR frame generation (mvfg)" : "LSFG frame generation (mvfg off; LSFG restarts its history)");
#endif
}

static void fg_dispatch(VkCommandBuffer cmd, int pass, VkDescriptorSet set, const fg_push &pc, uint32_t w, uint32_t h)
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fg_pipe[pass]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fg_playout[pass], 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, g_fg_playout[pass], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (w + 7u) / 8u, (h + 7u) / 8u, 1);
    g_blk_dispatches++;
}

/* the Guard (mvfg.comp pass 8) on this block's generated frames, after the generator wrote them - LSFG's
 * (lsfg_guard_record) or MOTION's resolves (mvfg_record): the player from the real frame inside her outline. r = the
 * frame count % 3 the frames belong to; pc carries seq and the times. SDR only; /data/vivr/ps5-fg-noguard turns it off. */
static void guard_dispatch(VkCommandBuffer cmd, fg_push pc, uint32_t r, uint32_t gens, uint32_t target, const char *who)
{
    if (!g_fg_guard_on || g_fg_hdr || gens < 1 || gens > 2)
        return;
    const uint32_t tgt = target & 1u;
    pc.half_ = 0;
    fg_dispatch(cmd, 8, g_fg_set_resolve[r][0][tgt], pc, 1, 1);
    if (!FG_PROF(2))
    {
        pc.half_ = 1;
        fg_dispatch(cmd, 8, g_fg_set_resolve[r][0][tgt], pc, g_fg_cap_w / 8u, g_fg_cap_h / 8u);
        pc.half_ = 2;
        fg_dispatch(cmd, 8, g_fg_set_resolve[r][0][tgt], pc, g_fg_cap_w / 8u, g_fg_cap_h / 8u);
    }
    /* v0.8: the per-pixel tests once per render pixel and block (the keys buffer's second half), not once per 4K
     * pixel and generated frame */
    if (!FG_PROF(1))
    {
        pc.half_ = 4;
        fg_dispatch(cmd, 8, g_fg_set_resolve[r][0][tgt], pc, g_fg_cap_w, g_fg_cap_h); /* the ring's size: mvfg.comp's RW x RH */
    }
    for (uint32_t g = 0; g < gens; g++)
    {
        if (FG_PROF(0) || (FG_PROF(9) && g != 0))
            continue;
        pc.half_ = 3;
        pc.t = g == 0 ? pc.t0 : pc.t1;
        fg_dispatch(cmd, 8, fg_resolve_set(r, g, tgt), pc, FG_OW, FG_OH); /* her pixels from the frame the resolve read */
    }
    if (++g_fg_guard_blocks == 1)
        flog(VIVR_DIR "ps5-worker.txt", "Guard: first block recorded (%s, frame %u, ring %u, %u generated)\n", who, pc.seq,
             r, gens);
}

/* one pass of either generator: upstream's (fg_dispatch: its sizes are constants) or, classic, the VR generator with
 * its own push constants - base_w x base_h the render size; a pyramid pass's source level lvl_w x lvl_h, target dw x dh */
static void fg_run(VkCommandBuffer cmd, bool classic, int pass, VkDescriptorSet set, const fg_push &pc, uint32_t w,
                   uint32_t h, uint32_t base_w, uint32_t base_h, uint32_t lvl_w = 0, uint32_t lvl_h = 0, uint32_t dw = 0,
                   uint32_t dh = 0)
{
#if G6_VR
    if (classic)
    {
        fg_push_c c = {};
        c.seq = pc.seq;
        c.ntimes = pc.ntimes;
        c.t0 = pc.t0;
        c.t1 = pc.t1;
        c.t = pc.t;
        c.half_ = pc.half_;
        c.hud_mask = (pc.hud_mask & 3u) | ((pc.hud_mask & 32u) != 0u ? 4u : 0u); /* HUD rectangles, 10-bit, HEAD */
        c.stale = pc.stale;
        c.rw = lvl_w ? lvl_w : base_w;
        c.rh = lvl_h ? lvl_h : base_h;
        c.dw = dw;
        c.dh = dh;
        c.sx = (float)FG_OW / (float)base_w;
        c.sy = (float)FG_OH / (float)base_h;
        c.near_z = g_fg_block_near;
        c.stab = pc.stab;
        memcpy(c.q_ab, pc.q_ab, sizeof(c.q_ab));
        memcpy(c.q_prev, g_fg_head.q_prev, sizeof(c.q_prev));
        c.tan_[1] = pc.tan_[1];
        c.tan_[0] = pc.tan_[1] * (float)base_w / (float)base_h;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fgc_pipe[pass]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fgc_playout[pass], 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, g_fgc_playout[pass], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
        vkCmdDispatch(cmd, (w + 7u) / 8u, (h + 7u) / 8u, 1);
        g_blk_dispatches++;
        return;
    }
#else
    (void)classic, (void)base_w, (void)base_h, (void)lvl_w, (void)lvl_h, (void)dw, (void)dh;
#endif
    fg_dispatch(cmd, pass, set, pc, w, h);
}

/* time `half`'s pyramid: down to the coarsest level, then back up (the levels halve from the render size) */
static void fg_pyramid(VkCommandBuffer cmd, bool classic, const fg_push &pc, uint32_t rw, uint32_t rh, uint32_t half)
{
    uint32_t lw[FG_LEVELS + 1], lh[FG_LEVELS + 1];
    for (int l = 0; l <= FG_LEVELS; l++)
    {
        lw[l] = l == 0 ? rw : (lw[l - 1] + 1u) / 2u;
        lh[l] = l == 0 ? rh : (lh[l - 1] + 1u) / 2u;
    }
    for (int l = 0; l < FG_LEVELS; l++)
        fg_run(cmd, classic, 4, g_fg_set_down[half][l], pc, lw[l + 1], lh[l + 1], rw, rh, lw[l], lh[l], lw[l + 1], lh[l + 1]);
    for (int l = FG_LEVELS - 1; l >= 0; l--)
        fg_run(cmd, classic, 5, g_fg_set_up[half][l], pc, lw[l], lh[l], rw, rh, lw[l], lh[l], lw[l + 1], lh[l + 1]);
}

/* flip intervals against the game's frame time (mvfg_record): blocks, summed |difference| in us against this block's
 * frame time and the last one's */
static uint64_t g_fg_clock_n = 0, g_fg_clock_err_us[2] = {0, 0};

/* the last generator round, for a second one in the same block (vr.inc's third frame on the headset's refresh) */
static struct
{
    uint64_t seq, count;
    fg_push pc;
    bool classic;    /* the VR generator ran it (mvfg_record) */
    uint32_t rw, rh; /* the render size it ran at */
} g_fg_round = {~0ull, 0, {}, false, FG_RW, FG_RH};
static uint64_t g_fg_extra_rounds = 0;

/* ---- the early snapshot (upstream #164, bsk193: f18e795 / ce2244f; ported 2026-12-04) ----
 * The game's motion image is only sure to hold motion while its upscaler reads it: after PSSR the game may reuse that
 * memory, and pass 0 at the frame's end (in the chain) then copies something else. Upstream saw it with the PS5 preset
 * on a Pro ("grain over the whole picture"); here with the Pro tier (the preset off) at PSSR 35 % whenever the minimap
 * draws (console 2026-12-04: the motion image's every texel garbage while it is up - 17 % NaN or over 4000 px, the
 * rest plausible-looking - clean with it off; "transparent pixelated squares" in every generated frame, the real ones
 * and the TV clean). So pass 0 for frame f runs right before PSSR's own commands, in the game's command stream:
 *   the game's PSSR wrapper (eboot+0x43875a0) asks libScePsml_mfsr2 how many words its dispatch needs (import
 *   ZLL31lzzxr4, GOT eboot+0xa3eb360), reserves them in its AGC command buffer and has the library write them there
 *   (import lrJwpLjKXRc, GOT eboot+0xa3eb368: ctx, {words *, count}, parameters), then moves the write pointer on.
 *   es_size_hook adds our block's words to the count; es_write_hook copies our block to the start of the span and
 *   hands the library the rest. Our block is the VR generator's pass 0 alone, built ahead by the worker (es_build,
 *   frame f+2 when frame f is published: recorded and run in the same order as the chains).
 * The write hook is installed before the size hook, so a size is never raised without the words being written. A
 * block not ready in time: no snapshot, that frame's tag does not match and it is shown without generated frames.
 * While early snapshots arrive the chain's own pass 0 only sets the tag's flags (pc.stale bit 2); when they stop (a
 * menu, the other upscaler, upstream's generator) it copies again as before. Only the VR generator (mvfg_classic) has
 * the tag-only pass 0 here. */
#define ES_GOT_SIZE (GAME_BASE + 0xa3eb360ull)
#define ES_GOT_WRITE (GAME_BASE + 0xa3eb368ull)
#define ES_RING 8
#define ES_MAX_WORDS 4096u
enum
{
    ES_NONE = 0,
    ES_READY = 1,
    ES_TAKEN = 2
};
struct es_slot
{
    volatile int state;
    uint64_t frame;
    uint32_t words;
    uint32_t buf[ES_MAX_WORDS];
};
struct es_span
{
    uint32_t *ptr;
    uint32_t words;
};
typedef uint64_t (*es_fn6)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
/* on the heap (the inline set-up, before es_install): as a static array its 128 KiB pushed the module's image past its
 * pre-allocated 32 MiB region (console 2026-12-04: total_size 0x2014000 - the loader's late path then took ~590 MiB
 * the headset's eye images need, and VR started flat) */
static es_slot *g_es_slots = nullptr;
static VkCommandBuffer g_es_cmds[ES_RING] = {};
static bool g_es_cmds_ok = false, g_es_hooked = false;
static volatile uint64_t g_es_next_frame = 0; /* the frame the game is recording (the flip hook: its last frame + 1) */
static volatile uint64_t g_es_last_hit = 0;   /* the last frame whose snapshot went into the game's stream */
static volatile uint64_t g_es_hits = 0, g_es_misses = 0;
static uint64_t g_es_built = 0, g_es_build_fails = 0, g_es_early_blocks = 0;
static uint64_t g_es_orig_size = 0, g_es_orig_write = 0;
static es_slot *volatile g_es_pending = nullptr;
static volatile uint32_t *g_es_marker = nullptr;

/* the game's render thread, inside its PSSR wrapper: memory only. All six integer registers are forwarded as they
 * came (as mv_apply_hook does), and the library is called before anything of ours runs. */
static uint64_t es_size_hook(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    const uint64_t rc = ((es_fn6)g_es_orig_size)(a, b, c, d, e, f);
    uint32_t *const out = (uint32_t *)(uintptr_t)b;
    g_es_pending = nullptr;
    if ((uint32_t)rc == 0 && out != nullptr && g_es_on)
    {
        const uint64_t fr = g_es_next_frame;
        es_slot &s = g_es_slots[fr % ES_RING];
        int ready = ES_READY;
        if (fr != 0 && s.frame == fr &&
            __atomic_compare_exchange_n(&s.state, &ready, ES_TAKEN, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        {
            *out += s.words;
            g_es_pending = &s;
        }
        else
            g_es_misses++;
    }
    return rc;
}
static uint64_t es_write_hook(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    es_slot *const s = g_es_pending;
    es_span *const span = (es_span *)(uintptr_t)b;
    g_es_pending = nullptr;
    if (s == nullptr || span == nullptr || span->ptr == nullptr || span->words <= s->words)
        return ((es_fn6)g_es_orig_write)(a, b, c, d, e, f);
    /* our block first in the span, the library's words after it: the library writes its part, then ours is copied */
    uint32_t *const ours = span->ptr;
    es_span rest = {span->ptr + s->words, span->words - s->words};
    const uint64_t rc = ((es_fn6)g_es_orig_write)(a, (uint64_t)(uintptr_t)&rest, c, d, e, f);
    if ((uint32_t)rc == 0) /* else the wrapper does not move its write pointer: nothing of the span is run */
    {
        memcpy(ours, s->buf, (size_t)s->words * sizeof(uint32_t));
        g_es_hits++;
        g_es_last_hit = s->frame;
    }
    return rc;
}
/* the worker thread, once: both GOT slots must already point into a system library (PSSR has run) */
static void es_install(void)
{
    const char *const L = VIVR_DIR "ps5-worker.txt";
    const uint64_t a = *(volatile uint64_t *)(uintptr_t)ES_GOT_SIZE, b = *(volatile uint64_t *)(uintptr_t)ES_GOT_WRITE;
    const uint64_t active = *(volatile uint64_t *)(uintptr_t)MV_ACTIVE_ADDR;
    const bool pssr = mv_plausible(active) && *(volatile uint64_t *)(uintptr_t)active == MV_VT_PSSR;
    if (!pssr || a < 0x800000000ull || b < 0x800000000ull || a == b)
    {
        flog(L, "early snapshot: not hooked (%s; the PSSR library's slots hold %#llx, %#llx)\n",
             pssr ? "slots not bound to a system library" : "the active upscaler is not PSSR", (unsigned long long)a,
             (unsigned long long)b);
        return;
    }
    g_es_orig_size = a;
    g_es_orig_write = b;
    const uint64_t page = ES_GOT_SIZE & ~0x3fffull;
    if (mprotect((void *)(uintptr_t)page, 0x4000, 0x3) != 0)
    {
        flog(L, "early snapshot: mprotect refused the GOT page - not hooked\n");
        return;
    }
    *(volatile uint64_t *)(uintptr_t)ES_GOT_WRITE = (uint64_t)(uintptr_t)&es_write_hook; /* first: see above */
    *(volatile uint64_t *)(uintptr_t)ES_GOT_SIZE = (uint64_t)(uintptr_t)&es_size_hook;
    const int back = mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
    g_es_hooked = true;
    flog(L, "early snapshot: hooked the PSSR library's size query (%#llx) and command write (%#llx); RELRO back rc %d\n",
         (unsigned long long)a, (unsigned long long)b, back);
}
/* is frame seq+1's snapshot expected early? (one arrived for one of the last frames) */
static bool es_early(uint64_t seq)
{
    const uint64_t hit = g_es_last_hit;
    return g_es_on && g_es_hooked && hit != 0 && hit + 4 >= seq + 1;
}
/* the VR generator's pass 0 for `frame` alone, for the early block: the motion's live size, as mvfg_record reads it */
static bool es_record(VkCommandBuffer cmd, uint64_t frame)
{
#if G6_VR
    uint32_t words[3][8];
    uint64_t in[22];
    if (!g_fg_ready || !g_fgc_ok || g_fg_vr_gen92 || !mv_snapshot(words, in))
        return false;
    const uint32_t rw = (((words[0][2] & 0x3fffu) << 2) | (words[0][1] >> 30)) + 1u;
    const uint32_t rh = ((words[0][2] >> 14) & 0x3fffu) + 1u;
    if (rw < 640u || rw > g_fg_cap_w || rh < 360u || rh > g_fg_cap_h || !(g_fg_vr_wants || rw != FG_RW || rh != FG_RH))
        return false; /* upstream's generator runs this block: its own pass 0 at the frame's end */
    ps5vk_ps5_set_raw_view(g_mv_views[0], words[0]);
    ps5vk_ps5_set_raw_view(g_mv_views[1], words[1]);
    fg_push pc = {};
    pc.seq = (uint32_t)(frame - 1u);
    fg_run(cmd, true, 0, g_fg_set_snap, pc, rw, rh, rw, rh);
    return true;
#else
    (void)cmd, (void)frame;
    return false; /* only the VR generator has the tag-only pass 0 */
#endif
}

/* the worker, in place of LSFG's Record: true when this block writes `gens` generated frames into output set target,
 * at times t0 (and t1) between the last real frame (0) and this one (1) */
static bool mvfg_record(VkCommandBuffer cmd, uint64_t seq, uint32_t gens, uint32_t target, float t0, float t1)
{
    const uint64_t count = g_backend->Advance();
    g_fg_block_count = count; /* vr.inc: this block's real frame is the backend's frame count % 3 */
    g_fg_head.applied = false;
#if G6_VR
    g_fg_block_classic = false;
#endif
    if (g_fg_copy)
    {
        /* generation blocked (10-bit buffers without the opt-in, or the detector has not voted yet): our display
         * buffers are still presented, so write the real frame through instead of leaving them stale */
        fg_push pc = {};
        pc.seq = (uint32_t)seq;
        pc.ntimes = gens;
        pc.hud_mask = 8u; /* bit 3: copy the real frame */
        for (uint32_t g = 0; g < gens; g++)
        {
            pc.t = 0.5f;
            pc.half_ = g;
            fg_dispatch(cmd, 6, g_fg_set_resolve[count % 3][g][target & 1], pc, FG_OW, FG_OH);
        }
        g_fg_gen_blocks++;
        return true;
    }
    uint32_t words[3][8];
    uint64_t in[22];
    if (!mv_snapshot(words, in))
    {
        g_fg_last_seq = ~0ull;
        return false;
    }
    ps5vk_ps5_set_raw_view(g_mv_views[0], words[0]);
    ps5vk_ps5_set_raw_view(g_mv_views[1], words[1]);
    { /* the game's own clock: its upscaler input +0x38 is the frame time in ms (FSR2's frameTimeDelta; console
       * 2026-12-01: 24.7 .. 25.4 against flips 25.00 apart). Logged for the first blocks, and how far the flip
       * intervals the headset's frame times come from stray from it, against this block's and the last one's */
        static uint64_t s_last = 0;
        static uint32_t s_logs = 0;
        static float s_dt_last = 0.0f;
        const uint64_t now = tsc();
        float f[4];
        memcpy(f, &in[6], sizeof(f));
        const double flip_ms = s_last ? (double)TSC_NS(s_last, now) / 1e6 : 0.0;
        if (s_last && s_logs < 24)
        {
            s_logs++;
            flog(VIVR_DIR "ps5-worker.txt",
                 "clock: block %llu flip-to-flip %.2f ms | in+0x30 %08x %08x %08x %08x = %g %g %g %g\n",
                 (unsigned long long)seq, flip_ms, (unsigned)in[6], (unsigned)(in[6] >> 32), (unsigned)in[7],
                 (unsigned)(in[7] >> 32), (double)f[0], (double)f[1], (double)f[2], (double)f[3]);
        }
        if (flip_ms > 5.0 && flip_ms < 100.0 && f[2] > 5.0f && f[2] < 100.0f && s_dt_last > 5.0f && s_dt_last < 100.0f)
        {
            g_fg_clock_n++;
            g_fg_clock_err_us[0] += (uint64_t)(fabs(flip_ms - (double)f[2]) * 1000.0);
            g_fg_clock_err_us[1] += (uint64_t)(fabs(flip_ms - (double)s_dt_last) * 1000.0);
        }
        s_dt_last = f[2];
        s_last = now;
    }
    if (gens < 1 || gens > 2)
        gens = 1;
    fg_push pc = {};
    pc.seq = (uint32_t)seq;
    pc.ntimes = gens;
    pc.t0 = t0;
    pc.t1 = t1;
    /* bit 1 = the display buffers are 10-bit (HDR): the input images hold packed 2:10:10:10 words;
     * bit 2 = the money, the status bars and the vehicle popup, each held while it is seen on screen (mvfg.comp);
     * bit 4 = the minimap and compass boxes always on (/data/vivr/ps5-fg-hudalways; off by default): their check is skipped */
    pc.hud_mask = (g_fg_hud_mask ? 1u : 0u) | (g_fg_hdr ? 2u : 0u) | (g_fg_hud_extra ? 4u : 0u) | (g_fg_hud_always ? 16u : 0u);
    { /* the camera this block's frames were drawn from, for vr.inc's eye pairs: the near plane in metres (upscaler
       * input +0x40; its lowest 3 bits carry VR step 3's frame tag, vr.inc vr_cam_hook) and the vertical field of view */
        const uint32_t nb = (uint32_t)(in[8] & 0xffffffffu), vb = (uint32_t)(in[9] & 0xffffffffu);
        float near_z = 0.0f, vfov = 0.0f;
        memcpy(&near_z, &nb, sizeof(near_z));
        memcpy(&vfov, &vb, sizeof(vfov));
        g_fg_block_near = near_z >= 0.005f && near_z <= 5.0f ? near_z : 0.05f;
        g_fg_block_vfov = vfov > 0.1f && vfov < 3.0f ? vfov : 0.0f;
    }
    g_fg_head.applied = g_fg_head.on && g_fg_block_vfov > 0.0f;
    if (g_fg_head.applied)
    {
        pc.hud_mask |= 32u; /* bit 5: HEAD (mvfg.comp head_map) */
        memcpy(pc.q_ab, g_fg_head.q_ab, sizeof(pc.q_ab));
        pc.tan_[1] = tanf(0.5f * g_fg_block_vfov);
        pc.tan_[0] = pc.tan_[1] * (float)g_fg_cap_w / (float)g_fg_cap_h; /* mvfg.comp's image: the ring's RW x RH */
    }
    /* did the game run its upscaler (new motion) since the last block? */
    const uint64_t calls = g_mv_calls;
    const uint64_t new_calls = calls - g_fg_calls_seen;
    g_fg_calls_seen = calls;
    g_fg_call_hist[new_calls < 3 ? new_calls : 3]++;
    g_fg_zero_run = new_calls ? 0u : g_fg_zero_run + 1u;
    const bool stale = g_fg_stale_on && g_fg_zero_run >= FG_STALE_RUN;
    g_fg_stale_blocks += stale;
    const uint64_t cuts = g_mv_cuts;
    const bool cut = g_fg_cut_on && cuts != g_fg_cuts_seen && new_calls != 0;
    g_fg_cuts_seen = cuts;
    g_fg_cut_blocks += cut;
    pc.stale = (stale ? 1u : 0u) | (cut ? 2u : 0u);
#if G6_VR
    /* the live render size from the motion's descriptor (DRS-aware, as it ran). The VR generator (mvfg_classic.comp,
     * the same passes on the same sets with its own push constants) runs at it; upstream's (mvfg.comp) is built for
     * FG_RW x FG_RH. So the VR one runs in VR (unless /data/vivr/ps5-fg-vr-gen92) and on the TV whenever the game renders
     * below that - our Render resolution row (1296p, 1080p, 720p), which upstream does not have: upstream's at 1296p
     * read motion and depth at the wrong size, outlines round the player and rectangles at the edges (console
     * 2026-12-04, the first flat launches that ran upstream's generator) */
    uint32_t rw = (((words[0][2] & 0x3fffu) << 2) | (words[0][1] >> 30)) + 1u;
    uint32_t rh = ((words[0][2] >> 14) & 0x3fffu) + 1u;
    if (rw < 640u || rh < 360u)
        rw = g_fg_cap_w, rh = g_fg_cap_h;
    {
        /* the ring is sized at bring-up (fg_ring_size): a larger render is refused, nothing is written past it */
        static uint32_t s_out_w = 0, s_out_h = 0;
        const bool out = rw > g_fg_cap_w || rh > g_fg_cap_h;
        if (out ? (rw != s_out_w || rh != s_out_h) : s_out_w != 0u)
            flog(VIVR_DIR "ps5-worker.txt",
                 out ? "mvfg: render size %ux%u is larger than the ring (%ux%u, sized at bring-up): real frames only - "
                       "restart the game to size it again (or " VIVR_DIR "ps5-fg-fullring)\n"
                     : "mvfg: render size %ux%u fits the ring (%ux%u) again\n",
                 rw, rh, g_fg_cap_w, g_fg_cap_h);
        s_out_w = out ? rw : 0u;
        s_out_h = out ? rh : 0u;
        if (out)
        {
            g_fg_last_seq = ~0ull;
            g_fg_ring_refused++;
            return false;
        }
    }
    const bool sub = rw != FG_RW || rh != FG_RH;
    const bool classic = g_fgc_ok && !g_fg_vr_gen92 && (g_fg_vr_wants || sub);
    if (!classic)
        rw = g_fg_cap_w, rh = g_fg_cap_h; /* upstream's generator: the ring's size (2560x1440 unless it is smaller) */
    {
        static int s_said = -1;
        const int now = classic ? (g_fg_vr_wants ? 1 : 2) : 0;
        if (now != s_said)
            flog(VIVR_DIR "ps5-worker.txt", "live: mvfg generator %s (render %ux%u)\n",
                 now == 1   ? "the VR one (mvfg_classic.comp)"
                 : now == 2 ? "the VR one (mvfg_classic.comp): the game renders below 2560x1440"
                            : "upstream's (mvfg.comp)",
                 rw, rh);
        s_said = now;
    }
    g_fg_block_classic = classic;
#else
    const bool classic = false;
    const uint32_t rw = g_fg_cap_w, rh = g_fg_cap_h; /* 2560x1440: without the VR generator the ring stays full */
#endif
    if (classic && es_early(seq))
    {
        pc.stale |= 4u; /* the early snapshot copied frame seq+1's motion + depth before PSSR: only its tag's flags */
        fg_run(cmd, classic, 0, g_fg_set_snap, pc, 8, 8, rw, rh);
        pc.stale &= ~4u;
        g_es_early_blocks++;
    }
    else
        fg_run(cmd, classic, 0, g_fg_set_snap, pc, rw, rh, rw, rh); /* frame seq+1's motion + depth into its slot */
    blk_stage(BLK_SNAP);
    const bool can = g_fg_last_seq == seq - 1 && count >= 1;
    g_fg_last_seq = seq;
    g_fg_blocks++;
    if (!can)
        return false;
    if (g_fg_stab_on)
    {
        const bool hist = g_fg_stab_seq == seq - 1 && !cut;
        g_fg_stab_cur ^= 1u;
        pc.stab = FG_STAB_ON | (hist ? FG_STAB_HIST : 0u) | (g_fg_stab_cur ? FG_STAB_CUR1 : 0u) |
                  ((uint32_t)(g_fg_stab_new * 255.0f + 0.5f) << 8) | /* bits 8..15: this frame's share x 255 */
                  ((g_fg_stab_hold & 255u) << 16);                  /* bits 16..23: the hold's frames */
        g_fg_stab_seq = seq;
        g_fg_stab_blocks++;
        g_fg_stab_fresh += !hist;
    }
    fg_run(cmd, classic, 1, g_fg_set_prep, pc, rw, rh, rw, rh);
    blk_stage(BLK_PREP);
    fg_run(cmd, classic, 2, g_fg_set_scatter, pc, rw, rh, rw, rh);
    fg_run(cmd, classic, 3, g_fg_set_scatter2, pc, rw, rh, rw, rh);
    blk_stage(BLK_SCATTER);
    for (uint32_t h = 0; h < gens; h++)
        fg_pyramid(cmd, classic, pc, rw, rh, h);
    blk_stage(BLK_PYRAMIDS);
    /* pass 7: one invocation on the first resolve's set (its frames A and B) -> tags.tag[3] for both resolves */
    if ((pc.hud_mask & 1u) && !FG_PROF(8))
    {
        /* upstream's twice: half_ 0 - one invocation: the votes' reset and, unless the boxes are always on (bit 4),
         * the minimap / compass check; half_ 1 - the HUD elements' votes, one grid point per invocation
         * (FG_HUD_GROUPS groups). The VR generator's once (the minimap / compass check only) */
        pc.half_ = 0;
        fg_run(cmd, classic, 7, g_fg_set_resolve[count % 3][0][target & 1], pc, 1, 1, rw, rh);
        if (!classic)
        {
            pc.half_ = 1;
            fg_dispatch(cmd, 7, g_fg_set_resolve[count % 3][0][target & 1], pc, FG_HUD_GROUPS * 8u, 8u);
        }
    }
    if (g_fg_test_noresolve && !classic)
        pc.hud_mask |= 8u;
    for (uint32_t g = 0; g < gens; g++)
    {
        pc.t = g == 0 ? pc.t0 : pc.t1;
        pc.half_ = g;
        fg_run(cmd, classic, 6, fg_resolve_set((uint32_t)(count % 3), g, target & 1u), pc, FG_OW, FG_OH, rw, rh);
    }
    /* the Guard after the resolves (its scratch is the keys buffer: the resolves have read it, pass 1 clears it again);
     * upstream's generator only (the VR one has no pass 8) */
    if (!g_fg_test_noresolve && !classic)
        guard_dispatch(cmd, pc, (uint32_t)(count % 3), gens, target, "MOTION");
    blk_stage(BLK_RESOLVES);
    g_fg_round.seq = seq;
    g_fg_round.count = count;
    g_fg_round.pc = pc;
    g_fg_round.classic = classic;
    g_fg_round.rw = rw;
    g_fg_round.rh = rh;
    g_fg_gen_blocks++;
    return true;
}

/* the LSFG Guard (mvfg.comp pass 8), recorded by the worker right after LSFG's own passes (loop_label_inline.inc):
 * MOTION's snapshot (pass 0: the game's motion and depth of the next frame into its slot, the same bookkeeping as
 * mvfg_record) every block, then - with the Guard on, SDR and LSFG's frames written - its four steps. LSFG's Record
 * used the frame count Count() - 1, so the resolve sets of that count bind exactly its two frames and output images. */
static void lsfg_guard_record(VkCommandBuffer cmd, uint64_t seq, uint32_t gens, uint32_t target, bool generated)
{
    if (!g_fg_ready || !g_backend)
        return;
    uint32_t words[3][8];
    uint64_t in[22];
    if (!mv_snapshot(words, in))
        return;
    ps5vk_ps5_set_raw_view(g_mv_views[0], words[0]);
    ps5vk_ps5_set_raw_view(g_mv_views[1], words[1]);
    fg_push pc = {};
    pc.seq = (uint32_t)seq;
    const uint64_t calls = g_mv_calls;
    const uint64_t new_calls = calls - g_fg_calls_seen;
    g_fg_calls_seen = calls;
    g_fg_zero_run = new_calls ? 0u : g_fg_zero_run + 1u;
    const bool stale = g_fg_stale_on && g_fg_zero_run >= FG_STALE_RUN;
    const uint64_t cuts = g_mv_cuts;
    const bool cut = g_fg_cut_on && cuts != g_fg_cuts_seen && new_calls != 0;
    g_fg_cuts_seen = cuts;
    pc.stale = (stale ? 1u : 0u) | (cut ? 2u : 0u);
    fg_dispatch(cmd, 0, g_fg_set_snap, pc, g_fg_cap_w, g_fg_cap_h);
    if (!generated || g_backend->Count() == 0)
        return;
    pc.ntimes = gens;
    pc.t0 = gens == 2 ? 1.0f / 3.0f : 0.5f;
    pc.t1 = 2.0f / 3.0f;
    guard_dispatch(cmd, pc, (uint32_t)((g_backend->Count() - 1) % 3), gens, target, "LSFG");
}

/* the hybrid's two halves (mvfg.comp pass 9), on the resolve sets of frame count % 3 = r: restore = false saves LSFG's
 * UI pixels of each generated frame (right after LSFG's Record), true puts them back over FSR3's (after fsr3_record) */
static void hybrid_pass(VkCommandBuffer cmd, uint64_t seq, uint32_t r, uint32_t gens, uint32_t target, bool restore)
{
    if (gens < 1 || gens > 2)
        return;
    fg_push pc = {};
    pc.seq = (uint32_t)seq;
    for (uint32_t g = 0; g < gens; g++)
    {
        pc.half_ = (restore ? 2u : 0u) + g;
        fg_dispatch(cmd, 9, g_fg_set_resolve[r][g][target & 1u], pc, FG_OW, FG_OH);
    }
    if (restore && ++g_hybrid_blocks == 1)
        flog(VIVR_DIR "ps5-worker.txt", "hybrid: first block (frame %llu, ring %u, %u generated)\n", (unsigned long long)seq,
             r, gens);
}

/* a second round in the same block, after mvfg_record's: one more frame at time t into output 0 of set `target`,
 * once whatever read that output's first frame has run (the driver orders the dispatches in the stream). Prep clears
 * the keys and level 0 the round scatters into, and its dilation of the same snapshot comes out the same; the HUD
 * tags (pass 7) are the block's already. */
static bool mvfg_record_extra(VkCommandBuffer cmd, uint64_t seq, uint32_t target, float t)
{
    if (g_fg_round.seq != seq)
        return false;
    fg_push pc = g_fg_round.pc;
    pc.stab = 0u; /* the block's steadied depth is written: this round's prep leaves it */
    pc.ntimes = 1;
    pc.t0 = t;
    const bool classic = g_fg_round.classic;
    const uint32_t rw = g_fg_round.rw, rh = g_fg_round.rh;
    fg_run(cmd, classic, 1, g_fg_set_prep, pc, rw, rh, rw, rh);
    fg_run(cmd, classic, 2, g_fg_set_scatter, pc, rw, rh, rw, rh);
    fg_run(cmd, classic, 3, g_fg_set_scatter2, pc, rw, rh, rw, rh);
    fg_pyramid(cmd, classic, pc, rw, rh, 0);
    pc.t = t;
    pc.half_ = 0;
    fg_run(cmd, classic, 6, g_fg_set_resolve[g_fg_round.count % 3][0][target & 1], pc, FG_OW, FG_OH, rw, rh);
    blk_stage(BLK_EXTRA);
    g_fg_extra_rounds++;
    return true;
}
