/* vr.inc - GTA VI in the PSVR2, in 3D from the game's depth (VR-DESIGN.md §6). Included by loop_label_inline.inc
 * with G6_VR=1; idle until /data/vivr/ps5-fg-vr exists.
 *
 * The headset path is HLA-PSVR2's (GPL-3.0, ps5xr/runtime/src/psvr2.c) as ported in gta6-dump/vr/vrpresent.c:
 *   load libSceHmd2 (sysmodule 0x12a) + libSceVrTracker2 (0x12b), bind their 13.60 exports by module base + offset
 *   after a rodata anchor check; sceHmd2Initialize -> Open(foreground user) -> tracker QueryMemory/Initialize/
 *   RegisterDevice -> reprojection QuerySizeAlign/Initialize (~129 MiB of direct memory) -> EnableVrMode(120 Hz) ->
 *   VideoOut bus 32 with one type-0x10 layer per buffer -> wait for VR-port vblanks -> per frame BeginFrame ->
 *   SetParam (FOV tangents, render pose, predicted display time) -> SubmitFlip.
 *
 * VR output (console 2026-12-01: smooth, right colours, depth): Hmd2's reprojection keeps a window fixed in the
 * room (render pose identity, tangents a 16:9 window; half-width tangent from the flag file's content, re-read
 * live). Only eye pairs are flipped: VR buffers 4..9, side by side and linear, which vrstereo.comp writes in the
 * generator's block from each 4K frame and its depth (vr_record) - the game's display words are packed 10-bit and
 * are unpacked there. VR buffers 0..3 are our 4 registered TV buffers (g_our_bufs), shown only while no generator
 * runs: flipped with one, ten frames went in and Hmd2's queue wedged for the rest of the process.
 * In VR mode the generated frames are not flipped into bus 0 (the TV keeps the game's own flips): each block's
 * frames fall on the headset's refresh grid (vr_plan_block), the present thread queues their pairs (vr_enqueue)
 * and the VR thread shows the oldest at every refresh.
 * EnableVrMode needs the AV service patched (vr_av_gate: the loader does it on request).
 *
 * Live switches: /data/vivr/ps5-fg-vr (file: on; its content = the window's half-width tangent, or `auto`: the game's
 * own field of view, so everything shows at its true size), /data/vivr/ps5-fg-vr-ipd (the eye baseline in mm, default
 * 63; 0 = flat), /data/vivr/ps5-fg-vr-cap (the largest disparity in eye px, default 128: lower flattens what is nearer
 * than ~0.35 m and narrows the smeared background beside it), /data/vivr/ps5-fg-vr-sharp (sharpening, 0 .. 1, default
 * 1.0), /data/vivr/ps5-fg-vr-head (file: the game camera follows the head, step 3; the facing when it appears is
 * straight ahead), /data/vivr/ps5-fg-vr-steady (the stereo depth steadied over frames: this frame's share, default 0.05;
 * 1 = each frame's own), /data/vivr/ps5-fg-vr-grab (file: a crop of each eye of the next frames on show, vr_grab_frame).
 * Read when the output starts
 * (toggle the VR flag to apply): /data/vivr/ps5-fg-vr-hz (120, else 90 Hz), /data/vivr/ps5-fg-vr-fps (the game's frame rate
 * while the headset shows it, default the refresh / 3), /data/vivr/ps5-fg-vr-swaprb (red/blue swapped in the eye
 * descriptors). Log: /data/vivr/ps5-vr.txt. */

#include <math.h>
#include <stdlib.h>

/* lsfg_test.cpp declares these after the loop is included */
extern "C" int64_t sceKernelGetDirectMemorySize(void);
extern "C" int32_t sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *);
extern "C" int32_t sceKernelAvailableDirectMemorySize(int64_t, int64_t, uint64_t, uint64_t *, uint64_t *);
extern "C" int32_t sceKernelMapDirectMemory(void **, size_t, int, int, int64_t, size_t);
/* the screen size while VR is on (vr_poll_flag); no file = "auto". VR itself is on unless VR_OFF_FLAG exists (owner
 * 2026-12-06: a first launch with the headset goes straight into VR) */
#define VR_FLAG VIVR_DIR "ps5-fg-vr"
#define VR_OFF_FLAG VIVR_DIR "ps5-fg-vr-off"
#define VR_SWAPRB_FLAG VIVR_DIR "ps5-fg-vr-swaprb"
#define VR_8BIT_FLAG VIVR_DIR "ps5-fg-vr-8bit" /* eye layers 8:8:8:8 instead of 2:10:10:10 (Hmd2's panel); read when the output starts */
#define VR_IPD_FLAG VIVR_DIR "ps5-fg-vr-ipd" /* the eye baseline in mm, live; 0 = flat */
#define VR_IPD_DEFAULT 63.0f
#define VR_SHARP_FLAG VIVR_DIR "ps5-fg-vr-sharp" /* contrast-adaptive sharpening of the eye pairs, 0 .. 1, live */
#define VR_SHARP_DEFAULT 1.0f
#define VR_WHITE_FLAG VIVR_DIR "ps5-fg-vr-white" /* HDR output: the nits shown as the headset's white, live */
#define VR_WHITE_DEFAULT 200.0f
#define VR_GAMMA_FLAG VIVR_DIR "ps5-fg-vr-gamma" /* the eye images' gamma: > 1 lifts dark areas (dusk), 1 .. 2.5, live */
#define VR_GAMMA_DEFAULT 1.0f
/* lens-matched eye images (Hmd2's lookup tables, vr_warp_fill): 0 (rectilinear) .. 1.5. Whether Hmd2 gets the tables
 * is read when the output starts (the VR flag off/on: 0 then leaves them out); the strength is live. Console
 * 2026-12-05 at 1.35x eyes: 1.0 "can't tell", 1.3 "sharper" than rectilinear; past 1.3 the middle passes both the
 * panel's ~22 px/degree and GTA's 4K picture's (~21 at 84 degrees), and 20-50 degrees out loses */
#define VR_WARP_FLAG VIVR_DIR "ps5-fg-vr-warp"
#define VR_WARP_DEFAULT 1.3f
#define VR_WARP_TAB 16384u /* floats a table (Hmd2 wants at least the eye's width or height) */
#define VR_BILINEAR_FLAG VIVR_DIR "ps5-fg-vr-bilinear" /* exists: the frame read bilinear (else Catmull-Rom), live */
#define VR_CAP_FLAG VIVR_DIR "ps5-fg-vr-cap" /* the largest disparity, eye px, live */
/* in scale-1 eye px: nearer than k / cap shows at that one depth. 64 flattened a scooter's handlebars and the arms
 * into one cutout (everything nearer than ~0.7 m at the 74 degree vehicle FOV, console 2026-12-05); 128 gave them
 * depth (flat only nearer than ~0.35 m); with 160 "128 seemed ok too", and more costs strain and wider fill bands.
 * 160 is the default since v0.2.0 (owner 2026-12-06: his own setting) */
#define VR_CAP_DEFAULT 160.0f
#define VR_STEADY_FLAG VIVR_DIR "ps5-fg-vr-steady" /* this frame's share of the steadied stereo depth, live */
#define VR_STEADY_DEFAULT 0.05f /* console 2026-12-05: 0.25 -> 0.1 -> 0.05 each calmed thin lines, motion fine */
#define VR_HOLD_FLAG VIVR_DIR "ps5-fg-vr-hold" /* frames a thin line's stereo depth is held when the raster misses it, live */
#define VR_HOLD_DEFAULT 3u
#define VR_FILL_MIRROR_FLAG VIVR_DIR "ps5-fg-vr-fill-mirror" /* exists: holes beside near objects mirror the background (else blur it: the default since v0.2.0, owner 2026-12-06), live */
/* the gap fills on trial (vrstereo.comp FILL_*, pc.phase bits 8-10 in phases 1 and 3; docs/vr-gapfill.md), live. The
 * first present in this order wins; none = VR_FILL_MIRROR_FLAG decides (blur or mirror) */
#define VR_FILL_CONEXL_FLAG VIVR_DIR "ps5-fg-vr-fill-conexl"
#define VR_FILL_CONEWIDE_FLAG VIVR_DIR "ps5-fg-vr-fill-conewide"
#define VR_FILL_GRADE_FLAG VIVR_DIR "ps5-fg-vr-fill-grade"
#define VR_FILL_MIX50_FLAG VIVR_DIR "ps5-fg-vr-fill-mix50"
#define VR_FILL_CONEROT_FLAG VIVR_DIR "ps5-fg-vr-fill-conerot"
/* the gap edges blended into the real picture beside them (vrstereo.comp, pc.phase bits 11-14: the width in eye px;
 * bit 15 is HDR's), live: absent or 0 = HARD (no blend), empty = SOFT, a number = that width (1 .. 15 eye px; the
 * menu's SOFTER writes VR_FILL_EDGES_SOFTER), anything else (over 15, negative, not a number) = SOFT. vr_edges_width
 * reads it for both the eye pass and the menu, so the two agree */
#define VR_FILL_EDGES_FLAG VIVR_DIR "ps5-fg-vr-fill-edges"
#define VR_FILL_EDGES_SOFT 4u
#define VR_FILL_EDGES_SOFTER 8u
/* the gap band (vrstereo.comp main step 4, pc.eye_geom bits 29-31: the eye px beside a depth step whose gap opens in
 * that eye are filled with the gap, so no line of the edge's mixed colour is left at its ends), live: absent = off,
 * empty = VR_FILL_BAND_DEFAULT, a number 1 .. 7 = that width (0 or less = off, over 7 = 7; the menu offers 1, 2, 3, 4
 * and 6). docs/vr-gapfill.md "Gap band" */
#define VR_FILL_BAND_FLAG VIVR_DIR "ps5-fg-vr-fill-band"
#define VR_FILL_BAND_DEFAULT 2u
/* the width (eye px, 0 = HARD) from VR_FILL_EDGES_FLAG's text: n = sw_text's result (< 0: no file), t its text */
static uint32_t vr_edges_width(int n, const char *t)
{
    if (n < 0)
        return 0u;
    char *end = nullptr;
    const long v = n > 0 ? strtol(t, &end, 10) : 0;
    if (n == 0 || end == t) /* empty, or no number */
        return VR_FILL_EDGES_SOFT;
    return v == 0 ? 0u : v >= 1 && v <= 15 ? (uint32_t)v : VR_FILL_EDGES_SOFT;
}
/* the width (eye px, 0 = off) from VR_FILL_BAND_FLAG's text: n = sw_text's result (< 0: no file), t its text */
static uint32_t vr_band_width(int n, const char *t)
{
    if (n < 0)
        return 0u;
    char *end = nullptr;
    const long v = n > 0 ? strtol(t, &end, 10) : 0;
    return n == 0 || end == t ? VR_FILL_BAND_DEFAULT : v < 1 ? 0u : v > 7 ? 7u : (uint32_t)v;
}
#define VR_GRAB_FLAG VIVR_DIR "ps5-fg-vr-grab"
#define VR_SETTLE_US UINT64_C(2000000) /* least time from EnableVrMode to the first flip: the link retrains ~1 s */
#define VR_LOG VIVR_DIR "ps5-vr.txt"
#define VR_LOG_PREV VIVR_DIR "ps5-vr-prev.txt" /* the launch before's VR_LOG (set aside at the module's start) */
#define VR_TAN_DEFAULT 1.1f /* 95 degrees wide; not yet compared in real VR mode */
#define VR_MODE_90HZ UINT64_C(0x2000c)
#define VR_MODE_120HZ UINT64_C(0x2000f)
#define VR_HZ_FLAG VIVR_DIR "ps5-fg-vr-hz" /* the headset's refresh: 120, else 90; read when the output starts */
#define VR_FPS_FLAG VIVR_DIR "ps5-fg-vr-fps" /* the game's frame rate in VR mode (default refresh / 3); read then too */
#define VR_HEAD_OFF_FLAG VIVR_DIR "ps5-fg-vr-head-off" /* step 3: the game camera follows the head (vr_cam_hook) unless it exists (on by default since v0.2.0), live */
#define VR_HEAD_LAG_FLAG VIVR_DIR "ps5-fg-vr-head-lag" /* step 3: submit the pose this many camera calls before the tag's (negative: after), live */
#define VR_HEAD_RAW_FLAG VIVR_DIR "ps5-fg-vr-head-raw" /* step 3: generated frames interpolate the head's turn too, live */
#define VR_FREEZE_FLAG VIVR_DIR "ps5-fg-vr-freeze" /* the headset keeps one pair: Hmd2's correction alone moves it, live */
#define VR_HEAD_DIRECT_FLAG VIVR_DIR "ps5-fg-vr-head-direct" /* step 3: GTA's camera thread asks the tracker itself, live */
#define VR_HEAD_AIM_FLAG VIVR_DIR "ps5-fg-vr-head-aim" /* step 3b: the camera system's own frame turns: aim follows the head, live */
/* the aim mode in third person (the view-mode controller, vr_fp_ctrl, says third): absent = as VR_HEAD_AIM_FLAG; "0" =
 * no aim (only the picture turns: the head tracking of before aim modes), "2" = AIM, "6" = GUN. Live (console
 * 2026-12-10: the owner likes GUN in first person and the plain head tracking in third) */
#define VR_HEAD_AIM_3P_FLAG VIVR_DIR "ps5-fg-vr-head-aim-3p"
#define VR_HEAD_DEAD_FLAG VIVR_DIR "ps5-fg-vr-head-dead" /* step 3: degrees the head moves before the game camera does, live */
/* AIMING EYE: while L2 is held in first person, the game's own picture goes to one eye unshifted and the other eye takes
 * the whole disparity (vrstereo.comp eye_share), so a gun's sights and red dots line up with the target in that eye, as
 * in shooting with the dominant eye (owner 2026-12-11: "the sights and gun double ... the red dot sights don't align").
 * Absent = right, "left", "both" = off (each eye half, as always). Live */
#define VR_AIM_EYE_FLAG VIVR_DIR "ps5-fg-vr-aim-eye"
#define VR_AIM_EYE_EASE_NS 150000000ull /* the shift moves over to the aiming eye in this long, and back */
static volatile int g_vr_aim_eye = 1;        /* 1 = right, -1 = left, 0 = both */
static volatile bool g_vr_view_fp = false;   /* the game's view is first person (vr_poll_flag, [vr_fp_ctrl + 0x98] == 2) */
static volatile uint64_t g_vr_ads_until = 0; /* tsc: L2 held until about then (menu.inc menu_pad_hook) */
/* AIM PULL-BACK: while L2 is held in first person the camera eases back this far along the view (vr_cam_offset), on
 * VR_AIM_EYE_EASE_NS's ease. GTA puts the sights a few cm from the camera: in the headset at the face, the gun huge and
 * the depth at its extreme; leaning back 10-20 cm while aiming "felt better than the default" (owner 2026-12-11).
 * cm, 0 = off. Live */
#define VR_AIM_BACK_FLAG VIVR_DIR "ps5-fg-vr-aim-back"
#define VR_AIM_BACK_DEFAULT 15.0f
static volatile float g_vr_aim_back = VR_AIM_BACK_DEFAULT * 0.01f; /* metres */
/* SCOPE VIEW: in first person, while the game's field of view is under VR_SCOPE_FOV_DEG (a scope: the FOV patch's
 * wrapper leaves that as the game has it while aiming, patches/make_xml.py fov_vr70, same threshold), the picture is
 * flat and the window keeps VR_SCOPE_SCALE of the unzoomed size (VR_VA_FOV_UNZOOMED), so the scope's view is magnified
 * in front of you. 15: GTA's own first-person aiming zooms to ~21 (console 2026-12-11) and must stay out; a scope's
 * own value is not measured yet (the `scope:` line). VR_SCOPE_FLAG present = on; absent = off (true size, small: the
 * default since v0.2.0, owner 2026-12-06). Live */
#define VR_SCOPE_FLAG VIVR_DIR "ps5-fg-vr-scope"
#define VR_SCOPE_FOV_DEG 15.0f
#define VR_SCOPE_SCALE 0.8f
static volatile bool g_vr_scope = true;
/* AIM FIELD OF VIEW: degrees tall at least while aiming down the sights in first person - written to VR_VA_FOV_AIM
 * only then, and the FOV patch's wrapper raises the game's to it. GTA zooms its first-person aiming to ~21 degrees:
 * at true size in the headset a narrow tunnel ("the FOV is way too narrow", owner 2026-12-11). 70 = no zoom (as the
 * FOV patch had it before the wrapper). Not with Aim zoom (the game's own zoom, magnified). Live */
#define VR_AIM_FOV_FLAG VIVR_DIR "ps5-fg-vr-aim-fov"
#define VR_AIM_FOV_DEFAULT 60.0f
static volatile float g_vr_aim_fov = VR_AIM_FOV_DEFAULT;
static volatile bool g_vr_aim_ok = false; /* aiming down the sights in first person, on foot (vr_record_begin) */
/* off by default: in a first A/B the block GPU wait went 6.1 -> 13.1 ms at 1 degree (Hmd2 catch-ups 0.16 -> 3.8/s,
 * "lots of judder", console 2026-12-05), but the windows moved between scenes and heavy stretches came with it off
 * too: whether a still camera makes GTA's frame dearer needs a fixed-spot A/B (VR-DESIGN.md step 3) */
#define VR_HEAD_DEAD_DEFAULT 0.0f
/* degrees over which the window's edges fade to black (vrstereo.comp flags bits 24-31), 0 .. 25, live. The edges are
 * where GTA's camera looked: its pose, asked VR_RENDER_AHEAD_US ahead, reaches the panel later (GTA's frame, our block,
 * the queue), so they trail the head ("if I wiggle my head I see them moving around a lot", console 2026-12-05; inside
 * them Hmd2 corrects each frame from the pose it was drawn with). Asking 50 ms ahead made the frames worse and felt
 * laggier; a 3 degree fade was liked (6 less) */
#define VR_EDGE_FADE_FLAG VIVR_DIR "ps5-fg-vr-edge-fade"
#define VR_EDGE_FADE_DEFAULT 3.0f
#define VR_TIMING_FLAG VIVR_DIR "ps5-fg-vr-timing" /* exists: a `timing:` line a second (vr_timing_log), live */
#define VR_PHASE_FLAG VIVR_DIR "ps5-fg-vr-phase" /* us after the VR port's vblank each frame begins, live */
/* exists: the eye-tracking probe (vr_gaze_poll) - Hmd2's gaze on, a `gaze:` line a second and a green ring in the
 * headset where the eyes point, live */
#define VR_GAZE_FLAG VIVR_DIR "ps5-fg-vr-gaze"
/* degrees added to the gaze before it is used (right +, up +), live: the ring sat a few degrees above where the eyes
 * looked (console 2026-12-08) */
#define VR_GAZE_DX_FLAG VIVR_DIR "ps5-fg-vr-gaze-dx"
#define VR_GAZE_DY_FLAG VIVR_DIR "ps5-fg-vr-gaze-dy"
/* degrees around where the eyes look that the eye pass draws at full quality (Catmull-Rom + sharpening); past it, 4
 * degrees of blend, then bilinear and unsharpened. Absent = VR_FOVEATE_DEFAULT, 0 = off (everywhere full). Eye
 * tracking runs while it is on (the ring only with VR_GAZE_FLAG); a lost gaze holds ~0.1 s, then the middle of the
 * view, so it saves GPU time without a calibrated tracker. Live */
#define VR_FOVEATE_FLAG VIVR_DIR "ps5-fg-vr-foveate"
/* on by default (2026-12-04): off, the eye pass costs ~1.3 ms more a block than at 10° (warp 4.26 vs 2.92 ms, PSSR
 * 52 %), and panning ran the game's frame into our block 39 times in 21 s against once at 5° (docs/vr-tests.md). 10°,
 * not the owner's 5°: an uncalibrated tracker's circle can miss the gaze (VR-DESIGN.md, foveation 20° vs 5°) */
#define VR_FOVEATE_DEFAULT 10.0f
/* exists: the foveation stays in the middle of the view and the headset's eye tracking is off (Hmd2's gaze stream
 * stopped, the gaze ring with it; menu VR eyes > Foveation type STATIONARY; owner 2026-12-06). Live */
#define VR_FOVEATE_FIXED_FLAG VIVR_DIR "ps5-fg-vr-foveate-fixed"
/* exists: the periphery past the foveation's circle is tinted red (vrstereo.comp flags bit 7), to see that it follows
 * the eyes. Live */
#define VR_FOVEATE_SHOW_FLAG VIVR_DIR "ps5-fg-vr-foveate-show"
/* exists: the eyes' baseline stays level when the head tilts (vrstereo.comp baseline(); the menu's Tilt stereo OFF).
 * Live */
#define VR_TILT_OFF_FLAG VIVR_DIR "ps5-fg-vr-tilt-off"
#define VR_FP_START_OFF_FLAG VIVR_DIR "ps5-fg-vr-fp-start-off" /* exists: no first person at the start (vr_fp_tick) */
#define VR_HUD_OFF_FLAG VIVR_DIR "ps5-fg-vr-hud-off" /* exists: the HUD is not pulled into view (vrstereo.comp hud_at) */
/* exists with 1: edge-guided depth (vrstereo.comp disparity, pc.phase bit 5: outlines follow the 4K picture's colour
 * edges, not the render grid); absent or 0: each eye pixel's depth its nearest depth texel's. Off by default: it costs
 * 0.57 ms a block at 1296p (3.58 vs 3.01 ms warp, the club) and 0.69 at PSSR 35 % (3.75 vs 3.06, the beach club), for
 * "slightly better" at 1296p and no better at PSSR 35 %, still jaggy there (owner, 2026-12-04). Live */
#define VR_EDGE_GUIDE_FLAG VIVR_DIR "ps5-fg-vr-edge-guide"
/* UI over the world in front (vrstereo.comp ui_disparity, pc.phase bit 6 of the mark pass; owner 2026-12-06: "In game
 * contextual UI renders too close to object so edges cover text"): present = the UI takes the depth of whatever is
 * under it, as before. Needs the UI layer mapped (ps5-fg-uidesc.txt or a built-in descriptor). Live */
#define VR_UI_DEPTH_OFF_FLAG VIVR_DIR "ps5-fg-vr-ui-depth-off"
#define VR_UI_DEPTH_SHOW_FLAG VIVR_DIR "ps5-fg-vr-ui-depth-show" /* present: the UI tinted green (pc.phase bit 7). Live */
/* how far in the HUD is drawn (vrstereo.comp hud_at): the strips' outer edges at this share of the nose-side tangent,
 * 0.3 .. 0.95; absent = 0.55 (menu NEAR; owner 2026-12-10 asked for it nearer than the first 0.85, now EDGE). Live */
#define VR_HUD_PULL_FLAG VIVR_DIR "ps5-fg-vr-hud-pull"
#define VR_HUD_PULL_DEFAULT 0.55f
/* AIMING'S VIEW (owner 2026-12-06: holding L2 "narrows my FOV ... we only see the black border box zoom instead"; read
 * live: the game's view 81 -> 60, the Aim field of view, and the window with it, the picture at true size. c111m's
 * zoom in a window kept: "way too pronounced. let's just have it not zoom at all"). Off (absent or 0): aiming in first
 * person on foot keeps the view as it was drawn just before L2 (g_vr_aim_keep_deg: the FOV wrapper raises the game's
 * narrower aiming view to it), so neither the picture nor the window changes. On (1): the game's view narrows to the
 * Aim field of view while the window keeps its size from before L2, the picture zoomed in it (81 / 60 = x1.35), held
 * through the ~0.9 s the view takes to widen again after L2 (vr_record_begin). Live. Scopes (under 15 degrees) stay
 * the game's either way. VR_VA_FOV_ZOOM is "First person FOV (VR 70)" 2.0's word to let the game's own zoom (about 21
 * degrees) through: never written, so 0. VR_VA_FOV_UNZOOMED: that patch's unzoomed field of view (degrees tall; 0 =
 * not first person). Both game .bss the game leaves alone (reg_shared.h) */
#define VR_AIM_ZOOM_FLAG VIVR_DIR "ps5-fg-vr-aim-zoom"
#define VR_VA_FOV_ZOOM 0xe7c5fc0u
#define VR_VA_FOV_UNZOOMED 0xe7c5fc4u
#define VR_VA_FOV_AIM 0xe7c5fbcu /* float: the field of view aiming in first person is raised to, else 0 (the FOV wrapper) */
static_assert(VR_VA_FOV_AIM + 4u <= VR_VA_FOV_ZOOM && VR_VA_FOV_AIM >= 0xe7c55d8u,
              "the aim field of view's word is not between the published inputs and the aim zoom's words");
static_assert(VR_VA_FOV_UNZOOMED + 4u <= VR_VA_LOOK_SLOT, "the aim zoom's words overlap the look hook's slot");
static volatile bool g_vr_aim_zoom = false; /* VR_AIM_ZOOM_FLAG */
static float g_vr_aim_keep_deg = 0.0f; /* the drawn view's height in first person before L2 (vr_record_begin), degrees */
/* the least field of view (degrees tall) outside first person (vr_cam_hook): third person and cut scenes drawn wider,
 * to fill more of the headset. Absent = VR_MIN_FOV_DEFAULT; 0 = the game's own. Live */
#define VR_MIN_FOV_FLAG VIVR_DIR "ps5-fg-vr-min-fov"
#define VR_MIN_FOV_DEFAULT 70.0f
static volatile float g_vr_min_fov = VR_MIN_FOV_DEFAULT;
/* THE CAMERA'S TURN out of the generator's motion (vr_block_head): the whole turn of the drawn camera between a block's
 * real frames (the stick's, the head's, comfort's) is taken out of the motion like the head's alone was, and each
 * generated frame's window turned back by its share (vr_record_pair), its render pose the head's between A and B.
 * A stick turn was interpolated by its motion vectors - 100+ px a frame at 30 fps - and smeared where the head's,
 * taken out, did not (owner 2026-12-11). 0 = off, 1 = first person (default; a third-person camera orbits, its
 * position moves too), 2 = every view. Live */
#define VR_TURN_FLAG VIVR_DIR "ps5-fg-vr-turn"
static volatile uint32_t g_vr_turn_mode = 1;
/* TWO WHEELS: on a motorbike, scooter or bicycle GTA's first-person camera sits low (owner 2026-12-11: "far too low",
 * the flat game with a first-person mod too). In first person while the player's vehicle is a two-wheeler
 * (vr_two_wheels) the camera is raised this many cm, straight up in the world (vr_cam_hook). 0 = off, -30 .. 80. Live.
 * CARS (any other vehicle but an aircraft - cars, vans, boats): VR_CAR_RAISE_FLAG the same (-30 .. 40, default 0).
 * Both are the menu's defaults; the wheel's + / - move this ride's eyes by VR_RIDE_STEP_CM on top, nothing saved, gone
 * when the player gets out (vr_seat_step, vr_say_poll; owner 2026-12-05) */
#define VR_BIKE_RAISE_FLAG VIVR_DIR "ps5-fg-vr-bike-raise"
#define VR_BIKE_RAISE_DEFAULT 20.0f
static volatile float g_vr_bike_raise = VR_BIKE_RAISE_DEFAULT * 0.01f; /* metres */
#define VR_CAR_RAISE_FLAG VIVR_DIR "ps5-fg-vr-car-raise"
static volatile float g_vr_car_raise = 0.0f; /* metres */
#define VR_RIDE_STEP_CM 2.0f
static volatile float g_vr_ride_adj = 0.0f;  /* metres: this ride's + / - */
static volatile uint64_t g_vr_ride_veh = 0;  /* the vehicle g_vr_ride_adj is for, 0 = none */
static volatile uint32_t g_vr_ride_note = 0; /* vr_say_poll's note: count << 16 | (cm + 128) & 0xff */
/* exists: in look mode (aim mode 6) running goes where the head looks; else where the body faces (the left stick is
 * turned back by the head's yaw, menu.inc menu_pad_hook). Live */
#define VR_MOVE_HEAD_FLAG VIVR_DIR "ps5-fg-vr-move-head"
static volatile bool g_vr_move_head = false;
/* on by default (VR_PITCH_HOLD_OFF_FLAG turns it off), with aim off and in look mode: the game's own levelling of the
 * camera's pitch is taken back each frame (console 2026-12-09: running, the view "tries to move my vision back to
 * center" with the look input held active; 2026-12-10 the same with aim off). The camera hook measures it - the
 * frame's pitch less the frame before's and the pitch the look input sent (stick + head) - and the look hook adds it
 * back the next frame; only pulls under 15 degrees a frame away from the pitch's limits, so cuts and aim snaps pass.
 * VR_PITCH_HOLD_FLAG's text: the share taken back, 0.1 .. 1 (absent or empty 1). Live */
#define VR_PITCH_HOLD_FLAG VIVR_DIR "ps5-fg-vr-pitch-hold"
#define VR_PITCH_HOLD_OFF_FLAG VIVR_DIR "ps5-fg-vr-pitch-hold-off"
static volatile float g_vr_pitch_hold = 1.0f; /* the share taken back, 0 = off */
static float g_vr_ph_corr = 0.0f, g_vr_ph_sent = 0.0f, g_vr_ph_prev = 0.0f, g_vr_ph_last_e = 0.0f; /* game thread */
static volatile float g_vr_ph_skip_max = 0.0f; /* the largest pull let through (radians), since the last log line */
static uint32_t g_vr_ph_sent_time = 0, g_vr_ph_prev_time = 0;
static bool g_vr_ph_have_prev = false;
/* pulls taken back; of them toward level (the game's levelling) and the other way from the frame before's (a
 * correction fighting itself) */
static uint64_t g_vr_ph_frames = 0, g_vr_ph_fixes = 0, g_vr_ph_level = 0, g_vr_ph_flips = 0;
static double g_vr_ph_sum = 0.0; /* radians taken back */
static float g_vr_yw_sent = 0.0f; /* the yaw the look input sends this frame (stick; mode 6 also the head), radians */
/* COMFORT: first person -> third person while the game turns the camera itself (a hijack, a fight, a locked
 * animation: owner 2026-12-10 "switch to showing those animations in third person"). The game has no flag for it (the
 * view-mode controller's +0xd0..+0xd6 stayed 0 through a hijack, a vehicle exit and a fight, console 2026-12-10), and
 * the camera's raw turn rate is no use (running with the head in mode 6: 200-400 degrees/s, as fast as the hijack's).
 * So vr_cf_measure takes each game frame's turn of the game camera less what the look input sent (stick, head) - the
 * turn nobody asked for - and 3 frames above the threshold in first person on foot switch the view to third the way
 * the "First person" patch does (controller +0x98 = mode 0, +0x9c = 2), once first person on foot has held for 3 s.
 * 2.5 s of calm ends it (back with R3 + D-pad right); leaving that
 * controller (a vehicle) or switching by hand hands it back. Measured with aim OFF, SMOOTH and GUN, not in AIM (the
 * look input carries no frame there, vr_look_hook). On by default since v0.2.0 (owner 2026-12-06: a fresh install had it off); VR_COMFORT_OFF_FLAG turns it
 * off. VR_COMFORT_FLAG's text: the threshold in degrees/s (no file or empty: VR_COMFORT_DEFAULT). Live */
#define VR_COMFORT_FLAG VIVR_DIR "ps5-fg-vr-comfort-3p"
#define VR_COMFORT_OFF_FLAG VIVR_DIR "ps5-fg-vr-comfort-3p-off"
#define VR_COMFORT_DEFAULT 150.0f
static volatile float g_vr_comfort_thr = 0.0f; /* radians/s; 0 = off */
/* getting out of a car: first person this long after Triangle in the seat, then third for the rest of the exit (owner
 * 2026-12-06: "add a slight delay when getting out of cars, so i stay in first person a bit longer"). Seconds, 0 .. 4;
 * on foot before then: the whole exit in first person. Live */
#define VR_CAR_EXIT_DELAY_FLAG VIVR_DIR "ps5-fg-vr-car-exit-delay"
#define VR_CAR_EXIT_DELAY_DEFAULT 1.0f
static volatile float g_vr_car_exit_delay = VR_CAR_EXIT_DELAY_DEFAULT;
static float g_vr_cf_yaw = 0.0f, g_vr_cf_pitch = 0.0f; /* game thread */
static uint32_t g_vr_cf_time = 0;
static bool g_vr_cf_have = false;
static volatile float g_vr_cf_peak = 0.0f; /* the largest unexplained turn since the last log line, radians/s */
static uint32_t g_vr_cf_hot = 0; /* game frames above the threshold since the last log line */
static uint32_t g_vr_cf_n = 0;   /* game frames measured since the last log line */
static uint32_t g_vr_cf_to3 = 0, g_vr_cf_back = 0;
static volatile int g_vr_cf_car = 0, g_vr_cf_mode = -1; /* the car step (vr_cf_measure) and the view mode, for the log */
/* set by the menu's pad hook (menu.inc): the last Triangle press on foot (tsc; the game's enter-a-vehicle button), and
 * whether Fly like Superman flies the player - its turns are no forced camera, and comfort leaves them alone */
static volatile uint64_t g_vr_cf_tri_tsc = 0;
static volatile uint64_t g_vr_cf_up_tsc = 0; /* the last D-pad up press on foot (tsc): the phone's button (vr_cf_measure) */
static volatile bool g_vr_cf_flying = false;
/* Fly like Superman's turn (menu.inc fly_step: the right stick while flying), radians a second, + = left: added to the
 * game camera's look input (vr_look_hook) - in first person the camera stays put while the body turns, until the body
 * is at its side ("it seems to pivot my body around my head first", owner 2026-12-04) */
static volatile float g_vr_fly_turn = 0.0f;
/* g_vr_fly_turn's share of this game frame (radians); 0 at a second call in the same frame */
static float vr_fly_turn_step(uint32_t now)
{
    static uint32_t s_t = 0;
    const uint32_t dms = now - s_t;
    s_t = now;
    const float r = g_vr_fly_turn;
    return r != 0.0f && dms < 200u ? r * (float)dms * 0.001f : 0.0f;
}
/* SNAP TURN (M2): the Sense right stick on foot (sense.inc sense_apply) asks for a step of g_vr_snap_deg; the look hook
 * puts it into the game's look input in one game frame, as the fly's turn, and the camera hook marks that frame a
 * camera cut (the frame's flags | 0xc, VR_SNAP_CUT), so frame generation shows the nearer real frame instead of
 * smearing a 30-degree jump it cannot take out (vr_block_head stops at 29) and the game drops its own history.
 * VR_SNAP_FLAG: degrees a step (default 30; 0: the Sense right stick turns smoothly as the DualSense's);
 * VR_SNAP_NOCUT_FLAG: no cut mark (an A/B). The DualSense's right stick always turns smoothly */
#define VR_SNAP_FLAG VIVR_DIR "ps5-fg-vr-snap"
#define VR_SNAP_NOCUT_FLAG VIVR_DIR "ps5-fg-vr-snap-nocut"
#define VR_SNAP_DEFAULT 30.0f
#define VR_SNAP_CUT 0xcu       /* the camera frame's cut bits (+0xa4; docs/game-patches.md blink-off: tested & 0xc) */
#define VR_SNAP_STALE_NS 250000000ull /* a step not taken this soon (no look hook: head tracking off) is dropped */
static volatile float g_vr_snap_deg = VR_SNAP_DEFAULT;
static volatile bool g_vr_snap_cut = true;
static volatile int32_t g_vr_snap_req = 0;     /* the step asked for: +1 left, -1 right, 0 none */
static volatile uint64_t g_vr_snap_req_tsc = 0;
static volatile bool g_vr_snap_pend = false;   /* a step went in: the camera hook marks this game frame a cut */
static uint64_t g_vr_snaps = 0, g_vr_snap_cuts = 0, g_vr_snap_dropped = 0;
/* the asked-for step (radians, + = left) once in this game frame; 0 at a second call in the same frame */
static float vr_snap_step(uint32_t now)
{
    static uint32_t s_t = 0;
    const int32_t r = __atomic_exchange_n(&g_vr_snap_req, 0, __ATOMIC_ACQ_REL);
    if (!r)
        return 0.0f;
    if (now == s_t || TSC_NS(g_vr_snap_req_tsc, tsc()) > VR_SNAP_STALE_NS)
    {
        if (now == s_t)
            __atomic_store_n(&g_vr_snap_req, r, __ATOMIC_RELEASE); /* the next frame's */
        else
            g_vr_snap_dropped++;
        return 0.0f;
    }
    s_t = now;
    g_vr_snaps++;
    g_vr_snap_pend = g_vr_snap_cut;
    return (r > 0 ? 1.0f : -1.0f) * g_vr_snap_deg * 0.017453293f;
}
static bool g_vr_fp_patch = false; /* the "First person" patch (fp-toggle) is in the game: VR_GAME_PATCHES_FILE */
#define VR_QUEUE_FULL ((int32_t)0x8a72001a)
#define VR_NO_DEVICE ((int32_t)0x8a720007) /* sceHmd2Open: the device fds are -1 (Hmd2 loaded before the headset) */
#define VO_BUSY ((int32_t)0x80290009)
#define VR_FRAME_W 3840u
#define VR_FRAME_H 2160u
#define VR_EYE_BASE 4 /* VR buffers 0..3: our TV buffers; 4..10: the eye pairs */
#define VR_EYES 7 /* eye-pair slots, one per frame in turn: 7 keep a queued frame's slot (vr_enqueue_block) */
#define VR_HMD2_RESERVE (UINT64_C(160) << 20) /* left free by the eye buffer: Hmd2's 32 + 1 + 96 MiB at output start */
#define VR_NBUF (VR_EYE_BASE + VR_EYES)
#define VR_EYE_SCALE_FLAG VIVR_DIR "ps5-fg-vr-eye-scale" /* eye image resolution, 1.0 .. 1.5 (bigger = sharper); read once at stereo init */
#define VR_EYE_SCALE_DEFAULT 1.4f /* console 2026-12-10: 1.40 (573 MiB) fits with and without Pro mode, the club at 90 flips */

extern "C" int32_t sceSysmoduleLoadModule(uint16_t id);
extern "C" int32_t sceUserServiceGetForegroundUser(int32_t *user);
extern "C" uint64_t sceKernelGetProcessTime(void);
extern "C" int scePthreadSetprio(pthread_t thread, int prio);
extern "C" int scePthreadGetprio(pthread_t thread, int *prio);
extern "C" int scePthreadGetaffinity(pthread_t thread, uint64_t *mask);
extern "C" int sceKernelGetCurrentCpu(void);
static float vr_read_number(const char *path, float dflt, float lo, float hi); /* below */
/* the tracker's two threads and the VR thread (256 the highest .. 767), read at init. 700 (HLA's) left the tracker
 * behind GTA's threads on its cores, and Hmd2's reprojection (256) waits for its pose each refresh */
#define VR_PRIO_FLAG VIVR_DIR "ps5-fg-vr-prio"
#define VR_PRIO_DEFAULT 256
extern "C" int32_t sceVideoOutOpen(int32_t user, int32_t bus, int32_t index, const void *param);
extern "C" int32_t sceVideoOutClose(int32_t handle);
extern "C" void sceVideoOutSetBufferAttribute2(void *attr, uint64_t pixel_format, uint32_t tiling, uint32_t width,
                                               uint32_t height, uint64_t option, uint32_t dcc_control, uint64_t dcc_cb);
extern "C" int32_t sceVideoOutRegisterBuffers2(int32_t handle, int32_t set, int32_t start, void *buffers, int32_t count,
                                               void *attr, int32_t category, void *option);
extern "C" int32_t sceVideoOutUnregisterBuffers(int32_t handle, int32_t set);
extern "C" int32_t sceVideoOutConfigureOutput(int32_t handle, uint64_t mode, const void *, const void *, const void *);
extern "C" int32_t sceVideoOutGetVblankStatus(int32_t handle, void *status);

/* the module behind a sysmodule id, and its segments (HLA's module_info_t). sceKernelGetModuleList lists only the
 * title's own modules here (eboot.bin, libc.prx, one NP prx), and sceKernelVirtualQuery skips the system libraries,
 * so the handle comes from libSceSysmodule (verified with ps5debug on 13.60: 0x12a -> libSceHmd2.sprx). */
extern "C" int32_t sceSysmoduleGetModuleHandleInternal(uint32_t id, int32_t *handle);
struct vr_module_info
{
    uint64_t size;
    char name[256];
    struct
    {
        uint64_t addr;
        uint32_t size;
        int32_t prot;
    } seg[4];
    uint32_t nseg;
    uint8_t fingerprint[20];
};
extern "C" int32_t sceKernelGetModuleInfo(int32_t handle, vr_module_info *info);

/* 13.60 export offsets (HLA's vr_exports_1360.h) and the anchors that prove the build */
#define HMD2_INITIALIZE 0x2a670u
#define HMD2_OPEN 0x2a740u
#define HMD2_GET_FOV 0x27940u
#define HMD2_REP_QUERY_BUFFER 0x218c0u
#define HMD2_REP_QUERY_DISPLAY 0x21940u
#define HMD2_REP_INITIALIZE 0x21a00u
#define HMD2_REP_ENABLE 0x21f00u
#define HMD2_REP_DISABLE 0x21f90u
#define HMD2_REP_BEGIN 0x220d0u
#define HMD2_REP_PREDICT 0x220e0u
#define HMD2_REP_SET_PARAM 0x22110u
#define HMD2_ANCHOR 0x7c686u
#define HMD2_ANCHOR_TEXT "Not Initialized"
/* not an export: Hmd2's own module start, which opens /dev/hmd2_cmd + /dev/hmd2_imu once (step 0, VR-DESIGN.md §2),
 * and the cmd fd it keeps */
#define HMD2_DEVICE_START 0x2b140u
#define HMD2_CMD_FD 0xb803cu
/* gaze (not exports; read from the 13.60 module, unverified on the console). Hmd2's init (+0x2aed0) opens
 * /dev/hmd2_gaze; InternalGazeStart / Stop send the stream's on / off ioctl (0x8004bc08) on the cmd fd; GazeGetResult
 * (param, result) checks param's size 0x10 and result's 0x38 and fills the newest sample */
#define HMD2_GAZE_START 0x31b60u
#define HMD2_GAZE_STOP 0x31b80u
#define HMD2_GAZE_RESULT 0x35510u
struct vr_gaze_param
{
    uint32_t size; /* 0x10 */
    int32_t hmd;   /* the open handle */
    uint64_t time; /* 0: the newest [INFERENCE] */
};
struct vr_gaze_result
{
    uint32_t size;    /* 0x38 */
    int32_t status;   /* 0: valid; -1 none, -2 / -3 other refusals */
    uint64_t time;    /* the sample's */
    uint32_t eyes;    /* 1: both eyes seen [INFERENCE] */
    float dir[3];     /* the gaze in the head's frame (x right, y up, -z ahead; 0 0 -1 when none) */
    uint32_t more[6]; /* not yet known (pupils, openness?) */
};
static_assert(sizeof(vr_gaze_param) == 0x10 && sizeof(vr_gaze_result) == 0x38, "Hmd2's gaze structs");
#define TRK_QUERY_MEMORY 0xe0u
#define TRK_INITIALIZE 0x230u
#define TRK_REGISTER_DEVICE 0x11e0u
#define TRK_GET_RESULT 0x2890u
#define TRK_ANCHOR 0x1225e5u
#define TRK_ANCHOR_TEXT "MININLIERS-FOR-MULTICAMSTRICTGRAVITYBOOT"

struct vr_size_align
{
    uint64_t size, align;
};
static struct
{
    int (*init)(const void *);
    int (*open)(int32_t, int32_t, int32_t, const void *);
    int (*get_fov)(float *);
    vr_size_align (*rep_qbuf)(void);
    vr_size_align (*rep_qdisp)(void);
    int (*rep_init)(const void *, const void *);
    int (*rep_enable)(uint64_t);
    int (*rep_disable)(void);
    int (*rep_begin)(uint64_t);
    int (*rep_predict)(uint64_t, uint64_t *);
    int (*rep_set_param)(uint32_t, uint64_t, const void *, const void *);
    int (*device_start)(uint64_t, uint64_t);
    int (*trk_query)(const void *, void *);
    int (*trk_init)(const void *);
    int (*trk_register)(int32_t, int32_t);
    int (*trk_result)(const void *, void *);
    int (*gaze_start)(void);
    int (*gaze_stop)(void);
    int (*gaze_result)(const vr_gaze_param *, vr_gaze_result *);
    int32_t hmd; /* the open handle, registered with the tracker */
    uintptr_t hmd2_base, trk_base;
} g_vr;

enum
{
    VR_IDLE = 0,  /* nothing done yet, or the headset was not there: retried while the flag exists */
    VR_READY = 1, /* Hmd2 open, tracker + reprojection initialised */
    VR_FAILED = 2 /* a step after the allocations failed: off for this session */
};
static int g_vr_state = VR_IDLE;
static volatile bool g_vr_output = false; /* VR mode + bus 32 running (read by the worker: stereo or not) */
static volatile bool g_vr_mode_on = false; /* EnableVrMode took: only then may generated frames skip the TV */
static volatile uint32_t g_vr_hz = 90u;    /* the headset's refresh (VR_HZ_FLAG) */
/* the game's frame period while the headset shows it (the flip hook's limiter), 0 = the TV's. Uncapped, GTA filled the
 * GPU and the headset's compositor (Hmd2's reprojection, on the GPU too) missed refreshes: the VR port counted 67 .. 81
 * vblanks a second at 33 .. 38 fps against 90 at the 40 fps cap (console 2026-12-01), every miss a hitch head
 * movement showed. Refresh / 3 leaves it headroom and gives each game frame exactly 3 refreshes (vr_plan_block). */
static volatile uint64_t g_vr_game_period = 0;
#define VR_GAME_PHASE_FLAG VIVR_DIR "ps5-fg-vr-game-phase" /* us after a VR vblank the game's frames are due, live */
#define VR_GAME_PHASE_US 7000u /* with VR_REP_LEAD_US: 6000-8000 left Hmd2 the fewest catch-ups, 10000 twice as many */
#define VR_REP_LEAD_US 7000u   /* Hmd2's lead before each scan-out (vr_init, +0x30): its most, HLA's 3000 too short */
/* the VR port's last vblank in tsc and its period (vr_thread, each refresh), and where on that grid the game's frames
 * are due (vr_game_due) */
static volatile uint64_t g_vr_vb_tsc = 0, g_vr_vb_period_tsc = 0;
static volatile uint32_t g_vr_game_phase_us = VR_GAME_PHASE_US;

/* the flip hook's due time for the game's frame after the one flipped at `last` (tsc): the period on, rounded to the
 * nearest point of the VR port's vblank grid moved by g_vr_game_phase_us. On the CPU's clock alone (last + period)
 * the game's frames drifted against the headset's refreshes by about a refresh in 10 s (console 2026-12-02: a queue
 * trim every ~10 s, and late VR flips in bursts every ~9 s at any submit phase, the generator's GPU work meeting
 * Hmd2's reprojection; the judder came and went with them). */
static uint64_t vr_game_due(uint64_t last)
{
    const uint64_t want = last + g_vr_game_period, vb = g_vr_vb_tsc, p = g_vr_vb_period_tsc;
    if (!g_vr_output || !vb || !p)
        return want;
    const uint64_t g0 = vb + NS_TO_TSC((uint64_t)g_vr_game_phase_us * 1000ull);
    const int64_t d = (int64_t)(want - g0), ip = (int64_t)p;
    const int64_t n = d >= 0 ? (d + ip / 2) / ip : -((-d + ip / 2) / ip);
    return g0 + (uint64_t)(n * ip);
}
static int32_t g_vr_vh = -1;
/* the VR buffer to show: 0..3 our TV buffers (one frame in both eyes), VR_EYE_BASE.. the eye pairs (step 2) */
static volatile int32_t g_vr_latest = -1;
static volatile float g_vr_tan = VR_TAN_DEFAULT;
static volatile bool g_vr_tan_auto = false; /* the flag says `auto`: g_vr_tan follows the game's field of view */
static volatile float g_vr_tan_scale = 1.0f; /* `auto <scale>`: the window's size against the game's field of view */
/* a paused menu or map (GTA ran no upscaler for VR_MENU_ENTER blocks): the window shrinks to this x its size, so the
 * menu's edges and text come into the view (at true size they sit 45-60 degrees out, VrUiScout 2026-12-06); back after
 * VR_MENU_LEAVE blocks with new frames. 0.3 .. 1 (1 = off), live. Paused, the picture is also flat (k = 0): the frame
 * is the flipped one with the menu in it, and the depth is the last world frame's (or what GTA reuses its memory for),
 * which split the menu into two images */
#define VR_MENU_SCALE_FLAG VIVR_DIR "ps5-fg-vr-menu-scale"
#define VR_MENU_SCALE_DEFAULT 0.6f
#define VR_MENU_ENTER 6u /* ~0.2 s: a hitch or a camera cut does not resize the window */
#define VR_MENU_LEAVE 3u
static volatile float g_vr_menu_scale = VR_MENU_SCALE_DEFAULT;
static bool g_vr_paused = false;
static bool g_vr_win_place = false; /* paused just now: the window goes where the head faces (vr_record_begin) */
static float g_vr_fov[4] = {1.842f, 0.947f, 1.329f, 1.329f}; /* the headset's tangents: temple, nose, up, down */
static volatile float g_vr_ipd_mm = VR_IPD_DEFAULT; /* the eye baseline; 0 = flat (both eyes the TV's frame) */
static volatile float g_vr_sharp = VR_SHARP_DEFAULT;
static volatile bool g_vr_10bit = true; /* the eye layers' T# FORMAT 50, vrstereo.comp flags bit 2; set at output start */
static volatile float g_vr_white = VR_WHITE_DEFAULT;
static volatile float g_vr_gamma = VR_GAMMA_DEFAULT;
static volatile bool g_vr_fine = true;  /* Catmull-Rom reads of the frame (VR_BILINEAR_FLAG), vrstereo.comp flags bit 4 */
static volatile float g_vr_warp = 0.0f; /* the lens matching the pass draws with and the tables hold, flags bits 16-23 */
static volatile float g_vr_edge_fade = VR_EDGE_FADE_DEFAULT;
static volatile float g_vr_cap = VR_CAP_DEFAULT;
static volatile float g_vr_steady = VR_STEADY_DEFAULT; /* VR_STEADY_FLAG (mvfg.comp PASS 1); 1 = off */
static volatile uint32_t g_vr_hold = VR_HOLD_DEFAULT;  /* VR_HOLD_FLAG (mvfg.comp PASS 1); 0 = off */
static volatile bool g_vr_fill_mirror = false;         /* VR_FILL_MIRROR_FLAG: vrstereo.comp flags bit 3 */
static volatile uint32_t g_vr_fill = 0u;              /* VR_FILL_*_FLAG: vrstereo.comp FILL_* (pc.phase bits 8-10) */
static volatile uint32_t g_vr_edges = 0u; /* VR_FILL_EDGES_FLAG: the gap edges' blend, eye px (pc.phase bits 11-14) */
static volatile uint32_t g_vr_band = 0u;  /* VR_FILL_BAND_FLAG: the gap band, eye px (pc.eye_geom bits 29-31) */
static volatile bool g_vr_fovea_show = false;          /* VR_FOVEATE_SHOW_FLAG: vrstereo.comp flags bit 7 */
static volatile bool g_vr_tilt = true;                 /* not VR_TILT_OFF_FLAG: the baseline follows the head's roll */
static volatile bool g_vr_fp_start = true;              /* not VR_FP_START_OFF_FLAG: vr_fp_tick presses into first person */
static volatile bool g_vr_hud = true;                   /* not VR_HUD_OFF_FLAG: the HUD's sides drawn again in view */
static volatile bool g_vr_edge_guide = false;           /* VR_EDGE_GUIDE_FLAG: vrstereo.comp pc.phase bit 5 */
static volatile bool g_vr_ui_depth = true;              /* not VR_UI_DEPTH_OFF_FLAG: vrstereo.comp pc.phase bit 6 */
static volatile bool g_vr_ui_show = false;              /* VR_UI_DEPTH_SHOW_FLAG: vrstereo.comp pc.phase bit 7 */
static volatile uint32_t g_vr_hud_pull = 55;            /* VR_HUD_PULL_FLAG in hundredths (pc.stab bits 8-15) */
static volatile uint64_t g_vr_fp_press_until = 0;       /* tsc: until then the pad hook adds R3 + D-pad right */
static uint64_t g_vr_frames = 0, g_vr_ok = 0, g_vr_begin_fails = 0, g_vr_queue_full = 0, g_vr_submit_fails = 0;
static uint64_t g_vr_no_frame = 0, g_vr_device_restarts = 0, g_vr_starts = 0, g_vr_stereo_frames = 0;
static int32_t g_vr_last_begin_rc = 0, g_vr_last_submit_rc = 0, g_vr_last_param_rc = 0;
/* the registration: one layer set per buffer; kept for as long as it is registered */
static uint8_t g_vr_layer[VR_NBUF][0x130];
static struct
{
    void *layers;
    uint32_t count, pad;
} g_vr_sets[VR_NBUF];
static struct
{
    void *data, *metadata, *reserved0, *reserved1;
} g_vr_bufs[VR_NBUF];
static uint8_t g_vr_attr[80];

/* ---- step 2: the eye pairs (vrstereo.comp), written in the generator's block ----
 * VR_EYES side-by-side textures (guard band, left eye, band, right eye, band) in one host-visible buffer (its mapping
 * is its GPU address): per output set (the block's target), gen 1, gen 2 and the real frame. */
#include "vrstereo_spv.h"
struct vr_stereo_push
{
    uint32_t seq, slot, rw, rh;
    float sx, sy, near_z, k, cap;
    uint32_t flags, phase; /* phase: bits 0-1 0 = mark where each depth texel lands, 1 = the eye pair, 2 = clear the
                            * marks; bits 16-31 the pair's tag (vr_land_tag), which its marks carry */
    float tw;      // the window's half-width tangent
    float fov[6];  // the headset's tangents: left temple, left nose, right temple, right nose, up, down
    float rot[9];  // the head's frame to the window's, rows
    float sharp;   // contrast-adaptive sharpening, 0 = off .. 1
    float white;   // HDR output: the nits shown as white (vrstereo.comp hdr_to_sdr)
    uint32_t stab; // bit 0: the block's steadied depth (mvfg.inc g_fg_stab_z) is read
    float tg;                            // the pair's content time (1 = the real frame)
    uint32_t eye_geom; // packed eye geometry: bits 0-9 eye_w/32, 10-19 eye_h/8, 20-26 guard/32 (tex_w = 2*eye_w + 3*guard);
                       // bits 27-28 Gap AA / Gap rows (vrgapaa.inc, per pair); bits 29-31 the gap band (g_vr_band;
                       // pc.phase has no bit left)
};
/* this block's push constants (vr_record_begin), shared by its pairs (vr_record_pair) and the history pass (vrhist.inc) */
static vr_stereo_push g_vr_block_pc;
static VkPipeline g_vr_st_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_vr_st_layout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_vr_st_dsl = VK_NULL_HANDLE;
#define VR_ST_BINDINGS 13u /* vrstereo.comp's bindings 0 .. 12 (13 is the replay's probe) */
static VkDescriptorSet g_vr_st_gen[2][2] = {}; /* [generation][output set] */
static VkDescriptorSet g_vr_st_real[3] = {};   /* [frame count % 3] */
/* THE HUD PULLED INTO VIEW (vrstereo.comp hud_at). The game draws its whole UI into its own 3840x2160 RGBA8 layer
 * (premultiplied) and blends it onto the picture (upstream PR #138, idarius: found with its command-buffer probe). The
 * eye pass reads that layer through the game's own image descriptor, installed on a dummy view of ours (mvview.inc's
 * driver hook), at binding 9, and draws the UI of the frame's left and right strips again where the lenses show
 * them. The descriptor: found on a PS5 Pro, 13.60, with our launcher's built-in pssr-off and TileHeap 4700 MiB, by
 * PR #138's command-buffer probe (dcbprobe.inc, console 2026-12-10: the one draw blending a 3840x2160 layer onto the
 * display buffer samples 0xfbdfda0000) - used only when the launcher put pssr-off in the game (it lists it in
 * VR_GAME_PATCHES_FILE; PR #138 found 0xfbdd080000 on a base PS5 and 0xfbdbf80000 on a Pro with PSSR kept, both of
 * them other memory here: "colored square pixels"). With a VR resolution PSSR 35 / 40 / 45 / 52 % (pssr-NN in that
 * file: PSSR kept, TileHeap 4700 MiB) the game makes the layer at one address a scale, whatever the launch's scale and
 * the switches before (VR_UI_PSSR); the PSSR-off address there drew other memory after the radio wheel ("a ton of
 * colored pixels where the UI blocks go"). /data/vivr/ps5-fg-uidesc.txt (8 hex words, as PR #138 reads it) overrides them
 * at the launch, and is the only way on other setups. The GPU must never read unmapped memory: the layer's range is
 * queried every poll, and the HUD is drawn only while all of it is mapped. (2026-12-10: the display alpha as the mark
 * instead, upstream's rule for base consoles, passed the whole strips on this Pro.) */
extern "C" int64_t sceKernelGetDirectMemorySize(void); /* libkernel: tells a Pro from a base PS5 */
extern "C" int sceKernelQueryMemoryProtection(void *addr, void **start, void **end, uint32_t *prot) __attribute__((weak));
#define VR_UIDESC_FILE VIVR_DIR "ps5-fg-uidesc.txt"
#define VR_GAME_PATCHES_FILE VIVR_DIR "ps5-fg-game-patches.txt" /* native/one/patches.inc gp_write_state */
static uint32_t g_vr_ui_words[8] = {0xfbdfda00u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu,
                                    0x00000000u, 0x00700000u, 0x006b0000u, 0x00fbe1d8u};
static VkImageView g_vr_ui_view = VK_NULL_HANDLE;
static volatile bool g_vr_ui_mapped = false; /* the layer's whole range mapped (vr_ui_poll) */
static volatile bool g_vr_ui_known = false;  /* the words are this setup's: the file's, or a built-in one's */
static volatile int g_vr_pssr_launch = 0;   /* this launch's PSSR scale in % (pssr-NN in VR_GAME_PATCHES_FILE), 0: none */
static volatile int g_vr_pssr_now = 0; /* the PSSR scale running in %: the launch's, then each live switch's once it
                                        * runs (vr_pssr_live_poll); 0: none. The menu header's chip */
static volatile bool g_vr_haze_live = false; /* haze-live in the game (VR_GAME_PATCHES_FILE): vr_haze_poll sets the haze */
static volatile bool g_vr_pssr_switched = false; /* this launch's PSSR scale was switched live (vr_pssr_live_poll) */
/* the PSSR rungs (patches/make_xml.py, native/one/patches.inc gp_vr_pssr_scale): 52 is 31/60 of 4K (1984x1116), its
 * float one step above 31/60 so 3840 times it is 1984, not 1983; 60 is 0.6f, not 60 * 0.01f (0.59999996: 2303 wide).
 * 60 (2304x1296, EXTREME) has no VR_UI_PSSR entry: the UI layer search (vr_ui_search_poll) finds its layer */
static bool vr_pssr_rung(int p) { return p == 35 || p == 40 || p == 45 || p == 52 || p == 60; }
static float vr_pssr_scale(int p) { return p == 52 ? 0.51666671f : p == 60 ? 0.6f : (float)p * 0.01f; }
/* the UI layer at each PSSR rung (dcbprobe, console 2026-12-04: the display-buffer draw sampling a 3840x2160 RGBA8
 * layer; 35 % the same at a fresh 35 % launch and live from 52 %, 45 % and 52 % the same in two and three sessions,
 * HUD in view clean at all four). Only the address and the last word (its metadata, 0x1fe0000 past it) differ */
static const struct
{
    int pct;
    uint32_t w[8];
} VR_UI_PSSR[] = {
    {35, {0xfbe75a00u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu, 0x00000000u, 0x00700000u, 0x006b0000u, 0x00fbe958u}},
    {40, {0xfbe61f00u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu, 0x00000000u, 0x00700000u, 0x006b0000u, 0x00fbe81du}},
    {45, {0xfbe46500u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu, 0x00000000u, 0x00700000u, 0x006b0000u, 0x00fbe663u}},
    {52, {0xfbe21800u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu, 0x00000000u, 0x00700000u, 0x006b0000u, 0x00fbe416u}},
};
static const uint32_t *vr_ui_pssr_words(int pct)
{
    for (const auto &e : VR_UI_PSSR)
        if (e.pct == pct)
            return e.w;
    return nullptr;
}
static uint64_t vr_ui_base(void) { return ((uint64_t)(g_vr_ui_words[1] & 0xffu) << 32 | g_vr_ui_words[0]) << 8; }
/* is [base, base + 3840 x 2160 x 4) mapped? Mappings that each start where the last ended, up to 16 (PR #138 e324503:
 * on a Pro the layer spans several); a gap or a failed query is "no" */
static bool vr_ui_range_mapped(uint64_t base)
{
    if (!sceKernelQueryMemoryProtection || !base)
        return false;
    const uint64_t end = base + 3840ull * 2160ull * 4ull;
    uint64_t at = base;
    for (int i = 0; i < 16 && at < end; i++)
    {
        void *s = nullptr, *e = nullptr;
        uint32_t prot = 0;
        if (sceKernelQueryMemoryProtection((void *)(uintptr_t)at, &s, &e, &prot) != 0 || (uint64_t)(uintptr_t)s > at ||
            (uint64_t)(uintptr_t)e <= at)
            return false;
        at = (uint64_t)(uintptr_t)e;
    }
    return at >= end;
}
/* /data/vivr/ps5-fg-uidesc.txt's 8 hex words, if it holds a 3840x2160 RGBA8 descriptor like ours (words 2 and 3) */
static bool vr_ui_read_file(uint32_t w[8])
{
    FILE *const f = fopen(VR_UIDESC_FILE, "r");
    if (!f)
        return false;
    const bool ok = fscanf(f, "%x %x %x %x %x %x %x %x", &w[0], &w[1], &w[2], &w[3], &w[4], &w[5], &w[6], &w[7]) == 8 &&
                    w[2] == g_vr_ui_words[2] && w[3] == g_vr_ui_words[3];
    fclose(f);
    return ok;
}
/* a new descriptor from the file, for the worker to install between eye passes (vr_ui_take): the VR thread never
 * changes the view's words itself - the worker records the eye pass with them, and half-new words could point the GPU
 * at unmapped memory. Only a descriptor whose whole range is mapped is handed over. */
static uint32_t g_vr_ui_next[8];
static volatile bool g_vr_ui_next_ready = false;
static char g_vr_ui_next_from[40]; /* where they came from, for the log */
static uint64_t vr_ui_base_of(const uint32_t w[8]) { return ((uint64_t)(w[1] & 0xffu) << 32 | w[0]) << 8; }
/* the worker, before it records an eye pass: install a new descriptor, if one is waiting */
static void vr_ui_take(void)
{
    if (!__atomic_load_n(&g_vr_ui_next_ready, __ATOMIC_ACQUIRE))
        return;
    memcpy(g_vr_ui_words, g_vr_ui_next, sizeof(g_vr_ui_words));
    ps5vk_ps5_set_raw_view(g_vr_ui_view, g_vr_ui_words);
    g_vr_ui_known = true;
    __atomic_store_n(&g_vr_ui_next_ready, false, __ATOMIC_RELEASE);
    flog(VR_LOG, "hud: the UI layer's view now %#llx (from %s)\n", (unsigned long long)vr_ui_base(), g_vr_ui_next_from);
}
/* new words for the worker (vr_ui_take), if their whole layer is mapped; said when say (and always once mapped).
 * true = handed over */
static bool vr_ui_offer(const uint32_t w[8], const char *from, bool say)
{
    if (!g_vr_ui_view || __atomic_load_n(&g_vr_ui_next_ready, __ATOMIC_ACQUIRE))
        return false;
    const bool m = vr_ui_range_mapped(vr_ui_base_of(w));
    if (say || m)
        flog(VR_LOG, "hud: %s names %#llx: %s\n", from, (unsigned long long)vr_ui_base_of(w),
             m ? "mapped, installing it" : "NOT mapped, kept the one before");
    if (!m)
        return false;
    memcpy(g_vr_ui_next, w, sizeof(g_vr_ui_next));
    snprintf(g_vr_ui_next_from, sizeof(g_vr_ui_next_from), "%s", from);
    __atomic_store_n(&g_vr_ui_next_ready, true, __ATOMIC_RELEASE);
    return true;
}
/* the poll: each time HUD in view is switched on, the file again (a new descriptor without a restart); then the
 * mapping now, said when it changes. No HUD while a new descriptor waits for the worker. */
static void vr_ui_poll(bool hud)
{
    static bool s_hud = false;
    if (hud && !s_hud)
    {
        uint32_t w[8];
        if (vr_ui_read_file(w) && memcmp(w, g_vr_ui_words, sizeof(w)) != 0)
            vr_ui_offer(w, VR_UIDESC_FILE, true);
    }
    s_hud = hud;
    const bool waiting = __atomic_load_n(&g_vr_ui_next_ready, __ATOMIC_ACQUIRE);
    const bool m = g_vr_ui_view != VK_NULL_HANDLE && g_vr_ui_known && !waiting && vr_ui_range_mapped(vr_ui_base());
    static int s_said = -1;
    if ((int)m != s_said && !waiting)
    {
        s_said = m;
        flog(VR_LOG, "hud: the UI layer at %#llx is %s\n", (unsigned long long)vr_ui_base(),
             m                     ? "mapped: the HUD is drawn in view"
             : !g_vr_ui_view       ? "not set up: no HUD in view"
             : g_vr_pssr_switched && !g_vr_ui_known
                 ? "the scale's before a live PSSR switch: no HUD in view until the new scale's is in"
             : !g_vr_ui_known      ? "not known for this setup (no pssr-off or PSSR rung, no " VR_UIDESC_FILE "): no HUD in view"
                                   : "NOT mapped: no HUD in view");
    }
    g_vr_ui_mapped = m;
}

/* the UI layer search (dcbprobe.inc uiauto_*, port of upstream 1b241ee + 5N d83babc): a descriptor found in the game's
 * own draws and verified to the exact 3840x2160 RGBA8 UI T# (words 1-6 as the built-ins, word 7 = base + 0x1FE0000).
 * Precedence file > search > built-in: a ps5-fg-uidesc.txt, when present, governs and the search's result is left
 * idle; otherwise a verified result is installed over a wrong or unknown built-in guess (base PS5, other render
 * sizes, or the layer moved). A found / nothing-found line goes in the VR log either way (a missing HUD stays visible). */
static void vr_ui_search_poll(void)
{
    if (g_uiauto_off || !g_vr_ui_view)
        return;
    uint32_t file_w[8];
    if (vr_ui_read_file(file_w)) /* the file override wins: leave the search's result alone */
        return;
    uint32_t w[8];
    if (uiauto_take(w))
    {
        const uint64_t base = vr_ui_base_of(w);
        if (base != vr_ui_base() || !g_vr_ui_known) /* a known rung already on this base: nothing to do */
            flog(VR_LOG, "hud: the UI layer search found %#llx (%llu us, %u links, try %u, scan %u) - %s\n",
                 (unsigned long long)base, (unsigned long long)g_uiauto_us, g_uiauto_links, g_uiauto_tries,
                 g_uiauto_scans,
                 vr_ui_offer(w, "the UI layer search", false) ? "installing it" : "not installable now (unmapped or busy), kept the one before");
    }
    /* nothing found and no HUD in view: say so, and try afresh (~10 s at 0.5 s polls) */
    static uint32_t s_polls = 0;
    if (!g_vr_ui_mapped && ++s_polls >= 20u)
    {
        s_polls = 0;
        const int st = __atomic_load_n(&g_uiauto_state, __ATOMIC_ACQUIRE);
        if (st == 0 && g_uiauto_tries >= 120u)
            flog(VR_LOG, "hud: the UI layer search found nothing in %u tries (no UI drawn then, or the kicks did not "
                 "link) - trying again\n", g_uiauto_tries);
        if (st == 2 || (st == 0 && g_uiauto_tries >= 120u))
            uiauto_rescan();
    }
}
static uint8_t *g_vr_eye = nullptr;            /* the buffer's mapping = its GPU address */
static VkBuffer g_vr_eye_buf = VK_NULL_HANDLE; /* the buffer (vrcap.inc copies a pair from it) */
static VkBuffer g_vr_land = VK_NULL_HANDLE;    /* phase 0's marks, one uint per window cell of each eye */
static VkImageView g_vr_dmap = VK_NULL_HANDLE; /* phase 0's disparity per depth texel, read by phase 1 */
static float *g_vr_warp_tab = nullptr; /* Hmd2's tables: left across, left down, right across, right down, VR_WARP_TAB
                                        * floats apart; the mapping = the GPU address */
static bool g_vr_warp_on = false;      /* the eye layers were registered with the tables (vr_output_start) */
/* the message banner (vr_say_show): the eye buffer's tail, vrstereo.comp binding 7. VR_SAY_WORDS words: a header of 8,
 * then up to VR_SAY_W x VR_SAY_H texels, two a word (premultiplied grey, alpha; the header gives the rows used).
 * VR_SAY_FLAG: a tester's text, word-wrapped ("|" breaks the line too), shown in the headset for as long as the file
 * exists; while it shows, the pad's answers (menu.inc: L1 + R1 held, Cross = YES, Circle = NO; without a question the
 * game gets those presses) go to VR_ANSWERS_LOG as "<unix time> YES|NO", remove the file (the question is answered)
 * and show as "YES - sent" */
#include "menu_font.h"
#define VR_SAY_FLAG VIVR_DIR "ps5-fg-vr-say"
#define VR_ANSWERS_LOG VIVR_DIR "ps5-fg-vr-answers.txt"
#define VR_SAY_W 1024u
#define VR_SAY_LINES 6
#define VR_SAY_H 360u /* VR_SAY_LINES lines of 54 + the padding */
#define VR_SAY_WORDS (8u + VR_SAY_W * VR_SAY_H / 2u)
static uint32_t *g_vr_say = nullptr;
/* the menu panel (vr_panel_show): after the banner in the eye buffer, vrstereo.comp binding 8. A header of 8 words (the
 * banner's), then VR_PANEL_W x VR_PANEL_H premultiplied RGBA8 texels: the in-game menu's canvas (menu_draw.h MD_W x
 * MD_H), handed over by menu.inc's drawing thread each time it draws the menu while the headset shows our pairs */
#define VR_PANEL_W 1024u
#define VR_PANEL_H 1152u
#define VR_PANEL_WORDS (8u + VR_PANEL_W * VR_PANEL_H)
#define VR_PANEL_HALF_W 0.40f /* tangents: ~44 degrees across, 1280 texels a tangent - about the panel's density */
#define VR_PANEL_Y (-0.04f)   /* its centre's tangent y, a little below straight ahead */
static uint32_t *g_vr_panel = nullptr;
/* the Sense controllers drawn in the headset (sense.inc sense_hands_fill): after the panel in the eye buffer,
 * vrstereo.comp binding 10 (hands_at). One slot of VR_HANDS_SLOT_WORDS per eye texture slot (frame % VR_EYES), filled
 * when the pair is recorded with that pair's render pose, so a slot lives as long as its eye texture */
#define VR_HANDS_SLOT_WORDS 32u
#define VR_HANDS_WORDS (VR_EYES * VR_HANDS_SLOT_WORDS)
static uint32_t *g_vr_hands = nullptr;
static uint64_t g_vr_say_until = 0;       /* tsc the banner hides at; 0 = no timer */
static int64_t g_vr_say_mtime = 0;        /* VR_SAY_FLAG's modification time last seen (ns; 0 = no file) */
static bool g_vr_say_from_file = false;   /* the banner shows VR_SAY_FLAG's text */
/* the answers: pushed on the game's input thread (menu_input), drained by the VR thread (vr_say_poll) */
static volatile uint32_t g_vr_ans_w = 0;
static uint32_t g_vr_ans_r = 0;
static volatile uint8_t g_vr_ans[16];
static void vr_answer_push(bool yes)
{
    const uint32_t w = g_vr_ans_w;
    g_vr_ans[w & 15u] = yes ? 1u : 0u;
    __atomic_store_n(&g_vr_ans_w, w + 1u, __ATOMIC_RELEASE);
}
/* L1 + R1 + Triangle (menu.inc menu_input): the head's facing now becomes straight ahead. Counted on the game's input
 * thread, acted on by the VR thread (vr_say_poll) */
static volatile uint32_t g_vr_recenter_w = 0;
static uint32_t g_vr_recenter_r = 0;
/* runtime eye geometry, computed once at stereo init from VR_EYE_SCALE_FLAG (vr_compute_eye_geom); the source frame
 * (TV buffers, VideoOut attribute, flat layer) stays VR_FRAME_W x VR_FRAME_H whatever the scale */
static float g_vr_eye_scale = 1.0f;
static uint32_t g_vr_eye_w = 1920u; /* per eye, multiple of 32 */
static uint32_t g_vr_eye_h = 2160u; /* multiple of 8 */
static uint32_t g_vr_guard = 384u;  /* a black band before, between and after the eye images, multiple of 32 */
static uint32_t g_vr_tex_w = 4992u; /* 2*eye_w + 3*guard, a multiple of 64 (vr_tsharp linear rows) */
static size_t g_vr_eye_bytes = 0;   /* one slot: tex_w * eye_h * 4 */
static size_t g_vr_land_bytes = 0;  /* phase 0's marks: 2 * eye_w * eye_h * 4, then the pair's fovea word */
static uint64_t g_vr_stereo_blocks = 0;

/* The window's facing (radians: yaw about +Y, then pitch about +X). Fixed in the room while the head looks within the
 * zone of it, else it slides along at the zone's edge. The zone ends 20 degrees short of the window's edges, so they
 * can be looked at (at least 25 degrees across, 15 up and down). */
static float g_vr_win_yaw = 0.0f, g_vr_win_pitch = 0.0f;
static uint64_t g_vr_pose_fails = 0;
static uint32_t g_vr_pose_rc = 0; /* the last sceVrTracker2GetResult */
struct vr_pose
{
    float pos[3];  /* metres, the tracker's space */
    float quat[4]; /* xyzw */
};
/* each eye pair's render pose, by frame number (vr_record_pair): the head pose its picture was drawn from */
static vr_pose g_vr_frame_pose[8];
static vr_pose g_vr_pose_prev, g_vr_pose_cur; /* the last block's and this one's: generated frames lie between */
static uint64_t g_vr_pose_seq = ~0ull;        /* the frame g_vr_pose_cur is (step 3, vr_block_head) */
#define VR_RENDER_AHEAD_US 25000u  /* from a block's recording to its pairs' display, about */
#define VR_BEGIN_PHASE_US 1000u    /* the VR thread begins each frame this long after a vblank of the headset */

static void vr_face_track(float head, float zone, float *win)
{
    float d = head - *win;
    d -= 6.2831853f * floorf((d + 3.14159265f) / 6.2831853f); /* the short way round */
    if (d > zone)
        *win += d - zone;
    else if (d < -zone)
        *win += d + zone;
}

/* the head's pose at process time time_us: the tracker's result for the open handle (HLA's tracker_get: 0x20 bytes
 * in, pose at +0x60 / +0x70); false when it has none */
static bool vr_head_pose(uint64_t time_us, vr_pose *out)
{
    struct /* 0x20 or 0x30 bytes, or GetResult answers 0x8a740006 (console 2026-12-01: 0x18 did) */
    {
        uint32_t size;
        int32_t handle;
        uint32_t flags; /* must be 0 */
        uint32_t pad;
        uint64_t time;
        uint64_t reserved;
    } tp = {};
    static_assert(sizeof(tp) == 0x20, "sceVrTracker2GetResult's param is 0x20 bytes");
    tp.size = sizeof(tp);
    tp.handle = g_vr.hmd;
    tp.time = time_us;
    uint8_t tr[0x400] __attribute__((aligned(16)));
    memset(tr, 0, sizeof(tr));
    const int trc = g_vr.trk_result(&tp, tr);
    g_vr_pose_rc = (uint32_t)trc;
    static uint32_t s_logged = 0, s_last_rc = 1;
    if (s_logged < 6 && (s_logged == 0 || (uint32_t)trc != s_last_rc))
    { /* the first answer, then each change of rc */
        s_logged++;
        s_last_rc = (uint32_t)trc;
        const float *f = (const float *)tr;
        flog(VR_LOG, "pose: GetResult(handle 0x%08x, time %llu) -> 0x%08x | pos %.3f %.3f %.3f quat %.3f %.3f %.3f %.3f\n",
             (unsigned)g_vr.hmd, (unsigned long long)time_us, (unsigned)trc, (double)f[0x60 / 4], (double)f[0x64 / 4],
             (double)f[0x68 / 4], (double)f[0x70 / 4], (double)f[0x74 / 4], (double)f[0x78 / 4], (double)f[0x7c / 4]);
    }
    if (trc != 0)
    {
        g_vr_pose_fails++;
        return false;
    }
    memcpy(out->pos, tr + 0x60, sizeof(out->pos));
    memcpy(out->quat, tr + 0x70, sizeof(out->quat));
    return true;
}

/* step 3: the head pose for GTA's camera function, asked of the tracker by the VR thread once a refresh, after its
 * flip (vr_head_publish), and read lock-free by the hook (vr_head_published). Asked from GTA's thread itself, at
 * moments the headset's refreshes do not set, late VR flips rose from 0 .. 12 to 7 .. 29 a second (console
 * 2026-12-02, 1080p, head tracking off then on). The hook draws with the pose it reads and that is the render pose,
 * so which moment it was predicted for does not matter. */
static vr_pose g_vr_pub_pose;
static uint32_t g_vr_pub_seq = 0;                /* even: stable, odd: being written, 0: none yet */
static volatile bool g_vr_head_direct = false;   /* VR_HEAD_DIRECT_FLAG: the hook asks the tracker (the old way) */
static volatile uint32_t g_vr_cam_pose_us_max = 0; /* the hook's longest pose read since the last timing line */

static void vr_head_publish(void)
{
    vr_pose p;
    if (!vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &p))
        return;
    const uint32_t s = g_vr_pub_seq;
    __atomic_store_n(&g_vr_pub_seq, s + 1u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    g_vr_pub_pose = p;
    __atomic_store_n(&g_vr_pub_seq, s + 2u, __ATOMIC_RELEASE);
}

static bool vr_head_published(vr_pose *out)
{
    for (int i = 0; i < 8; i++)
    {
        const uint32_t s = __atomic_load_n(&g_vr_pub_seq, __ATOMIC_ACQUIRE);
        if (s == 0u)
            return false;
        if (s & 1u)
            continue;
        const vr_pose p = g_vr_pub_pose;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_vr_pub_seq, __ATOMIC_RELAXED) == s)
        {
            *out = p;
            return true;
        }
    }
    return false;
}

/* the window turns after the head's facing (-Z turned by q) once it leaves the zone */
static void vr_window_follow(const float q[4], float tw)
{
    const float fx = -2.0f * (q[0] * q[2] + q[3] * q[1]);
    const float fy = 2.0f * (q[3] * q[0] - q[1] * q[2]);
    const float fz = 2.0f * (q[0] * q[0] + q[1] * q[1]) - 1.0f;
    const float margin = 0.349f; /* 20 degrees */
    vr_face_track(atan2f(-fx, -fz), fmaxf(0.4363f, atanf(tw) - margin), &g_vr_win_yaw);
    vr_face_track(asinf(fmaxf(-1.0f, fminf(1.0f, fy))), fmaxf(0.2618f, atanf(tw * (9.0f / 16.0f)) - margin),
                  &g_vr_win_pitch);
}

static void vr_window_quat(float q[4]) /* yaw about +Y, then pitch about +X */
{
    const float cy = cosf(g_vr_win_yaw * 0.5f), sy = sinf(g_vr_win_yaw * 0.5f);
    const float cp = cosf(g_vr_win_pitch * 0.5f), sp = sinf(g_vr_win_pitch * 0.5f);
    q[0] = cy * sp;
    q[1] = sy * cp;
    q[2] = -sy * sp;
    q[3] = cy * cp;
}

static void vr_quat_matrix(const float q[4], float m[9]) /* rows */
{
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1.0f - 2.0f * (y * y + z * z), m[1] = 2.0f * (x * y - w * z), m[2] = 2.0f * (x * z + w * y);
    m[3] = 2.0f * (x * y + w * z), m[4] = 1.0f - 2.0f * (x * x + z * z), m[5] = 2.0f * (y * z - w * x);
    m[6] = 2.0f * (x * z - w * y), m[7] = 2.0f * (y * z + w * x), m[8] = 1.0f - 2.0f * (x * x + y * y);
}

static void vr_quat_mul(const float a[4], const float b[4], float o[4]) /* o = a b, xyzw */
{
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

/* the pose a fraction t from a to b (t = 1: b); a pose with no rotation yet (all zero) gives b */
static vr_pose vr_pose_lerp(const vr_pose &a, const vr_pose &b, float t)
{
    const float d = a.quat[0] * b.quat[0] + a.quat[1] * b.quat[1] + a.quat[2] * b.quat[2] + a.quat[3] * b.quat[3];
    const float sa = (1.0f - t) * (d < 0.0f ? -1.0f : 1.0f);
    vr_pose p;
    float len = 0.0f;
    for (int i = 0; i < 4; i++)
    {
        p.quat[i] = sa * a.quat[i] + t * b.quat[i];
        len += p.quat[i] * p.quat[i];
    }
    if (t >= 1.0f || len < 1e-6f)
        return b;
    const float inv = 1.0f / sqrtf(len);
    for (int i = 0; i < 4; i++)
        p.quat[i] *= inv;
    for (int i = 0; i < 3; i++)
        p.pos[i] = (1.0f - t) * a.pos[i] + t * b.pos[i];
    return p;
}

/* the present thread, after VideoOut took a frame for the TV: the TV buffer that holds it (the headset shows it while
 * no generator runs) */
static inline void vr_shown(int32_t b)
{
    __atomic_store_n(&g_vr_latest, b, __ATOMIC_RELEASE);
}

/* The headset's present queue. In VR mode the generated frames are not flipped into bus 0: the TV's port is the
 * system's in the 2-port layout, those flips fail, and their retries stall the game's flip hook (console
 * 2026-12-01: 84% of the frames real-only, GTA at ~6 real frames/s). The present thread queues a block's pairs
 * (vr_plan_block's frames, in order) and the VR thread shows the oldest at each refresh (vr_thread: one a refresh).
 * An empty queue holds the last pair, which leaves a frame of cushion against the game's jitter. Blocks that find
 * more than VR_CUSHION frames still queued VR_TRIM_BLOCKS times in a row drop the oldest, back to one: the latency
 * stays bounded. Trimming at once took turns with holds, 1 .. 3 a second each (simulated: a block's arrival moves
 * 8 ms against the refreshes, so the frames left queued go 0, 1, 2); after 30 in a row, 0.02 holds a second.
 *
 * Frame f's pair is drawn into eye slot f % VR_EYES (vr_record_pair) and drawn over by frame f + 7: at most 3 frames
 * a block puts that in the block three after f's at the earliest, which runs on the GPU 3 game frames after f's -
 * 62 ms at 45 fps, against the 55 ms a 3-frame block with a frame of cushion takes to show. Six slots, or slots by
 * (output set, kind), had their frames drawn over by the block two after, 46 .. 53 ms at 35 .. 40 fps: a later frame
 * shown between earlier ones ("rubberbanding", console 2026-12-01, once the queue had filled to 6 and stayed). A pair
 * whose slot a later frame has taken is dropped, not shown. Each entry carries its render pose: a pose per slot,
 * written when the next block was recorded, went out with the pairs still queued. Single producer (the present
 * thread), single consumer (the VR thread); a full queue drops its oldest. */
#define VR_QUEUE 6u
#define VR_CUSHION 1u      /* frames still queued when a block's arrive: more, VR_TRIM_BLOCKS times in a row, go */
#define VR_TRIM_BLOCKS 30u
static_assert(VR_QUEUE <= VR_EYES, "a queued pair's slot must not be drawn over by the frames queued after it");
struct vr_qe
{
    uint64_t frame; /* its number: its pair is in eye slot frame % VR_EYES */
    vr_pose pose;   /* the head pose it was drawn from: its render pose */
};
static vr_qe g_vr_queue[VR_QUEUE];
static volatile uint32_t g_vr_q_head = 0, g_vr_q_tail = 0;
static volatile uint64_t g_vr_drawn_end = 0; /* frames below this have run on the GPU (queued blocks) */
static uint64_t g_vr_q_dropped = 0, g_vr_q_holds = 0, g_vr_q_trims = 0, g_vr_q_stale = 0;
static volatile uint64_t g_vr_gpu_wait_ns = 0, g_vr_gpu_waits = 0; /* the present thread's waits for blocks' GPU work */
/* does Hmd2 miss refreshes because our block, copied into GTA's stream without a suspend point, holds the GPU? In busy
 * seconds BeginFrame sometimes predicts a display 8.2 ms ahead instead of 19.3 - the slot the frame before it had: Hmd2
 * catching up after a refresh it missed - with the VR thread waking on time and BeginFrame not holding (console
 * 2026-12-02). The present thread keeps the last blocks' GPU intervals (GTA's label to our marker, process time; end
 * 0 while running); the VR thread counts, for those catch-ups and for every frame (while the intervals are being
 * recorded), whether a block was on the GPU 0-4, 4-8 and 8-12 ms before the frame began */
static volatile uint64_t g_vr_blk_iv[8][2] = {};
static volatile uint32_t g_vr_blk_iv_n = 0;
static uint64_t g_vr_cu[2][4] = {}; /* [catch-ups, all frames][frames, with a block 0-4, 4-8, 8-12 ms before] */
/* the present thread: each block's own GPU time, GTA's label for the frame it follows to its marker (when the label
 * came during the wait for the marker), summed since the last timing line; and all blocks */
static volatile uint64_t g_vr_blk_ns_sum = 0, g_vr_blk_ns_n = 0, g_vr_blk_ns_max = 0, g_vr_blk_all = 0;
/* Hmd2 takes a frame the moment it is flipped: "taken late" was the VR thread flipping late, 9 .. 18 ms after
 * BeginFrame on the busy strip against 0.1 ms on calm ground (console 2026-12-02). Since the last timing line: the
 * longest from the frame's prediction to its flip, of that SetParam and SubmitFlip, frames over 3 ms */
static uint64_t g_vr_sub_max_ns = 0, g_vr_par_max_ns = 0, g_vr_flp_max_ns = 0, g_vr_sub_slow = 0;
static uint64_t g_vr_late = 0, g_vr_vblank = 0; /* frames begun late for their refresh (vr_thread), the vblank count */
/* is a frame one refresh late (BeginFrame's display 8.2 ms ahead, not 19.3) because the thread woke late from its sleep
 * to the refresh grid (scheduling), or because BeginFrame held it (Hmd2)? Since the last timing line: wake-ups more than
 * 2 ms past their due time and the most; BeginFrame calls that held over 2 ms and the longest */
static uint32_t g_vr_wake_slow = 0, g_vr_begin_slow = 0;
static uint64_t g_vr_wake_max_us = 0, g_vr_begin_max_us = 0;

/* the oldest queued pair whose slot still holds it; false when none is queued */
static bool vr_dequeue(vr_qe *out)
{
    for (;;)
    {
        uint32_t h = __atomic_load_n(&g_vr_q_head, __ATOMIC_ACQUIRE);
        const uint32_t t = __atomic_load_n(&g_vr_q_tail, __ATOMIC_ACQUIRE);
        if (t == h)
            return false;
        const vr_qe e = g_vr_queue[h % VR_QUEUE];
        /* the producer drops the oldest of a full queue the same way: whoever moves the head owns the entry */
        if (!__atomic_compare_exchange_n(&g_vr_q_head, &h, h + 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;
        if (e.frame + VR_EYES < __atomic_load_n(&g_vr_drawn_end, __ATOMIC_ACQUIRE))
        {
            g_vr_q_stale++;
            continue;
        }
        *out = e;
        return true;
    }
}

/* the present thread, once a block has run: its frames first .. first + n - 1, in order, behind the cushion */
static void vr_enqueue_block(uint64_t first, uint32_t n)
{
    if (!n)
        return;
    __atomic_store_n(&g_vr_drawn_end, first + n, __ATOMIC_RELEASE);
    static uint32_t s_over = 0; /* blocks in a row that found more than VR_CUSHION frames queued */
    uint32_t h = __atomic_load_n(&g_vr_q_head, __ATOMIC_ACQUIRE);
    if (g_vr_q_tail - h <= VR_CUSHION)
        s_over = 0;
    else if (++s_over >= VR_TRIM_BLOCKS)
    {
        s_over = 0;
        while (g_vr_q_tail - h > VR_CUSHION)
            if (__atomic_compare_exchange_n(&g_vr_q_head, &h, h + 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            {
                g_vr_q_trims++;
                h++;
            }
    }
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t t = g_vr_q_tail;
        uint32_t h = __atomic_load_n(&g_vr_q_head, __ATOMIC_ACQUIRE);
        while (t - h >= VR_QUEUE)
            if (__atomic_compare_exchange_n(&g_vr_q_head, &h, h + 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            {
                g_vr_q_dropped++;
                h++;
            }
        g_vr_queue[t % VR_QUEUE] = vr_qe{first + i, g_vr_frame_pose[(first + i) & 7u]};
        __atomic_store_n(&g_vr_q_tail, t + 1u, __ATOMIC_RELEASE);
    }
}

/* the eye geometry for a given scale (1.0 .. 1.5): per-eye width a multiple of 32, height a multiple of 8, the guard
 * band a multiple of 32, the texture width (2*eye_w + 3*guard) bumped up to a multiple of 64 (vr_tsharp linear rows).
 * At scale 1.0 every value is today's (1920 x 2160, guard 384, tex_w 4992). */
static void vr_compute_eye_geom(float s)
{
    g_vr_eye_scale = s;
    g_vr_eye_w = (uint32_t)(1920.0f * s / 32.0f + 0.5f) * 32u;
    g_vr_eye_h = (uint32_t)(2160.0f * s / 8.0f + 0.5f) * 8u;
    g_vr_guard = (uint32_t)(384.0f * s / 32.0f + 0.5f) * 32u;
    g_vr_tex_w = 2u * g_vr_eye_w + 3u * g_vr_guard;
    if (g_vr_tex_w % 64u) /* 3*guard is a multiple of 32; +32 to the guard flips tex_w's 32-bit so it is 64-aligned */
    {
        g_vr_guard += 32u;
        g_vr_tex_w = 2u * g_vr_eye_w + 3u * g_vr_guard;
    }
    g_vr_eye_bytes = (size_t)g_vr_tex_w * g_vr_eye_h * 4u;
    /* + the pair's fovea word, room to word 64, the gap marks (vrstereo.comp gap_mark, vrgapaa.inc; 1.9 MB at 2592x2920) */
    g_vr_land_bytes = ((size_t)2u * g_vr_eye_w * g_vr_eye_h + 64u + (size_t)2u * g_vr_eye_w * g_vr_eye_h / 32u) * 4u;
}

/* log the free direct memory: the sum of all free extents and the largest, 2 MiB aligned. sceKernelAvailableDirectMemorySize
 * returns the largest free region in [start, total); walk by advancing the search start past each found block (bounded to
 * 64 extents). This finds the disjoint free blocks from the largest rightward, so the sum is a lower bound. Returns the
 * largest */
static uint64_t vr_log_free_dmem(const char *when)
{
    const int64_t total = sceKernelGetDirectMemorySize();
    uint64_t sum = 0, largest = 0, start = 0;
    int n = 0;
    for (; n < 64; n++)
    {
        uint64_t addr = 0, size = 0;
        if (sceKernelAvailableDirectMemorySize((int64_t)start, total, 0x200000, &addr, &size) != 0 || size == 0)
            break;
        sum += size;
        if (size > largest)
            largest = size;
        start = addr + size;
        if ((int64_t)start >= total)
        {
            n++;
            break;
        }
    }
    flog(VR_LOG, "stereo: direct memory %lld MiB in all; %d free extents from the largest, sum %llu MiB, largest %llu MiB (%s)\n",
         (long long)(total >> 20), n, (unsigned long long)(sum >> 20), (unsigned long long)(largest >> 20), when);
    return largest;
}

#include "vrcap.inc" /* the VR stereo replay capture (/data/vivr/ps5-fg-vr-capture; native/tools/replay) */

/* the eye-pair pass, its buffer and its descriptor sets (after mvfg_init: it reads the generator's images) */
#include "vrhist.inc" /* the history gap fill (/data/vivr/ps5-fg-vr-fill-history; docs/vr-gapfill.md) */
#include "vrgapaa.inc" /* Gap AA / Gap rows (/data/vivr/ps5-fg-vr-fill-aa, -rows; docs/vr-gapfill.md) */
static void vr_stereo_init(VkDevice device, VmaAllocator allocator)
{
    if (!g_fg_ready)
    {
        flog(VR_LOG, "stereo: needs the motion-vector generator (not ready): flat only\n");
        return;
    }
    const VkDescriptorType CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const VkDescriptorType types[VR_ST_BINDINGS] = {CS, ST, SB, SB, SB, ST, ST, SB, SB, CS, SB, ST, SB};
    VkDescriptorSetLayoutBinding b[VR_ST_BINDINGS] = {};
    FG_LAYOUT_FITS(b);
    for (uint32_t i = 0; i < VR_ST_BINDINGS; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = VR_ST_BINDINGS;
    lci.pBindings = b;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(vr_stereo_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_vr_st_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_vrstereo_spv_words * 4u;
    smi.pCode = g_vrstereo_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    /* the compiler's small blocks from our own arena, not the game's heap (heap.cpp): two 2x2-periphery versions of
     * the shader ran the game's heap out at VR start (console 2026-12-09, nir_opt_copy_prop_vars) */
    lsfg_heap_scope(1);
    bool ok = vkCreateDescriptorSetLayout(device, &lci, nullptr, &g_vr_st_dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(device, &pci, nullptr, &g_vr_st_layout) == VK_SUCCESS &&
              vkCreateShaderModule(device, &smi, nullptr, &module) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_vr_st_layout;
        ok = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &g_vr_st_pipe) == VK_SUCCESS;
    }
    lsfg_heap_scope(-1);
    /* the eye image resolution, read once at module init (a change applies at GTA's next start): bigger = sharper.
     * Hmd2 takes its 129 MiB (32 + 1 + 96) after this, at output start: leave it room (vr_log_free_dmem below) */
    vr_compute_eye_geom(vr_read_number(VR_EYE_SCALE_FLAG, VR_EYE_SCALE_DEFAULT, 1.0f, 1.5f));
    /* the eye buffer (one dedicated host-visible allocation, its mapping = GPU address, 256-byte aligned) and the
     * landing marks (GPU-only, phase 0 -> phase 1). A failed allocation steps the scale down by 0.05 to 1.0: the
     * largest that fits (1.25's 457 MiB did, 1.4's 573 MiB did not, console 2026-12-05). */
    VkDeviceSize eye_bytes = 0, say_off = 0, panel_off = 0, hands_off = 0; /* the banner (VR_SAY_WORDS) after the slots,
                                                                            * then the menu panel (VR_PANEL_WORDS), then
                                                                            * the hands (VR_HANDS_WORDS), each 256-byte
                                                                            * aligned */
    VkBuffer eye = VK_NULL_HANDLE;
    void *mapped = nullptr;
    VmaAllocation eye_alloc = VK_NULL_HANDLE, land_alloc = VK_NULL_HANDLE;
    while (ok)
    {
        eye_bytes = (VkDeviceSize)g_vr_eye_bytes * VR_EYES;
        say_off = (eye_bytes + 255u) & ~(VkDeviceSize)255u;
        panel_off = (say_off + VR_SAY_WORDS * 4u + 255u) & ~(VkDeviceSize)255u;
        hands_off = (panel_off + VR_PANEL_WORDS * 4u + 255u) & ~(VkDeviceSize)255u;
        flog(VR_LOG, "stereo: eye images %ux%u (scale %.2f), slot %llu MiB, %u slots = %llu MiB\n",
             (unsigned)g_vr_eye_w, (unsigned)g_vr_eye_h, (double)g_vr_eye_scale, (unsigned long long)(g_vr_eye_bytes >> 20),
             (unsigned)VR_EYES, (unsigned long long)(eye_bytes >> 20));
        vr_log_free_dmem("before eye buffer");
        VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = hands_off + VR_HANDS_WORDS * 4u;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VmaAllocationCreateInfo aci = {};
        aci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        VmaAllocationInfo info = {};
        const bool eye_ok = vmaCreateBuffer(allocator, &bci, &aci, &eye, &eye_alloc, &info) == VK_SUCCESS &&
                            info.pMappedData && ((uintptr_t)info.pMappedData & 0xffu) == 0;
        mapped = eye_ok ? info.pMappedData : nullptr;
        bool land_ok = false;
        if (eye_ok)
        {
            VkBufferCreateInfo lbci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            lbci.size = g_vr_land_bytes;
            lbci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            VmaAllocationCreateInfo laci = {};
            laci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
            land_ok = vmaCreateBuffer(allocator, &lbci, &laci, &g_vr_land, &land_alloc, nullptr) == VK_SUCCESS;
        }
        /* Hmd2's 32 + 1 + 96 MiB come after this, at output start: on a base PS5 at 1.20 the eye buffer left 88 MiB,
         * the 96 MiB failed (0x80020023), reprojection never started and the headset stayed in Cinematic Mode
         * (2026-12-10, a friend's console). Too little left: the scale steps down as for a failed allocation */
        if (eye_ok && land_ok)
        {
            const uint64_t left = vr_log_free_dmem("after eye buffer");
            if (left >= VR_HMD2_RESERVE || g_vr_eye_scale <= 1.0f)
            {
                if (left < VR_HMD2_RESERVE)
                    flog(VR_LOG, "stereo: only %llu MiB left for the headset's %llu at scale 1.00 - its output may not "
                         "start\n", (unsigned long long)(left >> 20), (unsigned long long)(VR_HMD2_RESERVE >> 20));
                break;
            }
            flog(VR_LOG, "stereo: scale %.2f leaves %llu MiB, the headset needs %llu - a smaller scale\n",
                 (double)g_vr_eye_scale, (unsigned long long)(left >> 20), (unsigned long long)(VR_HMD2_RESERVE >> 20));
        }
        else
            flog(VR_LOG, "stereo: eye/land allocation FAILED at scale %.2f (eye %s, land %s)\n",
                 (double)g_vr_eye_scale, eye_ok ? "ok" : "no", land_ok ? "ok" : "no");
        if (eye)
        {
            vmaDestroyBuffer(allocator, eye, eye_alloc);
            eye = VK_NULL_HANDLE;
            eye_alloc = VK_NULL_HANDLE;
            mapped = nullptr;
        }
        if (g_vr_land)
        {
            vmaDestroyBuffer(allocator, g_vr_land, land_alloc);
            g_vr_land = VK_NULL_HANDLE;
            land_alloc = VK_NULL_HANDLE;
        }
        if (g_vr_eye_scale <= 1.0f)
        {
            ok = false;
            break;
        }
        vr_compute_eye_geom(g_vr_eye_scale - 0.05f > 1.0f ? g_vr_eye_scale - 0.05f : 1.0f);
    }
    /* the guard bands, black once (the pass writes only the eye images): before, between and after the eyes of
     * every slot, flushed to memory for the GPU and Hmd2 */
    if (ok)
    {
        for (uint32_t s = 0; s < VR_EYES; s++)
            for (uint32_t y = 0; y < g_vr_eye_h; y++)
                for (uint32_t band = 0; band < 3u; band++)
                {
                    uint32_t *const w = (uint32_t *)((uint8_t *)mapped + (size_t)s * g_vr_eye_bytes) +
                                        (size_t)y * g_vr_tex_w + band * (g_vr_guard + g_vr_eye_w);
                    for (uint32_t x = 0; x < g_vr_guard; x++)
                        w[x] = 0xc0000000u; /* black as 8:8:8:8 and as 2:10:10:10 (VR_8BIT_FLAG) */
                    ps5vk_flush_cpu_cache(w, g_vr_guard * 4u);
                }
        uint32_t *const say = (uint32_t *)((uint8_t *)mapped + say_off);
        memset(say, 0, VR_SAY_WORDS * 4u); /* nothing shown */
        ps5vk_flush_cpu_cache(say, VR_SAY_WORDS * 4u);
        uint32_t *const panel = (uint32_t *)((uint8_t *)mapped + panel_off);
        memset(panel, 0, 8u * 4u); /* its header: nothing shown */
        ps5vk_flush_cpu_cache(panel, 8u * 4u);
        uint32_t *const hands = (uint32_t *)((uint8_t *)mapped + hands_off);
        memset(hands, 0, VR_HANDS_WORDS * 4u); /* every slot: nothing drawn */
        ps5vk_flush_cpu_cache(hands, VR_HANDS_WORDS * 4u);
        g_vr_dmap = fg_image(device, allocator, FG_RW, FG_RH, VK_FORMAT_R32_SFLOAT);
        ok = g_vr_dmap != VK_NULL_HANDLE;
    }
    /* Hmd2's lookup tables for lens-matched eye images (vr_warp_fill), filled when the output starts */
    if (ok)
    {
        VkBufferCreateInfo tbci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        tbci.size = 4u * VR_WARP_TAB * sizeof(float);
        tbci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VmaAllocationCreateInfo taci = {};
        taci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        taci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        VkBuffer tab = VK_NULL_HANDLE;
        VmaAllocation tab_alloc = VK_NULL_HANDLE;
        VmaAllocationInfo tinfo = {};
        if (vmaCreateBuffer(allocator, &tbci, &taci, &tab, &tab_alloc, &tinfo) == VK_SUCCESS)
        {
            if (tinfo.pMappedData && ((uintptr_t)tinfo.pMappedData & 0xffu) == 0)
                g_vr_warp_tab = (float *)tinfo.pMappedData;
            else
                vmaDestroyBuffer(allocator, tab, tab_alloc);
        }
        if (!g_vr_warp_tab)
            flog(VR_LOG, "stereo: no memory for the lens-matching tables: rectilinear eye images only\n");
    }
    /* the UI layer's view (binding 9): a dummy of ours carrying the game's descriptor (g_vr_ui_words) */
    if (ok)
    {
        uint32_t w[8];
        const bool from_file = vr_ui_read_file(w);
        if (from_file)
            memcpy(g_vr_ui_words, w, sizeof(w));
        /* a built-in one only where it was found, on a PS5 Pro: the launcher's pssr-off in the game, or a PSSR rung
         * (VR_UI_PSSR: PSSR kept; the same words with the PS5 preset on and off). The launcher puts pssr-off in on a
         * base PS5 too (it changes nothing there), and there the layer is other memory (PR #138: 0xfbdd080000) - so the
         * console too, by the game's direct memory (12438 MiB base, 13654 MiB Pro; the line native/one/patches.inc and
         * menu.inc draw) */
        char gp[1024] = {};
        if (FILE *const pf = fopen(VR_GAME_PATCHES_FILE, "r"))
        {
            gp[fread(gp, 1, sizeof(gp) - 1, pf)] = 0;
            fclose(pf);
        }
        const int64_t dms = sceKernelGetDirectMemorySize();
        const bool pro = dms >= (INT64_C(13056) << 20);
        g_vr_pssr_launch = 0;
        static const int RUNGS[] = {35, 40, 45, 52, 60};
        for (int pct : RUNGS)
        {
            char id[16];
            snprintf(id, sizeof(id), "\npssr-%d\n", pct);
            if (pro && strstr(gp, id) != nullptr)
                g_vr_pssr_launch = pct;
        }
        g_vr_pssr_now = g_vr_pssr_launch;
        const uint32_t *const pssr_w = vr_ui_pssr_words(g_vr_pssr_launch);
        if (!from_file && pssr_w)
            memcpy(g_vr_ui_words, pssr_w, sizeof(g_vr_ui_words));
        g_vr_ui_known = from_file || pssr_w || (pro && strstr(gp, "\npssr-off\n") != nullptr);
        g_vr_fp_patch = strstr(gp, "\nfp-toggle\n") != nullptr;
        g_vr_haze_live = strstr(gp, "\nhaze-live\n") != nullptr;
        g_vr_ui_view = mv_dummy_view(device, allocator, VK_FORMAT_R8G8B8A8_UNORM);
        if (g_vr_ui_view)
            ps5vk_ps5_set_raw_view(g_vr_ui_view, g_vr_ui_words);
        char src[40];
        snprintf(src, sizeof(src), "built in: a Pro, PSSR %d %%", g_vr_pssr_launch);
        flog(VR_LOG, "hud: the UI layer's view (%#llx, %s) -> %s\n", (unsigned long long)vr_ui_base(),
             from_file       ? "from " VR_UIDESC_FILE
             : pssr_w        ? src
             : g_vr_ui_known ? "built in: a Pro, pssr-off is in"
                             : "built in, not this setup's",
             g_vr_ui_view ? "ok" : "FAILED: no HUD in view");
    }
    if (ok) /* bindings 11 and 12: a stand-in image and the state words; failing, other valid ones (history off) */
        vrhist_init(device, allocator, g_fg_stab_z, g_fg_tags);
    vrgapaa_init(device);
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (ok)
    {
        VkDescriptorPoolSize ps[3] = {{CS, 14}, {ST, 28}, {SB, 49}};
        VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ci.maxSets = 7;
        ci.poolSizeCount = 3;
        ci.pPoolSizes = ps;
        ok = vkCreateDescriptorPool(device, &ci, nullptr, &pool) == VK_SUCCESS;
    }
    auto make_set = [&](VkImageView src, VkImageView depth) {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g_vr_st_dsl;
        VkDescriptorSet s = VK_NULL_HANDLE;
        if (!src || !depth || vkAllocateDescriptorSets(device, &ai, &s) != VK_SUCCESS)
            return (VkDescriptorSet)VK_NULL_HANDLE;
        fg_writer w;
        w.begin(s);
        w.image(CS, src, g_fg_sampler);
        w.image(ST, depth);
        w.buffer(eye, eye_bytes);
        w.buffer(g_fg_tags, 64);
        w.buffer(g_vr_land, g_vr_land_bytes);
        w.image(ST, g_fg_stab_z);
        w.image(ST, g_vr_dmap);
        w.buffer(eye, VR_SAY_WORDS * 4u, say_off);
        w.buffer(eye, VR_PANEL_WORDS * 4u, panel_off);
        w.image(CS, g_vr_ui_view ? g_vr_ui_view : src, g_fg_sampler); /* without the UI view: never read (stab bit 1) */
        w.buffer(eye, VR_HANDS_WORDS * 4u, hands_off);
        w.image(ST, g_vrhist_stand_in); /* vrhist_setup points it at the history */
        w.buffer(g_vrhist_state, 64);
        if (w.n != VR_ST_BINDINGS)
        {
            flog(VR_LOG, "stereo: the eye pass's set has %u of its %u bindings written\n", (unsigned)w.n, VR_ST_BINDINGS);
            return (VkDescriptorSet)VK_NULL_HANDLE;
        }
        w.commit(device);
        return s;
    };
    for (int g = 0; ok && g < 2; g++)
        for (int t = 0; ok && t < 2; t++)
            ok = (g_vr_st_gen[g][t] = make_set(g_backend->OutputView((uint32_t)g, (uint32_t)t), g_fg_lvl[g][0])) != nullptr;
    for (int r = 0; ok && r < 3; r++)
        ok = (g_vr_st_real[r] = make_set(g_backend->FrameView((uint64_t)r), g_fg_dil)) != nullptr;
    if (ok)
    {
        g_vr_eye = (uint8_t *)mapped;
        g_vr_eye_buf = eye;
        g_vr_say = (uint32_t *)((uint8_t *)mapped + say_off);
        g_vr_panel = (uint32_t *)((uint8_t *)mapped + panel_off);
        g_vr_hands = (uint32_t *)((uint8_t *)mapped + hands_off);
    }
    vrcap_init(device, allocator);
    flog(VR_LOG, "stereo: pass + %llu MiB eye buffer at %p + 7 sets -> %s\n", (unsigned long long)(eye_bytes >> 20), mapped,
         ok ? "ready (eye pairs while VR is on and mvfg runs)" : "FAILED: flat only");
    vr_log_free_dmem("after setup"); /* the headroom left for a larger eye scale */
}

/* ---- the headset's frames at its refresh times ----
 * Each game frame's block gives the headset the frames that fall on its refresh grid, at their exact times: a
 * cursor walks content time (the worker's frame times) one refresh period at a time, and each grid point between
 * the last real frame (t = 0) and this one (t = 1) is a frame generated at that t, or the real frame within 3% of
 * t = 1. A fixed 1/3, 2/3, 1 gave 3 frames a game frame whatever its time: below 40 fps at 120 Hz too few, each
 * missing one a repeat ("choppy between 30 and 40, smooth at 40", console 2026-12-01). At most 3 a block (the
 * generator's round makes 2, a second round the third): 90 Hz covers 30 to 45 fps, 120 Hz 40 to 60; slower, a
 * block drops its extra grid points (a hitch each). */
struct vr_plan
{
    uint32_t n; /* frames, in order */
    float t[3]; /* their times; 1 = the real frame */
};
static uint64_t g_vr_cursor = 0, g_vr_last_block = 0;
static uint64_t g_vr_block_span_us = 0; /* this block's real frame after the last one's (vr_plan_block); 0: a first */
static uint64_t g_vr_plan_resets = 0, g_vr_plan_skips = 0, g_vr_plan_locked = 0, g_vr_plan_shed = 0,
                g_vr_plan_n[4] = {0, 0, 0, 0};

static inline bool vr_active(void)
{
    return g_vr_mode_on && g_vr_output && g_vr_eye && g_vr_land && g_fg_on;
}

/* ---- step 3: the game camera follows the head (VR-DESIGN.md §6) ----
 * native/one puts a jump into GTA's camera-to-viewport function (0xa776f0) at VR_VA_CAM_SITE, where the function's
 * stack copy of the camera frame (rbp - 0xe80: rows right, forward, up, then the position; world Z up, console
 * 2026-12-01) is complete and none of it used yet; its stub calls vr_cam_entry while VR_VA_CAM_SLOT holds it
 * (reg_shared.h). vr_cam_hook turns that copy by the head's rotation since the reference facing, so only what is
 * drawn turns: the camera system's own frame (0xd826970), which aiming and movement read, stays the game's, and
 * nothing builds up from frame to frame. Each turned frame carries a 3-bit tag in its near plane's lowest bits (a
 * change of 1e-7), which reaches the upscaler's inputs bit for bit (+0x40, console 2026-12-01): the block finds the
 * pose its real frame was drawn from by it (vr_cam_lookup) and submits that as the render pose, so Hmd2 corrects
 * only the head's motion since. */
#define VR_CAM_TAGS 8u
struct vr_cam_rec
{
    uint32_t near_bits; /* the tagged near plane; 0 while being written */
    uint32_t seq;       /* the camera call's number (g_vr_cam_seq) */
    vr_pose pose;       /* the head pose the frame was drawn from (the tracker's space) */
    float pitch;        /* the game camera's pitch (radians, up +) the head's turn was conjugated by (vr_cam_hook) */
    float rows[9];      /* the drawn camera's rows right, forward, up (world, Z up): what the frame was drawn with */
    bool fp;            /* the view mode was first person */
};
static vr_cam_rec g_vr_cam_ring[VR_CAM_TAGS];
static uint32_t g_vr_cam_seq = 0;
static volatile bool g_vr_head_on = false;       /* no VR_HEAD_OFF_FLAG and the hook is in (vr_head_arm) */
static volatile bool g_vr_head_recenter = false; /* the next frame's facing becomes straight ahead */
static float g_vr_head_ref_yaw = 0.0f;
static bool g_vr_pos_reref = true; /* a recentre: vr_cam_move takes the head's position then as its origin */
static uint64_t g_vr_cam_calls = 0, g_vr_cam_found = 0, g_vr_cam_missing = 0;
static uint64_t g_vr_cam_lag[4] = {}; /* camera calls from the tagged one to the newest at the block's flip: 0 1 2 3+ */
static volatile int32_t g_vr_head_lag = 0; /* VR_HEAD_LAG_FLAG: camera calls before the tag's, negative after */
static uint64_t g_vr_cam_off_miss = 0;      /* blocks whose offset call was not in the ring: the tag's own pose */
static volatile bool g_vr_head_raw = false; /* VR_HEAD_RAW_FLAG */
static bool g_vr_turn_on = false;                /* this block's generated frames: the camera's turn taken out */
static float g_vr_turn_q[4] = {0.0f, 0.0f, 0.0f, 1.0f}; /* A's view rays into B's (the window's turn at t = 0) */
static uint64_t g_vr_turn_blocks = 0, g_vr_turn_big = 0;
static float g_vr_turn_max = 0.0f; /* radians, since the last counters line */
static volatile float g_vr_head_dead = VR_HEAD_DEAD_DEFAULT * 0.017453293f; /* VR_HEAD_DEAD_FLAG, radians */
static volatile bool g_vr_freeze = false;   /* VR_FREEZE_FLAG: no new pairs (the worker records none) */
static_assert(GAME_BASE + VR_VA_CAM_SITE + VR_CAM_SITE_LEN == 0xe784d3ull, "vr_cam_entry's return address");

/* the head's turn since the reference facing, applied to a camera frame (rows right, forward, up of x y z w; w stays):
 * *head_out gets the pose it stands for; returns the game camera's pitch (radians, up +) before the turn, which the
 * turn was conjugated by */
static float vr_cam_turn(float *row, vr_pose *head_out)
{
    vr_pose head;
    float rel[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const uint64_t p0 = tsc();
    const bool got = g_vr_head_direct ? vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &head)
                                      : vr_head_published(&head);
    const uint32_t pose_us = (uint32_t)(TSC_NS(p0, tsc()) / 1000u);
    if (pose_us > g_vr_cam_pose_us_max)
        g_vr_cam_pose_us_max = pose_us;
    if (got)
    {
        static float s_hold[4];     /* the orientation the camera holds (the dead zone's centre) */
        static bool s_hold_ok = false;
        const float *q = head.quat;
        if (g_vr_head_recenter)
        { /* the facing (-Z turned by q) about +Y */
            g_vr_head_ref_yaw = atan2f(2.0f * (q[0] * q[2] + q[3] * q[1]), 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]));
            g_vr_head_recenter = false;
            g_vr_pos_reref = true;
            s_hold_ok = false;
        }
        /* the dead zone: GTA's TAA upscaler rebuilds 4K detail over frames only while its camera holds still, and a
         * head never does (a tremor of a render pixel or two a frame: "softer as soon as head tracking turns on",
         * console 2026-12-05). So the camera holds an orientation while the head stays within the zone of it, and is
         * dragged along at the zone's edge beyond; the frame records the held one, and Hmd2's correction covers the
         * rest, as it does a fixed window. The angle from the relative turn's vector part: acos of a dot near 1 loses
         * ~0.02 degrees to float rounding at this size */
        const float dz = g_vr_head_dead;
        if (dz > 0.0f && s_hold_ok)
        {
            const float ch[4] = {-s_hold[0], -s_hold[1], -s_hold[2], s_hold[3]};
            float d[4];
            vr_quat_mul(ch, q, d);
            const float sv = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float ang = 2.0f * asinf(sv < 1.0f ? sv : 1.0f);
            if (ang > dz)
            {
                vr_pose hp = head;
                memcpy(hp.quat, s_hold, sizeof(s_hold));
                memcpy(s_hold, vr_pose_lerp(hp, head, (ang - dz) / ang).quat, sizeof(s_hold));
            }
            memcpy(head.quat, s_hold, sizeof(s_hold));
        }
        else
            memcpy(s_hold, q, sizeof(s_hold));
        s_hold_ok = dz > 0.0f;
        const float h = 0.5f * g_vr_head_ref_yaw, back[4] = {0.0f, -sinf(h), 0.0f, cosf(h)};
        vr_quat_mul(back, q, rel);
    }
    else
    { /* none: the game's own view, drawn at the reference facing */
        memset(&head, 0, sizeof(head));
        head.quat[1] = sinf(0.5f * g_vr_head_ref_yaw);
        head.quat[3] = cosf(0.5f * g_vr_head_ref_yaw);
    }
    /* the rotation in the camera's axes (x right, y forward, z up) from the tracker's (x right, y up, -z forward):
     * H[j][i] = s(j) s(i) R[p(j)][p(i)], p = 0 2 1, s = + - +; the new axis i = sum over j of H'[j][i] axis j.
     * The game's frame is its yaw then its pitch (C = Y P, no roll), and C H put the stick's pitch before the head's
     * turn: with the head 90 degrees aside, the stick's pitch rolled the view (console 2026-12-01). Y H P instead -
     * the stick pitches about the head's own right axis - is C H' with H' = P^T H P, P the pitch about x by the
     * angle of the forward row above the horizon */
    float m[9];
    vr_quat_matrix(rel, m);
    static const int P[3] = {0, 2, 1};
    static const float S[3] = {1.0f, -1.0f, 1.0f};
    float a[3][3];
    for (int j = 0; j < 3; j++)
        for (int c = 0; c < 3; c++)
            a[j][c] = row[j * 4 + c];
    float hc[3][3];
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            hc[j][i] = S[j] * S[i] * m[P[j] * 3 + P[i]];
    const float fz = a[1][2] > 1.0f ? 1.0f : (a[1][2] < -1.0f ? -1.0f : a[1][2]);
    const float cp = sqrtf(1.0f - fz * fz), sp = fz;
    const float rx[3][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, cp, -sp}, {0.0f, sp, cp}}; /* P: y -> (0, c, s) */
    float t[3][3], h[3][3];
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            t[j][i] = hc[j][0] * rx[0][i] + hc[j][1] * rx[1][i] + hc[j][2] * rx[2][i]; /* H P */
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            h[j][i] = rx[0][j] * t[0][i] + rx[1][j] * t[1][i] + rx[2][j] * t[2][i]; /* P^T (H P) */
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 3; c++)
            row[i * 4 + c] = h[0][i] * a[0][c] + h[1][i] * a[1][c] + h[2][i] * a[2][c];
    *head_out = head;
    return asinf(fz);
}

/* step 3b (VR_HEAD_AIM_FLAG): the camera system's frame (GAME 0xd826970) turns where it is published, so aiming, the
 * weapon and the crosshair follow the head. The loader's aim stub (reg_shared.h VR_VA_AIM_*) runs the publisher's own
 * call of the setter and then this, while VR_VA_AIM_SLOT holds it; the camera function then draws that turned frame
 * as it is, and vr_cam_hook only tags it with the pose used here. The publisher writes the frame afresh at each call
 * (console 2026-12-06: it changed with every frame read), so the turn does not build up [INFERENCE: unless the game
 * derives the next frame from it] */
#define VR_AIM_FRAME (GAME_BASE + 0xd826970ull)
static volatile bool g_vr_aim_on = false; /* aim not OFF (VR_HEAD_AIM_FLAG), head tracking on and the aim hook in */
struct vr_aim_rec
{
    vr_pose head;
    float pitch;
};
static vr_aim_rec g_vr_aim_ring[2]; /* the newest two turns at the publisher; g_vr_aim_seq's is [seq & 1] */
static uint32_t g_vr_aim_seq = 0;
static uint64_t g_vr_aim_calls = 0;
/* VR_HEAD_AIM_FLAG's number, each step adding copies of the game camera's orientation that turn with the published
 * frame (by the same world rotation, about their own position):
 *   1 = the published frame only: the picture and the crosshair turned, the shots did not (console 2026-12-08)
 *   2 = + the active camera's world matrix, GAME [0xadb8a30] + 0x180 (read in 893 places): the shots follow the head;
 *       the first-person arms and gun did not, their shadows did (console 2026-12-08)
 *   3 = + [0xadb8a30] + 0xd40, 4 = + [0xadb8a38] + 0xd0 / 0x3b0 / 0x670 / 0x9a0 / 0xcd0, 5 = + [0xadb8a30] + 0x20:
 *       the copies that still held the game's own orientation at the same position (console 2026-12-08 reads) */
static volatile int g_vr_aim_mode = 2;
static volatile bool g_vr_aim_want = false; /* aim follows the head in the view now (vr_poll_flag: per view) */
#define VR_AIM_LOOK 6 /* 6 = the game's own look input turns with the head (vr_look_hook) instead of any matrix */
/* 7 = SMOOTH: the picture turns late in the camera function as with aim off (owner 2026-12-11: AIM "slightly laggier",
 * the head "collides with more things ... my body, car interiors" - the game's camera turned at the publisher), and
 * there the active camera's world matrix (mode 2's copy: the shots, and maybe the sound) turns with it
 * (vr_late_turn); the publisher only moves the position (VR_6DOF_FLAG, the eyes' raise on two wheels) */
#define VR_AIM_LATE 7
#define VR_AIM_MODE_MAX 7
/* SMOOTH: the world turn of the last camera call that turned the active matrix (new rows = W old rows), for the
 * publisher's position move in the head's axes */
static float g_vr_late_w[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
static volatile bool g_vr_look_on = false; /* mode 6, head tracking on and the loader's look hook in */
struct vr_aim_target
{
    uint32_t ptr_va; /* the game's pointer to the object */
    uint32_t off;    /* the rows: right, forward, up (x y z w), then the position */
    int mode;        /* turned from this mode on */
    uintptr_t p;     /* the object written last */
    float orig[12], written[12];
    uint64_t turns, reused;
    uintptr_t pp;              /* VR_6DOF_FLAG: the object whose position vr_cam_move wrote last */
    float porig[3], pwrit[3]; /* its position before and as written */
};
static vr_aim_target g_vr_aim_tg[] = {
    {0xadb8a30u, 0x180u, 2, 0, {}, {}, 0, 0, 0, {}, {}}, {0xadb8a30u, 0xd40u, 3, 0, {}, {}, 0, 0, 0, {}, {}},
    {0xadb8a38u, 0x0d0u, 4, 0, {}, {}, 0, 0, 0, {}, {}}, {0xadb8a38u, 0x3b0u, 4, 0, {}, {}, 0, 0, 0, {}, {}},
    {0xadb8a38u, 0x670u, 4, 0, {}, {}, 0, 0, 0, {}, {}}, {0xadb8a38u, 0x9a0u, 4, 0, {}, {}, 0, 0, 0, {}, {}},
    {0xadb8a38u, 0xcd0u, 4, 0, {}, {}, 0, 0, 0, {}, {}}, {0xadb8a30u, 0x020u, 5, 0, {}, {}, 0, 0, 0, {}, {}},
};
/* one copy's rows, turned by W = sum_k new_k (old_k .) - the published frame's turn. When the game left the rows as we
 * wrote them, the original from then is the base again, so the turn never builds up on itself */
static void vr_aim_turn_copy(vr_aim_target &t, const float old_rows[12], const float *new_rows)
{
    const uintptr_t p = (uintptr_t)*(volatile uint64_t *)(uintptr_t)(GAME_BASE + t.ptr_va);
    if (p < 0x100000000ull || p >= 0x80000000000ull)
        return;
    float *o = (float *)(p + t.off);
    float base[12];
    memcpy(base, o, sizeof(base));
    if (p == t.p && memcmp(base, t.written, sizeof(base)) == 0)
    {
        memcpy(base, t.orig, sizeof(base));
        t.reused++;
    }
    for (int i = 0; i < 3; i++)
    {
        const float l = base[i * 4] * base[i * 4] + base[i * 4 + 1] * base[i * 4 + 1] + base[i * 4 + 2] * base[i * 4 + 2];
        if (!(l > 0.8f && l < 1.2f))
            return; /* not a rotation: not touched */
    }
    float out[12];
    memcpy(out, base, sizeof(out));
    for (int i = 0; i < 3; i++)
    {
        const float *x = &base[i * 4];
        for (int c = 0; c < 3; c++)
        {
            float s = 0.0f;
            for (int k = 0; k < 3; k++)
                s += new_rows[k * 4 + c] *
                     (old_rows[k * 4] * x[0] + old_rows[k * 4 + 1] * x[1] + old_rows[k * 4 + 2] * x[2]);
            out[i * 4 + c] = s;
        }
    }
    memcpy(o, out, sizeof(out));
    t.p = p;
    memcpy(t.orig, base, sizeof(t.orig));
    memcpy(t.written, out, sizeof(t.written));
    t.turns++;
}
/* SMOOTH (VR_AIM_LATE), in the camera function after the picture's turn (old rows -> new), when this call draws the
 * game's camera - the published frame's forward row its unturned one (within ~2.5 degrees) at its position (within
 * a metre); other cameras' calls leave everything:
 * - the published frame (VR_AIM_FRAME) turns with it, the picture already drawn from it: what reads it later this
 *   frame - the sound (owner 2026-12-11: it did not follow the head with the shot matrix alone) - follows the head.
 *   The publisher writes it afresh each frame, so the turn never builds up
 * - the active camera's matrix (mode 2's copy: the shots) only while aiming or firing and 0.5 s after
 *   (g_vr_aim_until, menu.inc menu_pad_hook): turned always, the first-person body leaned with the head (owner
 *   2026-12-11) */
static uint64_t g_vr_aim_until = 0; /* tsc: L2 or R2 held until about then */
static void vr_late_turn(const float old_rows[12], const float *frame)
{
    static float s_orig[12], s_writ[12];
    float *const pf = (float *)(uintptr_t)VR_AIM_FRAME;
    float base[12];
    memcpy(base, pf, sizeof(base));
    if (memcmp(base, s_writ, sizeof(base)) == 0)
        memcpy(base, s_orig, sizeof(base)); /* the game left ours: its own from then */
    const float dot = base[4] * old_rows[4] + base[5] * old_rows[5] + base[6] * old_rows[6];
    const float dx = pf[12] - frame[12], dy = pf[13] - frame[13], dz = pf[14] - frame[14];
    if (dot < 0.999f || dx * dx + dy * dy + dz * dz > 1.0f)
        return;
    float w[9]; /* new rows = W old rows: W = sum_k new_k old_k^T */
    for (int c = 0; c < 3; c++)
        for (int e = 0; e < 3; e++)
            w[c * 3 + e] = frame[0 + c] * old_rows[0 + e] + frame[4 + c] * old_rows[4 + e] + frame[8 + c] * old_rows[8 + e];
    memcpy(g_vr_late_w, w, sizeof(w));
    float out[12];
    memcpy(out, base, sizeof(out));
    for (int k = 0; k < 3; k++)
        for (int c = 0; c < 3; c++)
            out[k * 4 + c] = w[c * 3 + 0] * base[k * 4 + 0] + w[c * 3 + 1] * base[k * 4 + 1] + w[c * 3 + 2] * base[k * 4 + 2];
    memcpy(pf, out, sizeof(out));
    memcpy(s_orig, base, sizeof(s_orig));
    memcpy(s_writ, out, sizeof(s_writ));
    if (tsc() >= __atomic_load_n(&g_vr_aim_until, __ATOMIC_RELAXED))
        return;
    for (vr_aim_target &t : g_vr_aim_tg)
        if (t.mode <= 2)
            vr_aim_turn_copy(t, old_rows, frame);
}
static void vr_6dof_publish(float *frame, vr_pose head); /* below, with VR_6DOF_FLAG */
static void vr_6dof_publish_rows(float *frame, const float *rows, vr_pose head);
extern "C" __attribute__((used)) void vr_aim_hook(void)
{
    if (!g_vr_head_on || !g_vr_aim_on || !vr_active())
        return;
    if (g_vr_aim_mode == VR_AIM_LATE)
    { /* SMOOTH: nothing turned here; the position moves in the head's axes - the frame's rows turned by the last late
       * turn (vr_late_turn), a game frame old */
        vr_pose h;
        const bool got = g_vr_head_direct ? vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &h)
                                          : vr_head_published(&h);
        if (got)
        {
            const float *const fr = (const float *)(uintptr_t)VR_AIM_FRAME;
            float tf[16];
            memcpy(tf, fr, sizeof(tf));
            for (int k = 0; k < 3; k++)
                for (int c = 0; c < 3; c++)
                    tf[k * 4 + c] = g_vr_late_w[c * 3 + 0] * fr[k * 4 + 0] + g_vr_late_w[c * 3 + 1] * fr[k * 4 + 1] +
                                    g_vr_late_w[c * 3 + 2] * fr[k * 4 + 2];
            vr_6dof_publish_rows((float *)(uintptr_t)VR_AIM_FRAME, tf, h);
        }
        return;
    }
    if (g_vr_aim_mode == VR_AIM_LOOK && g_vr_look_on)
    { /* the game turns itself (vr_look_hook): nothing to turn here; the position moves (VR_6DOF_FLAG) */
        const uint32_t an = __atomic_load_n(&g_vr_aim_seq, __ATOMIC_ACQUIRE);
        if (an)
            vr_6dof_publish((float *)(uintptr_t)VR_AIM_FRAME, g_vr_aim_ring[an & 1u].head);
        return;
    }
    g_vr_aim_calls++;
    float *const frame = (float *)(uintptr_t)VR_AIM_FRAME;
    float old_rows[12];
    memcpy(old_rows, frame, sizeof(old_rows));
    vr_aim_rec r;
    r.pitch = vr_cam_turn(frame, &r.head);
    const int mode = g_vr_aim_mode == VR_AIM_LOOK ? 2 : g_vr_aim_mode; /* 6 without the look hook: as 2 */
    for (vr_aim_target &t : g_vr_aim_tg)
        if (mode >= t.mode)
            vr_aim_turn_copy(t, old_rows, frame);
    vr_6dof_publish(frame, r.head);
    const uint32_t n = __atomic_load_n(&g_vr_aim_seq, __ATOMIC_RELAXED) + 1u;
    g_vr_aim_ring[n & 1u] = r;
    __atomic_store_n(&g_vr_aim_seq, n, __ATOMIC_RELEASE);
}

/* step 3c (VR_HEAD_AIM_FLAG 6): the head's yaw and pitch go into the game's own look input. The loader's look stub
 * (reg_shared.h VR_VA_LOOK_*) runs at the end of camLookAroundHelper::Update, where [helper] holds the frame's look
 * delta (x heading, y pitch, radians, + = left / up); this adds the head's change since the last game frame, so the
 * integrator's sum is the stick's plus the head's offset since the switch-on (no build-up, the stick still works) and
 * the camera, aiming and the weapon all turn with the head. Cameras blending in the same game frame (g_camTimeMs) get
 * the same delta. Roll stays out (the game camera has none); the pairs are tagged with the head's yaw and pitch only,
 * so Hmd2 corrects the roll and the latency */
#define VR_CAM_TIME_MS (GAME_BASE + 0xe799610ull)
#define VR_SEAT_FREE_MS 2000u /* vr_look_hook: after sitting down in a vehicle, the game's auto-centre runs this long */
/* seated in a vehicle: the local player's vehicle (Kuroosh's vice-mod-menu-ps5 offsets.hpp LocalPlayerVeh), set
 * while seated - a car and a helicopter alike - and 0 again on getting out (console 2026-12-10, a guided run, read
 * live). Not the camera frame's near plane (+0x54): 0.15 in some cars' first person, but 0.05 in that run's car and
 * helicopter as on foot - so the comfort switch fired in a helicopter */
#define VR_VA_PLAYER_VEHICLE 0xdcebce0ull
static inline bool vr_seated(void)
{
    return *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_PLAYER_VEHICLE) != 0;
}
/* the player's vehicle (0: on foot) */
static inline uint64_t vr_vehicle(void)
{
    return *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_PLAYER_VEHICLE);
}
/* a two-wheeler: the vehicle's class (its vtable, + GAME_BASE) the Sanchez's (console 2026-12-11, read live: the
 * Sanchez 0xa38dcf8, the Infernus 0xa38d858 - the two differ in one entry, the class descriptor) or the one after it
 * with the same functions (0xa38e198, another two-wheel class [unconfirmed]). The vehicle's +0x20 is its model
 * (+0x60 there: the model's hash) */
#define VR_VT_TWO_WHEELS_A 0xa38dcf8ull
#define VR_VT_TWO_WHEELS_B 0xa38e198ull
static inline bool vr_two_wheels(uint64_t veh)
{
    if (veh < 0x100000000ull || veh >= 0x80000000000ull)
        return false;
    const uint64_t vt = *(volatile uint64_t *)(uintptr_t)veh - GAME_BASE;
    return vt == VR_VT_TWO_WHEELS_A || vt == VR_VT_TWO_WHEELS_B;
}
static uint64_t g_vr_look_calls = 0, g_vr_look_frames = 0;
/* the head's yaw from the straight-ahead facing (radians, + = left) while look mode runs, else 0: the game's input
 * thread turns the left stick back by it (menu.inc, VR_MOVE_HEAD_FLAG absent), so running goes where the body faces */
static volatile float g_vr_look_yaw = 0.0f;
extern "C" __attribute__((used)) void vr_look_hook(float *helper)
{
    static bool s_seeded = false;
    static uint32_t s_time = 0;
    static float s_last[2], s_d[2];
    if (!g_vr_head_on || !vr_active())
    {
        s_seeded = false;
        g_vr_look_yaw = 0.0f;
        return;
    }
    const uint32_t now = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
    /* seated in a vehicle (vr_seated): for VR_SEAT_FREE_MS the game's own auto-centre runs and the head sends nothing,
     * so the vehicle's camera turns to face forward; then the head's facing becomes straight ahead. Else the turn the
     * head had given the camera on foot stayed - seated looking aside, where the door was (console 2026-12-10, with
     * the auto-centre held off below) */
    static bool s_seated = false;
    static uint32_t s_free_until = 0;
    const bool seated = vr_seated();
    if (seated != s_seated)
    {
        s_seated = seated;
        s_free_until = seated ? (now + VR_SEAT_FREE_MS) | 1u : 0u;
    }
    if (s_free_until)
    {
        if ((int32_t)(now - s_free_until) < 0)
        {
            s_seeded = false;
            g_vr_look_yaw = 0.0f;
            return;
        }
        s_free_until = 0;
        g_vr_head_recenter = true;
    }
    /* the look input stays "active" every frame, in every aim mode: with the head still the game's auto-centre (its
     * timers run while the stick's magnitude is 0) pulled the pitch back to level while running (console 2026-12-09,
     * mode 6; 2026-12-10 with aim off: "i start sprinting forward while tilting my head upwards, the game
     * automatically recenters my view back down") */
    helper[0x3c0 / 4] = 1.0f;
    if (!g_vr_look_on)
    { /* aim off or AIM: the head turns the matrices, not this input; the input carries the stick and, aim off, the
       * pitch hold's correction (vr_cam_hook measures it), once a game frame */
        static uint32_t s_ptime = 0;
        s_seeded = false;
        g_vr_look_yaw = 0.0f;
        helper[0] += vr_fly_turn_step(now) + vr_snap_step(now);
        if ((g_vr_aim_on && g_vr_aim_mode != VR_AIM_LATE) || now == s_ptime)
            return;
        s_ptime = now;
        if (g_vr_pitch_hold > 0.0f)
        {
            helper[1] += g_vr_ph_corr;
            g_vr_ph_corr = 0.0f;
        }
        g_vr_ph_sent = helper[1];
        g_vr_yw_sent = helper[0];
        g_vr_ph_sent_time = now;
        return;
    }
    g_vr_look_calls++;
    if (s_seeded && now == s_time)
    { /* another camera in this game frame (a blend): the same delta */
        helper[0] += s_d[0];
        helper[1] += s_d[1];
        return;
    }
    s_time = now;
    s_d[0] = vr_fly_turn_step(now) + vr_snap_step(now), s_d[1] = 0.0f; /* the fly's turn and a snap, then the head's */
    helper[0] += s_d[0];
    if (g_vr_pitch_hold > 0.0f)
    { /* the level pull the camera hook measured in the frame before, taken back */
        helper[1] += g_vr_ph_corr;
        g_vr_ph_corr = 0.0f;
    }
    g_vr_ph_sent = helper[1]; /* the pitch the look input sends this frame (stick, correction; the head's below) */
    g_vr_yw_sent = helper[0];
    g_vr_ph_sent_time = now;
    vr_pose head;
    const bool got = g_vr_head_direct ? vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &head)
                                      : vr_head_published(&head);
    if (!got)
        return;
    g_vr_look_frames++;
    const float *q = head.quat;
    /* the facing: -Z turned by q; yaw + = left (about +Y), pitch + = up */
    const float fx = -2.0f * (q[0] * q[2] + q[3] * q[1]), fy = -2.0f * (q[1] * q[2] - q[3] * q[0]),
                fz = -(1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]));
    const float yaw_abs = atan2f(-fx, -fz);
    if (g_vr_head_recenter)
    {
        g_vr_head_ref_yaw = yaw_abs;
        g_vr_head_recenter = false;
        g_vr_pos_reref = true;
        s_seeded = false;
    }
    float yaw = yaw_abs - g_vr_head_ref_yaw;
    yaw = yaw > 3.14159265f ? yaw - 6.2831853f : (yaw < -3.14159265f ? yaw + 6.2831853f : yaw);
    const float pitch = asinf(fy > 1.0f ? 1.0f : (fy < -1.0f ? -1.0f : fy));
    if (s_seeded)
    {
        float dy = yaw - s_last[0];
        dy = dy > 3.14159265f ? dy - 6.2831853f : (dy < -3.14159265f ? dy + 6.2831853f : dy);
        s_d[0] += dy;
        s_d[1] = pitch - s_last[1];
        helper[0] += dy;
        helper[1] += s_d[1];
        g_vr_ph_sent = helper[1];
        g_vr_yw_sent = helper[0];
    }
    s_last[0] = yaw;
    g_vr_look_yaw = yaw;
    s_last[1] = pitch;
    s_seeded = true;
    /* the pose this game frame is drawn from: the head's yaw and pitch, no roll */
    vr_aim_rec r;
    r.head = head;
    const float hy = 0.5f * yaw_abs, hp = 0.5f * pitch;
    const float qy[4] = {0.0f, sinf(hy), 0.0f, cosf(hy)}, qp[4] = {sinf(hp), 0.0f, 0.0f, cosf(hp)};
    vr_quat_mul(qy, qp, r.head.quat);
    r.pitch = -pitch; /* vr_cam_hook adds the game camera's pitch: the stick's share, which the turn is conjugated by */
    const uint32_t n = __atomic_load_n(&g_vr_aim_seq, __ATOMIC_RELAXED) + 1u;
    g_vr_aim_ring[n & 1u] = r;
    __atomic_store_n(&g_vr_aim_seq, n, __ATOMIC_RELEASE);
}

/* 6DoF (on unless VR_6DOF_OFF_FLAG; owner 2026-12-06: the default since v0.2.0): the drawn camera moves with the head - its position since the last recentre (the tracker's metres,
 * x right, y up, z back) turned into the head's own axes, which the drawn frame's rows are (right, forward, up), and
 * added to the frame's position (+0x30; GTA's units are metres) times the flag's scale, as far as the head goes (the
 * 0.5 m cap is gone: owner 2026-12-11, it "locked" the view past it). Like the
 * turn's dead zone, the camera holds a position while the head stays within VR_6DOF_DEAD of it and is dragged at
 * that edge: GTA's TAA rebuilds detail only while its camera holds still, and a tracked head shakes by millimetres.
 * The held position is the render pose's, so Hmd2 corrects the rest.
 * The camera moves where the aim hook turns it, at the publisher (vr_6dof_publish), and the published frame with its
 * copies: moved only in the camera function, NPCs' hair stayed with the view (console 2026-12-10: on with it) */
#define VR_6DOF_FLAG VIVR_DIR "ps5-fg-vr-6dof" /* its text: the scale (no file or empty: 1) */
#define VR_6DOF_OFF_FLAG VIVR_DIR "ps5-fg-vr-6dof-off"
#define VR_6DOF_DEAD 0.01f
static volatile float g_vr_6dof = 0.0f;     /* the scale, 0 = off (the flag poll sets it) */
static float g_vr_6dof_ref[3];             /* the head's position at the last recentre (the tracker's metres) */
static float g_vr_6dof_hold[3];            /* the held position (the dead zone's centre), the render pose's */
static bool g_vr_6dof_moved = false;       /* the camera's copies hold our offset (vr_cam_move_copies) */
static float g_vr_6dof_last[3];            /* the offset applied in the last frame (metres, the head's axes), for the log */
static float g_vr_head_y = 0.0f; /* the headset's height in the tracker's space (metres; its origin: the room setup's floor?) */
/* THE PHONE (owner 2026-12-06: "the phone locks to my face position for translation, left-right and forward-back"):
 * GTA holds it up before the camera it publishes, and the publisher's move (vr_6dof_publish) is where the head's
 * offset reaches everything downstream - so the phone went with the head. While it is out (first person on foot, the
 * game's field of view down at the phone's, VR_PHONE_FOV_MAX: vr_cam_hook sets g_vr_phone_fov) the publisher
 * leaves the game's camera where the game put it and the camera function moves (1) the drawn frame alone or (2) the
 * drawn frame and the copies.
 * VR_6DOF_PHONE_FLAG picks, live; absent = 1 (console 2026-12-06: the phone stays in the hand; NPCs' hair near you
 * drifts off their heads as you lean meanwhile - accepted for now), 0 = as everywhere else, 3 / 4 = 1 / 2 all the
 * time (a test). The drawn view ends where it would have either way */
#define VR_6DOF_PHONE_FLAG VIVR_DIR "ps5-fg-vr-6dof-phone"
static volatile int g_vr_6dof_phone = 1;
static volatile bool g_vr_phone_fov = false;
/* the phone's field of view is the game's base 54 x 1.296 (the First person FOV patch) = 70, the patch's floor; on
 * foot the game's own moves round its rest otherwise - walking 81 <-> 79.8, sprinting up to 88 and back (VR log
 * 2026-12-06): a drop of over a degree under the rest took those for the phone, the hair off with the head's move
 * and the view pulled back as you ran. The phone: under its rest by over a degree and at most this */
#define VR_PHONE_FOV_MAX 72.0f
/* GTA's phone state, a byte (01.002.001, read live 2026-12-06: a diff of the game's globals with the phone up and
 * away, then watched over four raises, the same address after a restart): 3 from the end of the raise (the view at
 * 70) to the start of the put-away, about a second before the view widens again; 2 while an app is open on it (owner:
 * opening one "triggers another slight zoom back in": phone mode, and with it the pull-back, ended there; read live:
 * 3 -> 0 for ~0.15 s -> 2, back to 3 out of the app); an app's loading screen reads 0 for 0.97 - 1.17 s, then 1 a
 * moment, then 2 (8 loads; owner: "app loading screen (distance zooms back in temporarily)"); otherwise 0, or 1 for a
 * few seconds after a put-away and now and then sprinting. With the field of view: other first-person moments at the
 * patch's floor are not the phone. Phone mode rides over 1.5 s of the byte off 2 / 3, so at a put-away it ends as the
 * view widens (~1.1 s after the byte drops) */
#define VR_VA_PHONE_STATE 0xaf0a4a8u
#define VR_PHONE_STATE_UP 3u
#define VR_PHONE_STATE_APP 2u
#define VR_PHONE_STATE_GAP_NS 1500000000ull /* rides over an app's loading screen */
static inline bool vr_phone_state_up(void)
{
    const uint8_t s = *(volatile uint8_t *)(uintptr_t)(GAME_BASE + VR_VA_PHONE_STATE);
    return s == VR_PHONE_STATE_UP || s == VR_PHONE_STATE_APP;
}
/* cm the drawn view eases back along the view while the phone is out (vr_cam_offset), so the phone GTA holds close
 * before its camera sits farther from the eyes (owner 2026-12-06: "pull the head back a couple inches when phone
 * comes out"). Only with VR_6DOF_PHONE_FLAG 1 or 2: at the publisher the phone would go back with it. 0 = off. Live */
#define VR_PHONE_BACK_FLAG VIVR_DIR "ps5-fg-vr-phone-back"
#define VR_PHONE_BACK_DEFAULT 5.0f
static volatile float g_vr_phone_back = VR_PHONE_BACK_DEFAULT * 0.01f; /* metres */
static int vr_6dof_late(void)
{
    const int m = g_vr_6dof_phone;
    return m >= 3 ? m - 2 : m >= 1 && g_vr_phone_fov ? m : 0;
}
/* the camera system's copies (g_vr_aim_tg) at the drawn camera's position (within a metre of at) move by w too: GTA
 * draws relative to the camera, and parts of the frame read their camera's position from them - with only the drawn
 * copy moved, NPCs' hair stayed with the view as the head moved (console 2026-12-09). A copy the game left as written
 * starts from its position before, so the offset never builds up; at = nullptr puts every one we moved back */
/* the published frame itself (VR_AIM_FRAME), after the copies: hair came off without it (console 2026-12-10) */
static vr_aim_target g_vr_6dof_pub = {0u, 0u, 0, 0, {}, {}, 0, 0, 0, {}, {}};
/* per log interval: publisher calls, publisher moves, published frame moved; camera calls whose drawn frame had the
 * publisher's move, and those it was added to (the drawn frame came from elsewhere, or the publisher did not run) */
static uint32_t g_vr_6dof_n[5]; /* GTA's thread; read by the log as a sample */
static void vr_cam_move_copies(const float w[3], const float *at)
{
    vr_aim_target &s_pub = g_vr_6dof_pub;
    const size_t n = sizeof(g_vr_aim_tg) / sizeof(g_vr_aim_tg[0]);
    for (size_t i = 0; i <= n; i++)
    {
        vr_aim_target &t = i < n ? g_vr_aim_tg[i] : s_pub;
        const uintptr_t p = i < n ? (uintptr_t)*(volatile uint64_t *)(uintptr_t)(GAME_BASE + t.ptr_va)
                                  : (uintptr_t)VR_AIM_FRAME;
        if (i < n && (p < 0x100000000ull || p >= 0x80000000000ull))
            continue; /* a copy's pointer outside the heap (the published frame is in the image, below it) */
        float *const o = (float *)(p + t.off) + 12;
        float base[3];
        memcpy(base, o, sizeof(base));
        const bool ours = p == t.pp && memcmp(base, t.pwrit, sizeof(base)) == 0;
        if (ours)
            memcpy(base, t.porig, sizeof(base));
        if (!at)
        { /* switched off: ours back */
            if (ours)
                memcpy(o, base, sizeof(base));
            t.pp = 0;
            continue;
        }
        const float dx = base[0] - at[0], dy = base[1] - at[1], dz = base[2] - at[2];
        if (dx * dx + dy * dy + dz * dz > 1.0f)
            continue; /* another camera's */
        float out[3];
        for (int c = 0; c < 3; c++)
            out[c] = base[c] + w[c];
        memcpy(o, out, sizeof(out));
        t.pp = p;
        memcpy(t.porig, base, sizeof(base));
        memcpy(t.pwrit, out, sizeof(out));
    }
}
/* the head's offset from the recentre position in its own axes (x right, y up, z back; metres, scaled); false while
 * off or without a pose */
static bool vr_6dof_offset(const vr_pose &h, float l[3])
{
    const float k = g_vr_6dof;
    if (k <= 0.0f || g_vr_pos_reref || (h.pos[0] == 0.0f && h.pos[1] == 0.0f && h.pos[2] == 0.0f))
        return false;
    float m[9], t[3];
    vr_quat_matrix(h.quat, m);
    for (int i = 0; i < 3; i++)
        t[i] = (h.pos[i] - g_vr_6dof_ref[i]) * k;
    for (int c = 0; c < 3; c++) /* the head's axes: R^T t */
        l[c] = m[0 * 3 + c] * t[0] + m[1 * 3 + c] * t[1] + m[2 * 3 + c] * t[2];
    return true;
}
/* GTA's thread: the recentre position and the held one for head (whose position becomes the held one); false while
 * off or without a pose */
static bool vr_6dof_hold(vr_pose *head)
{
    if (head->pos[0] != 0.0f || head->pos[1] != 0.0f || head->pos[2] != 0.0f)
        g_vr_head_y = head->pos[1];
    if (g_vr_6dof <= 0.0f || (head->pos[0] == 0.0f && head->pos[1] == 0.0f && head->pos[2] == 0.0f))
    {
        g_vr_pos_reref = true;
        return false;
    }
    if (g_vr_pos_reref)
    {
        memcpy(g_vr_6dof_ref, head->pos, sizeof(g_vr_6dof_ref));
        memcpy(g_vr_6dof_hold, head->pos, sizeof(g_vr_6dof_hold));
        g_vr_pos_reref = false;
    }
    float d[3], n = 0.0f;
    for (int i = 0; i < 3; i++)
        d[i] = head->pos[i] - g_vr_6dof_hold[i], n += d[i] * d[i];
    n = sqrtf(n);
    if (n > VR_6DOF_DEAD)
        for (int i = 0; i < 3; i++)
            g_vr_6dof_hold[i] += d[i] * (1.0f - VR_6DOF_DEAD / n);
    memcpy(head->pos, g_vr_6dof_hold, sizeof(g_vr_6dof_hold));
    return true;
}
/* the idle hold (VR_IDLE_HOLD_FLAG): standing still in first person, the camera's position follows the player's head
 * bone, which the idle animation moves (console 2026-12-04, the published frame read 90 times in 13 s, the headset
 * still: x 1.5, y 0.8, z 0.4 cm peak to peak, its rows still within 0.03 degrees) - not in the render pose, so Hmd2
 * cannot take it out and the world sways in the headset. The player's root position (ped +0x70, menu.inc's
 * FLY_VA_PLAYER) does not move then (0.0 cm in 4 s) and does while walking (3.3 m/s), so while the root stands still
 * the camera's position is held in a dead zone of the flag's radius, dragged only at its edge (a crouch or a turn
 * moves it farther and follows, the radius behind); once the root moves the camera is the game's again. Moved as the
 * head's offset is (vr_cam_offset): the published frame and its copies. Once per game frame (VR_CAM_TIME_MS) at the
 * publisher, where the frame is the game's own; the camera calls after it in that frame take the same move */
#define VR_IDLE_HOLD_FLAG VIVR_DIR "ps5-fg-vr-idle-hold" /* the dead zone's radius in metres; 0 = off */
#define VR_IDLE_HOLD_DEFAULT 0.02f
#define VR_IDLE_MOVE_MPS 0.15f /* the root faster than this: walking, driving - the game's position as it is */
#define VR_VA_PLAYER_PED 0xdcdbcb0ull
/* the player ped's record and its flags (GET_VEHICLE_PED_IS_IN's handler 0x6aeeb50, its lookup 0x11560): the ped's
 * handle (ped +0x9c, type 3 in bits 17-21), its slot a u16 in the table at [0xdcece58] at (index x the u32 at
 * 0xdcece4c + 0x47), the record slot x [pool +0x478] + [pool +0x470], pool [0xdcece68]; the handler's vehicle is
 * +0x8a8 (the last one: kept on foot) under flag 0x20. Read live through two entries, an exit, a shop door and a
 * Triangle with nothing near (2026-12-06): 0x100000 from the entry's start (3.4 s before the seat: the walk, the door)
 * to 0.5 s after the seat, 0x20 seated, 0x200000 with 0x100000 getting out; the door and the empty press left 0 */
#define VR_VA_REC_STRIDE 0xdcece4cull
#define VR_VA_REC_SLOTS 0xdcece58ull
#define VR_VA_REC_POOL 0xdcece68ull
#define VR_REC_ENTERING 0x100000u
#define VR_REC_LEAVING 0x200000u
#define VR_REC_SEATED 0x20u
static uint32_t vr_ped_flags(void)
{
    const auto heap = [](uint64_t a) { return a >= 0x100000000ull && a < 0x80000000000ull; };
    const uint64_t ped = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_PLAYER_PED);
    if (!heap(ped))
        return 0;
    const uint32_t h = *(volatile uint32_t *)(uintptr_t)(ped + 0x9cu);
    const uint64_t slots = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_REC_SLOTS),
                   pool = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_REC_POOL);
    if ((h & 0x3e0000u) != 0x60000u || !heap(slots) || !heap(pool))
        return 0;
    const uint32_t idx = (h & 0x1ffffu) * *(volatile uint32_t *)(uintptr_t)(GAME_BASE + VR_VA_REC_STRIDE) + 0x47u;
    const uint16_t slot = *(volatile uint16_t *)(uintptr_t)(slots + (uint64_t)idx * 2u);
    if (slot == 0xffffu)
        return 0;
    const uint64_t rec = (uint64_t)slot * *(volatile uint64_t *)(uintptr_t)(pool + 0x478u) +
                         *(volatile uint64_t *)(uintptr_t)(pool + 0x470u);
    return heap(rec) ? *(volatile uint32_t *)(uintptr_t)(rec + 0x10u) : 0u;
}
static volatile float g_vr_idle_hold = VR_IDLE_HOLD_DEFAULT;
static float g_vr_idle_cam[3];  /* the held position (GTA's world, metres) */
static float g_vr_idle_root[3]; /* the root's position at the last game frame */
static float g_vr_idle_w[3];    /* this game frame's move */
static uint32_t g_vr_idle_ms = 0;
static bool g_vr_idle_seed = false;
/* flying (menu.inc's fly, g_vr_cf_flying): the root moves and the fall animation swings the head bone well past the
 * dead zone (owner 2026-12-04: "I still bounce up and down somewhat while hovering in no clip", the root still to
 * 0.1 m, and the comfort measure read 0 degrees/s unexplained: the camera's position alone). The camera is held at the
 * root plus the head's offset from it averaged over VR_FLY_CAM_TAU_MS, in the body's own axes (a turn carries it) */
#define VR_FLY_CAM_TAU_MS 1000.0f
/* c110h held "3194 cm" in most 5 s windows, hovering too (console 2026-12-04): another camera, about 30 m off, called
 * first in some game frames [INFERENCE]. Each call is held from its own frame. Farther from the average than
 * VR_FLY_CAM_CUT: another camera, left as the game has it; VR_FLY_CAM_REAL game frames in a row with no near camera
 * are a real jump (the hold starts over there). Farther than VR_FLY_CAM_HOLD: the average is dragged along, the camera
 * never held farther from the game's */
#define VR_FLY_CAM_HOLD 0.6f
#define VR_FLY_CAM_CUT 5.0f
#define VR_FLY_CAM_REAL 3u
static float g_vr_fly_cam_loc[3]; /* that average, in the body's axes (right, forward, up), metres */
static uint32_t g_vr_fly_cam_ms = 0, g_vr_fly_cam_dms = 0, g_vr_fly_cam_far = 0;
/* moved: a near camera moved the average this game frame */
static bool g_vr_fly_cam_seed = false, g_vr_fly_cam_moved = false;
/* since menu.inc's last fly line: the largest swing held back and the largest jump (m), the frames left alone and the
 * restarts */
static volatile float g_vr_fly_cam_dev = 0.0f, g_vr_fly_cam_jump = 0.0f;
static volatile uint32_t g_vr_fly_cam_skips = 0, g_vr_fly_cam_restarts = 0;
static bool vr_idle_offset(const float *f, float w[3])
{
    const uint64_t ped = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_PLAYER_PED);
    if ((g_vr_idle_hold <= 0.0f && !g_vr_cf_flying) || !g_vr_view_fp || ped < 0x100000000ull ||
        ped >= 0x80000000000ull)
    { /* the fly's hold runs with the idle hold off too */
        g_vr_idle_seed = false;
        g_vr_fly_cam_seed = false;
        return false;
    }
    const uint32_t now = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
    if (g_vr_cf_flying)
    { /* each call from its own frame: c110h moved every call of a game frame by the first call's move, and with the
       * other camera first the view jumped there for a frame ("i keep seeing it flash and pull me towards it and then
       * snap back instantly", owner 2026-12-04) */
        g_vr_idle_seed = false; /* on foot again: the dead zone starts over */
        float m[16];            /* the body's rows right, forward, up, then the root (ped +0x40) */
        for (int i = 0; i < 16; i++)
            m[i] = ((const volatile float *)(uintptr_t)(ped + 0x40u))[i];
        float loc[3];
        for (int r = 0; r < 3; r++)
            loc[r] = (f[12] - m[12]) * m[4 * r] + (f[13] - m[13]) * m[4 * r + 1] + (f[14] - m[14]) * m[4 * r + 2];
        if (now != g_vr_fly_cam_ms)
        { /* a new game frame: the last one with no near camera counts toward a real jump */
            g_vr_fly_cam_far = g_vr_fly_cam_moved ? 0u : g_vr_fly_cam_far + 1u;
            g_vr_fly_cam_dms = now - g_vr_fly_cam_ms;
            g_vr_fly_cam_ms = now;
            g_vr_fly_cam_moved = false;
            if (g_vr_fly_cam_dms > 1000u)
                g_vr_fly_cam_seed = false;
        }
        float e[3], dev = 0.0f;
        for (int r = 0; r < 3; r++)
            e[r] = loc[r] - g_vr_fly_cam_loc[r], dev += e[r] * e[r];
        dev = sqrtf(dev);
        if (!g_vr_fly_cam_seed || g_vr_fly_cam_far >= VR_FLY_CAM_REAL)
        {
            if (g_vr_fly_cam_seed)
                g_vr_fly_cam_restarts++;
            memcpy(g_vr_fly_cam_loc, loc, sizeof(loc));
            g_vr_fly_cam_seed = true, g_vr_fly_cam_far = 0, g_vr_fly_cam_moved = true;
        }
        else if (dev > VR_FLY_CAM_CUT)
        { /* another camera: as the game has it. true with no move - the copies near the held camera stay ours */
            if (dev > g_vr_fly_cam_jump)
                g_vr_fly_cam_jump = dev;
            g_vr_fly_cam_skips++;
            w[0] = w[1] = w[2] = 0.0f;
            return true;
        }
        else if (!g_vr_fly_cam_moved)
        { /* the frame's first near camera moves the average */
            float k = fminf((float)g_vr_fly_cam_dms / VR_FLY_CAM_TAU_MS, 1.0f);
            if (dev > VR_FLY_CAM_HOLD)
                k = fmaxf(k, 1.0f - VR_FLY_CAM_HOLD / dev);
            for (int r = 0; r < 3; r++)
                g_vr_fly_cam_loc[r] += e[r] * k;
            if (dev > g_vr_fly_cam_dev)
                g_vr_fly_cam_dev = dev;
            g_vr_fly_cam_moved = true;
        }
        for (int c = 0; c < 3; c++)
            w[c] = m[12 + c] + g_vr_fly_cam_loc[0] * m[c] + g_vr_fly_cam_loc[1] * m[4 + c] +
                   g_vr_fly_cam_loc[2] * m[8 + c] - f[12 + c];
        return w[0] != 0.0f || w[1] != 0.0f || w[2] != 0.0f;
    }
    g_vr_fly_cam_seed = false;
    if (!g_vr_idle_seed || now != g_vr_idle_ms)
    {
        const volatile float *const p = (const volatile float *)(uintptr_t)(ped + 0x70u);
        const float root[3] = {p[0], p[1], p[2]};
        const uint32_t dms = now - g_vr_idle_ms;
        float mv = 0.0f;
        for (int c = 0; c < 3; c++)
            mv += (root[c] - g_vr_idle_root[c]) * (root[c] - g_vr_idle_root[c]);
        const float lim = VR_IDLE_MOVE_MPS * (float)dms * 0.001f;
        memcpy(g_vr_idle_root, root, sizeof(root));
        if (!g_vr_idle_seed || dms > 1000u || mv > lim * lim)
            memcpy(g_vr_idle_cam, f + 12, sizeof(g_vr_idle_cam)); /* moving (or new): the game's position */
        else
        {
            const float r = g_vr_idle_hold;
            float d[3], n = 0.0f;
            for (int c = 0; c < 3; c++)
                d[c] = f[12 + c] - g_vr_idle_cam[c], n += d[c] * d[c];
            if (n > r * r)
            {
                const float k = 1.0f - r / sqrtf(n);
                for (int c = 0; c < 3; c++)
                    g_vr_idle_cam[c] += d[c] * k;
            }
        }
        for (int c = 0; c < 3; c++)
            g_vr_idle_w[c] = g_vr_idle_cam[c] - f[12 + c];
        g_vr_idle_ms = now;
        g_vr_idle_seed = true;
    }
    memcpy(w, g_vr_idle_w, sizeof(g_vr_idle_w));
    return w[0] != 0.0f || w[1] != 0.0f || w[2] != 0.0f;
}
/* veh's eyes raised in first person, metres: Bike / Car eye height, plus this ride's + / - (vr_seat_step) within the
 * class's range; 0 on foot and in an aircraft */
static float vr_ride_raise(uint64_t veh)
{
    if (!veh)
        return 0.0f;
    const bool bike = vr_two_wheels(veh);
    if (!bike && hotas_kind(veh) != 0)
        return 0.0f;
    const float base = bike ? g_vr_bike_raise : g_vr_car_raise;
    return veh == g_vr_ride_veh ? fmaxf(-0.3f, fminf(bike ? 0.8f : 0.4f, base + g_vr_ride_adj)) : base;
}
static uint64_t vr_fp_ctrl(void);
/* GTA's thread: the camera's move in the world for the frame f (rows right, forward, up, position): the head's
 * (VR_6DOF_FLAG, held) plus the eyes' raise in first person on two wheels (VR_BIKE_RAISE_FLAG, straight up). Moved
 * the same way as the head's - the published frame and the copies: the drawn frame alone lifted the view and left
 * NPCs' hair floating that high above their heads (console 2026-12-11). false: none (the copies we moved go back) */
static bool vr_cam_offset(const float *f, vr_pose *head, float w[3])
{
    bool any = false;
    w[0] = w[1] = w[2] = 0.0f;
    float l[3];
    if (vr_6dof_hold(head) && vr_6dof_offset(*head, l))
    {
        memcpy(g_vr_6dof_last, l, sizeof(l));
        for (int c = 0; c < 3; c++) /* right x, forward -z, up y */
            w[c] = l[0] * f[0 + c] - l[2] * f[4 + c] + l[1] * f[8 + c];
        any = true;
    }
    {
        float iw[3];
        if (vr_idle_offset(f, iw))
        {
            for (int c = 0; c < 3; c++)
                w[c] += iw[c];
            any = true;
        }
    }
    {
        const float raise = vr_ride_raise(vr_vehicle());
        const uint64_t vc = raise != 0.0f ? vr_fp_ctrl() : 0;
        if (vc && *(volatile int32_t *)(uintptr_t)(vc + 0x98u) == 2)
            w[2] += raise, any = true; /* GTA's world: z up, metres */
    }
    { /* aiming in first person (VR_AIM_BACK_FLAG): the camera eased back along the view; GTA's thread, a call or two a
       * frame - the ease runs on the clock */
        static float s_back = 0.0f;
        static uint64_t s_t = 0;
        const uint64_t now = tsc();
        const float full = g_vr_aim_back;
        const bool aiming =
            full > 0.0f && g_vr_aim_ok && now < __atomic_load_n(&g_vr_ads_until, __ATOMIC_RELAXED);
        const float target = aiming ? full : 0.0f;
        const float step = s_t ? (float)TSC_NS(s_t, now) / (float)VR_AIM_EYE_EASE_NS * fmaxf(full, 0.05f) : 1.0f;
        s_t = now;
        s_back = target > s_back ? fminf(target, s_back + step) : fmaxf(target, s_back - step);
        if (s_back > 0.0f)
        {
            for (int c = 0; c < 3; c++) /* back: against the forward row */
                w[c] -= s_back * f[4 + c];
            any = true;
        }
    }
    { /* the phone out (VR_PHONE_BACK_FLAG): the drawn view eased back along the view over 0.3 s, as the game raises it;
       * only while the head's move is the drawn frame's alone (vr_6dof_late), so the phone stays where GTA holds it */
        static float s_pb = 0.0f;
        static uint64_t s_pt = 0;
        const uint64_t now = tsc();
        const float full = g_vr_phone_back;
        const float target = full > 0.0f && g_vr_phone_fov && vr_6dof_late() ? full : 0.0f;
        const float step = s_pt ? (float)TSC_NS(s_pt, now) / 300000000.0f * fmaxf(full, 0.01f) : 1.0f;
        s_pt = now;
        s_pb = target > s_pb ? fminf(target, s_pb + step) : fmaxf(target, s_pb - step);
        if (s_pb > 0.0f)
        {
            for (int c = 0; c < 3; c++) /* back: against the forward row */
                w[c] -= s_pb * f[4 + c];
            any = true;
        }
    }
    if (!any && g_vr_6dof_moved)
    {
        vr_cam_move_copies(nullptr, nullptr);
        g_vr_6dof_moved = false;
    }
    return any;
}
/* the camera at the publisher (vr_aim_hook, after its turn): the published frame (VR_AIM_FRAME) and the copies move
 * by the camera's offset, before anything downstream copies them. Moved later, in the camera function, the drawn frame
 * and the copies alone left NPCs' hair behind - part of the frame took the camera's position in between (console
 * 2026-12-09); the turn has always been made here, and hair stayed on with it */
/* rows: the frame's rows the head's offset is in (SMOOTH: turned as the picture is, the frame itself is not) */
static void vr_6dof_publish_rows(float *frame, const float *rows, vr_pose head)
{
    g_vr_6dof_n[0]++;
    if (vr_6dof_late())
    { /* the phone: the camera function moves it instead (vr_cam_move); what we moved at the last publish goes back */
        if (g_vr_6dof_moved)
        {
            vr_cam_move_copies(nullptr, nullptr);
            g_vr_6dof_moved = false;
        }
        return;
    }
    float w[3];
    if (!vr_cam_offset(rows, &head, w))
        return;
    const float at[3] = {frame[12], frame[13], frame[14]};
    vr_cam_move_copies(w, at); /* the published frame is the last of them */
    g_vr_6dof_moved = true;
    g_vr_6dof_n[1]++;
    if (g_vr_6dof_pub.pp)
        g_vr_6dof_n[2]++;
}
static void vr_6dof_publish(float *frame, vr_pose head)
{
    vr_6dof_publish_rows(frame, frame, head);
}
/* GTA's thread, each camera call: the render pose takes the held position; without the aim hook (VR_HEAD_AIM_FLAG
 * absent) the drawn frame and the copies move here, late */
static void vr_cam_move(uint8_t *frame, vr_pose *head)
{
    float *const f = (float *)frame;
    float w[3];
    if (!vr_cam_offset(f, head, w))
        return;
    const int late = vr_6dof_late();
    if (late == 1)
    { /* the phone, the drawn frame alone (the copies we moved before go back) */
        if (g_vr_6dof_moved)
        {
            vr_cam_move_copies(nullptr, nullptr);
            g_vr_6dof_moved = false;
        }
        for (int c = 0; c < 3; c++)
            f[12 + c] += w[c];
        return;
    }
    if (g_vr_aim_on && !late)
    { /* moved at the publisher (vr_6dof_publish): the drawn frame is its copy if it is nearer the moved position than
       * the one before; otherwise (the camera function drew from another source) it moves here too */
        const vr_aim_target &p = g_vr_6dof_pub;
        float dw = 0.0f, dorig = 0.0f;
        for (int c = 0; c < 3; c++)
        {
            dw += (f[12 + c] - p.pwrit[c]) * (f[12 + c] - p.pwrit[c]);
            dorig += (f[12 + c] - p.porig[c]) * (f[12 + c] - p.porig[c]);
        }
        if (p.pp && dw < dorig)
        {
            g_vr_6dof_n[3]++;
            return;
        }
        g_vr_6dof_n[4]++;
        for (int c = 0; c < 3; c++)
            f[12 + c] += w[c];
        return;
    }
    const float at[3] = {f[12], f[13], f[14]};
    for (int c = 0; c < 3; c++)
        f[12 + c] += w[c];
    vr_cam_move_copies(w, at);
    g_vr_6dof_moved = true;
}

/* the game draws the world: its upscaler ran in the last 100 ms of game time (mvview.inc counts the calls). Not on
 * loading screens, menus or a paused game. The comfort switch and the pitch hold act only then (console 2026-12-10:
 * loading a save, the loading camera's swings read as 226 degrees/s unexplained turns - 31 of 31 frames - and the
 * switch wrote the view-mode controller during the load; the game closed) */
static bool vr_world_live(uint32_t now)
{
    static uint64_t s_calls = 0;
    static uint32_t s_at = 0;
    const uint64_t c = g_mv_calls;
    if (c != s_calls)
        s_calls = c, s_at = now;
    return now - s_at < 100u;
}
/* the player's ped in its ragdoll body (console 2026-12-04, read live through standing, a climb, the skydive and the
 * fall): the ped's physics body (+0x38) is swapped for its ragdoll one, kept at +0xd8 -> +0xb0 - near the ground or
 * water while flying (the flailing "falling" pose, the first-person camera on its head) and a moment at a take-off.
 * Standing, climbing and the skydive keep the animated body */
#define VR_FLY_RAG3_MS 250u  /* flying, the ragdoll this long: third person */
#define VR_FLY_RAG1_MS 1000u /* no ragdoll this long: first person again */
static volatile uint32_t g_vr_fly_rag_frames = 0, g_vr_fly_rag3 = 0; /* since menu.inc's last fly line */
static bool vr_ped_ragdoll(void)
{
    const uint64_t ped = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_PLAYER_PED);
    if (ped < 0x100000000ull || ped >= 0x80000000000ull)
        return false;
    const uint64_t body = *(volatile uint64_t *)(uintptr_t)(ped + 0x38),
                   comp = *(volatile uint64_t *)(uintptr_t)(ped + 0xd8);
    if (body < 0x100000000ull || body >= 0x80000000000ull || comp < 0x100000000ull || comp >= 0x80000000000ull)
        return false;
    return *(volatile uint64_t *)(uintptr_t)(comp + 0xb0) == body;
}
/* COMFORT (no VR_COMFORT_OFF_FLAG): f = the game's own camera frame (rows right, forward, up of x y z w) */
static void vr_cf_measure(const float *f)
{
    const uint32_t now = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
    if (now == g_vr_cf_time)
        return;
    const float yaw = atan2f(-f[4], f[5]), pitch = asinf(f[6] > 1.0f ? 1.0f : (f[6] < -1.0f ? -1.0f : f[6]));
    const uint32_t dt_ms = now - g_vr_cf_time;
    float rate = 0.0f;
    bool got = false;
    if (g_vr_cf_have && g_vr_ph_sent_time == now && dt_ms > 0u && dt_ms < 100u && vr_world_live(now))
    {
        float dy = yaw - g_vr_cf_yaw;
        dy = dy > 3.14159265f ? dy - 6.2831853f : (dy < -3.14159265f ? dy + 6.2831853f : dy);
        /* the look input's yaw as the heading's, + = left [its sign unverified: whichever explains more] */
        const float ey = fminf(fabsf(dy - g_vr_yw_sent), fabsf(dy + g_vr_yw_sent));
        const float ep = (pitch - g_vr_cf_pitch) - g_vr_ph_sent;
        const float e = sqrtf(ey * ey + ep * ep);
        if (e < 0.7854f) /* 45 degrees in a frame: a camera cut, not motion */
        {
            rate = e / ((float)dt_ms * 0.001f);
            got = true;
            g_vr_cf_n++;
            if (rate > g_vr_cf_peak)
                g_vr_cf_peak = rate;
        }
    }
    g_vr_cf_yaw = yaw;
    g_vr_cf_pitch = pitch;
    g_vr_cf_time = now;
    g_vr_cf_have = true;
    const float thr = g_vr_comfort_thr;
    static uint32_t s_hot = 0, s_calm_ms = 0, s_fp_ms = 0;
    static bool s_auto = false;
    static uint64_t s_ctrl = 0;
    /* a car (owner 2026-12-10): getting in - third person through the walk, the unlock or break-in, the Square to
     * steal, the NPCs, until seated; first person in the seat; Triangle to get out - third person through the exit
     * and 2 s on foot, then first again. The way in is the game's own entering flag (vr_ped_flags), not Triangle:
     * Triangle at a shop door or with nothing near switched to third person for 20 s (owner 2026-12-06). In the
     * seat, each switch is the "First person" patch's own toggle (R3 + D-pad right, as the start in first person),
     * one press a switch: a press flips, so none is repeated */
    enum { CAR_NONE, CAR_ENTER, CAR_SEATED, CAR_LEAVING, CAR_OUT };
    static int s_car = CAR_NONE;
    static uint32_t s_car_ms = 0;
    static bool s_car_pressed = false, s_exit_to3 = false;
    if (thr <= 0.0f)
        return;
    { /* the fly's ragdoll (vr_ped_ragdoll): third person once it has lasted VR_FLY_RAG3_MS while flying ("put me in
       * comfort mode when it does", owner 2026-12-04), first person again VR_FLY_RAG1_MS after it ends */
        static bool s_rag3 = false;
        static uint32_t s_rag_ms = 0, s_unrag_ms = 0;
        const uint32_t st = dt_ms < 100u ? dt_ms : 0u;
        const bool rag = vr_ped_ragdoll();
        if (rag && g_vr_cf_flying)
            g_vr_fly_rag_frames++;
        s_rag_ms = rag ? s_rag_ms + st : 0u;
        const uint64_t c = g_vr_fp_patch && !g_vr_paused ? vr_fp_ctrl() : 0u;
        if (c)
        {
            volatile int32_t *const md = (volatile int32_t *)(uintptr_t)(c + 0x98u);
            if (!s_rag3)
            {
                if (g_vr_cf_flying && s_rag_ms >= VR_FLY_RAG3_MS && *md == 2)
                { /* the "First person" patch's own switch to third: mode 0, coming from 2 */
                    *(volatile uint64_t *)(uintptr_t)(c + 0x98u) = 0x200000000ull;
                    s_rag3 = true, s_unrag_ms = 0;
                    g_vr_fly_rag3++;
                }
            }
            else if (*md != 0)
                s_rag3 = false; /* the view switched by hand: theirs */
            else
            {
                s_unrag_ms = rag ? 0u : s_unrag_ms + st;
                if (s_unrag_ms >= VR_FLY_RAG1_MS)
                { /* the patch's toggle, as the start in first person */
                    g_vr_fp_press_until = tsc() + NS_TO_TSC(150000000ull);
                    s_rag3 = false;
                }
            }
        }
    }
    const int aircraft = hotas_kind(vr_vehicle()); /* 1 a helicopter, 2 a plane, 0 neither */
    if (g_vr_cf_flying)
    { /* the menu's fly (superman on foot): the ragdoll block above owns its view. The forced-camera measure read
       * the flight's own camera turns as forced and switched again and again (console 2026-12-10), so nothing else
       * runs here */
        s_hot = 0, s_fp_ms = 0;
        g_vr_cf_tri_tsc = 0;
        return;
    }
    /* a helicopter or plane (owner 2026-12-05: entering one did not reach first person - this guard used to return
     * before the seat was ever seen) now runs the car state machine below, so the seat switches to first person as a
     * car does. Its camera turns with the flight, but in the seat s_car is CAR_SEATED, which returns before the
     * forced-camera measure, so comfort still stands down there */
    const uint64_t tri = g_vr_cf_tri_tsc;
    const bool button = tri && tsc() - tri < NS_TO_TSC(300000000ull);
    if (tri && !button)
        g_vr_cf_tri_tsc = 0;
    if (!g_vr_fp_patch || g_vr_paused)
        return;
    const uint64_t ctrl = vr_fp_ctrl();
    if (!ctrl)
        return;
    volatile int32_t *const mode = (volatile int32_t *)(uintptr_t)(ctrl + 0x98u);
    const bool seated = vr_seated();
    const uint32_t step = dt_ms < 100u ? dt_ms : 0u; /* a pause or a load: no time counted across it */
    const auto press = [&]() { /* the patch's toggle, as the start in first person */
        g_vr_fp_press_until = tsc() + NS_TO_TSC(150000000ull);
    };
    if (button)
        g_vr_cf_tri_tsc = 0;
    if (seated && s_car != CAR_SEATED && s_car != CAR_LEAVING)
    { /* in the seat (from an entry, or any other way in): first person after a moment */
        s_car = CAR_SEATED, s_car_ms = 0, s_car_pressed = false;
        s_auto = false;
    }
    g_vr_cf_car = s_car;
    g_vr_cf_mode = *mode;
    { /* on an aircraft change: the seat's view into the VR log - why first person did or did not follow (owner
       * 2026-12-05; car step 0 none, 1 getting in, 2 seated, 3 getting out, 4 out; view mode 2 = first person) */
        static int s_ac = -1;
        if (aircraft != s_ac)
        {
            s_ac = aircraft;
            dlog(VR_LOG, "comfort: aircraft kind %d (1 heli, 2 plane), car step %d, view mode %d, seated %d\n",
                 aircraft, s_car, *mode, (int)seated);
        }
    }
    const uint32_t pf = vr_ped_flags();
    const bool entering = (pf & (VR_REC_ENTERING | VR_REC_LEAVING | VR_REC_SEATED)) == VR_REC_ENTERING;
    switch (s_car)
    {
    case CAR_NONE:
        if (entering && !seated && *mode == 2)
        { /* the "First person" patch's own switch to third: mode 0, coming from 2 */
            *(volatile uint64_t *)(uintptr_t)(ctrl + 0x98u) = 0x200000000ull;
            s_car = CAR_ENTER, s_car_ms = 0;
            s_auto = false;
            g_vr_cf_to3++;
            return;
        }
        break;
    case CAR_ENTER: /* not seated yet: an unlock, a break-in, a steal take their time */
        s_car_ms = entering ? 0u : s_car_ms + step;
        if (*mode == 2)
            s_car = CAR_NONE; /* first person again by hand */
        else if (s_car_ms >= 500u)
        { /* the entry ended without a seat (walked away, the car locked for good) */
            press();
            s_car = CAR_NONE, s_fp_ms = 0;
            g_vr_cf_back++;
        }
        return;
    case CAR_SEATED:
        if (!seated)
        { /* out without the button (thrown out, a cut scene): third on foot a moment, as an exit */
            if (*mode == 2)
                *(volatile uint64_t *)(uintptr_t)(ctrl + 0x98u) = 0x200000000ull;
            s_car = CAR_OUT, s_car_ms = 0;
            return;
        }
        s_car_ms += step;
        if (!s_car_pressed && s_car_ms >= 500u)
        {
            s_car_pressed = true;
            if (*mode != 2)
            {
                press();
                g_vr_cf_back++;
            }
        }
        else if (s_car_pressed && button && s_car_ms >= 1500u)
        { /* Triangle in the seat: getting out - third person for the exit, after the delay (CAR_LEAVING) */
            s_car = CAR_LEAVING, s_car_ms = 0;
            s_exit_to3 = false;
        }
        return;
    case CAR_LEAVING:
        s_car_ms += step;
        if (!s_exit_to3 && s_car_ms >= (uint32_t)(g_vr_car_exit_delay * 1000.0f))
        {
            s_exit_to3 = true;
            if (*mode == 2)
            {
                press();
                g_vr_cf_to3++;
            }
        }
        if (!seated)
        { /* out: third on foot a moment, as an exit - or, on foot before the delay was up, first person all along */
            s_car = s_exit_to3 ? CAR_OUT : CAR_NONE, s_car_ms = 0, s_fp_ms = 0;
            return;
        }
        if (s_car_ms >= 5000u)
            s_car = CAR_SEATED, s_car_ms = 0, s_car_pressed = false; /* still seated: Triangle did something else */
        return;
    case CAR_OUT: /* on foot: 2 s of third person, then first */
        s_car_ms += step;
        if (s_car_ms >= 2000u)
        {
            if (*mode != 2)
            {
                press();
                g_vr_cf_back++;
            }
            s_car = CAR_NONE, s_fp_ms = 0;
        }
        return;
    }
    /* forced camera on foot (a stumble, a fight): measured frames only. In third person the look hook sends no head
     * input (head-aim-3p 0), so the way back counts an unmeasured frame as calm (console 2026-12-10) */
    if (!got && !s_auto)
        return;
    { /* turns the game makes for you are not counted, and the count so far starts again:
       * - L2 (owner 2026-12-06: "when i hold it to 'interact' with a nearby NPC, it locks onto them and i think
       *   targets the camera to their face, currently this triggers comfort mode almost right away"): the game turns
       *   the camera to whoever L2 locks onto - a gun's aim assist does too. While L2 is held and 1 s after.
       * - the phone (owner 2026-12-06: "if i look in certain directions like straight down and open my phone ... it
       *   tries to activate comfort mode on occasion as the camera pulls quickly upwards"): the game levels the camera
       *   as the phone comes up. From its first sign to 1 s after the last: D-pad up within 1.5 s (the phone's button
       *   [INFERENCE: GTA V's]), the game's view under 76 degrees in first person (the raise takes it 81 -> 70 in
       *   0.6 s, read live; walking and sprinting stay over 79), or GTA's phone state up or in an app (vr_phone_state_up) */
        static uint64_t s_asked_tsc = 0;
        const uint64_t tn = tsc();
        const uint64_t up = g_vr_cf_up_tsc;
        const bool asked = tn < __atomic_load_n(&g_vr_ads_until, __ATOMIC_RELAXED) ||
                           (up && tn >= up && tn - up < NS_TO_TSC(1500000000ull)) ||
                           (*mode == 2 && f[20] > 1.0f && f[20] < 76.0f) || vr_phone_state_up();
        if (asked)
            s_asked_tsc = tn;
        if (!s_auto && s_asked_tsc && tn - s_asked_tsc < NS_TO_TSC(1000000000ull))
        {
            s_hot = 0;
            return;
        }
    }
    if (!got)
        rate = 0.0f;
    else if (rate > thr)
        g_vr_cf_hot++;
    if (!s_auto)
    { /* armed after 3 s of first person on foot: the switch back's own camera swing (and any view change, a vehicle
       * left) measured 200-1000 degrees/s and switched again at once - 21 times in a session (console 2026-12-10) */
        s_fp_ms = *mode == 2 ? s_fp_ms + step : 0u;
        s_hot = s_fp_ms >= 3000u && rate > thr ? s_hot + 1u : 0u;
        if (s_hot >= 3u)
        { /* the "First person" patch's own switch to third: mode 0, coming from 2 */
            *(volatile uint64_t *)(uintptr_t)(ctrl + 0x98u) = 0x200000000ull;
            s_auto = true;
            s_ctrl = ctrl;
            s_calm_ms = 0;
            s_hot = 0;
            s_fp_ms = 0; /* armed again only after 3 s more of first person: left full, a view the game put back
                          * at once switched again the next frame - twice in a second (console 2026-12-10) */
            g_vr_cf_to3++;
        }
        return;
    }
    if (ctrl != s_ctrl || *mode != 0)
    { /* the view switched by hand, or a new controller: theirs now */
        s_auto = false;
        return;
    }
    /* back after 2.5 s of calm: 1.5 s let a car entry's still moments switch back to first person and again to third
     * before the seat (console 2026-12-10) */
    s_calm_ms = rate < 0.5f * thr ? s_calm_ms + step : 0u;
    if (s_calm_ms >= 2500u)
    {
        press();
        s_auto = false;
        g_vr_cf_back++;
    }
}

/* VR_PITCH_HOLD_FLAG: the first camera call of a game frame measures the pull the look hook takes back. fz = the
 * forward row's z of the game's own frame (mode 6: its pitch includes the head's, which the input sent) */
static void vr_ph_measure(float fz)
{
    const uint32_t now = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
    if (now == g_vr_ph_prev_time)
        return;
    const float p = asinf(fz > 1.0f ? 1.0f : (fz < -1.0f ? -1.0f : fz));
    /* not in a helicopter or plane: their camera pitches with the flight - the hold pulled it back toward level, up to
     * 12 degrees a frame, in loops and inverted (console 2026-12-11, the owner's Duster) */
    if (g_vr_pitch_hold > 0.0f && g_vr_ph_have_prev && g_vr_ph_sent_time == now && vr_world_live(now) &&
        !hotas_kind(vr_vehicle()))
    {
        const float e = p - (g_vr_ph_prev + g_vr_ph_sent); /* what moved the pitch besides the input */
        g_vr_ph_frames++;
        if (fabsf(e) < 0.2618f && fabsf(p) < 1.2f) /* under 15 degrees, short of the limits */
        {
            g_vr_ph_corr = -e * g_vr_pitch_hold;
            g_vr_ph_fixes++;
            g_vr_ph_sum += (double)fabsf(e);
            g_vr_ph_level += e * p < 0.0f;
            g_vr_ph_flips += e * g_vr_ph_last_e < 0.0f;
            g_vr_ph_last_e = e;
        }
        else if (fabsf(e) > g_vr_ph_skip_max)
            g_vr_ph_skip_max = fabsf(e);
    }
    g_vr_ph_prev = p;
    g_vr_ph_prev_time = now;
    g_vr_ph_have_prev = true;
}

/* GTA's thread, in its camera function: frame = its stack copy of the camera frame. Turned here, or (step 3b) read
 * from the frame the publisher's hook turned: then tagged with the pose used there */
extern "C" __attribute__((used)) void vr_cam_hook(uint8_t *frame)
{
    if (!g_vr_head_on || !vr_active() || g_vr_paused) /* paused: the menu's background stays still (record_begin) */
        return;
    g_vr_cam_calls++;
    { /* a snap went into this game frame's look input (vr_snap_step): every camera of the frame is marked a cut, the
       * stack copy drawn from here and the published frame the post effects test */
        static uint32_t s_cut_time = 0;
        static bool s_cut_on = false;
        const uint32_t cn = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
        if (g_vr_snap_pend)
        {
            g_vr_snap_pend = false;
            s_cut_on = true, s_cut_time = cn;
            g_vr_snap_cuts++;
        }
        else if (s_cut_on && cn != s_cut_time)
            s_cut_on = false;
        if (s_cut_on)
        {
            frame[0xa4] |= (uint8_t)VR_SNAP_CUT;
            *(volatile uint8_t *)(uintptr_t)(VR_AIM_FRAME + 0xa4) |= (uint8_t)VR_SNAP_CUT;
        }
    }
    /* comfort in every aim mode: its car steps run in AIM too (GUN drops to AIM in a vehicle); it measures only
     * frames the look hook sent input for (vr_cf_measure) */
    vr_cf_measure((const float *)frame);
    vr_pose head;
    float pitch;
    const uint32_t an = __atomic_load_n(&g_vr_aim_seq, __ATOMIC_ACQUIRE);
    const bool late = g_vr_aim_on && g_vr_aim_mode == VR_AIM_LATE;
    if (g_vr_aim_on && an && !late)
    {
        const vr_aim_rec a = g_vr_aim_ring[an & 1u];
        head = a.head;
        /* look mode: the frame's pitch is the stick's plus the head's; the generator's head turn (g_fg_head) is
         * conjugated by the stick's alone. Else the publisher's hook gave the game's pitch before the head's turn */
        const float fz = ((const float *)frame)[6]; /* the forward row's z */
        pitch = g_vr_look_on ? asinf(fz > 1.0f ? 1.0f : (fz < -1.0f ? -1.0f : fz)) + a.pitch : a.pitch;
        if (g_vr_look_on)
            vr_ph_measure(fz);
    }
    else
    { /* aim off: the game's pitch moves with the stick alone, and the pull is held as in mode 6 (console 2026-12-10:
       * "view is still recentering when i have aim off" - sprinting levelled the game's camera under the head's
       * pitch). SMOOTH: the same, and the active camera's matrix turns with the picture (vr_late_turn) */
        float old_rows[12];
        memcpy(old_rows, frame, sizeof(old_rows));
        vr_ph_measure(((const float *)frame)[6]);
        pitch = vr_cam_turn((float *)frame, &head);
        if (late)
            vr_late_turn(old_rows, (const float *)frame);
    }
    vr_cam_move(frame, &head);
    /* THE FIELD OF VIEW the frame draws with: its +0x50 (degrees tall). The camera function stores the game's
     * (0xdc269c0, clamped 1..130) there and builds the projection from it after this point (tan of +0x50 * pi / 360).
     * - Outside first person: at least VR_MIN_FOV_FLAG's. Third person (about 49) and cut scenes (28-45) drew a narrow
     *   window in the headset, black round it (owner 2026-12-10).
     * - First person on foot, not aiming: never narrower than the widest since it began. Taking the phone out narrowed
     *   it (owner 2026-12-06: "zooms in"; read live: 81 -> 70 over 0.6 s and back as it was put away, the view word
     *   2 throughout - the phone's view takes the game's base 54, x1.296 by the First person FOV patch, not the
     *   player's wider setting). Aiming (L2; the view word reads 0 then), a seat, leaving first person or a gap in the
     *   calls (the pause menu, where the setting changes) starts it again, so the aim field of view, the aim zoom and
     *   a scope stay the patch's - but not within a second of the phone last out: a hitch over 0.5 s, or the view
     *   word reading third person for a moment, with the phone up (console 2026-12-06, the game stalled by heavy
     *   memory reads) left the rest at the phone's 70, phone mode and the pull-back off until it came out again */
    {
        static float s_fp_rest = 0.0f;
        static uint64_t s_fov_tsc = 0;
        static uint64_t s_phone_tsc = 0; /* the last call with the phone out */
        static uint64_t s_state_tsc = 0; /* the last call with GTA's phone state up or in an app */
        const uint64_t now = tsc();
        const bool phone_hold = s_phone_tsc && TSC_NS(s_phone_tsc, now) < 1000000000ull;
        if ((!s_fov_tsc || TSC_NS(s_fov_tsc, now) > 500000000ull) && !phone_hold)
            s_fp_rest = 0.0f;
        s_fov_tsc = now;
        float fv;
        memcpy(&fv, frame + 0x50, sizeof(fv));
        float want = 0.0f;
        bool phone = false; /* the game's own at the phone's (VR_PHONE_FOV_MAX), under its rest: VR_6DOF_PHONE_FLAG */
        if (!g_vr_view_fp) /* aiming down the sights reads 0 there too: vr_record_begin's latched view */
        {
            if (!phone_hold)
                s_fp_rest = 0.0f;
            want = g_vr_min_fov > 1.0f ? g_vr_min_fov : 0.0f;
        }
        else
        {
            const uint64_t vc = g_vr_fp_patch ? vr_fp_ctrl() : 0u;
            const bool rest = vc && *(volatile int32_t *)(uintptr_t)(vc + 0x98u) == 2 && !vr_seated() &&
                              now >= __atomic_load_n(&g_vr_ads_until, __ATOMIC_RELAXED);
            if (!rest)
            {
                if (!phone_hold)
                    s_fp_rest = 0.0f;
            }
            else if (fv > 1.0f && fv <= 130.0f)
            {
                if (fv > s_fp_rest)
                    s_fp_rest = fv;
                if (vr_phone_state_up())
                    s_state_tsc = now;
                phone = fv <= VR_PHONE_FOV_MAX && s_fp_rest - fv > 1.0f && s_state_tsc &&
                        TSC_NS(s_state_tsc, now) < VR_PHONE_STATE_GAP_NS;
                want = s_fp_rest;
            }
        }
        if (phone)
            s_phone_tsc = now;
        if (phone != g_vr_phone_fov)
        {
            g_vr_phone_fov = phone;
            if (g_vr_6dof_phone > 0 && g_vr_6dof > 0.0f)
                dlog(VR_LOG, "6dof: the game's field of view %.1f, its rest %.1f - %s\n", (double)fv,
                     (double)s_fp_rest,
                     phone ? "the phone: the head's move in the camera function (ps5-fg-vr-6dof-phone)"
                           : "at the publisher again");
        }
        if (fv > 1.0f && fv < want)
        {
            fv = want;
            memcpy(frame + 0x50, &fv, sizeof(fv));
        }
    }
    /* the tag (rbp - 0xe2c: the near plane), the pose it stands for and the rows drawn with */
    const float *const fr = (const float *)frame;
    const bool fp = g_vr_view_fp;
    const uint32_t cseq = __atomic_add_fetch(&g_vr_cam_seq, 1u, __ATOMIC_RELAXED);
    const uint32_t tag = cseq & (VR_CAM_TAGS - 1u);
    uint32_t nb;
    memcpy(&nb, frame + 0x54, sizeof(nb));
    nb = (nb & ~(VR_CAM_TAGS - 1u)) | tag;
    memcpy(frame + 0x54, &nb, sizeof(nb));
    vr_cam_rec &r = g_vr_cam_ring[tag];
    __atomic_store_n(&r.near_bits, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    r.seq = cseq;
    r.pose = head;
    r.pitch = pitch;
    const float rows[9] = {fr[0], fr[1], fr[2], fr[4], fr[5], fr[6], fr[8], fr[9], fr[10]};
    memcpy(r.rows, rows, sizeof(rows));
    r.fp = fp;
    __atomic_store_n(&r.near_bits, nb, __ATOMIC_RELEASE);
}

/* the pose the frame with this (tagged) near plane was drawn from, or with off != 0 the pose of the camera call that
 * many before its, after it when negative (VR_HEAD_LAG_FLAG; the tag's own when that call is not in the ring); false
 * when no turned frame has the tag or the ring has moved on. *cam_seq: the tagged call's number; *pitch: the game
 * camera's pitch the tagged frame's head turn was conjugated by; rows / *fp: the tagged frame's own (never the
 * offset call's) */
static bool vr_cam_lookup(uint32_t near_bits, int32_t off, vr_pose *out, uint32_t *cam_seq, float *pitch, float *rows,
                          bool *fp)
{
    const vr_cam_rec &r = g_vr_cam_ring[near_bits & (VR_CAM_TAGS - 1u)];
    if (__atomic_load_n(&r.near_bits, __ATOMIC_ACQUIRE) != near_bits)
        return false;
    const uint32_t s = r.seq;
    vr_pose p = r.pose;
    const float pt = r.pitch;
    float rw[9];
    memcpy(rw, r.rows, sizeof(rw));
    const bool f = r.fp;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&r.near_bits, __ATOMIC_ACQUIRE) != near_bits)
        return false;
    *cam_seq = s;
    *pitch = pt;
    memcpy(rows, rw, sizeof(rw));
    *fp = f;
    if (off != 0)
    {
        const uint32_t want = s - (uint32_t)off;
        const vr_cam_rec &b = g_vr_cam_ring[want & (VR_CAM_TAGS - 1u)];
        const uint32_t nb = __atomic_load_n(&b.near_bits, __ATOMIC_ACQUIRE);
        const uint32_t bs = b.seq;
        const vr_pose q = b.pose;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (nb == 0u || bs != want || __atomic_load_n(&b.near_bits, __ATOMIC_ACQUIRE) != nb)
            g_vr_cam_off_miss++;
        else
            p = q;
    }
    *out = p;
    return true;
}

/* the turn between two drawn camera frames (rows right, forward, up; world): b's view rays into a's, in the view's
 * axes x right, y up, -z ahead (mvfg head_map's), as M_a^T M_b with M's columns right, up, -forward. False when it
 * is a half turn or more (no rotation to take out: a cut) */
static bool vr_cam_turn_quat(const float *a, const float *b, float q[4])
{
    const float ca[3][3] = {{a[0], a[1], a[2]}, {a[6], a[7], a[8]}, {-a[3], -a[4], -a[5]}};
    const float cb[3][3] = {{b[0], b[1], b[2]}, {b[6], b[7], b[8]}, {-b[3], -b[4], -b[5]}};
    float m[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            m[i * 3 + j] = ca[i][0] * cb[j][0] + ca[i][1] * cb[j][1] + ca[i][2] * cb[j][2];
    const float tr = m[0] + m[4] + m[8];
    if (!(tr > 0.0f))
        return false;
    const float s = sqrtf(tr + 1.0f) * 2.0f; /* 4 w */
    q[0] = (m[7] - m[5]) / s, q[1] = (m[2] - m[6]) / s, q[2] = (m[3] - m[1]) / s, q[3] = 0.25f * s;
    const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++)
        q[i] /= n;
    return true;
}

/* step 3, each VR block before the generator records (loop_label_inline): the pose this block's real frame (B, frame
 * seq) was drawn from, by its near plane's tag, after the last block's (A), and the head's turn between them for the
 * generator (g_fg_head): with it it takes the turn out of the motion, so its frames are drawn from B's
 * pose and Hmd2's reprojection turns them, exactly, as it does a held frame. Interpolated like other motion, a head
 * turn left the motion vectors' halos round everything (owner 2026-12-02: "the same artifacts as turning with the
 * stick, more pronounced"), and they were gone with real frames only. */
static void vr_block_head(uint64_t seq, uint32_t near_bits, uint32_t cam_latest)
{
    static uint32_t s_run = 0; /* blocks in a row with head poses, each the frame after the last */
    g_fg_head.on = false;
    g_vr_turn_on = false;
    if (!g_vr_head_on)
    {
        s_run = 0;
        return;
    }
    vr_pose head;
    uint32_t cs = 0;
    static float s_pitch = 0.0f; /* the last tagged frame's camera pitch (vr_cam_hook) */
    static float s_rows_cur[9], s_rows_prev[9];
    static uint32_t s_rows_run = 0; /* blocks in a row (each the frame after the last) whose frame's rows were found */
    float pitch = s_pitch, rows[9];
    bool fp = false, found = false;
    if (vr_cam_lookup(near_bits, g_vr_head_lag, &head, &cs, &pitch, rows, &fp))
    {
        g_vr_cam_found++;
        found = true;
        g_vr_cam_lag[cam_latest - cs < 3u ? cam_latest - cs : 3u]++;
        s_pitch = pitch;
    }
    else
    { /* a frame the hook did not turn, or its record already reused: the last pose */
        g_vr_cam_missing++;
        head = g_vr_pose_cur;
        memcpy(rows, s_rows_cur, sizeof(rows));
    }
    if (seq != g_vr_pose_seq + 1u)
        s_run = 0;
    const vr_pose a = s_run ? g_vr_pose_cur : head, a2 = s_run >= 2u ? g_vr_pose_prev : a;
    g_vr_pose_prev = a;
    g_vr_pose_cur = head;
    g_vr_pose_seq = seq;
    float ra[9], ra2[9];
    memcpy(ra, s_run ? s_rows_cur : rows, sizeof(ra));
    memcpy(ra2, s_run >= 2u ? s_rows_prev : ra, sizeof(ra2));
    memcpy(s_rows_prev, ra, sizeof(ra));
    memcpy(s_rows_cur, rows, sizeof(rows));
    s_rows_run = !found ? 0u : s_run ? s_rows_run + 1u : 1u;
    s_run++;
    if (s_run < 2u || g_vr_head_raw)
        return;
    /* the drawn frame is the camera's pitch P after the head's turn (vr_cam_hook: C P^T H P), so the image turns by
     * the head's turn conjugated by P: P^-1 (A^-1 B) P, P a turn about the tracker's +x (forward -z up to +y) */
    const float ca[4] = {-a.quat[0], -a.quat[1], -a.quat[2], a.quat[3]};
    const float ca2[4] = {-a2.quat[0], -a2.quat[1], -a2.quat[2], a2.quat[3]};
    float ab[4], aa[4], t[4];
    vr_quat_mul(ca, head.quat, ab); /* rays seen with B's orientation -> A's */
    vr_quat_mul(ca2, a.quat, aa);   /* A's -> A's previous frame's (the VR generator maps A's motion by it) */
    const float hp = 0.5f * pitch, pq[4] = {sinf(hp), 0.0f, 0.0f, cosf(hp)}, pc[4] = {-pq[0], 0.0f, 0.0f, pq[3]};
    vr_quat_mul(ab, pq, t);
    vr_quat_mul(pc, t, g_fg_head.q_ab);
    vr_quat_mul(aa, pq, t);
    vr_quat_mul(pc, t, g_fg_head.q_prev);
    g_fg_head.on = true;
    /* the camera's whole turn instead (VR_TURN_FLAG): B's, A's and A's previous frame's own rows all found */
    const uint32_t tm = g_vr_turn_mode;
    if (tm && s_rows_run >= 3u && (tm >= 2u || fp))
    {
        float qt[4], qp[4];
        const float lim = 0.9689f; /* |w| of a 29 degree turn: more is a cut or a comfort switch */
        if (vr_cam_turn_quat(ra, rows, qt) && vr_cam_turn_quat(ra2, ra, qp) && fabsf(qt[3]) >= lim &&
            fabsf(qp[3]) >= lim)
        {
            memcpy(g_fg_head.q_ab, qt, sizeof(qt));
            memcpy(g_fg_head.q_prev, qp, sizeof(qp));
            g_vr_turn_q[0] = -qt[0], g_vr_turn_q[1] = -qt[1], g_vr_turn_q[2] = -qt[2], g_vr_turn_q[3] = qt[3];
            g_vr_turn_on = true;
            g_vr_turn_blocks++;
            const float ang = 2.0f * acosf(fminf(1.0f, fabsf(qt[3])));
            if (ang > g_vr_turn_max)
                g_vr_turn_max = ang;
        }
        else
            g_vr_turn_big++;
    }
}

/* the stub's target, mid-way through GTA's camera function: keeps every register the call may change (the function
 * holds values in xmm/ymm registers across this point), aligns the stack for the call, runs the replaced
 * instruction and goes on at the site's next one (GAME_BASE + VR_VA_CAM_SITE + 7) */
extern "C" void vr_cam_entry(void);
__asm__(".pushsection .text.vr_cam_entry,\"ax\",@progbits\n"
        ".p2align 4\n"
        ".globl vr_cam_entry\n"
        ".hidden vr_cam_entry\n"
        ".type vr_cam_entry,@function\n"
        "vr_cam_entry:\n"
        "  lea -128(%rsp), %rsp\n"
        "  push %rax\n  push %rcx\n  push %rdx\n  push %rsi\n  push %rdi\n"
        "  push %r8\n  push %r9\n  push %r10\n  push %r11\n"
        "  mov %rsp, %rax\n"
        "  and $-32, %rsp\n"
        "  sub $544, %rsp\n"
        "  mov %rax, 512(%rsp)\n"
        "  vmovdqa %ymm0, 0(%rsp)\n  vmovdqa %ymm1, 32(%rsp)\n  vmovdqa %ymm2, 64(%rsp)\n"
        "  vmovdqa %ymm3, 96(%rsp)\n  vmovdqa %ymm4, 128(%rsp)\n  vmovdqa %ymm5, 160(%rsp)\n"
        "  vmovdqa %ymm6, 192(%rsp)\n  vmovdqa %ymm7, 224(%rsp)\n  vmovdqa %ymm8, 256(%rsp)\n"
        "  vmovdqa %ymm9, 288(%rsp)\n  vmovdqa %ymm10, 320(%rsp)\n  vmovdqa %ymm11, 352(%rsp)\n"
        "  vmovdqa %ymm12, 384(%rsp)\n  vmovdqa %ymm13, 416(%rsp)\n  vmovdqa %ymm14, 448(%rsp)\n"
        "  vmovdqa %ymm15, 480(%rsp)\n"
        "  lea -0xe80(%rbp), %rdi\n"
        "  call vr_cam_hook\n"
        "  vmovdqa 0(%rsp), %ymm0\n  vmovdqa 32(%rsp), %ymm1\n  vmovdqa 64(%rsp), %ymm2\n"
        "  vmovdqa 96(%rsp), %ymm3\n  vmovdqa 128(%rsp), %ymm4\n  vmovdqa 160(%rsp), %ymm5\n"
        "  vmovdqa 192(%rsp), %ymm6\n  vmovdqa 224(%rsp), %ymm7\n  vmovdqa 256(%rsp), %ymm8\n"
        "  vmovdqa 288(%rsp), %ymm9\n  vmovdqa 320(%rsp), %ymm10\n  vmovdqa 352(%rsp), %ymm11\n"
        "  vmovdqa 384(%rsp), %ymm12\n  vmovdqa 416(%rsp), %ymm13\n  vmovdqa 448(%rsp), %ymm14\n"
        "  vmovdqa 480(%rsp), %ymm15\n"
        "  mov 512(%rsp), %rsp\n"
        "  pop %r11\n  pop %r10\n  pop %r9\n  pop %r8\n"
        "  pop %rdi\n  pop %rsi\n  pop %rdx\n  pop %rcx\n  pop %rax\n"
        "  lea 128(%rsp), %rsp\n"
        "  mov 0x258(%rbx), %rax\n"
        "  push $0xe784d3\n"
        "  ret\n"
        ".size vr_cam_entry, .-vr_cam_entry\n"
        ".popsection\n");

/* the look stub's target (step 3c), after the stub ran the 13 replaced bytes: every register kept as for
 * vr_cam_entry, vr_look_hook(rbx = the look-around helper), then on at the site's next instruction */
static_assert(GAME_BASE + VR_VA_LOOK_SITE + VR_LOOK_SITE_LEN == 0x4f97490ull, "vr_look_entry's return address");
extern "C" void vr_look_entry(void);
__asm__(".pushsection .text.vr_look_entry,\"ax\",@progbits\n"
        ".p2align 4\n"
        ".globl vr_look_entry\n"
        ".hidden vr_look_entry\n"
        ".type vr_look_entry,@function\n"
        "vr_look_entry:\n"
        "  lea -128(%rsp), %rsp\n"
        "  push %rax\n  push %rcx\n  push %rdx\n  push %rsi\n  push %rdi\n"
        "  push %r8\n  push %r9\n  push %r10\n  push %r11\n"
        "  mov %rsp, %rax\n"
        "  and $-32, %rsp\n"
        "  sub $544, %rsp\n"
        "  mov %rax, 512(%rsp)\n"
        "  vmovdqa %ymm0, 0(%rsp)\n  vmovdqa %ymm1, 32(%rsp)\n  vmovdqa %ymm2, 64(%rsp)\n"
        "  vmovdqa %ymm3, 96(%rsp)\n  vmovdqa %ymm4, 128(%rsp)\n  vmovdqa %ymm5, 160(%rsp)\n"
        "  vmovdqa %ymm6, 192(%rsp)\n  vmovdqa %ymm7, 224(%rsp)\n  vmovdqa %ymm8, 256(%rsp)\n"
        "  vmovdqa %ymm9, 288(%rsp)\n  vmovdqa %ymm10, 320(%rsp)\n  vmovdqa %ymm11, 352(%rsp)\n"
        "  vmovdqa %ymm12, 384(%rsp)\n  vmovdqa %ymm13, 416(%rsp)\n  vmovdqa %ymm14, 448(%rsp)\n"
        "  vmovdqa %ymm15, 480(%rsp)\n"
        "  mov %rbx, %rdi\n"
        "  call vr_look_hook\n"
        "  vmovdqa 0(%rsp), %ymm0\n  vmovdqa 32(%rsp), %ymm1\n  vmovdqa 64(%rsp), %ymm2\n"
        "  vmovdqa 96(%rsp), %ymm3\n  vmovdqa 128(%rsp), %ymm4\n  vmovdqa 160(%rsp), %ymm5\n"
        "  vmovdqa 192(%rsp), %ymm6\n  vmovdqa 224(%rsp), %ymm7\n  vmovdqa 256(%rsp), %ymm8\n"
        "  vmovdqa 288(%rsp), %ymm9\n  vmovdqa 320(%rsp), %ymm10\n  vmovdqa 352(%rsp), %ymm11\n"
        "  vmovdqa 384(%rsp), %ymm12\n  vmovdqa 416(%rsp), %ymm13\n  vmovdqa 448(%rsp), %ymm14\n"
        "  vmovdqa 480(%rsp), %ymm15\n"
        "  mov 512(%rsp), %rsp\n"
        "  pop %r11\n  pop %r10\n  pop %r9\n  pop %r8\n"
        "  pop %rdi\n  pop %rsi\n  pop %rdx\n  pop %rcx\n  pop %rax\n"
        "  lea 128(%rsp), %rsp\n"
        "  push $0x4f97490\n"
        "  ret\n"
        ".size vr_look_entry, .-vr_look_entry\n"
        ".popsection\n");

/* the VR thread, at each flag poll: the hook's slot holds vr_cam_entry while VR runs, VR_HEAD_OFF_FLAG is absent and the
 * loader put the jump in (VR_VA_CAM_OK); the aim slot holds vr_aim_hook while head tracking is on, VR_HEAD_AIM_FLAG
 * exists and the aim site is in (VR_VA_AIM_OK). Each switch-on takes the head's facing then as straight ahead */
static void vr_head_arm(bool vr_on)
{
    const bool want = vr_on && !sw_on(VR_HEAD_OFF_FLAG);
    const bool hook = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_CAM_OK) == VR_CAM_OK_MAGIC;
    const bool on = want && hook;
    static bool s_told = false, s_aim_told = false;
    if (want && !hook && !s_told)
    {
        s_told = true;
        flog(VR_LOG, "head tracking: asked for, but the loader's camera hook is not in (see ps5-fg-loader.txt)\n");
    }
    const bool want_aim = on && g_vr_aim_want;
    const bool aim_hook = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_AIM_OK) == VR_AIM_OK_MAGIC;
    const bool aim = want_aim && aim_hook;
    if (want_aim && !aim_hook && !s_aim_told)
    {
        s_aim_told = true;
        flog(VR_LOG, "head tracking: aim asked for, but the loader's aim hook is not in (see ps5-fg-loader.txt)\n");
    }
    volatile uint64_t *aim_slot = (volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_AIM_SLOT);
    volatile uint64_t *look_slot = (volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_LOOK_SLOT);
    const bool look_hook = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_LOOK_OK) == VR_LOOK_OK_MAGIC;
    const bool look = aim && g_vr_aim_mode == VR_AIM_LOOK && look_hook;
    static bool s_look_told = false;
    if (aim && g_vr_aim_mode == VR_AIM_LOOK && !look_hook && !s_look_told)
    {
        s_look_told = true;
        flog(VR_LOG, "head tracking: mode 6 asked for, but the loader's look hook is not in: mode 2 instead\n");
    }
    if (!look && g_vr_look_on)
    {
        g_vr_look_on = false;
        g_vr_head_recenter = true; /* the matrices turn again from the facing now */
        flog(VR_LOG, "head tracking: look input off (the game keeps the turn it has; the matrices turn again)\n");
    }
    /* the look hook is in whenever the head is: it keeps the game's auto-centre off in every aim mode */
    static bool s_look_slot = false;
    if (s_look_slot != (on && look_hook))
    {
        s_look_slot = on && look_hook;
        *look_slot = s_look_slot ? (uint64_t)(uintptr_t)&vr_look_entry : 0;
    }
    if (!aim && g_vr_aim_on)
    { /* first: the camera function turns its copy again once the publisher's turn is gone */
        *aim_slot = 0;
        g_vr_aim_on = false;
        flog(VR_LOG, "head tracking: aim off (only the picture turns; aiming stays the game camera's)\n");
    }
    if (on != g_vr_head_on)
    {
        volatile uint64_t *slot = (volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_VA_CAM_SLOT);
        if (on)
        {
            g_vr_head_recenter = true;
            g_vr_head_on = true;
            *slot = (uint64_t)(uintptr_t)&vr_cam_entry;
        }
        else
        {
            g_vr_head_on = false;
            *slot = 0;
        }
        flog(VR_LOG, "head tracking: %s\n",
             on ? "on (the game camera follows the head; the facing now is straight ahead)" : "off");
    }
    if (aim && !g_vr_aim_on)
    {
        g_vr_head_recenter = true;
        g_vr_aim_on = true;
        *aim_slot = (uint64_t)(uintptr_t)&vr_aim_hook;
        flog(VR_LOG, "head tracking: aim on (the camera system's frame turns: aiming follows the head; the facing now "
             "is straight ahead)\n");
    }
    if (look && !g_vr_look_on)
    {
        g_vr_head_recenter = true;
        g_vr_look_on = true;
        flog(VR_LOG, "head tracking: look input on (mode 6: the head's yaw and pitch turn the game's own camera, aim and "
             "weapon; the facing now is straight ahead)\n");
    }
}

static vr_plan vr_plan_block(uint64_t now)
{
    vr_plan p = {};
    const uint64_t b0 = g_vr_last_block, period = NS_TO_TSC(1000000000ull / g_vr_hz);
    g_vr_last_block = now;
    g_vr_block_span_us = b0 && now > b0 && TSC_NS(b0, now) <= 200000000ull ? TSC_NS(b0, now) / 1000u : 0u;
    if (!b0 || now <= b0 || TSC_NS(b0, now) > 200000000ull)
    { /* the first block, or after a pause: the real frame, and the grid starts a period after it */
        g_vr_plan_resets++;
        g_vr_cursor = now + period;
        p.n = 1;
        p.t[0] = 1.0f;
        g_vr_plan_n[1]++;
        return p;
    }
    if (g_vr_cursor <= b0)
        g_vr_cursor = b0 + 1u;
    const double span = (double)(now - b0);
    {   /* a frame a whole number of refreshes long (within 3%: the game held to a rate the refresh divides,
         * vr_output_start): the grid moves onto the real frames - generated ones a refresh apart before the real one,
         * so a real frame shows every block and no second round runs */
        const double k = span / (double)period, kr = floor(k + 0.5);
        if (kr >= 1.0 && kr <= 3.0 && fabs(k - kr) < 0.03 * kr)
        {
            p.n = (uint32_t)kr;
            for (uint32_t i = 0; i < p.n; i++)
                p.t[i] = i + 1u == p.n ? 1.0f : (float)(1.0 - (double)(p.n - 1u - i) * (double)period / span);
            g_vr_cursor = now + period;
            g_vr_plan_locked++;
            g_vr_plan_n[p.n]++;
            return p;
        }
    }
    while (g_vr_cursor <= now && p.n < 3u)
    {
        const float t = (float)((double)(g_vr_cursor - b0) / span);
        p.t[p.n++] = t > 0.97f ? 1.0f : t;
        g_vr_cursor += period;
    }
    if (g_vr_cursor <= now)
    { /* more than 3 grid points in this frame: the rest are dropped */
        g_vr_plan_skips++;
        while (g_vr_cursor <= now)
            g_vr_cursor += period;
    }
    /* the game slower than a third of the refresh (more than 3% over 3 refreshes): the GPU is over its budget, so three
     * generated frames would need a second round (+1.55 ms a block at 1.40) and keep it there - the game never got back
     * to its locked rate (console 2026-12-06: 36 of 90 flips; 90 of 90 whenever it fell back into the lock). The third
     * grid point is dropped instead (the headset repeats a frame), and the time saved lets the lock come back */
    if (p.n == 3u && p.t[2] < 1.0f && span > 3.09 * (double)period)
    {
        p.n = 2u;
        g_vr_plan_shed++;
    }
    g_vr_plan_n[p.n]++;
    return p;
}

/* the next frame's number (g_vr_block_pc: this block's push constants, by vr_stereo_push) */
static uint64_t g_vr_next_frame = 0;

/* the worker, in the generator's block after its round (has_gens), VR mode on: the window's size, the head pose the
 * block's pairs are drawn from, and their push constants. True when the pairs can be recorded. Always eye pairs
 * while mvfg runs: with no baseline (flat) the pair is the same picture twice (k = 0), which keeps the 10-bit unpack
 * in one place - the TV buffers, registered as RGBA8, would show packed 2:10:10:10 words as rainbow colours. */
/* step 3: the pose is vr_block_head's, looked up before the generator recorded */
static volatile float g_vr_roll_last = 0.0f; /* the baseline's roll in the last block (radians, + = tilted left), for the log */
static bool vr_record_begin(uint64_t seq)
{
    const float ipd = g_vr_ipd_mm;
    if (!vr_active())
        return false;
    { /* THE VIEW: first person is [ctrl + 0x98] == 2 - but aiming down the sights reads 0 there (console 2026-12-11,
       * read live: 2 -> 0 on L2), as third person does (the First person patch's toggle writes 0). So while L2 is held
       * (and 1 s after, while the game settles back) the view is the one before it was pressed. Aiming in first person
       * on foot (not seated: L2 brakes there) turns on the aim field of view, the aiming eye and the pull-back */
        static bool s_hip_fp = false;
        static uint64_t s_l2_tsc = 0;
        const uint64_t now = tsc();
        const uint64_t vc = vr_fp_ctrl();
        const int32_t v = vc ? *(volatile int32_t *)(uintptr_t)(vc + 0x98u) : -1;
        const bool l2 = now < __atomic_load_n(&g_vr_ads_until, __ATOMIC_RELAXED);
        if (l2)
            s_l2_tsc = now;
        const bool l2_recent = s_l2_tsc && TSC_NS(s_l2_tsc, now) < 1000000000ull;
        if (v != 0 || !l2_recent)
            s_hip_fp = v == 2;
        g_vr_view_fp = v == 2 || (v == 0 && s_hip_fp && l2_recent);
        g_vr_aim_ok = l2 && g_vr_view_fp && !vr_seated() && !g_vr_paused;
        /* Aim zoom off: the view kept while aiming and for 1.5 s after - the game's view is still its aiming one at
         * the release and widens back over ~0.8 s; without the hold it snapped to the patch's floor (70) and widened
         * back, a zoom in and out at every release (read live 2026-12-06) */
        static uint64_t s_aim_end = 0;
        if (g_vr_aim_ok)
            s_aim_end = now;
        const bool keep = !g_vr_aim_zoom && g_vr_view_fp && !vr_seated() && !g_vr_paused && s_aim_end &&
                          TSC_NS(s_aim_end, now) < 1500000000ull;
        const float aim_fov = g_vr_aim_ok && g_vr_aim_zoom ? g_vr_aim_fov : keep ? g_vr_aim_keep_deg : 0.0f;
        *(volatile float *)(uintptr_t)(GAME_BASE + VR_VA_FOV_AIM) = aim_fov; /* the FOV patch's wrapper reads it */
    }
    /* `auto`: the window spans the game camera's own field of view, so everything shows at its true angular size
     * (the upscaler's input +0x48, FSR2's vertical field of view, radians; 16:9) */
    float tw = g_vr_tan;
    float vfov = g_fg_block_vfov;
    /* a scope in first person (VR_SCOPE_FLAG): its narrow field of view magnified in a window of the unzoomed size,
     * flat (pc.k below) */
    /* the unzoomed size: the FOV patch writes 0 there while aiming (the view state 0), so the last one before it */
    static float s_unzoomed = 0.0f;
    const float u_now = *(volatile float *)(uintptr_t)(GAME_BASE + VR_VA_FOV_UNZOOMED) * 0.017453293f;
    if (u_now > 0.5f && u_now < 3.0f)
        s_unzoomed = u_now;
    const float u = s_unzoomed;
    const bool scoped = g_vr_scope && g_vr_view_fp && vfov > 0.01f && vfov < VR_SCOPE_FOV_DEG * 0.017453293f &&
                        u * VR_SCOPE_SCALE > vfov && u < 3.0f;
    {
        static bool s_scoped = false;
        if (scoped != s_scoped)
        {
            s_scoped = scoped;
            if (scoped)
                dlog(VR_LOG, "scope: the game's field of view %.1f degrees tall - flat, magnified x%.1f\n",
                     (double)(vfov * 57.29578f), (double)(u * VR_SCOPE_SCALE / vfov));
            else
                dlog(VR_LOG, "scope: off\n");
        }
    }
    if (g_vr_view_fp && !g_vr_aim_ok && !scoped && vfov > 0.5f && vfov < 2.4f)
        g_vr_aim_keep_deg = vfov * 57.29578f; /* aiming keeps it (VR_AIM_ZOOM_FLAG off) */
    if (scoped)
        vfov = u * VR_SCOPE_SCALE;
    else if (g_vr_aim_zoom)
    { /* aim zoom (VR_AIM_ZOOM_FLAG): the window's size from before L2, while held and until the game's view is back to
       * it after (1.5 s at most) */
        static float s_win = 0.0f;
        static uint64_t s_aim_tsc = 0;
        const uint64_t t = tsc();
        if (g_vr_aim_ok)
            s_aim_tsc = t;
        const bool held = g_vr_view_fp && s_aim_tsc && TSC_NS(s_aim_tsc, t) < 1500000000ull;
        if (held && s_win > vfov && s_win < 3.0f)
            vfov = s_win;
        else if (!g_vr_aim_ok)
            s_win = vfov;
    }
    if (g_vr_tan_auto && vfov > 0.2f && vfov < 3.0f)
    {
        tw = fminf(3.0f, tanf(0.5f * vfov) * (16.0f / 9.0f) * g_vr_tan_scale);
        g_vr_tan = tw;
        static float s_logged_tw = 0.0f;
        static uint32_t s_logs = 0;
        if (fabsf(tw - s_logged_tw) > 0.01f * tw && s_logs < 40)
        {
            s_logs++;
            s_logged_tw = tw;
            dlog(VR_LOG, "window: auto, the game's field of view %.1f degrees tall -> half-width tangent %.3f (%.0f "
                 "degrees wide)\n", (double)(vfov * 57.29578f), (double)tw,
                 (double)(2.0f * atanf(tw) * 57.29578f));
        }
    }
    {
        /* PAUSED: no new frames for VR_MENU_ENTER blocks, or the game's clock (VR_CAM_TIME_MS) stopped for 0.25 s -
         * GTA's settings pages draw the world again behind the menu, and new frames alone turned head tracking and
         * the depth back on there (owner 2026-12-11); while the clock stands still it stays paused. Or GTA's menu
         * flag (byte 0xadb71ac bit 2, 01.002.001: lowbit's viradio research, credited by VI-Patch - the radio's, and
         * up as well for the L1 loadout and the pause menu, console 2026-12-11): the loadout runs on in slow motion,
         * and in 3D at full size, head-tracked, it was "very large" and its parts doubled */
        static uint32_t s_still = 0, s_moving = 0, s_gt = 0;
        static uint64_t s_gt_tsc = 0;
        const bool still = g_fg_zero_run >= FG_STALE_RUN;
        s_still = still ? s_still + 1u : 0u;
        s_moving = still ? 0u : s_moving + 1u;
        const uint32_t gt = *(volatile uint32_t *)(uintptr_t)VR_CAM_TIME_MS;
        const uint64_t nt = tsc();
        if (gt != s_gt || !s_gt_tsc)
            s_gt = gt, s_gt_tsc = nt;
        const bool clock_stopped = TSC_NS(s_gt_tsc, nt) > 250000000ull;
        const bool wheel = (*(volatile uint8_t *)(uintptr_t)(GAME_BASE + 0xadb71acull) & 4u) != 0u;
        const bool paused = wheel || (g_vr_paused ? s_moving < VR_MENU_LEAVE || clock_stopped
                                                  : s_still >= VR_MENU_ENTER || clock_stopped);
        if (paused != g_vr_paused)
        {
            g_vr_paused = paused;
            g_vr_win_place = paused;
            dlog(VR_LOG, "window: %s\n",
                 paused ? (wheel           ? "a wheel or menu (the game's menu flag): flat, smaller, fixed where you looked"
                           : clock_stopped ? "paused (the game's clock stopped): flat, smaller, fixed where you looked"
                                           : "a paused menu (no new frames): flat, smaller, fixed where you looked")
                        : "new frames again: depth, head tracking and its usual size");
        }
        if (paused && g_vr_menu_scale < 0.999f)
            tw *= g_vr_menu_scale; /* this block's only: g_vr_tan keeps the usual size */
    }
    /* the head pose the pairs are drawn from (and submitted with). Step 3: the pose GTA drew this block's real frame
     * from (its near plane's tag, vr_cam_hook), and the window is that view. Else, and while paused (the menu stays
     * in the room, not on the face - owner 2026-12-11): the pose about when they show, the window turning after it,
     * first placed where the head faces */
    vr_pose head;
    const bool head_cam = g_vr_head_on && !g_vr_paused;
    if (head_cam)
        head = g_vr_pose_cur;
    else
    {
        if (vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &head))
        {
            if (g_vr_win_place)
            { /* the facing now (-Z turned by the head's rotation), as vr_window_follow reads it */
                const float *q = head.quat;
                const float fx = -2.0f * (q[0] * q[2] + q[3] * q[1]), fy = 2.0f * (q[3] * q[0] - q[1] * q[2]);
                const float fz = 2.0f * (q[0] * q[0] + q[1] * q[1]) - 1.0f;
                g_vr_win_yaw = atan2f(-fx, -fz);
                g_vr_win_pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fy)));
                g_vr_win_place = false;
            }
            vr_window_follow(head.quat, tw);
        }
        else
        { /* none: drawn from the window's facing, the reprojection turns it (step 1's way) */
            memset(&head, 0, sizeof(head));
            vr_window_quat(head.quat);
        }
        g_vr_pose_prev = head; /* every pair this one: the window turns in the shader */
        g_vr_pose_cur = head;
    }
    vr_stereo_push pc = {};
    pc.seq = (uint32_t)seq;
    /* the depth's active size: the generator's live render size for this frame (the motion descriptor's; a 720p or
     * 1080p game fills only the top left of the FG_RW x FG_RH buffers - console 2026-12-08: at 720p most of the
     * picture showed flat and the stereo sat in a box at the top left) */
    const bool live = g_fg_round.seq == seq;
    pc.rw = live ? g_fg_round.rw : FG_RW;
    pc.rh = live ? g_fg_round.rh : FG_RH;
    pc.sx = (float)FG_OW / (float)pc.rw;
    pc.sy = (float)FG_OH / (float)pc.rh;
    pc.near_z = g_fg_block_near;
    /* an eye's focal length in eye pixels (eye_w across the window's 2 x tangent) x the baseline in metres; an eye
     * pixel is window / eye_w wide (half a 4K pixel at scale 1) */
    pc.k = ipd > 0.0f && !g_vr_paused && !scoped ? (float)(g_vr_eye_w / 2u) / tw * (ipd * 0.001f) : 0.0f;
    /* the largest disparity is in eye pixels of the scale-1 eye (1920 wide): the same angle at any eye scale */
    pc.cap = g_vr_cap * (float)g_vr_eye_w / 1920.0f;
    pc.flags = (g_fg_hdr ? 1u : 0u) | (g_fg_hud_mask ? 2u : 0u) | (g_vr_10bit ? 4u : 0u) | (g_vr_fill_mirror ? 8u : 0u) |
               (g_vr_fine ? 16u : 0u) | (g_fg_block_classic ? 0u : 32u) | (g_vr_fovea_show ? 128u : 0u) |
               /* the banner, the menu panel or the gaze ring shows: only then does each pixel look them up */
               ((g_vr_say && __atomic_load_n(&g_vr_say[0], __ATOMIC_ACQUIRE)) ||
                        (g_vr_panel && (__atomic_load_n(&g_vr_panel[0], __ATOMIC_ACQUIRE) ||
                                        __atomic_load_n(&g_vr_panel[7], __ATOMIC_ACQUIRE)))
                    ? 64u
                    : 0u) |
               ((uint32_t)((g_vr_gamma - 1.0f) * 100.0f + 0.5f) << 8) |
               ((uint32_t)(g_vr_warp * 100.0f + 0.5f) << 16) | ((uint32_t)(g_vr_edge_fade * 10.0f + 0.5f) << 24);
    pc.tw = tw;
    pc.fov[0] = g_vr_fov[0];
    pc.fov[1] = g_vr_fov[1];
    pc.fov[2] = g_vr_fov[0]; /* the right eye's temple is on its image's right */
    pc.fov[3] = g_vr_fov[1]; /* and its nose on the left */
    pc.fov[4] = g_vr_fov[2];
    pc.fov[5] = g_vr_fov[3];
    pc.sharp = g_vr_sharp;
    pc.white = g_vr_white;
    vr_ui_take(); /* a new UI-layer descriptor, installed here on the recording thread (vr_ui_poll) */
    /* the HUD pulled in: not while paused - the pause menu's layer is see-through over the world GTA draws again
     * behind it, so vrstereo.comp's ui_menu (opaque at 3 of 8 points) missed it and its side strips were drawn again
     * inside the view, the menu's lists twice (owner 2026-12-11); the map is opaque and ui_menu still covers it */
    pc.stab = (g_fg_stab_seq == seq ? 1u : 0u) | (g_vr_hud && g_vr_ui_mapped && !g_vr_paused ? 2u : 0u) |
              (g_vr_hud_pull << 8);
    { /* the aiming eye (VR_AIM_EYE_FLAG): pc.stab bits 2-7, signed, +31 = all of the disparity in the left eye (the
       * right one sees the frame as drawn), -31 the reverse; eased over VR_AIM_EYE_EASE_NS. Not bits 16-31: tilt
       * stereo's roll is there (below), and sharing them made the picture jump side to side (console 2026-12-11) */
        static float s_bias = 0.0f;
        static uint64_t s_t = 0;
        static int s_said = 0;
        const uint64_t now = tsc();
        const int eye = g_vr_aim_eye;
        const bool aiming = eye != 0 && g_vr_aim_ok;
        const float target = aiming ? (float)eye : 0.0f;
        const float step = s_t ? (float)TSC_NS(s_t, now) / (float)VR_AIM_EYE_EASE_NS : 1.0f;
        s_t = now;
        s_bias = target > s_bias ? fminf(target, s_bias + step) : fmaxf(target, s_bias - step);
        pc.stab |= ((uint32_t)(int32_t)lrintf(s_bias * 31.0f) & 0x3fu) << 2;
        const int said = aiming ? eye : 0;
        if (said != s_said)
        {
            s_said = said;
            dlog(VR_LOG, "aim eye: %s\n", said > 0 ? "aiming - the right eye sees the sights" : said < 0 ? "aiming - the left eye sees the sights" : "both eyes again");
        }
    }
    { /* the vehicle's class when it changes (a new two-wheel class shows here: vr_two_wheels) */
        static uint64_t s_veh = 0;
        const uint64_t veh = vr_vehicle();
        if (veh != s_veh)
        {
            s_veh = veh;
            if (veh >= 0x100000000ull && veh < 0x80000000000ull)
            {
                const uint64_t model = *(volatile uint64_t *)(uintptr_t)(veh + 0x20u);
                const uint64_t hash =
                    model >= 0x100000000ull && model < 0x80000000000ull ? *(volatile uint64_t *)(uintptr_t)(model + 0x60u) : 0;
                dlog(VR_LOG, "vehicle: class %#llx, model %016llx%s\n",
                     (unsigned long long)(*(volatile uint64_t *)(uintptr_t)veh - GAME_BASE), (unsigned long long)hash,
                     vr_two_wheels(veh)       ? " - two wheels: the eyes raised in first person"
                     : hotas_kind(veh) == 1 ? " - a helicopter: no pitch hold, no forced-camera switch; the seat switches to first person"
                     : hotas_kind(veh) == 2 ? " - a plane: no pitch hold, no forced-camera switch; the seat switches to first person"
                                            : "");
            }
            else
                dlog(VR_LOG, "vehicle: none\n");
        }
    }
    pc.eye_geom = (g_vr_eye_w / 32u) | ((g_vr_eye_h / 8u) << 10) | ((g_vr_guard / 32u) << 20) | (g_vr_band << 29); /* guard / 32 < 128 */
    if (head_cam)
    { /* the window is the view drawn: no turn */
        for (int i = 0; i < 9; i++)
            pc.rot[i] = i % 4 == 0 ? 1.0f : 0.0f;
    }
    else
    { /* head to window: the window's rotation transposed, after the head's */
        float wq[4], rw[9], rh[9];
        vr_window_quat(wq);
        vr_quat_matrix(wq, rw);
        vr_quat_matrix(head.quat, rh);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                pc.rot[i * 3 + j] = rw[0 * 3 + i] * rh[0 * 3 + j] + rw[1 * 3 + i] * rh[1 * 3 + j] + rw[2 * 3 + i] * rh[2 * 3 + j];
    }
    { /* the eyes' baseline (vrstereo.comp baseline()): the head's roll about the view, from the window to the head when
       * the pair shows, its x axis in the window's (pc.rot's first column); in head_cam mode the window is the render
       * pose and Hmd2 turns its image by the rest */
        float rel[9];
        memcpy(rel, pc.rot, sizeof(rel));
        vr_pose now;
        if (head_cam && vr_head_pose(sceKernelGetProcessTime() + VR_RENDER_AHEAD_US, &now))
        {
            float rr[9], rn[9];
            vr_quat_matrix(head.quat, rr);
            vr_quat_matrix(now.quat, rn);
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++)
                    rel[i * 3 + j] = rr[0 * 3 + i] * rn[0 * 3 + j] + rr[1 * 3 + i] * rn[1 * 3 + j] + rr[2 * 3 + i] * rn[2 * 3 + j];
        }
        const float roll = g_vr_tilt && (rel[0] != 0.0f || rel[3] != 0.0f) ? atan2f(rel[3], rel[0]) : 0.0f;
        g_vr_roll_last = roll;
        pc.stab |= (uint32_t)(int32_t)fmaxf(-32767.0f, fminf(32767.0f, roundf(roll * (32768.0f / 3.14159265f)))) << 16;
    }
    g_vr_block_pc = pc;
    g_vr_stereo_blocks++;
    return true;
}

/* the eye pass's marks carry their pair's tag (vrstereo.comp), 1 .. VR_LAND_TAGS, so they are not cleared after every
 * pair (a 65 MB write a pair at eye scale 1.40). atomicMax keeps the larger tag, so none may outlast the wrap: the last
 * VR_LAND_CLEAR_RUN pairs before it clear the marks after their warp (a run: a whole block can be missed on the GPU),
 * and the first ones before their marks (the buffer starts as it was allocated) */
#define VR_LAND_TAGS 65535u
#define VR_LAND_CLEAR_RUN 16u
static uint32_t vr_land_tag(uint64_t frame)
{
    return (uint32_t)(frame % VR_LAND_TAGS) + 1u;
}

/* one dispatch of the eye pass: its phase (with the pair's tag) into the push constants; the block stage it ends */
static void vr_pair_phase(VkCommandBuffer cmd, vr_stereo_push &pc, uint32_t phase, uint32_t gx, uint32_t gy,
                          blk_kind kind)
{
    pc.phase = phase;
    vkCmdPushConstants(cmd, g_vr_st_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, gx, gy, 1);
    g_blk_dispatches++;
    blk_stage(kind);
}

/* the next frame's eye pair, into its slot (frame % VR_EYES): from generated frame `gen` (its output image and
 * per-time depth: read before the generator's next round overwrites them), or the real frame (gen < 0: its ring
 * image and the dilated snapshot), at content time t (1 = the real frame). Its number; its render pose is the
 * block's at t (g_vr_frame_pose): B's when the generator kept B's head orientation (vr_block_head). */
static void sense_hands_fill(uint32_t *w, const vr_pose &render, uint64_t at_us); /* sense.inc: this pair's view */
static uint64_t vr_record_pair(VkCommandBuffer cmd, uint32_t target, int gen, float t)
{
    const uint64_t frame = g_vr_next_frame++;
    /* with the camera's turn taken out (vr_block_head), a generated frame shows the camera's orientation at t: the
     * window turned back from B's by the turn's share still to come, and its render pose the head's at t, so Hmd2
     * corrects only from there */
    const bool turn = g_vr_turn_on && g_fg_head.applied && !g_vr_paused;
    g_vr_frame_pose[frame & 7u] =
        g_fg_head.applied && !turn ? g_vr_pose_cur : vr_pose_lerp(g_vr_pose_prev, g_vr_pose_cur, t);
    vr_stereo_push pc = g_vr_block_pc;
    VkDescriptorSet set = gen >= 0 ? g_vr_st_gen[gen][target & 1u] : g_vr_st_real[g_fg_block_count % 3];
    pc.slot = (uint32_t)(frame % VR_EYES);
    if (g_vr_hands)
    { /* the controllers, in this pair's render pose's frame, where they are when it shows: the pairs show a refresh
       * apart, the real frame (t = 1) last, so a pair at t shows (1 - t) of the block's span before it */
        uint32_t *const hw = g_vr_hands + pc.slot * VR_HANDS_SLOT_WORDS;
        const float early = gen >= 0 ? 1.0f - t : 0.0f;
        sense_hands_fill(hw, g_vr_frame_pose[frame & 7u],
                         sceKernelGetProcessTime() + VR_RENDER_AHEAD_US - (uint64_t)(early * (float)g_vr_block_span_us));
        ps5vk_flush_cpu_cache(hw, VR_HANDS_SLOT_WORDS * 4u);
    }
    pc.tg = gen >= 0 ? t : 1.0f;
    const uint32_t turned = turn && gen >= 0 && t < 1.0f ? 16u : 0u; /* vrstereo.comp: the window's turned edges */
    const uint32_t guide = g_vr_edge_guide ? 32u : 0u;               /* vrstereo.comp disparity: edge-guided depth */
    if (turned)
    {
        vr_pose id = {}, tq = {};
        id.quat[3] = 1.0f;
        memcpy(tq.quat, g_vr_turn_q, sizeof(tq.quat));
        vr_quat_matrix(vr_pose_lerp(id, tq, 1.0f - t).quat, pc.rot);
    }
    pc.eye_geom |= vrgapaa_begin(cmd, pc.slot, pc.eye_geom); /* Gap AA / Gap rows: its marks (binds its own pipeline) */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vr_st_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vr_st_layout, 0, 1, &set, 0, nullptr);
    /* the marks are this frame's by their tag: written (one thread per depth texel), read by the warp */
    const uint32_t tag = vr_land_tag(frame), eye_gx = (2u * g_vr_eye_w) / 8u, eye_gy = g_vr_eye_h / 8u;
    if (frame < VR_LAND_CLEAR_RUN)
        vr_pair_phase(cmd, pc, 2u | (tag << 16), eye_gx, eye_gy, BLK_CLEAR);
    /* the mark pass: UI over the world in front while the UI layer is mapped (vrstereo.comp ui_disparity) */
    const uint32_t ui_front = g_vr_ui_depth && g_vr_ui_mapped && !g_vr_paused ? 64u : 0u;
    vr_pair_phase(cmd, pc, 0u | ui_front | (tag << 16), (pc.rw + 7u) / 8u, (pc.rh + 7u) / 8u, BLK_MARK);
    const uint32_t show = (g_vr_ui_show && g_vr_ui_mapped ? 128u : 0u) | /* vrstereo.comp: the UI tinted green */
                          (g_vr_fill << 8) | (g_vr_edges << 11) |          /* the gap fill, its edges */
                          g_vrhist_phase;                                    /* the history fill (vrhist.inc) */
    vr_pair_phase(cmd, pc, 1u | turned | guide | show | (tag << 16), eye_gx, eye_gy, BLK_PAIR); /* the eye images; the bands are black already */
    /* the periphery's 2x2 blocks, a thread each, when the say header's fovea word is on (vrstereo.comp main). Always
     * dispatched: the word and g_vr_foveate_deg change apart, and without it phase 1 would leave those blocks unwritten.
     * Off: a quarter grid of threads that end at once */
    vr_pair_phase(cmd, pc, 3u | turned | guide | show | (tag << 16), (g_vr_eye_w + 7u) / 8u, ((g_vr_eye_h + 1u) / 2u + 7u) / 8u, BLK_PAIR);
    if (tag > VR_LAND_TAGS - VR_LAND_CLEAR_RUN)
        vr_pair_phase(cmd, pc, 2u | (tag << 16), eye_gx, eye_gy, BLK_CLEAR);
    vrgapaa_end(cmd, pc.slot, pc.eye_geom, pc.flags); /* the gaps' ends smoothed, its marks cleared (after the eye pass) */
    if (gen < 0) /* the replay capture (vrcap.inc), only while armed: this pair's inputs and push constants */
        vrcap_record(cmd, pc, ui_front | (tag << 16), 1u | turned | guide | show | (tag << 16));
    return frame;
}

/* the lowest segment of sysmodule `id`, if it is `file` and the anchor text sits in one of its readable segments */
static uintptr_t vr_module_base(uint32_t id, const char *file, uint32_t anchor, const char *text)
{
    int32_t h = -1;
    const int32_t hrc = sceSysmoduleGetModuleHandleInternal(id, &h);
    vr_module_info mi;
    memset(&mi, 0, sizeof(mi));
    mi.size = sizeof(mi);
    const int32_t irc = hrc == 0 ? sceKernelGetModuleInfo(h, &mi) : -1;
    uintptr_t base = 0;
    bool ok = false;
    if (irc == 0 && strcmp(mi.name, file) == 0)
    {
        for (uint32_t s = 0; s < mi.nseg && s < 4; s++)
            if (!base || mi.seg[s].addr < base)
                base = (uintptr_t)mi.seg[s].addr;
        const uintptr_t want = base + anchor;
        const size_t len = strlen(text) + 1;
        for (uint32_t s = 0; s < mi.nseg && s < 4; s++)
        {
            const uintptr_t lo = (uintptr_t)mi.seg[s].addr, hi = lo + mi.seg[s].size;
            if (want >= lo && want + len <= hi && (mi.seg[s].prot & 1))
                ok = memcmp((const void *)want, text, len) == 0;
        }
    }
    flog(VR_LOG, "sysmodule 0x%x: handle rc 0x%08x h 0x%x, info rc 0x%08x name %.64s base %p -> anchor %s\n", id,
         (unsigned)hrc, (unsigned)h, (unsigned)irc, mi.name, (void *)base, ok ? "ok" : "NOT FOUND");
    return ok ? base : 0;
}

/* direct memory for the VR runtime (HLA's direct_alloc), zeroed */
static void *vr_alloc(uint64_t size, uint64_t align)
{
    size = (size + 0xffffu) & ~UINT64_C(0xffff);
    if (align < 0x10000)
        align = 0x10000;
    int64_t phys = -1;
    void *va = nullptr;
    const int32_t arc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, align, 12, &phys);
    const int32_t mrc = arc == 0 ? sceKernelMapDirectMemory(&va, size, 0x33, 0, phys, align) : -1;
    flog(VR_LOG, "alloc %llu MiB align 0x%llx: alloc 0x%08x map 0x%08x at %p\n", (unsigned long long)(size >> 20),
         (unsigned long long)align, (unsigned)arc, (unsigned)mrc, va);
    if (arc != 0 || mrc != 0 || !va)
        return nullptr;
    memset(va, 0, size);
    ps5vk_flush_cpu_cache(va, size);
    return va;
}

/* a system notification from inside the game (as the loader's notify, ps5fg.c): for what the headset cannot show */
struct vr_notify_request
{
    char useless1[45];
    char message[3075];
};
extern "C" int sceKernelSendNotificationRequest(int, vr_notify_request *, size_t, int);
static void vr_notify(const char *msg)
{
    static vr_notify_request req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg);
    (void)sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static bool vr_bind(void)
{
    if (g_vr.hmd2_base && g_vr.trk_base)
        return true;
    const int32_t r1 = sceSysmoduleLoadModule(0x12a);
    const int32_t r2 = sceSysmoduleLoadModule(0x12b);
    const uintptr_t hb = vr_module_base(0x12a, "libSceHmd2.sprx", HMD2_ANCHOR, HMD2_ANCHOR_TEXT);
    const uintptr_t tb = vr_module_base(0x12b, "libSceVrTracker2.sprx", TRK_ANCHOR, TRK_ANCHOR_TEXT);
    flog(VR_LOG, "load Hmd2 0x%08x VrTracker2 0x%08x; bases %p %p (anchors checked)\n", (unsigned)r1, (unsigned)r2,
         (void *)hb, (void *)tb);
    if (!hb || !tb)
    {
        /* another firmware's headset libraries (every address below is 13.60's): VR stays off, and without a word the
         * headset just shows the TV picture in its cinematic mode, which looks like VIVR did not load (2026-12-07) */
        static bool s_said = false;
        if (!s_said)
        {
            s_said = true;
            flog(VR_LOG, "VR: the headset libraries are not 13.60's (anchor %s) - VR stays off\n",
                 !hb ? "of libSceHmd2" : "of libSceVrTracker2");
            vr_notify("VIVR: VR could not start.\nThis system software's PS VR2 libraries are not the ones VIVR knows "
                      "(VR needs 13.60). The game stays on the TV.");
        }
        return false;
    }
    g_vr.init = (int (*)(const void *))(hb + HMD2_INITIALIZE);
    g_vr.open = (int (*)(int32_t, int32_t, int32_t, const void *))(hb + HMD2_OPEN);
    g_vr.get_fov = (int (*)(float *))(hb + HMD2_GET_FOV);
    g_vr.rep_qbuf = (vr_size_align (*)(void))(hb + HMD2_REP_QUERY_BUFFER);
    g_vr.rep_qdisp = (vr_size_align (*)(void))(hb + HMD2_REP_QUERY_DISPLAY);
    g_vr.rep_init = (int (*)(const void *, const void *))(hb + HMD2_REP_INITIALIZE);
    g_vr.rep_enable = (int (*)(uint64_t))(hb + HMD2_REP_ENABLE);
    g_vr.rep_disable = (int (*)(void))(hb + HMD2_REP_DISABLE);
    g_vr.rep_begin = (int (*)(uint64_t))(hb + HMD2_REP_BEGIN);
    g_vr.rep_predict = (int (*)(uint64_t, uint64_t *))(hb + HMD2_REP_PREDICT);
    g_vr.rep_set_param = (int (*)(uint32_t, uint64_t, const void *, const void *))(hb + HMD2_REP_SET_PARAM);
    g_vr.device_start = (int (*)(uint64_t, uint64_t))(hb + HMD2_DEVICE_START);
    g_vr.gaze_start = (int (*)(void))(hb + HMD2_GAZE_START);
    g_vr.gaze_stop = (int (*)(void))(hb + HMD2_GAZE_STOP);
    g_vr.gaze_result = (int (*)(const vr_gaze_param *, vr_gaze_result *))(hb + HMD2_GAZE_RESULT);
    g_vr.trk_query = (int (*)(const void *, void *))(tb + TRK_QUERY_MEMORY);
    g_vr.trk_init = (int (*)(const void *))(tb + TRK_INITIALIZE);
    g_vr.trk_register = (int (*)(int32_t, int32_t))(tb + TRK_REGISTER_DEVICE);
    g_vr.trk_result = (int (*)(const void *, void *))(tb + TRK_GET_RESULT);
    g_vr.hmd2_base = hb;
    g_vr.trk_base = tb;
    return true;
}

/* Hmd2 open; tracker + reprojection. Returns the new state. */
static int vr_init(void)
{
    if (!vr_bind())
        return VR_FAILED;
    uint8_t initp[16];
    memset(initp, 0, sizeof(initp));
    const int irc = g_vr.init(initp); /* 0x8a720001 = already initialised (a retry after no headset) */
    if (irc != 0 && irc != (int)0x8a720001)
    {
        flog(VR_LOG, "sceHmd2Initialize 0x%08x (0x8a72001f: the title is not a VR app - appinfo.db attribute3)\n",
             (unsigned)irc);
        return VR_FAILED;
    }
    float fov[16];
    memset(fov, 0, sizeof(fov));
    const int frc = g_vr.get_fov(fov);
    if (frc == 0 && fov[0] > 0.5f && fov[1] > 0.5f && fov[2] > 0.5f && fov[3] > 0.5f)
        memcpy(g_vr_fov, fov, sizeof(g_vr_fov));
    int32_t user = -1;
    const int32_t urc = sceUserServiceGetForegroundUser(&user);
    int hmd = g_vr.open(user, 0, 0, nullptr);
    if (hmd == VR_NO_DEVICE && *(volatile int32_t *)(g_vr.hmd2_base + HMD2_CMD_FD) == -1)
    {
        /* Hmd2 was loaded before the headset came up: its module start opens the devices only once */
        const int drc = g_vr.device_start(0, 0);
        g_vr_device_restarts++;
        hmd = g_vr.open(user, 0, 0, nullptr);
        flog(VR_LOG, "Hmd2 devices were closed: device start 0x%08x, cmd fd %d, open again 0x%08x\n", (unsigned)drc,
             *(volatile int32_t *)(g_vr.hmd2_base + HMD2_CMD_FD), (unsigned)hmd);
    }
    g_vr.hmd = hmd;
    flog(VR_LOG, "init 0x%08x fov 0x%08x (%.3f %.3f %.3f %.3f) user 0x%08x (rc 0x%08x) open 0x%08x\n", (unsigned)irc,
         (unsigned)frc, (double)fov[0], (double)fov[1], (double)fov[2], (double)fov[3], (unsigned)user, (unsigned)urc,
         (unsigned)hmd);
    if (hmd < 0)
        return VR_IDLE; /* no headset (yet): tried again while the flag exists */

    /* the tracker */
    uint32_t qparam[8], qout[8];
    memset(qparam, 0, sizeof(qparam));
    memset(qout, 0, sizeof(qout));
    qparam[0] = 0x20;
    const int qrc = g_vr.trk_query(qparam, qout);
    void *twork = qrc == 0 ? vr_alloc(qout[1], qout[2]) : nullptr;
    int trc = -1, rrc = -1;
    if (twork)
    {
        uint8_t ip[0x48];
        memset(ip, 0, sizeof(ip));
        *(uint32_t *)(ip + 0x00) = 0x48;
        const int32_t prio = (int32_t)vr_read_number(VR_PRIO_FLAG, (float)VR_PRIO_DEFAULT, 256.0f, 767.0f);
        flog(VR_LOG, "tracker: its threads at priority %d\n", (int)prio);
        *(int32_t *)(ip + 0x08) = prio;
        *(int32_t *)(ip + 0x0c) = prio;
        *(uint64_t *)(ip + 0x10) = 0x1f00;
        *(uint64_t *)(ip + 0x18) = 0x1f00;
        *(void **)(ip + 0x20) = twork;
        *(uint32_t *)(ip + 0x28) = qout[1];
        *(uint32_t *)(ip + 0x2c) = qout[2];
        trc = g_vr.trk_init(ip);
        if (trc == 0)
            rrc = g_vr.trk_register(0, hmd);
    }
    flog(VR_LOG, "tracker: query 0x%08x (%u bytes, align 0x%x) init 0x%08x register 0x%08x\n", (unsigned)qrc, qout[1],
         qout[2], (unsigned)trc, (unsigned)rrc);
    if (trc != 0 || rrc != 0)
        return VR_FAILED;

    /* the reprojection */
    const vr_size_align wb = g_vr.rep_qbuf(), db = g_vr.rep_qdisp();
    void *const work = vr_alloc(wb.size, wb.align);
    void *const disp = work ? vr_alloc(db.size, db.align) : nullptr;
    int prc = -1;
    if (disp)
    {
        /* +0x10 its thread's priority, +0x14 its cores (moving it, or the tracker's, to all 13 changed nothing),
         * +0x18/+0x1c its GPU compute pipe/queue. +0x30: us, 2000..7000 (0 = 3000), rounded up to 100, which Hmd2
         * hands VideoOut with the headset's port (13.60: 0x18c7b): how early before each scan-out its correction
         * starts [inference; BeginFrame's horizon grew by the same 4 ms]. At 3000 GTA's GPU work at 1296p made it
         * late: the whole view doubled in head turns, even on a frozen pair; none at 720p or with GTA paused, and
         * only slight at 7000 (console 2026-12-04). */
        uint8_t rp[72];
        memset(rp, 0, sizeof(rp));
        *(void **)(rp + 0x00) = work;
        *(void **)(rp + 0x08) = disp;
        *(uint32_t *)(rp + 0x10) = 256;
        *(int32_t *)(rp + 0x14) = 0x1f00;
        *(uint32_t *)(rp + 0x18) = 1;
        *(uint32_t *)(rp + 0x30) = VR_REP_LEAD_US;
        prc = g_vr.rep_init(rp, nullptr);
    }
    flog(VR_LOG, "reprojection: work %llu display %llu bytes, lead %u us, init 0x%08x\n", (unsigned long long)wb.size,
         (unsigned long long)db.size, VR_REP_LEAD_US, (unsigned)prc);
    return prc == 0 ? VR_READY : VR_FAILED;
}

/* Lens-matched eye images (Ghost-VR's "output warp", its warp.h): Hmd2 undoes a warp with per-eye 1D lookup tables,
 * libSceHmd2's "Fsr1dLut" (the registered layer's fsrEn, +0x44), which Horizon Call of the Mountain fills every frame.
 * For each panel pixel Hmd2 works out the eye's rectilinear position u (0..1 across the eye's field of view; one
 * table across, one down), reads the table there and samples the stored image at that position instead. So the pass
 * may store an eye with its pixels spread evenly over angle instead of over tangent: a rectilinear eye over PS VR2's
 * field spends most of its pixels at the edges, where the panel shows few, and too few straight ahead. Strength s
 * blends the two (0 = rectilinear); at 1 the middle holds 1.52x the detail across, 1.44x down, in the same memory.
 * One axis: lo, hi = the tangents of its two edges, position 0 at lo. vrstereo.comp warp_u is the same formula. */
static double vr_warp_u(double w, double lo, double hi, double s)
{
    const double t0 = atan(lo), t1 = atan(hi);
    return (1.0 - s) * w + s * (tan(-t0 + w * (t0 + t1)) + lo) / (lo + hi);
}
/* du/dw: the rectilinear positions one stored one spans */
static double vr_warp_du(double w, double lo, double hi, double s)
{
    const double t0 = atan(lo), t1 = atan(hi), t = tan(-t0 + w * (t0 + t1));
    return (1.0 - s) + s * (t0 + t1) * (1.0 + t * t) / (lo + hi);
}
/* the table Hmd2 reads: entry i = the stored position of rectilinear position (i + 0.5) / n, u(w) inverted by Newton
 * steps from the entry before (u rises with w for s up to ~2.9) */
static void vr_warp_table(float *out, uint32_t n, double lo, double hi, double s)
{
    double w = 0.5 / n;
    for (uint32_t i = 0; i < n; i++)
    {
        const double u = (i + 0.5) / n;
        for (int k = 0; k < 8; k++)
        {
            const double step = (vr_warp_u(w, lo, hi, s) - u) / vr_warp_du(w, lo, hi, s);
            w = w - step < 0.0 ? 0.0 : w - step > 1.0 ? 1.0 : w - step;
            if (fabs(step) < 1e-9)
                break;
        }
        out[i] = (float)w;
    }
}
/* the detail straight ahead against a rectilinear eye: dw/du at the straight-ahead point's stored position (Ghost-VR's
 * warp_centre_gain takes du/dw at tan = 0, exact at strength 1 only: 1.81x for 1.79x at 1.3) */
static double vr_warp_gain(double lo, double hi, double s)
{
    const double u = lo / (lo + hi);
    double w = u;
    for (int k = 0; k < 20; k++)
    {
        const double step = (vr_warp_u(w, lo, hi, s) - u) / vr_warp_du(w, lo, hi, s);
        w = w - step < 0.0 ? 0.0 : w - step > 1.0 ? 1.0 : w - step;
    }
    return 1.0 / vr_warp_du(w, lo, hi, s);
}
/* all four tables at strength s, the headset's tangents: across, the left eye's temple first and the right eye's
 * nose (vrstereo.comp left_t); down, the top first */
static void vr_warp_fill(float s)
{
    const uint32_t n[2] = {g_vr_eye_w, g_vr_eye_h};
    for (int e = 0; e < 2; e++)
        for (int axis = 0; axis < 2; axis++)
        {
            const double lo = axis ? g_vr_fov[2] : e ? g_vr_fov[1] : g_vr_fov[0];
            const double hi = axis ? g_vr_fov[3] : e ? g_vr_fov[0] : g_vr_fov[1];
            float *const t = g_vr_warp_tab + (size_t)(e * 2 + axis) * VR_WARP_TAB;
            vr_warp_table(t, n[axis], lo, hi, (double)s);
            ps5vk_flush_cpu_cache(t, n[axis] * sizeof(float));
        }
}
/* a table's T#: 1D 32_FLOAT, word for word as Horizon Call of the Mountain's (Ghost-VR psvr2.c tsharp_table) */
static void vr_tsharp_table(uint32_t *o, uint64_t gpu, uint32_t n)
{
    memset(o, 0, 32);
    o[0] = (uint32_t)(gpu >> 8);
    o[1] = (uint32_t)(gpu >> 40) | (22u << 20) | (((n - 1u) & 3u) << 30);
    o[2] = ((n - 1u) >> 2) & 0xfffu;
    o[3] = 4u | (8u << 28);
    o[5] = 0x00700000u;
}

/* the words ps5vk writes for an image (ps5vk_draw.c ps5vk_write_image_descriptor): 2D, one level, FORMAT `fmt` (gfx10:
 * 56 8_8_8_8_UNORM, 50 2_10_10_10_UNORM, driver/ps5vk_image.c); tiled = the colour target's SW_MODE 27 (64KB_R_X),
 * else linear (rows of w texels: w a multiple of 64) */
#define VR_FMT_8 56u
#define VR_FMT_10 50u
static void vr_tsharp(uint32_t *o, uint64_t gpu, uint32_t w, uint32_t h, bool tiled, bool swap_rb, uint32_t fmt)
{
    memset(o, 0, 32);
    o[0] = (uint32_t)(gpu >> 8);
    o[1] = (fmt << 20) | (((w - 1u) & 3u) << 30) | (uint32_t)(gpu >> 40);
    o[2] = ((w - 1u) >> 2) | ((h - 1u) << 14) | 0x80000000u;
    const uint32_t dst_sel = swap_rb ? (6u | (5u << 3) | (4u << 6) | (7u << 9)) : 0x0facu;
    o[3] = (tiled ? 0x91b00000u : 0x90000000u) | dst_sel;
    o[5] = 0x00400000u;
}

static bool vr_av_gate(bool restore);

static void vr_output_stop(void)
{
    if (!g_vr_output)
        return;
    const int drc = g_vr.rep_disable();
    int urc = 0;
    for (int i = 0; i < 50; i++)
    {
        urc = sceVideoOutUnregisterBuffers(g_vr_vh, 0);
        if (urc != VO_BUSY)
            break;
        usleep(10000);
    }
    const int crc = sceVideoOutClose(g_vr_vh);
    flog(VR_LOG, "output stopped: disable 0x%08x unregister 0x%08x close 0x%08x (frames %llu ok %llu)\n",
         (unsigned)drc, (unsigned)urc, (unsigned)crc, (unsigned long long)g_vr_frames, (unsigned long long)g_vr_ok);
    g_vr_vh = -1;
    g_vr_output = false;
    g_vr_mode_on = false;
    g_vr_game_period = 0;
    vr_av_gate(true);
}

/* Gate B (VR-DESIGN.md §6 step 1): SceSysAvControl.elf decides which process may take the headset. EnableVrMode
 * asks it for layout 0 and, for a title whose TV output is not the default format (GTA: 4K HDR 120 Hz), one test
 * falls through into "hdmi output is not default format" (0x802a000b, which VideoOut reports as 0x80290019); with
 * three small changes to its code (the loader's av_gate_service has them; two sites are Ghost-VR's) the call
 * returns 0. This module has no kernel runtime, so it asks the loader: VR_AV_REQ "1" = patched, "0" = done with it
 * (the loader leaves the service patched until a reboot: no write into its running code at the game's close, the
 * likely cause of the console crashes on exits); the loader answers in VR_AV_ACK ("1" / "0", "x" refused). True when
 * it confirmed in time. */
#define VR_AV_REQ VIVR_DIR "ps5-fg-vr-av"
#define VR_AV_ACK VIVR_DIR "ps5-fg-vr-av-ok"

static bool vr_av_gate(bool restore)
{
    const char want = restore ? '0' : '1';
    int fd = open(VR_AV_ACK, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd >= 0)
    {
        const char waiting = 'w';
        (void)!write(fd, &waiting, 1);
        close(fd);
    }
    fd = open(VR_AV_REQ, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd < 0)
    {
        flog(VR_LOG, "av gate: cannot write %s\n", VR_AV_REQ);
        return false;
    }
    (void)!write(fd, &want, 1);
    close(fd);
    const uint64_t t0 = sceKernelGetProcessTime();
    for (char a = 0;;)
    {
        fd = open(VR_AV_ACK, O_RDONLY);
        if (fd >= 0)
        {
            (void)!read(fd, &a, 1);
            close(fd);
        }
        if (a == want)
            break;
        if (a == 'x' || sceKernelGetProcessTime() - t0 > 20000000u)
        {
            /* the loader serves the request from its wait loop, which starts once its launch handling is over:
             * console 2026-12-01, 3 s was too short */
            flog(VR_LOG, "av gate: the loader did not %s the AV service (answer '%c': %s)\n", restore ? "restore" : "patch",
                 a ? a : '-', a ? "refused" : "none in 20 s");
            return false;
        }
        usleep(20000);
    }
    flog(VR_LOG, "av gate: the loader %s after %llu ms\n",
         restore ? "answered (the service stays patched until a reboot)" : "patched the AV service",
         (unsigned long long)((sceKernelGetProcessTime() - t0) / 1000u));
    return true;
}

static bool vr_output_start(void)
{
    const bool swap_rb = sw_on(VR_SWAPRB_FLAG);
    /* the eye layers' format: Hmd2 takes the T# with the registration below (the per-frame SetParam layer carries
     * none; a live rewrite of it showed the pass's 10-bit words as 8-bit, rainbow, console 2026-12-05), so it is set
     * here, with the pass's packing (vrstereo.comp flags bit 2). 10-bit: smoother gradients, the same colours */
    g_vr_10bit = !sw_on(VR_8BIT_FLAG);
    flog(VR_LOG, "output: eye layers %s\n", g_vr_10bit ? "10-bit (2:10:10:10)" : "8-bit (VR_8BIT_FLAG)");
    /* lens-matched eye images: Hmd2 takes the tables with the registration too, so whether it has them is decided
     * here; the strength stays live (vr_poll_flag refills the tables) */
    {
        const float warp = vr_read_number(VR_WARP_FLAG, VR_WARP_DEFAULT, 0.0f, 1.5f);
        g_vr_warp_on = g_vr_warp_tab && g_vr_eye && warp > 0.0f;
        g_vr_warp = g_vr_warp_on ? warp : 0.0f;
        if (g_vr_warp_on)
        {
            vr_warp_fill(g_vr_warp);
            const double ga = vr_warp_gain(g_vr_fov[0], g_vr_fov[1], g_vr_warp);
            const double gd = vr_warp_gain(g_vr_fov[2], g_vr_fov[3], g_vr_warp);
            flog(VR_LOG, "output: lens-matched eye images, strength %.2f: %.2fx the detail across, %.2fx down in the middle\n",
                 (double)g_vr_warp, ga, gd);
        }
        else
            flog(VR_LOG, "output: rectilinear eye images (VR_WARP_FLAG)\n");
    }
    g_vr_hz = vr_read_number(VR_HZ_FLAG, 90.0f, 90.0f, 120.0f) >= 119.0f ? 120u : 90u;
    const uint64_t vr_mode = g_vr_hz == 120u ? VR_MODE_120HZ : VR_MODE_90HZ;
    vr_av_gate(false); /* without it EnableVrMode is refused (0x80290019) and the headset stays cinematic */
    const int erc = g_vr.rep_enable(vr_mode);
    g_vr_mode_on = erc == 0;
    const uint64_t t_vr = sceKernelGetProcessTime();
    const int32_t vh = sceVideoOutOpen(0xff, 32, 0, nullptr);
    if (vh < 0)
    {
        flog(VR_LOG, "output: EnableVrMode 0x%08x, VideoOut bus 32 open 0x%08x\n", (unsigned)erc, (unsigned)vh);
        g_vr.rep_disable();
        g_vr_mode_on = false;
        vr_av_gate(true);
        return false;
    }
    memset(g_vr_layer, 0, sizeof(g_vr_layer));
    memset(g_vr_sets, 0, sizeof(g_vr_sets));
    memset(g_vr_bufs, 0, sizeof(g_vr_bufs));
    const int nbuf = g_vr_eye ? VR_NBUF : VR_EYE_BASE;
    for (int b = 0; b < nbuf; b++)
    {
        const bool eye = b >= VR_EYE_BASE;
        const uint64_t gpu = eye ? (uint64_t)(uintptr_t)(g_vr_eye + (size_t)(b - VR_EYE_BASE) * g_vr_eye_bytes)
                                 : g_our_bufs[b];
        *(uint32_t *)g_vr_layer[b] = 0x10;
        const uint32_t tw_tex = eye ? g_vr_tex_w : VR_FRAME_W, th_tex = eye ? g_vr_eye_h : VR_FRAME_H;
        const uint32_t fmt = eye && g_vr_10bit ? VR_FMT_10 : VR_FMT_8;
        vr_tsharp((uint32_t *)(g_vr_layer[b] + 0x04), gpu, tw_tex, th_tex, !eye, swap_rb, fmt);
        vr_tsharp((uint32_t *)(g_vr_layer[b] + 0x24), gpu, tw_tex, th_tex, !eye, swap_rb, fmt);
        if (eye && g_vr_warp_on)
        {
            const uint32_t n[2] = {g_vr_eye_w, g_vr_eye_h};
            for (int e = 0; e < 2; e++)
                for (int axis = 0; axis < 2; axis++)
                    vr_tsharp_table((uint32_t *)(g_vr_layer[b] + 0x48 + e * 0x60 + axis * 0x20),
                                    (uint64_t)(uintptr_t)(g_vr_warp_tab + (size_t)(e * 2 + axis) * VR_WARP_TAB), n[axis]);
            g_vr_layer[b][0x44] = 1; /* fsrEn */
        }
        g_vr_sets[b].layers = g_vr_layer[b];
        g_vr_sets[b].count = 1;
        g_vr_bufs[b].data = &g_vr_sets[b];
    }
    memset(g_vr_attr, 0, sizeof(g_vr_attr));
    sceVideoOutSetBufferAttribute2(g_vr_attr, UINT64_C(0x8000000000000000), 0, VR_FRAME_W, VR_FRAME_H, 0, 0, 0);
    const int32_t rrc = sceVideoOutRegisterBuffers2(vh, 0, 0, g_vr_bufs, nbuf, g_vr_attr, 0x10, nullptr);
    const int32_t crc = rrc == 0 ? sceVideoOutConfigureOutput(vh, vr_mode, nullptr, nullptr, nullptr) : -1;
    {
        const float hz = (float)g_vr_hz, fps = vr_read_number(VR_FPS_FLAG, hz / 3.0f, 20.0f, hz);
        g_vr_game_period = crc == 0 ? NS_TO_TSC((uint64_t)(1e9f / fps)) : 0;
        flog(VR_LOG, "output: %u Hz, the game held to %.1f fps\n", (unsigned)g_vr_hz, (double)fps);
    }
    flog(VR_LOG,
         "output: EnableVrMode 0x%08x, bus 32 handle %d, register %d buffers 0x%08x configure 0x%08x, TV buffers %p %p %p "
         "%p, eye pairs %p%s\n",
         (unsigned)erc, (int)vh, nbuf, (unsigned)rrc, (unsigned)crc, (void *)g_our_bufs[0], (void *)g_our_bufs[1],
         (void *)g_our_bufs[2], (void *)g_our_bufs[3], (void *)g_vr_eye, swap_rb ? ", red/blue swapped" : "");
    if (rrc != 0)
    {
        sceVideoOutClose(vh);
        g_vr.rep_disable();
        g_vr_mode_on = false;
        vr_av_gate(true);
        return false;
    }
    /* Hmd2's queue wedges for the rest of the process when flipped before the headset's display scans out: the
     * USB-C link retrains for about a second after EnableVrMode. The bus-32 vblank count is no proof of that (it
     * ticks in 20 ms even when VR mode never engaged), so besides waiting for it, at least VR_SETTLE_US must have
     * passed since EnableVrMode (console 2026-12-01: without this, 10 flips went in and every BeginFrame after
     * was queue-full). */
    uint64_t vst[32];
    const uint64_t t0 = sceKernelGetProcessTime();
    uint64_t first = ~UINT64_C(0), seen = 0;
    while (sceKernelGetProcessTime() - t0 < 5000000u)
    {
        memset(vst, 0, sizeof(vst));
        if (sceVideoOutGetVblankStatus(vh, vst) == 0)
        {
            if (first == ~UINT64_C(0))
                first = vst[0];
            seen = vst[0] - first;
            if (seen >= 3)
                break;
        }
        usleep(5000);
    }
    flog(VR_LOG, "output: VR-port vblanks %llu after %llu ms", (unsigned long long)seen,
         (unsigned long long)((sceKernelGetProcessTime() - t0) / 1000u));
    while (sceKernelGetProcessTime() - t_vr < VR_SETTLE_US)
        usleep(5000);
    flog(VR_LOG, "; first flip %llu ms after EnableVrMode\n",
         (unsigned long long)((sceKernelGetProcessTime() - t_vr) / 1000u));
    g_vr_vh = vh;
    g_vr_output = true;
    g_vr_starts++;
    return true;
}

/* one VR frame: the latest frame, a 16:9 window straight ahead - its eye pair (the TV buffer only while no
 * generator runs) */

/* Hmd2's ring of frames in flight (13.60): ten entries under Hmd2 + 0xc0440 + 0x3f28. BeginFrame (+0x14f00) adds
 * one and answers 0x8a72001a when the ring is full and the frame is not in it; +0x15270 ends every frame up to the
 * one named, and Hmd2's flip processing is the only caller. Frames it has consumed (entry state 2) but not ended
 * stay for good, and ten of them wedge BeginFrame: full means head == tail, the end routine's own "empty" test,
 * so it returns 0 having popped nothing (console 2026-12-01: wedged after 4 s in one session, after 20 minutes in
 * the next, after 40 s in the third). BeginFrame full for 20 ms: the ring is emptied here under Hmd2's mutex; the
 * frames in it were shown or dropped long before. */
struct vr_hmd2_ring
{
    uint8_t pad[0xd7f0];
    uintptr_t entries;
    int32_t size, count, head, tail;
};
#define HMD2_RING_CONTEXT (0xc0440u + 0x3f28u)
#define HMD2_RING_MUTEX 0xd848u
#define HMD2_MUTEX_LOCK 0x67b70u /* Hmd2's imports of the libc mutex calls, the ones its ring routines make */
#define HMD2_MUTEX_UNLOCK 0x67b90u
#define HMD2_ENTRY_BYTES 0x1590u
#define HMD2_ENTRY_STATE 0x20u /* 0 begun, 1 submitted, 2 consumed */
static uint64_t g_vr_releases = 0;
static uint64_t g_vr_release_log = 0; /* process time of the last log line */

static void vr_ring_release(void)
{
    uint8_t *const ring = (uint8_t *)(g_vr.hmd2_base + HMD2_RING_CONTEXT);
    void (*const lock)(void *) = (void (*)(void *))(g_vr.hmd2_base + HMD2_MUTEX_LOCK);
    void (*const unlock)(void *) = (void (*)(void *))(g_vr.hmd2_base + HMD2_MUTEX_UNLOCK);
    struct vr_hmd2_ring *const r = (struct vr_hmd2_ring *)ring;
    lock(ring + HMD2_RING_MUTEX);
    unsigned states[3] = {0, 0, 0};
    const uint8_t *const e = (const uint8_t *)r->entries;
    for (int32_t i = 0; e && i < r->count && i < r->size; i++)
    {
        const uint32_t s = *(const uint32_t *)(e + (size_t)((r->head + i) % r->size) * HMD2_ENTRY_BYTES + HMD2_ENTRY_STATE);
        if (s < 3)
            states[s]++;
    }
    const int32_t count = r->count;
    r->tail = r->head;
    r->count = 0;
    unlock(ring + HMD2_RING_MUTEX);
    g_vr_releases++;
    const uint64_t now = sceKernelGetProcessTime();
    if (now - g_vr_release_log < 1000000u)
        return; /* the compositor is away: one line a second while the releases repeat */
    g_vr_release_log = now;
    flog(VR_LOG, "vr: BeginFrame full for 20 ms -> emptied the ring: %d frames (begun %u, submitted %u, consumed %u); "
         "release %llu\n",
         (int)count, states[0], states[1], states[2], (unsigned long long)g_vr_releases);
}

/* display timing (VR_TIMING_FLAG): each frame's turn on the VR port (VideoOut's flip status: the number of the frame
 * flipped last, the time it was flipped) against the display time Hmd2 predicted for it, and how far ahead of its
 * begin that prediction lay. late2 / late5: flips taken over 2 / 5 ms after the line before's earliest take
 * (g_vr_tm_base). About 8 / 3 a second while panning at either foveation setting (2026-12-04, docs/vr-tests.md):
 * the head-pan hitches followed the game: line's overruns instead */
struct vr_timing
{
    uint64_t n, skipped, none_new;
    float sum, sum2, lo, hi, ahead_lo, ahead_hi;
    int32_t pending_hi;
    uint32_t q_lo, q_hi;
    uint32_t late2, late5;
};
static vr_timing g_vr_tm = {0, 0, 0, 0.0f, 0.0f, 1e9f, -1e9f, 1e9f, -1e9f, 0, ~0u, 0, 0, 0};
static float g_vr_tm_base = 1e9f; /* the last line's earliest take (flipped - predicted, ms); none yet: nothing late */
static uint64_t g_vr_tm_disp[256], g_vr_tm_frame[256]; /* by frame & 255: its number, its predicted display time */
static volatile bool g_vr_timing_on = false;
static volatile uint32_t g_vr_phase_us = VR_BEGIN_PHASE_US;

/* the GPU's own clock in a block (while VR_TIMING_FLAG exists): what each stage of our work costs. The worker notes
 * where each stage ends (blk_stage: the dispatches recorded by then); once the block is built, the driver's timestamp
 * packet (ps5vk_query.c ps5vk_timestamp_packet: a RELEASE_MEM at the bottom of the pipe writing the 100 MHz clock,
 * measured on the console) goes into its words behind each of those dispatches - only when the words parse as whole
 * type-3 packets holding as many dispatches as were recorded, else the block runs as built. The present thread reads
 * the clocks once the block's marker is in (vr_prof_read) and sums each stage's time for the timing line */
#define VR_PROF_MAX 24u
#define VR_PROF_RING 4u
#define VR_PROF_OFF 0x1000u /* the clocks in the frame label's page (0x4000 bytes; label, copy flag, marker below 0x100) */
struct vr_prof_plan
{
    uint64_t seq; /* the block whose words hold the stamps, once they do */
    uint32_t n;
    uint8_t kind[VR_PROF_MAX];
    uint32_t cut[VR_PROF_MAX]; /* the dispatches recorded when the stage ended */
};
static vr_prof_plan g_vr_prof[VR_PROF_RING] = {};
static vr_prof_plan *g_vr_prof_cur = nullptr; /* the block being recorded, when it is stamped */
static uint64_t g_vr_prof_ticks[BLK_KINDS] = {}, g_vr_prof_n[BLK_KINDS] = {}; /* BLK_START: first stamp to last */
static uint64_t g_vr_prof_blocks = 0, g_vr_prof_unstamped = 0, g_vr_prof_unread = 0;

static volatile uint64_t *vr_prof_clocks(uint64_t seq)
{
    return (volatile uint64_t *)((volatile uint8_t *)g_label + VR_PROF_OFF) + (seq % VR_PROF_RING) * VR_PROF_MAX;
}

static void vr_prof_begin(uint64_t seq, bool on)
{
    g_blk_dispatches = 0;
    g_vr_prof_cur = nullptr;
    if (!on)
        return;
    vr_prof_plan &p = g_vr_prof[seq % VR_PROF_RING];
    __atomic_store_n(&p.seq, ~0ull, __ATOMIC_RELEASE);
    p.n = 0;
    g_vr_prof_cur = &p;
    blk_stage(BLK_START);
}

static void blk_stage(blk_kind kind)
{
    vr_prof_plan *const p = g_vr_prof_cur;
    if (!p || p->n >= VR_PROF_MAX)
        return;
    p->kind[p->n] = kind;
    p->cut[p->n] = g_blk_dispatches;
    p->n++;
}

/* block seq's built words (n of max): the clock packets in, each behind the dispatch that ends its stage (BLK_START:
 * behind the first packet, the wait for the module's copy of the game's frame); the new word count */
static uint32_t vr_prof_insert(uint64_t seq, uint32_t *buf, uint32_t n, uint32_t max)
{
    vr_prof_plan *const pp = g_vr_prof_cur;
    g_vr_prof_cur = nullptr;
    if (!pp || n == 0)
        return n;
    vr_prof_plan &p = *pp;
    uint32_t at[VR_PROF_MAX];
    uint32_t i = 0, d = 0, k = 0;
    bool ok = true;
    while (ok && i < n)
    {
        const uint32_t h = buf[i];
        const uint32_t op = (h >> 8) & 0xffu;
        const uint32_t len = h == 0xffff1000u ? 1u : ((h >> 16) & 0x3fffu) + 2u; /* the one-word NOP, else count + 2 */
        /* type 3 only, and no COND_EXEC (0x22): it counts the words after it */
        ok = (h >> 30) == 3u && op != 0x22u && len <= n - i;
        if (!ok)
            break;
        i += len;
        d += op == 0x15u; /* DISPATCH_DIRECT */
        if (op == 0x15u || d == 0u)
            while (k < p.n && p.cut[k] == d)
                at[k++] = i;
    }
    if (!ok || i != n || d != g_blk_dispatches || k != p.n || n + 8u * p.n > max)
    {
        g_vr_prof_unstamped++;
        return n;
    }
    volatile uint64_t *const clk = vr_prof_clocks(seq);
    for (uint32_t s = 0; s < p.n; s++)
        clk[s] = 0;
    ps5vk_flush_cpu_cache((const void *)clk, p.n * sizeof(uint64_t));
    uint32_t end = n;
    for (uint32_t s = p.n; s-- > 0;)
    {
        memmove(buf + at[s] + 8u * (s + 1u), buf + at[s], (size_t)(end - at[s]) * sizeof(uint32_t));
        const uint64_t a = (uint64_t)(uintptr_t)(clk + s);
        uint32_t *const w = buf + at[s] + 8u * s;
        w[0] = 0xc0064900u; /* RELEASE_MEM, 8 words */
        w[1] = 0x0030c528u; /* BOTTOM_OF_PIPE_TS, event index 5, the completion marker's cache actions */
        w[2] = 0x63000000u; /* to memory, after the write is confirmed: the timestamp */
        w[3] = (uint32_t)a;
        w[4] = (uint32_t)(a >> 32);
        w[5] = w[6] = w[7] = 0u;
        end = at[s];
    }
    __atomic_store_n(&p.seq, seq, __ATOMIC_RELEASE);
    return n + 8u * p.n;
}

/* is the GPU the limit? (with the stamps above): game frame f's command buffer holds [the game's frame f][its label]
 * [our block f-1], and flip_hook hands it in. The game sends its frame's work to the GPU in parts as it records it, so
 * when the GPU has room our block starts right after the hand-in (0.02-0.06 ms at 1296p in the club, console
 * 2026-12-08); while it is still on the game's frame at the hand-in, our block starts that much later. The game's own
 * "GPU" frame time field measures neither: it read 26 ms = our block's end to the hand-in, the slot less our ~7 ms,
 * whatever was cut. The CPU clock goes onto the GPU's 100 MHz clock below. */
static volatile uint64_t g_vr_sub_tsc[16], g_vr_sub_seq[16]; /* by frame & 15: when its buffer was handed in */
static uint64_t g_vr_gt_end[8], g_vr_gt_seq[8];              /* by block & 7: its last stamp (ticks) */
/* the CPU clock onto the GPU's: each window of 256 blocks (~8 s) keeps its least-late sample (tsc when a block's end
 * was noticed, that block's last GPU stamp); the rate is the slope between the last two windows' (a fixed offset alone
 * put the hand-in 45-55 ms late, console 2026-12-08), the newest one the anchor */
struct vr_clk_pt
{
    double tsc, gpu; /* tsc ticks, GPU ticks */
};
static vr_clk_pt g_vr_clk_best = {0.0, 0.0}, g_vr_clk_a = {0.0, 0.0}, g_vr_clk_b = {0.0, 0.0};
static double g_vr_clk_best_score = 1e300;
static double g_vr_clk_rate = 0.0; /* tsc ticks a GPU tick: 0 until two windows are in */
static uint32_t g_vr_clk_n = 0;
static uint64_t g_vr_gt_n = 0, g_vr_gt_late = 0, g_vr_gt_skip = 0; /* frames measured, our block > 0.5 ms late, not */
static double g_vr_gt_lag = 0.0, g_vr_gt_lag_max = 0.0, g_vr_gt_span = 0.0;

/* flip_hook, game frame n's buffer about to go to the GPU */
static inline void vr_note_submit(uint64_t n)
{
    g_vr_sub_tsc[n & 15u] = tsc();
    __atomic_store_n(&g_vr_sub_seq[n & 15u], n, __ATOMIC_RELEASE);
}

/* the present thread, block seq read (t0, end: GPU ticks); seen: when its end was noticed (tsc, 0 = not waited for) */
static void vr_game_time(uint64_t seq, uint64_t t0, uint64_t end, uint64_t seen)
{
    if (seen)
    {
        /* the least late: the smallest tsc less the GPU time at the current rate (nominal 100 MHz at first) */
        const double r = g_vr_clk_rate > 0.0 ? g_vr_clk_rate : (double)g_tsc_hz / 1e8;
        const double score = (double)seen - (double)end * r;
        if (score < g_vr_clk_best_score)
        {
            g_vr_clk_best_score = score;
            g_vr_clk_best = {(double)seen, (double)end};
        }
        if (++g_vr_clk_n >= 256u)
        {
            g_vr_clk_a = g_vr_clk_b;
            g_vr_clk_b = g_vr_clk_best;
            if (g_vr_clk_a.gpu > 0.0 && g_vr_clk_b.gpu - g_vr_clk_a.gpu > 1e8) /* over 1 s apart */
                g_vr_clk_rate = (g_vr_clk_b.tsc - g_vr_clk_a.tsc) / (g_vr_clk_b.gpu - g_vr_clk_a.gpu);
            g_vr_clk_best_score = 1e300;
            g_vr_clk_n = 0;
        }
    }
    const uint64_t pi = (seq - 1u) & 7u, f = seq + 1u;
    if (g_vr_clk_rate > 0.0 && g_vr_gt_seq[pi] == seq - 1u &&
        __atomic_load_n(&g_vr_sub_seq[f & 15u], __ATOMIC_ACQUIRE) == f)
    {
        /* all in ns of the GPU clock (10 ns a tick) */
        const double handed =
            (g_vr_clk_b.gpu + ((double)g_vr_sub_tsc[f & 15u] - g_vr_clk_b.tsc) / g_vr_clk_rate) * 10.0;
        const double lag = (double)t0 * 10.0 - handed;               /* the GPU still on the game's frame */
        const double span = handed - (double)g_vr_gt_end[pi] * 10.0; /* our block before's end to the hand-in */
        g_vr_gt_n++;
        g_vr_gt_lag += lag;
        g_vr_gt_lag_max = lag > g_vr_gt_lag_max ? lag : g_vr_gt_lag_max;
        g_vr_gt_late += lag > 0.5e6;
        g_vr_gt_span += span;
    }
    else
        g_vr_gt_skip++;
    g_vr_gt_end[seq & 7u] = end;
    g_vr_gt_seq[seq & 7u] = seq;
}

/* the present thread, once block seq's marker is in: its stages' times into the sums; seen as vr_game_time's */
static void vr_prof_read(uint64_t seq, uint64_t seen)
{
    vr_prof_plan &p = g_vr_prof[seq % VR_PROF_RING];
    if (__atomic_load_n(&p.seq, __ATOMIC_ACQUIRE) != seq || p.n < 2u)
        return;
    volatile uint64_t *const clk = vr_prof_clocks(seq);
    ps5vk_flush_cpu_cache((const void *)clk, p.n * sizeof(uint64_t));
    uint64_t t[VR_PROF_MAX];
    for (uint32_t s = 0; s < p.n; s++)
    {
        t[s] = clk[s];
        if (t[s] == 0 || (s && t[s] < t[s - 1]))
        {
            g_vr_prof_unread++;
            return;
        }
    }
    for (uint32_t s = 1; s < p.n; s++)
    {
        g_vr_prof_ticks[p.kind[s]] += t[s] - t[s - 1];
        g_vr_prof_n[p.kind[s]]++;
    }
    g_vr_prof_ticks[BLK_START] += t[p.n - 1] - t[0];
    g_vr_prof_blocks++;
    vr_game_time(seq, t[0], t[p.n - 1], seen);
}

static void vr_timing_sample(void)
{
    static int64_t s_last = -1;
    vr_timing &m = g_vr_tm;
    const uint32_t q = __atomic_load_n(&g_vr_q_tail, __ATOMIC_ACQUIRE) - __atomic_load_n(&g_vr_q_head, __ATOMIC_ACQUIRE);
    m.q_lo = q < m.q_lo ? q : m.q_lo;
    m.q_hi = q > m.q_hi ? q : m.q_hi;
    uint64_t st[16] = {0};
    if (sceVideoOutGetFlipStatus(g_vr_vh, st) != 0)
        return;
    const int64_t arg = (int64_t)st[3];
    const int32_t pending = (int32_t)(st[6] >> 32);
    m.pending_hi = pending > m.pending_hi ? pending : m.pending_hi;
    if (arg == s_last)
    {
        m.none_new++;
        return;
    }
    if (s_last >= 0 && arg > s_last + 1)
        m.skipped += (uint64_t)(arg - s_last - 1);
    s_last = arg;
    if (arg < 0 || g_vr_tm_frame[arg & 255] != (uint64_t)arg)
        return;
    const float e = (float)(int64_t)(st[1] - g_vr_tm_disp[arg & 255]) / 1000.0f;
    m.n++;
    m.sum += e;
    m.sum2 += e * e;
    m.lo = e < m.lo ? e : m.lo;
    m.hi = e > m.hi ? e : m.hi;
    if (e > g_vr_tm_base + 2.0f)
    {
        m.late2++;
        if (e > g_vr_tm_base + 5.0f)
            m.late5++;
    }
}

static void vr_timing_log(void)
{
    vr_timing &m = g_vr_tm;
    const float mean = m.n ? m.sum / (float)m.n : 0.0f;
    const float sd = m.n ? sqrtf(fmaxf(0.0f, m.sum2 / (float)m.n - mean * mean)) : 0.0f;
    /* the game's side, since the last line: refreshes that showed the pair before (no new one in time), refreshes a
     * late block dropped, and the GPU wait for each block (GTA's next frame, then the block's own work) */
    static uint64_t s_holds = 0, s_skips = 0, s_wait_ns = 0, s_waits = 0;
    const uint64_t holds = g_vr_q_holds, skips = g_vr_plan_skips, wait_ns = g_vr_gpu_wait_ns, waits = g_vr_gpu_waits;
    const double wait_ms = waits > s_waits ? (double)(wait_ns - s_wait_ns) / 1e6 / (double)(waits - s_waits) : 0.0;
    flog(VR_LOG, "timing: flipped %llu (skipped %llu, no new flip %llu) | flipped - predicted %.2f +- %.2f ms [%.2f, "
         "%.2f], taken late > 2 ms %u, > 5 ms %u | predicted - begin [%.1f, %.1f] ms | flips pending <= %d | queue "
         "%u..%u, trims %llu | phase %u us | camera pose %s, longest %u us | holds %llu skips %llu, GPU wait %.1f ms a "
         "block\n",
         (unsigned long long)m.n, (unsigned long long)m.skipped, (unsigned long long)m.none_new, (double)mean,
         (double)sd, (double)m.lo, (double)m.hi, m.late2, m.late5, (double)m.ahead_lo, (double)m.ahead_hi,
         (int)m.pending_hi,
         m.q_lo, m.q_hi, (unsigned long long)g_vr_q_trims, (unsigned)g_vr_phase_us,
         g_vr_head_direct ? "asked in the game's thread" : "published", (unsigned)g_vr_cam_pose_us_max,
         (unsigned long long)(holds - s_holds), (unsigned long long)(skips - s_skips), wait_ms);
    if (g_vr_pitch_hold > 0.0f)
    { /* VR_PITCH_HOLD_FLAG, since the last line (read on the present thread: a frame's skew at most) */
        static uint64_t s_f = 0, s_x = 0, s_l = 0, s_fl = 0;
        static double s_sum = 0.0;
        const uint64_t f = g_vr_ph_frames, x = g_vr_ph_fixes, lv = g_vr_ph_level, fl = g_vr_ph_flips;
        const double sum = g_vr_ph_sum;
        const float skip = g_vr_ph_skip_max;
        g_vr_ph_skip_max = 0.0f;
        flog(VR_LOG, "pitch hold (%.2f): %llu frames measured, %llu pulls taken back, %.3f degrees each on average, "
             "%llu toward level, %llu the other way from the frame before's | largest let through %.1f degrees\n",
             g_vr_pitch_hold, (unsigned long long)(f - s_f), (unsigned long long)(x - s_x),
             x > s_x ? (sum - s_sum) / (double)(x - s_x) * 57.29578 : 0.0, (unsigned long long)(lv - s_l),
             (unsigned long long)(fl - s_fl), skip * 57.29578f);
        s_f = f;
        s_x = x;
        s_l = lv;
        s_fl = fl;
        s_sum = sum;
    }
    if (g_vr_comfort_thr > 0.0f)
    { /* comfort on (VR_COMFORT_OFF_FLAG absent), since the last line (read across threads: a frame's skew at most) */
        const float peak = g_vr_cf_peak;
        const uint32_t n = g_vr_cf_n, hot = g_vr_cf_hot;
        g_vr_cf_peak = 0.0f;
        g_vr_cf_n = 0;
        g_vr_cf_hot = 0;
        static const char *const car[] = {"none", "getting in", "seated", "getting out", "out"};
        const int cs = g_vr_cf_car;
        flog(VR_LOG, "comfort (third person over %.0f degrees/s): %u frames measured, %u over, the largest unexplained "
             "turn %.0f degrees/s | switched to third %u times, back %u | car: %s, view mode %d%s\n",
             (double)(g_vr_comfort_thr * 57.29578f), n, hot, (double)(peak * 57.29578f), (unsigned)g_vr_cf_to3,
             (unsigned)g_vr_cf_back, cs >= 0 && cs <= 4 ? car[cs] : "?", (int)g_vr_cf_mode,
             g_vr_fp_patch ? "" : " (the \"First person\" patch is not in: measured only)");
    }
    flog(VR_LOG, "tilt stereo: the eyes' baseline at the last block rolled %.1f degrees\n", (double)(g_vr_roll_last * 57.29578f));
    if (g_vr_6dof > 0.0f) /* VR_6DOF_FLAG: the head's offset in the last camera call (read across threads: a sample) */
    {
        flog(VR_LOG, "6dof (x%.2f): the head %.1f cm right, %.1f cm up, %.1f cm back of the recentre point | "
             "publisher calls %u, moves %u (published frame %u) | camera: drawn frame had the move %u, moved here %u | "
             "the headset %.1f cm above the tracker's origin\n",
             g_vr_6dof,
             g_vr_6dof_last[0] * 100.0f, g_vr_6dof_last[1] * 100.0f, g_vr_6dof_last[2] * 100.0f, g_vr_6dof_n[0],
             g_vr_6dof_n[1], g_vr_6dof_n[2], g_vr_6dof_n[3], g_vr_6dof_n[4], g_vr_head_y * 100.0f);
        for (int i = 0; i < 5; i++)
            g_vr_6dof_n[i] = 0;
    }
    flog(VR_LOG, "hmd2 catch-ups %llu: a block of ours on the GPU 0-4 ms before %llu, 4-8 %llu, 8-12 %llu | all frames "
         "%llu: %llu, %llu, %llu\n", (unsigned long long)g_vr_cu[0][0], (unsigned long long)g_vr_cu[0][1],
         (unsigned long long)g_vr_cu[0][2], (unsigned long long)g_vr_cu[0][3], (unsigned long long)g_vr_cu[1][0],
         (unsigned long long)g_vr_cu[1][1], (unsigned long long)g_vr_cu[1][2], (unsigned long long)g_vr_cu[1][3]);
    memset(g_vr_cu, 0, sizeof(g_vr_cu));
    {
        static uint64_t s_sum = 0, s_n = 0, s_all = 0;
        const uint64_t sum = g_vr_blk_ns_sum, n = g_vr_blk_ns_n, all = g_vr_blk_all;
        flog(VR_LOG, "block: our GPU work after the game's frame %.2f ms mean, %.2f max (%llu of %llu blocks measured)\n",
             n > s_n ? (double)(sum - s_sum) / 1e6 / (double)(n - s_n) : 0.0, (double)g_vr_blk_ns_max / 1e6,
             (unsigned long long)(n - s_n), (unsigned long long)(all - s_all));
        s_sum = sum;
        s_n = n;
        s_all = all;
        g_vr_blk_ns_max = 0;
    }
    {
        /* the GPU clock stamps (vr_prof_*): each stage's mean time a stamped block, and how often it ran in one */
        static uint64_t s_t[BLK_KINDS] = {}, s_n[BLK_KINDS] = {}, s_b = 0;
        const uint64_t b = g_vr_prof_blocks, nb = b - s_b;
        double ms[BLK_KINDS], per[BLK_KINDS];
        for (uint32_t k = 0; k < BLK_KINDS; k++)
        {
            ms[k] = nb ? (double)(g_vr_prof_ticks[k] - s_t[k]) * 1e-5 / (double)nb : 0.0; /* 100 MHz: 1e-5 ms a tick */
            per[k] = nb ? (double)(g_vr_prof_n[k] - s_n[k]) / (double)nb : 0.0;
            s_t[k] = g_vr_prof_ticks[k];
            s_n[k] = g_vr_prof_n[k];
        }
        s_b = b;
        flog(VR_LOG, "stages (GPU clock, ms a block, %llu blocks; unstamped %llu, unread %llu in all): copyin %.2f snap %.2f prep %.2f "
             "scatter %.2f pyramids %.2f resolves %.2f | second rounds %.2f (%.2f a block) | eye pairs: marks %.2f, "
             "warp %.2f (%.2f a block), clears %.2f (%.2f a block) | first to last stamp %.2f\n",
             (unsigned long long)nb, (unsigned long long)g_vr_prof_unstamped, (unsigned long long)g_vr_prof_unread,
             ms[BLK_COPYIN], ms[BLK_SNAP], ms[BLK_PREP], ms[BLK_SCATTER], ms[BLK_PYRAMIDS], ms[BLK_RESOLVES], ms[BLK_EXTRA],
             per[BLK_EXTRA], ms[BLK_MARK], ms[BLK_PAIR], per[BLK_PAIR], ms[BLK_CLEAR], per[BLK_CLEAR], ms[BLK_START]);
    }
    {
        /* vr_game_time: how late our block started after the game handed its frame in (the GPU still on the game's
         * frame, or on the copy our block waits for), and the CPU's time from our block before to the hand-in */
        const double n = (double)g_vr_gt_n;
        flog(VR_LOG, "game: our block started %.2f ms after the hand-in (mean; max %.2f), over 0.5 ms in %llu of %llu "
             "frames (the GPU still on the game's frame) | hand-in %.2f ms after our block before | not measured %llu | "
             "GPU clock %+.0f ppm off 100 MHz\n",
             n ? g_vr_gt_lag / n / 1e6 : 0.0, g_vr_gt_lag_max / 1e6, (unsigned long long)g_vr_gt_late,
             (unsigned long long)g_vr_gt_n, n ? g_vr_gt_span / n / 1e6 : 0.0, (unsigned long long)g_vr_gt_skip,
             g_vr_clk_rate > 0.0 ? ((double)g_tsc_hz / 1e8 / g_vr_clk_rate - 1.0) * 1e6 : 0.0);
        g_vr_gt_n = g_vr_gt_late = g_vr_gt_skip = 0;
        g_vr_gt_lag = g_vr_gt_lag_max = g_vr_gt_span = 0.0;
    }
    flog(VR_LOG, "vr thread: prediction to flip max %.2f ms (SetParam %.2f, SubmitFlip %.2f), over 3 ms %llu | woke "
         "late > 2 ms %u (max %.2f ms), BeginFrame held > 2 ms %u (max %.2f ms)\n",
         (double)g_vr_sub_max_ns / 1e6, (double)g_vr_par_max_ns / 1e6, (double)g_vr_flp_max_ns / 1e6,
         (unsigned long long)g_vr_sub_slow, g_vr_wake_slow, (double)g_vr_wake_max_us / 1e3,
         g_vr_begin_slow, (double)g_vr_begin_max_us / 1e3);
    g_vr_sub_max_ns = g_vr_par_max_ns = g_vr_flp_max_ns = g_vr_sub_slow = 0;
    g_vr_wake_slow = g_vr_begin_slow = 0;
    g_vr_wake_max_us = g_vr_begin_max_us = 0;
    s_holds = holds;
    s_skips = skips;
    s_wait_ns = wait_ns;
    s_waits = waits;
    g_vr_cam_pose_us_max = 0;
    if (m.n >= 30u) /* a line of most of a second's flips: its earliest take is the next line's baseline */
        g_vr_tm_base = m.lo;
    m = {0, 0, 0, 0.0f, 0.0f, 1e9f, -1e9f, 1e9f, -1e9f, 0, ~0u, 0, 0, 0};
}

/* diagnostics, VR_GRAB_FLAG (file): a crop of each eye of the next VR_GRAB_N frames on show, in their order, copied
 * after each is submitted into g_vr_grab for a debugger to read (its address logged); the flag goes once they are in.
 * vr_grab_hdr, then per frame the left eye's crop and the right's (rows y0 .. + h, each eye's middle w columns, RGBA8).
 * The same frame number twice in a row: no new pair that refresh. rq: each frame's submitted render pose, dq: the head
 * pose the tracker predicts for its display time (disp), so a world-fixed point should sit still after Hmd2 turns each
 * picture by dq against rq (the head's strobe, console 2026-12-02); rp, dp: the same two poses' positions. */
#define VR_GRAB_N 24u
#define VR_GRAB_W 768u
#define VR_GRAB_H 96u
struct vr_grab_hdr
{
    uint64_t magic, n, frames[VR_GRAB_N], tsc[VR_GRAB_N];
    uint32_t w, h, y0, x0[2];
    float rq[VR_GRAB_N][4], dq[VR_GRAB_N][4];
    uint64_t disp[VR_GRAB_N];
    float rp[VR_GRAB_N][3], dp[VR_GRAB_N][3];
};
static_assert(sizeof(vr_grab_hdr) == 1960u, "the reader's layout");
static uint8_t *g_vr_grab = nullptr;
static uint32_t g_vr_grab_n = 0;
static bool g_vr_grab_armed = false;

static void vr_grab_arm(void)
{
    if (!g_vr_grab)
        g_vr_grab = (uint8_t *)malloc(sizeof(vr_grab_hdr) + (size_t)VR_GRAB_N * 2u * VR_GRAB_H * VR_GRAB_W * 4u);
    if (!g_vr_grab)
    {
        unlink(VR_GRAB_FLAG);
        flog(VR_LOG, "grab: no memory\n");
        return;
    }
    vr_grab_hdr *const h = (vr_grab_hdr *)g_vr_grab;
    memset(h, 0, sizeof(*h));
    h->magic = 0x0033424152475256ull; /* "VRGRAB3" */
    h->w = VR_GRAB_W;
    h->h = VR_GRAB_H;
    h->y0 = (g_vr_eye_h - VR_GRAB_H) / 2u;
    h->x0[0] = g_vr_guard + (g_vr_eye_w - VR_GRAB_W) / 2u;
    h->x0[1] = 2u * g_vr_guard + g_vr_eye_w + (g_vr_eye_w - VR_GRAB_W) / 2u;
    g_vr_grab_n = 0;
    g_vr_grab_armed = true;
    flog(VR_LOG, "grab: armed, %u frames into %p\n", VR_GRAB_N, (void *)g_vr_grab);
}

static void vr_grab_frame(bool pair, uint64_t frame, const vr_pose &rp, uint64_t disp)
{
    if (!g_vr_grab_armed || !pair || !g_vr_eye)
        return;
    vr_grab_hdr *const h = (vr_grab_hdr *)g_vr_grab;
    const uint8_t *const slot = g_vr_eye + (size_t)(frame % VR_EYES) * g_vr_eye_bytes;
    uint8_t *dst = g_vr_grab + sizeof(vr_grab_hdr) + (size_t)g_vr_grab_n * 2u * VR_GRAB_H * VR_GRAB_W * 4u;
    for (int e = 0; e < 2; e++)
        for (uint32_t y = 0; y < VR_GRAB_H; y++, dst += VR_GRAB_W * 4u)
            memcpy(dst, slot + ((size_t)(h->y0 + y) * g_vr_tex_w + h->x0[e]) * 4u, VR_GRAB_W * 4u);
    h->frames[g_vr_grab_n] = frame;
    h->tsc[g_vr_grab_n] = tsc();
    memcpy(h->rq[g_vr_grab_n], rp.quat, sizeof(rp.quat));
    memcpy(h->rp[g_vr_grab_n], rp.pos, sizeof(rp.pos));
    vr_pose dp;
    if (vr_head_pose(disp, &dp))
    {
        memcpy(h->dq[g_vr_grab_n], dp.quat, sizeof(dp.quat));
        memcpy(h->dp[g_vr_grab_n], dp.pos, sizeof(dp.pos));
    }
    h->disp[g_vr_grab_n] = disp;
    h->n = ++g_vr_grab_n;
    if (g_vr_grab_n == VR_GRAB_N)
    {
        g_vr_grab_armed = false;
        unlink(VR_GRAB_FLAG);
        flog(VR_LOG, "grab: %u frames at %p\n", VR_GRAB_N, (void *)g_vr_grab);
    }
}

static void vr_frame(uint64_t frame)
{
    g_vr_frames++;
    static vr_qe s_last = {}; /* the pair on show: its render pose */
    if (vr_dequeue(&s_last))
        __atomic_store_n(&g_vr_latest, VR_EYE_BASE + (int32_t)(s_last.frame % VR_EYES), __ATOMIC_RELEASE);
    else
        g_vr_q_holds += g_fg_on;
    const int32_t b = __atomic_load_n(&g_vr_latest, __ATOMIC_ACQUIRE);
    /* while mvfg runs only eye pairs go to the headset: the TV buffers hold packed 10-bit words behind an RGBA8
     * descriptor (rainbow), and the first flips with them were the last Hmd2 retired (console 2026-12-01: 10 ok,
     * then queue-full for the rest of the process) */
    if (b < 0 || (b < VR_EYE_BASE && g_fg_on))
    {
        g_vr_no_frame++;
        return;
    }
    const uint64_t b0 = sceKernelGetProcessTime();
    int rb = g_vr.rep_begin(frame);
    for (int t = 0; rb == VR_QUEUE_FULL && t < 60; t++)
    {
        if (t == 20)
            vr_ring_release(); /* full for 20 ms: the queue is wedged, not busy */
        g_vr_queue_full++;
        usleep(1000);
        rb = g_vr.rep_begin(frame);
    }
    {
        const uint64_t held = sceKernelGetProcessTime() - b0;
        g_vr_begin_max_us = held > g_vr_begin_max_us ? held : g_vr_begin_max_us;
        g_vr_begin_slow += held > 2000u;
    }
    g_vr_last_begin_rc = rb;
    if (rb != 0)
    {
        g_vr_begin_fails++;
        return;
    }
    uint64_t disp = 0;
    (void)g_vr.rep_predict(frame, &disp);
    if (!disp)
        disp = sceKernelGetProcessTime() + 20000u;
    g_vr_tm_disp[frame & 255] = disp;
    g_vr_tm_frame[frame & 255] = frame;
    if (g_vr_timing_on) /* the lead and the catch-ups feed only the timing lines (VR_TIMING_FLAG) */
    {
        const float ahead = (float)(int64_t)(disp - sceKernelGetProcessTime()) / 1000.0f;
        g_vr_tm.ahead_lo = ahead < g_vr_tm.ahead_lo ? ahead : g_vr_tm.ahead_lo;
        g_vr_tm.ahead_hi = ahead > g_vr_tm.ahead_hi ? ahead : g_vr_tm.ahead_hi;
    }
    if (g_vr_timing_on)
    {
        /* a catch-up: BeginFrame gave this frame the display the frame before had (Hmd2 missed a refresh) - not a
         * horizon threshold, which moves with the lead (+0x30) and the phase */
        static uint64_t s_prev_disp = 0;
        const bool cu = s_prev_disp && disp - s_prev_disp < 4000u;
        s_prev_disp = disp;
        const uint32_t n = __atomic_load_n(&g_vr_blk_iv_n, __ATOMIC_ACQUIRE);
        const uint64_t last = n ? g_vr_blk_iv[(n - 1u) & 7u][0] : 0u;
        if (last && b0 > last && b0 - last < 40000u) /* the intervals are being recorded (busy views) */
        {
            bool w[3] = {};
            const uint64_t now = sceKernelGetProcessTime();
            for (uint32_t i = 0; i < 8u && i < n; i++)
            {
                const uint64_t s = g_vr_blk_iv[(n - 1u - i) & 7u][0], e0 = g_vr_blk_iv[(n - 1u - i) & 7u][1];
                const uint64_t e = e0 ? e0 : now;
                for (uint32_t k = 0; k < 3u; k++)
                    w[k] = w[k] || (s < b0 - 4000u * k && e > b0 - 4000u * (k + 1u));
            }
            for (int c = cu ? 0 : 1; c < 2; c++)
            {
                g_vr_cu[c][0]++;
                for (uint32_t k = 0; k < 3u; k++)
                    g_vr_cu[c][k + 1u] += w[k];
            }
        }
    }
    const uint64_t s0 = tsc();
    const float tw = g_vr_tan, th = tw * (9.0f / 16.0f);
    const bool pair = b >= VR_EYE_BASE;
    /* an eye pair covers the headset's whole field of view (the window inside it, black around); a TV buffer is the
     * window itself. Tangents: temple, nose, up, down, the right eye's mirrored */
    const float tan_l[4] = {pair ? g_vr_fov[0] : tw, pair ? g_vr_fov[1] : tw, pair ? g_vr_fov[2] : th, pair ? g_vr_fov[3] : th};
    const float tan_r[4] = {pair ? g_vr_fov[1] : tw, pair ? g_vr_fov[0] : tw, pair ? g_vr_fov[2] : th, pair ? g_vr_fov[3] : th};
    const uint32_t ew = pair ? g_vr_eye_w : VR_FRAME_W; /* one eye's rectangle of the texture */
    const uint32_t eh = pair ? g_vr_eye_h : VR_FRAME_H; /* its height (the source frame's for a TV buffer) */
    g_vr_stereo_frames += pair;

    uint8_t lp[0x148];
    memset(lp, 0, sizeof(lp));
    uint32_t *const u = (uint32_t *)lp;
    u[0x00 / 4] = 0x10;
    const uint32_t tw_tex = pair ? g_vr_tex_w : VR_FRAME_W; /* an eye pair's texture is the wider one */
    u[0x08 / 4] = tw_tex; /* the texture */
    u[0x0c / 4] = eh;
    u[0x10 / 4] = tw_tex;
    u[0x14 / 4] = eh;
    /* the sampler Hmd2 reads the texture with (HLA's): the address word, the LOD range, the filters. It takes no
     * notice of the address mode (0x92 and a clamp-to-border word behaved alike, console 2026-12-01): past an eye's
     * rectangle it reads on into the texture, which is why the eye pairs carry black guard bands */
    u[0x18 / 4] = 0x92;
    u[0x1c / 4] = 0x00fff000;
    u[0x20 / 4] = 0x05500000;
    u[0x28 / 4] = ew; /* each eye's rectangle in the texture (x, y follows its size) */
    u[0x2c / 4] = eh;
    u[0x30 / 4] = pair ? g_vr_guard : 0u;
    u[0x38 / 4] = ew;
    u[0x3c / 4] = eh;
    u[0x40 / 4] = pair ? g_vr_guard + ew + g_vr_guard : 0u;
    memcpy(lp + 0x48, tan_l, 16);
    memcpy(lp + 0x58, tan_r, 16);
    /* the render pose (pos @0x68, quat xyzw @0x74). An eye pair's is the head pose it was drawn from (vr_record), so
     * Hmd2 corrects only the head's motion since: a pose held fixed while the head turned made it read far past the
     * eye images (the other eye's picture at the side, the layer from behind; console 2026-12-01). A TV buffer is the
     * window itself: its pose is the window's facing. */
    vr_pose rp;
    memset(&rp, 0, sizeof(rp));
    if (pair)
        rp = s_last.pose;
    else
    {
        vr_pose head;
        if (vr_head_pose(disp, &head))
            vr_window_follow(head.quat, tw);
        vr_window_quat(rp.quat);
    }
    if (rp.quat[0] == 0.0f && rp.quat[1] == 0.0f && rp.quat[2] == 0.0f && rp.quat[3] == 0.0f)
        rp.quat[3] = 1.0f;
    memcpy(lp + 0x68, rp.pos, sizeof(rp.pos));
    memcpy(lp + 0x74, rp.quat, sizeof(rp.quat));
    *(uint64_t *)(lp + 0x88) = disp;
    *(uint64_t *)(lp + 0x90) = frame;
    u[0x98 / 4] = 100u; /* HLA's; Hmd2 refuses the layer at 50 (SetParam 0x8a720009, console 2026-12-04) */
    u[0xa0 / 4] = ew;
    u[0xa4 / 4] = eh;
    u[0xa8 / 4] = ew;
    u[0xac / 4] = eh;
    struct
    {
        void *layers;
        int32_t count, pad;
        void *ext;
    } param = {lp, 1, 0, nullptr};
    const uint64_t s1 = tsc();
    const int prc = g_vr.rep_set_param((uint32_t)b, frame, &param, nullptr);
    const uint64_t s2 = tsc();
    const int32_t src = sceVideoOutSubmitFlip(g_vr_vh, b, 2, (int64_t)frame);
    const uint64_t s3 = tsc();
    {
        const uint64_t all = TSC_NS(s0, s3), par = TSC_NS(s1, s2), flp = TSC_NS(s2, s3);
        g_vr_sub_max_ns = all > g_vr_sub_max_ns ? all : g_vr_sub_max_ns;
        g_vr_par_max_ns = par > g_vr_par_max_ns ? par : g_vr_par_max_ns;
        g_vr_flp_max_ns = flp > g_vr_flp_max_ns ? flp : g_vr_flp_max_ns;
        g_vr_sub_slow += all > 3000000ull;
    }
    g_vr_last_param_rc = prc;
    g_vr_last_submit_rc = src;
    if (prc == 0 && src == 0)
        g_vr_ok++;
    else
        g_vr_submit_fails++;
    if (g_vr_timing_on)
        vr_timing_sample();
    vr_grab_frame(pair, s_last.frame, rp, disp);
}

/* a file's text: -1 = no file, else its length (0 = empty). Up to SW_TEXT_MAX - 1 bytes from the switch cache
 * (loop_label_inline.inc sw_text: the housekeeping thread reads it, not this headset thread); longer (the banner's)
 * read here, only while the file is there */
static int vr_read_text(const char *path, char *text, size_t size)
{
    if (size <= SW_TEXT_MAX)
        return sw_text(path, text, size);
    if (!sw_on(path))
        return -1;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    const ssize_t n = read(fd, text, size - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    return n > 0 ? (int)n : 0;
}

/* a number from a file: `dflt` when there is no file, it is empty or its value is out of [lo, hi] */
static float vr_read_number(const char *path, float dflt, float lo, float hi)
{
    char text[32];
    const int n = vr_read_text(path, text, sizeof(text));
    const float v = n > 0 ? strtof(text, nullptr) : dflt;
    return v >= lo && v <= hi ? v : dflt;
}

/* ---- the message banner, drawn here (the VR thread) into g_vr_say and composited by vrstereo.comp (say_at) into both
 * eyes: fixed in the view, ~14 degrees below the centre, floating VR_SAY_DIST_M ahead. A pair recorded while it is
 * being drawn may show it torn, once ---- */
#define VR_SAY_FONT MF_ROWB /* DejaVu Sans Bold, 42 px: ~2 degrees tall at the banner's size */
#define VR_SAY_HALF_W 0.45f /* the bitmap's half width in tangents: VR_SAY_W texels across 0.9, ~1140 a tangent */
#define VR_SAY_Y (-0.25f)   /* its centre's tangent y */
#define VR_SAY_DIST_M 1.0f  /* each eye's copy sits half the baseline / this (tangents) toward the nose */
static const mf_glyph *vr_say_glyph(char ch)
{
    const uint32_t cp = (uint8_t)ch >= 0x20u && (uint8_t)ch < 0x7fu ? (uint8_t)ch : (uint32_t)'?';
    const mf_font &f = g_mf_fonts[VR_SAY_FONT];
    for (uint32_t i = f.first; i < (uint32_t)f.first + f.count; i++)
        if (g_mf_glyphs[i].cp == cp)
            return &g_mf_glyphs[i];
    return nullptr;
}
static float vr_say_width(const char *s, size_t n)
{
    float w = 0.0f;
    for (size_t i = 0; i < n && s[i]; i++)
        if (const mf_glyph *g = vr_say_glyph(s[i]))
            w += g->adv;
    return w;
}
static void vr_say_hide(void)
{
    g_vr_say_until = 0;
    if (!g_vr_say)
        return;
    __atomic_store_n(&g_vr_say[0], 0u, __ATOMIC_RELEASE);
    ps5vk_flush_cpu_cache(g_vr_say, 4u);
}
/* the menu panel (menu.inc menu_thread): wanted while the headset shows our pairs */
static bool vr_panel_wanted(void)
{
    return g_vr_panel != nullptr && vr_active();
}
static bool vr_panel_shown(void)
{
    return g_vr_panel != nullptr && __atomic_load_n(&g_vr_panel[0], __ATOMIC_ACQUIRE) != 0u;
}
/* the menu's canvas (w x h, premultiplied RGBA, 16 bits a channel) into the panel, shown fixed in the view in both eyes
 * at the banner's distance. Written while the previous picture may still be read: a pair can show it half new, once */
static void vr_panel_show(const uint16_t *cv, uint32_t w, uint32_t h)
{
    uint32_t *const p = g_vr_panel;
    if (!p || w != VR_PANEL_W || h != VR_PANEL_H)
        return;
    uint32_t *const tx = p + 8;
    for (uint32_t i = 0; i < w * h; i++)
    {
        const uint16_t *c = cv + (size_t)i * 4u;
        tx[i] = (uint32_t)((c[0] * 255u + 32767u) / 65535u) | (uint32_t)((c[1] * 255u + 32767u) / 65535u) << 8 |
                (uint32_t)((c[2] * 255u + 32767u) / 65535u) << 16 | (uint32_t)((c[3] * 255u + 32767u) / 65535u) << 24;
    }
    const float ipd_m = g_vr_ipd_mm > 0.0f ? g_vr_ipd_mm * 0.001f : 0.0f;
    const float hdr[4] = {ipd_m * 0.5f / VR_SAY_DIST_M, VR_PANEL_Y, VR_PANEL_HALF_W,
                          VR_PANEL_HALF_W * (float)h / (float)w};
    memcpy(&p[1], hdr, sizeof(hdr));
    p[5] = w;
    p[6] = h;
    ps5vk_flush_cpu_cache(p, (size_t)VR_PANEL_WORDS * 4u);
    __atomic_store_n(&p[0], 1u, __ATOMIC_RELEASE);
    ps5vk_flush_cpu_cache(p, 4u);
}
static void vr_panel_hide(void)
{
    if (!g_vr_panel || !g_vr_panel[0])
        return;
    __atomic_store_n(&g_vr_panel[0], 0u, __ATOMIC_RELEASE);
    ps5vk_flush_cpu_cache(g_vr_panel, 4u);
}
/* the eye-tracking probe (VR_GAZE_FLAG) and foveation (VR_FOVEATE_FLAG), in the VR thread after each frame: the gaze
 * stream on, the newest sample read, a green ring at its direction (the panel header's word 7: x, y tangents, 16 bits
 * each, t x 8192 + 32768; 0 = none), the foveation's centre (the banner header's word 7: vrstereo.comp fovea()) and a
 * `gaze:` line a second */
static bool g_vr_gaze_on = false;
static volatile float g_vr_gaze_dx = 0.0f, g_vr_gaze_dy = 0.0f; /* radians */
static volatile uint32_t g_vr_foveate_deg = 0;
static volatile bool g_vr_foveate_fixed = false; /* VR_FOVEATE_FIXED_FLAG */
static void vr_gaze_poll(void)
{
    static uint32_t s_lost = 0, s_fovea = 0;
    const auto set_fovea = [](uint32_t v) {
        if (!g_vr_say || g_vr_say[7] == v)
            return;
        __atomic_store_n(&g_vr_say[7], v, __ATOMIC_RELEASE);
        ps5vk_flush_cpu_cache(&g_vr_say[7], 4u);
    };
    static bool s_started = false;
    static uint64_t s_next_us = 0;
    static uint32_t s_reads = 0, s_valid = 0;
    const auto set_ring = [](uint32_t v) {
        if (!g_vr_panel || g_vr_panel[7] == v)
            return;
        __atomic_store_n(&g_vr_panel[7], v, __ATOMIC_RELEASE);
        ps5vk_flush_cpu_cache(&g_vr_panel[7], 4u);
    };
    const uint32_t fov_deg = g_vr_foveate_deg;
    const bool fixed = g_vr_foveate_fixed;
    if (fixed || (!g_vr_gaze_on && !fov_deg))
    { /* no tracking: the foveation (if on) in the middle of the view */
        set_fovea(fixed && fov_deg ? (fov_deg > 255u ? 255u : fov_deg) << 24 | 2048u | 2048u << 12 : 0u);
        s_fovea = 0, s_lost = 0;
        if (s_started)
        {
            const int rc = g_vr.gaze_stop();
            s_started = false;
            set_ring(0u);
            flog(VR_LOG, "gaze: off%s (InternalGazeStop -> 0x%08x)\n", fixed ? " - foveation stationary" : "",
                 (unsigned)rc);
        }
        return;
    }
    if (!s_started)
    {
        const int rc = g_vr.gaze_start();
        s_started = true;
        s_reads = s_valid = 0;
        s_next_us = 0;
        flog(VR_LOG, "gaze: on (InternalGazeStart -> 0x%08x)\n", (unsigned)rc);
    }
    const vr_gaze_param prm = {sizeof(vr_gaze_param), g_vr.hmd, 0};
    vr_gaze_result r = {};
    r.size = sizeof(r);
    const int rc = g_vr.gaze_result(&prm, &r);
    s_reads++;
    /* eyes = both eyes seen (0 on a blink, and in a stream that never got going: status 0, the direction straight
     * ahead and every eye field 0 - console 2026-12-09, the stream started with VR at the game's start) */
    const bool ok = rc == 0 && r.status == 0 && r.eyes != 0 && r.dir[2] < -0.1f;
    float tx = 0.0f, ty = 0.0f;
    if (ok)
    {
        s_valid++;
        const float yaw = atan2f(r.dir[0], -r.dir[2]) + g_vr_gaze_dx;
        const float pitch = atan2f(r.dir[1], sqrtf(r.dir[0] * r.dir[0] + r.dir[2] * r.dir[2])) + g_vr_gaze_dy;
        tx = fmaxf(-3.9f, fminf(3.9f, tanf(fmaxf(-1.3f, fminf(1.3f, yaw)))));
        ty = fmaxf(-3.9f, fminf(3.9f, tanf(fmaxf(-1.3f, fminf(1.3f, pitch))) / cosf(yaw)));
    }
    set_ring(ok && g_vr_gaze_on ? (uint32_t)(tx * 8192.0f + 32768.5f) | (uint32_t)(ty * 8192.0f + 32768.5f) << 16
                                : 0u);
    if (ok)
    {
        s_lost = 0;
        s_fovea = (uint32_t)(fmaxf(-3.99f, fminf(3.99f, tx)) * 512.0f + 2048.5f) |
                  (uint32_t)(fmaxf(-3.99f, fminf(3.99f, ty)) * 512.0f + 2048.5f) << 12;
    }
    else if (++s_lost > 10u) /* a blink holds the last; a lost gaze: the middle of the view */
        s_fovea = 2048u | 2048u << 12;
    if (s_lost >= 270u)
    { /* 3 s with no eyes: the stream again, from the next poll (it does not recover by itself) */
        static uint32_t s_restarts = 0;
        const int src = g_vr.gaze_stop();
        s_started = false;
        s_lost = 0;
        if (++s_restarts <= 20u)
            flog(VR_LOG, "gaze: no eyes for 3 s - restarting the stream (InternalGazeStop -> 0x%08x, %u)\n",
                 (unsigned)src, s_restarts);
    }
    set_fovea(fov_deg ? (fov_deg > 255u ? 255u : fov_deg) << 24 | (s_fovea ? s_fovea : 2048u | 2048u << 12) : 0u);
    if (!g_vr_gaze_on) /* the gaze: line comes with the probe (VR_GAZE_FLAG), not with foveation */
        return;
    const uint64_t now = sceKernelGetProcessTime();
    if (now < s_next_us)
        return;
    s_next_us = now + 1000000u;
    flog(VR_LOG, "gaze: GetResult -> 0x%08x | status %d time %llu eyes %u | dir %.3f %.3f %.3f (%.1f right, %.1f up "
         "deg) | more %08x %08x %08x %08x %08x %08x (%g %g %g %g %g %g) | valid %u of %u reads\n",
         (unsigned)rc, r.status, (unsigned long long)r.time, r.eyes, (double)r.dir[0], (double)r.dir[1],
         (double)r.dir[2], (double)(atanf(tx) * 57.29578f), (double)(atanf(ty) * 57.29578f), r.more[0], r.more[1],
         r.more[2], r.more[3], r.more[4], r.more[5], (double)__builtin_bit_cast(float, r.more[0]),
         (double)__builtin_bit_cast(float, r.more[1]), (double)__builtin_bit_cast(float, r.more[2]),
         (double)__builtin_bit_cast(float, r.more[3]), (double)__builtin_bit_cast(float, r.more[4]),
         (double)__builtin_bit_cast(float, r.more[5]), s_valid, s_reads);
    s_reads = s_valid = 0;
}
/* text in a dark rounded box, word-wrapped to the banner's width ("|" or a newline also breaks it; past VR_SAY_LINES
 * lines the last ends in "..."); shown for ns, or until hidden (ns 0). The bitmap's rows follow the lines. */
static void vr_say_show(const char *text, uint64_t ns)
{
    uint32_t *const h = g_vr_say;
    if (!h)
        return;
    const float LINE_H = 54.0f, PAD_X = 30.0f, PAD_Y = 16.0f, R = 22.0f;
    const float max_w = (float)VR_SAY_W - 2.0f * PAD_X - 4.0f;
    static char ln[VR_SAY_LINES][128];
    int nl = 0;
    size_t cur = 0; /* the line being filled: ln[nl], cur characters */
    bool more = false;
    const auto flush = [&]() {
        if (nl == VR_SAY_LINES)
        {
            more = true;
            return;
        }
        ln[nl][cur] = 0;
        nl++;
        cur = 0;
    };
    for (const char *p = text; *p && !more;)
    {
        if (*p == '|' || *p == '\n')
        {
            flush();
            p++;
            continue;
        }
        if (*p == ' ' || *p == '\r' || *p == '\t')
        {
            p++;
            continue;
        }
        size_t wl = 0; /* the next word */
        while (p[wl] && p[wl] != ' ' && p[wl] != '|' && p[wl] != '\n' && p[wl] != '\r' && p[wl] != '\t')
            wl++;
        const size_t sep = cur ? 1u : 0u;
        if (cur && (vr_say_width(ln[nl], cur) + vr_say_width(" ", 1) + vr_say_width(p, wl) > max_w ||
                    cur + sep + wl >= sizeof(ln[0])))
        {
            flush();
            continue; /* the word starts the next line */
        }
        if (nl == VR_SAY_LINES)
        {
            more = true; /* text left, no line for it */
            break;
        }
        if (sep)
            ln[nl][cur++] = ' ';
        for (size_t i = 0; i < wl; i++) /* a word wider than a line breaks where it reaches the edge */
        {
            if (cur + 1u >= sizeof(ln[0]) || vr_say_width(ln[nl], cur) + vr_say_width(p + i, 1) > max_w)
            {
                flush();
                if (more || nl == VR_SAY_LINES)
                {
                    more = true;
                    break;
                }
            }
            ln[nl][cur++] = p[i];
        }
        p += wl;
    }
    if (cur && !more)
        flush();
    if (more && nl > 0) /* cut: the last line ends in "..." */
    {
        char *last = ln[nl - 1];
        size_t n = strlen(last);
        while (n && vr_say_width(last, n) + vr_say_width("...", 3) > max_w)
            n--;
        snprintf(last + n, sizeof(ln[0]) - n, "...");
    }
    if (nl == 0)
    {
        vr_say_hide();
        return;
    }
    float tw = 0.0f;
    for (int i = 0; i < nl; i++)
        tw = fmaxf(tw, vr_say_width(ln[i], sizeof(ln[0])));
    const float bw = fminf(tw + 2.0f * PAD_X, (float)VR_SAY_W - 2.0f), bh = (float)nl * LINE_H + 2.0f * PAD_Y;
    const uint32_t rows = (uint32_t)bh + 2u < VR_SAY_H ? (uint32_t)bh + 2u : VR_SAY_H;
    const float cx = (float)VR_SAY_W * 0.5f, cy = (float)rows * 0.5f;
    __atomic_store_n(&h[0], 0u, __ATOMIC_RELEASE); /* hidden while it is drawn */
    uint16_t *const tx = (uint16_t *)(h + 8);
    memset(tx, 0, (size_t)VR_SAY_W * rows * 2u);
    /* the box: grey 0.06 at 0.85, its edge anti-aliased over a texel */
    const uint32_t x0 = (uint32_t)fmaxf(cx - bw * 0.5f - 1.0f, 0.0f), x1 = (uint32_t)fminf(cx + bw * 0.5f + 1.0f, (float)VR_SAY_W);
    for (uint32_t y = 0; y < rows; y++)
        for (uint32_t x = x0; x < x1; x++)
        {
            const float qx = fabsf((float)x + 0.5f - cx) - (bw * 0.5f - R);
            const float qy = fabsf((float)y + 0.5f - cy) - (bh * 0.5f - R);
            const float ox = fmaxf(qx, 0.0f), oy = fmaxf(qy, 0.0f);
            const float d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - R;
            const float a = fminf(fmaxf(0.5f - d, 0.0f), 1.0f) * 0.85f;
            tx[y * VR_SAY_W + x] = (uint16_t)((uint32_t)(0.06f * a * 255.0f + 0.5f) | (uint32_t)(a * 255.0f + 0.5f) << 8);
        }
    /* the text: white, centred line by line */
    for (int i = 0; i < nl; i++)
    {
        float pen = cx - vr_say_width(ln[i], sizeof(ln[0])) * 0.5f;
        const int top = (int)(cy - (float)nl * LINE_H * 0.5f + (float)i * LINE_H + 2.0f);
        for (const char *s = ln[i]; *s; s++)
        {
            const mf_glyph *g = vr_say_glyph(*s);
            if (!g)
                continue;
            for (int j = 0; j < g->h; j++)
                for (int k = 0; k < g->w; k++)
                {
                    const int x = (int)(pen + 0.5f) + g->xoff + k, y = top + g->yoff + j;
                    if (x < 0 || x >= (int)VR_SAY_W || y < 0 || y >= (int)rows)
                        continue;
                    const uint32_t n = (uint32_t)(j * g->w + k);
                    const float cov = (float)((g_mf_bits[g->off + (n >> 1)] >> ((n & 1u) * 4u)) & 15u) * (1.0f / 15.0f);
                    if (cov <= 0.0f)
                        continue;
                    uint16_t &t = tx[(uint32_t)y * VR_SAY_W + (uint32_t)x];
                    const float g0 = (float)(t & 0xffu) * (1.0f / 255.0f), a0 = (float)(t >> 8) * (1.0f / 255.0f);
                    const float g1 = cov + g0 * (1.0f - cov), a1 = cov + a0 * (1.0f - cov);
                    t = (uint16_t)((uint32_t)(g1 * 255.0f + 0.5f) | (uint32_t)(a1 * 255.0f + 0.5f) << 8);
                }
            pen += g->adv;
        }
    }
    const float ipd_m = g_vr_ipd_mm > 0.0f ? g_vr_ipd_mm * 0.001f : 0.0f;
    const float hdr[4] = {ipd_m * 0.5f / VR_SAY_DIST_M, VR_SAY_Y, VR_SAY_HALF_W,
                          VR_SAY_HALF_W * (float)rows / (float)VR_SAY_W};
    memcpy(&h[1], hdr, sizeof(hdr));
    h[5] = VR_SAY_W;
    h[6] = rows;
    /* h[7] is the foveation's (vr_gaze_poll) */
    ps5vk_flush_cpu_cache(h, (8u + VR_SAY_W * rows / 2u) * 4u);
    __atomic_store_n(&h[0], 1u, __ATOMIC_RELEASE);
    ps5vk_flush_cpu_cache(h, 4u);
    g_vr_say_until = ns ? tsc() + NS_TO_TSC(ns) : 0;
}
/* the wheel's + (dir 1) / - (-1), the hotas reader thread (wheel.inc wheel_dial): this ride's eyes VR_RIDE_STEP_CM up /
 * down from the height in use, at once, nothing saved; a new vehicle starts from its default (vr_ride_raise).
 * vr_say_poll shows the height in the headset */
static void vr_seat_step(int dir)
{
    const uint64_t veh = vr_vehicle();
    if (!veh || (!vr_two_wheels(veh) && hotas_kind(veh) != 0))
        return; /* on foot, or an aircraft */
    if (veh != g_vr_ride_veh)
    {
        g_vr_ride_adj = 0.0f;
        g_vr_ride_veh = veh;
    }
    const bool bike = vr_two_wheels(veh);
    const float to = fmaxf(-0.3f, fminf(bike ? 0.8f : 0.4f, vr_ride_raise(veh) + dir * VR_RIDE_STEP_CM * 0.01f));
    g_vr_ride_adj = to - (bike ? g_vr_bike_raise : g_vr_car_raise);
    g_vr_ride_note = ((g_vr_ride_note >> 16) + 1u) << 16 | ((uint32_t)((int)roundf(to * 100.0f) + 128) & 0xffu);
}
/* the VR thread, every 0.5 s: VR_SAY_FLAG new or changed -> its text, shown until the file goes (or an answer removes
 * it); the pad's answers -> VR_ANSWERS_LOG and the banner for 2.5 s; a timed banner's time up -> hidden */
static void vr_say_poll(void)
{
    struct stat st;
    bool have = sw_on(VR_SAY_FLAG) && stat(VR_SAY_FLAG, &st) == 0; /* stat only while it is there (its time) */
    /* a message is for the session it was written in: shown until answered or its file is deleted, it had no end, so
     * one left behind came back at every launch (console 2026-12-04: "Exposure test done - thanks" for a whole
     * evening). The first poll runs as frame generation loads: a file older than that is an earlier session's */
    static time_t s_start = 0;
    if (!s_start)
    {
        s_start = time(nullptr);
        if (have && st.st_mtim.tv_sec < s_start)
        {
            unlink(VR_SAY_FLAG);
            have = false;
            flog(VR_LOG, "say: an earlier session's message removed (%s)\n", VR_SAY_FLAG);
        }
    }
    const int64_t m = have ? (int64_t)st.st_mtim.tv_sec * 1000000000ll + (int64_t)st.st_mtim.tv_nsec : 0;
    if (have && m != g_vr_say_mtime)
    {
        char text[512];
        if (vr_read_text(VR_SAY_FLAG, text, sizeof(text)) > 0)
        {
            vr_say_show(text, 0);
            g_vr_say_from_file = g_vr_say != nullptr;
            flog(VR_LOG, "say: %s%s\n", text, g_vr_say ? "" : " (not shown: no eye pairs)");
        }
    }
    else if (!have && g_vr_say_from_file)
    {
        vr_say_hide();
        g_vr_say_from_file = false;
    }
    g_vr_say_mtime = m;
    /* L1 + R1 + Triangle (g_vr_recenter_w), or the flight stick's L3 (hotas.inc g_hotas_recenter_w, owner 2026-12-05):
     * both counters only grow, so their sum does */
    const uint32_t rw = __atomic_load_n(&g_vr_recenter_w, __ATOMIC_ACQUIRE) +
                        __atomic_load_n(&g_hotas_recenter_w, __ATOMIC_ACQUIRE);
    if (rw != g_vr_recenter_r)
    {
        g_vr_recenter_r = rw;
        g_vr_head_recenter = true;
        flog(VR_LOG, "recenter: L1 + R1 + Triangle or the flight stick's L3 (head tracking %s)\n",
             g_vr_head_on ? "on" : "off");
        if (!g_vr_say_from_file)
            vr_say_show("View recentred", 1500000000ull);
    }
    { /* a paddle's new radio station (wheel.inc radio_note_log): its name for 2 s */
        static uint32_t s_radio = 0;
        const uint32_t rn = __atomic_load_n(&g_radio_name_seq, __ATOMIC_ACQUIRE);
        if (rn != s_radio)
        {
            s_radio = rn;
            char t[64];
            snprintf(t, sizeof(t), "%s", g_radio_name);
            if (!g_vr_say_from_file)
                vr_say_show(t, 2000000000ull);
        }
    }
    { /* the wheel's L3 (wheel.inc win_toggle): the windows' new state for 1.5 s */
        static uint32_t s_win = 0;
        const uint32_t wn = g_win_note;
        if (wn != s_win)
        {
            s_win = wn;
            const unsigned code = (wn >> 1) & 0x7fu;
            if (!g_vr_say_from_file)
                vr_say_show(code ? "Windows: not here" : wn & 1u ? "Windows up" : "Windows down", 1500000000ull);
        }
    }
    { /* the wheel's R2 button (wheel.inc eng_tick): the engine's new state for 1.5 s */
        static uint32_t s_eng = 0;
        const uint32_t en = g_eng_done;
        if (en != s_eng)
        {
            s_eng = en;
            if (!g_vr_say_from_file)
                vr_say_show((en >> 12) & 0xfu ? "Engine: not here" : en & 1u ? "Engine on" : "Engine off", 1500000000ull);
        }
    }
    { /* the wheel's L2 button (wheel.inc ad_note): Auto Drive for 1.5 s */
        static uint32_t s_ad = 0;
        const uint32_t an = g_ad_done;
        if (an != s_ad)
        {
            s_ad = an;
            static const char *const SAY[] = {"Auto Drive to waypoint", "Auto Drive: not here", "Auto Drive: no waypoint",
                                              "Auto Drive off", "Auto Drive off: you drive", "Auto Drive: arrived"};
            const unsigned code = (an >> 12) & 0xfu;
            if (!g_vr_say_from_file && code < 6)
                vr_say_show(SAY[code], 1500000000ull);
        }
    }
    if (!vr_seated()) /* out of the vehicle: the next ride starts from its default */
        g_vr_ride_veh = 0;
    { /* the wheel's + / - (vr_seat_step): the height for 1.5 s */
        static uint32_t s_note = 0;
        const uint32_t sn = g_vr_ride_note;
        if (sn != s_note)
        {
            s_note = sn;
            char t[48];
            snprintf(t, sizeof(t), "Eye height %+d cm (this ride)", (int)(sn & 0xffu) - 128);
            flog(VR_LOG, "ride: %s\n", t);
            if (!g_vr_say_from_file)
                vr_say_show(t, 1500000000ull);
        }
    }
    for (const uint32_t w = __atomic_load_n(&g_vr_ans_w, __ATOMIC_ACQUIRE); g_vr_ans_r != w; g_vr_ans_r++)
    {
        const bool yes = g_vr_ans[g_vr_ans_r & 15u] != 0;
        flog(VR_ANSWERS_LOG, "%lld %s\n", (long long)time(nullptr), yes ? "YES" : "NO");
        flog(VR_LOG, "answer: %s\n", yes ? "YES" : "NO");
        if (g_vr_say_from_file) /* the question is answered */
        {
            unlink(VR_SAY_FLAG);
            g_vr_say_from_file = false;
            g_vr_say_mtime = 0;
        }
        vr_say_show(yes ? "YES - sent" : "NO - sent", 2500000000ull);
    }
    if (g_vr_say_until && tsc() >= g_vr_say_until)
        vr_say_hide();
}
/* START IN FIRST PERSON (VR on): the "First person" patch (ZiZc3's, built in while VR is on: native/one/patches.inc
 * fp-toggle) toggles first / third person on foot with R3 + D-pad right; the game starts in third person, so each VR
 * session began with that press by hand (console 2026-12-10).
 * Here the press is made once for each view-mode controller, while it is in third person on foot, the game running
 * (not paused) for 3 s - a controller already in first person counts as done, so switching back by hand stays.
 * The controller: the game's registry (count u32 0xd827360, table u64 0xd827368, key 0x2b95ea5e in its home group of
 * 16 slots at +0x10 / +0x18 each 16 bytes, group 0x572bd4 & (count - 1), 0x110 bytes) - VI-Patch's fov_fp.asm isfp;
 * its int +0x98: 0 third person, 2 first person. Only with the patch in the game (the payload's built-in fp-toggle,
 * listed in VR_GAME_PATCHES_FILE): the buttons alone do other things. Not by reading the hook's bytes: the game's code pages are
 * execute-only, and that read crashed the game (console 2026-12-10). At most 3 presses a controller, 3 s apart.
 * [guess: a new controller each load] */
#define VR_FP_REG_CNT 0xd827360ull
#define VR_FP_REG_TBL 0xd827368ull
#define VR_FP_KEY 0x2b95ea5eu
#define VR_FP_HASH 0x572bd4u
static uint64_t vr_fp_ctrl(void)
{
    const uint32_t count = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + VR_FP_REG_CNT);
    const uint64_t tbl = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + VR_FP_REG_TBL);
    if (!count || !tbl)
        return 0;
    const uint64_t g = tbl + (uint64_t)((count - 1u) & VR_FP_HASH) * 0x110u;
    for (uint32_t s = 0; s < 16u; s++)
        if (*(volatile uint32_t *)(uintptr_t)(g + 0x10u + s * 16u) == VR_FP_KEY)
            return *(volatile uint64_t *)(uintptr_t)(g + 0x18u + s * 16u);
    return 0;
}
static void vr_fp_tick(uint64_t now)
{
    static uint64_t done = 0, seen = 0, since = 0;
    static int tries = 0;
    static bool said_patch = false;
    if (!g_vr_fp_start || !vr_active() || g_vr_paused)
    {
        since = 0;
        return;
    }
    const uint64_t ctrl = vr_fp_ctrl();
    if (!ctrl || ctrl == done)
        return;
    if (ctrl != seen)
        seen = ctrl, since = 0, tries = 0;
    const int mode = *(volatile int32_t *)(uintptr_t)(ctrl + 0x98u);
    if (mode == 2)
    {
        done = ctrl;
        flog(VR_LOG, "first person: %s\n", tries ? "on (our R3 + D-pad right)" : "already on");
        return;
    }
    /* on foot: not seated in a vehicle (vr_seated). Not +0x60 of the camera frame (the pad hook's): 0.2 on foot in
     * first person but 1.5 in third */
    const bool on_foot = !vr_seated();
    if (mode != 0 || !on_foot)
    {
        since = 0;
        return;
    }
    if (!g_vr_fp_patch)
    {
        if (!said_patch)
            flog(VR_LOG, "first person: the \"First person\" patch is not in the game - no start in first person\n");
        said_patch = true;
        done = ctrl;
        return;
    }
    if (!since)
        since = now;
    if (now - since < NS_TO_TSC(3000000000ull))
        return;
    if (tries >= 3)
    {
        done = ctrl;
        flog(VR_LOG, "first person: still third person after 3 presses - left as it is\n");
        return;
    }
    tries++;
    since = now;
    g_vr_fp_press_until = now + NS_TO_TSC(150000000ull);
    flog(VR_LOG, "first person: third person on foot - pressing R3 + D-pad right (%d of 3)\n", tries);
}

/* the loader's view of USB (ps5fg.c vr_hmd_note): false only when it reads "0" (no PS VR2 connected); no file (an
 * older loader) = present, as before. Without a headset the flag alone wants nothing: Hmd2 called without one brings up
 * the system's "you need PlayStation VR2" screen in a game marked as a PS VR2 title, and the generator, the frame
 * count and the menu would stay set up for a headset that is not there (console 2026-12-04: "30 real, 30 gen" and the
 * VR menu on the TV) */
static bool vr_hmd_present(void)
{
    char h[4];
    return !(sw_text(VIVR_DIR "ps5-fg-vr-hmd", h, sizeof(h)) > 0 && h[0] == '0');
}

/* LIVE PSSR SCALE (the VR resolution row between PSSR values, a PS5 Pro). The built-in pssr-NN (patches/make_xml.py
 * pssr_scale) sends PSSR's render-size function through a stub that takes the scale from the float at
 * VR_VA_PSSR_APPLIED (0: the launch's), and copies VR_VA_PSSR_WANT into it only while the game runs its device reset
 * (VR_IN_RESET), where it re-makes its render targets from the new size: queries before it keep the targets' size
 * (upstream's upscale_live.inc rule). Here: /data/vivr/ps5-fg-vr-res changed to a PSSR value at most the launch's (the
 * boot-time targets are the launch's size) writes WANT and sets the game's reset request byte, as its own setter
 * 0x852f9a0 does, only with the renderer up, no reset pending or running and PSSR the active upscaler (kind 5);
 * again every 3 s while APPLIED differs, 8 times at most. The UI layer moves with the scale (upstream #183): HUD in
 * view is off from the request until the new scale runs, then on with that scale's layer (VR_UI_PSSR). */
#define VR_VA_PSSR_WANT 0xe7c5fb0u
#define VR_VA_PSSR_APPLIED 0xe7c5fb4u
static_assert(VR_VA_PSSR_WANT >= 0xe7c55d8u && VR_VA_PSSR_APPLIED + 4u <= VR_VA_FOV_AIM,
              "the free .bss after mv_pub, below the FOV wrapper's floats");
/* make_xml.py heat_haze_live: its stub answers "no heat-haze layer" while this byte is 1 (0 as the game starts;
 * vr_haze_poll) */
#define VR_VA_HAZE_OFF 0xe7c5facu
static_assert(VR_VA_HAZE_OFF >= 0xe7c55d8u && VR_VA_HAZE_OFF + 4u <= VR_VA_PSSR_WANT, "the free .bss below WANT");
#define VR_RESET_PENDING (GAME_BASE + 0xe3bdd40ull) /* byte: the game's device-reset request */
#define VR_IN_RESET (GAME_BASE + 0xe3bdd41ull)      /* byte: 1 while 0x852fa50 runs a reset */
#define VR_RENDERER_UP (GAME_BASE + 0xe38418cull)   /* byte: the game asks for a reset only when this is 1 */
#define VR_UPSCALER_KIND (GAME_BASE + 0xb3d2158ull) /* the active upscaler's kind: 5 PSSR, 6 the fallback */
/* a Pro's VR render resolution with no /data/vivr/ps5-fg-vr-res: PSSR 45 % (native/one/patches.inc GP_VR_PSSR_DEFAULT;
 * the menu's PSSR row, menu.inc mvr_dflt) */
#define VR_PSSR_DEFAULT 45
static void vr_pssr_live_poll(void)
{
    static int s_want = 0, s_refused = 0, s_tries = 0, s_ui = 0, s_ui_said = 0;
    static uint64_t s_next = 0;
    if (!g_vr_pssr_launch)
        return;
    if (!s_want)
        s_want = g_vr_pssr_launch; /* the row starts at the launch's value: nothing to switch */
    /* no switch: a Pro's default (a PSSR launch is a Pro's), so the menu's pick back to it, which removes the switch,
     * switches back live */
    int p = (int)(vr_read_number(VIVR_DIR "ps5-fg-vr-res", (float)VR_PSSR_DEFAULT, 0.0f, 2000.0f) + 0.5f);
    if (p == 50)
        p = 52; /* a flag the former 50 % rung saved (native/one/patches.inc gp_vr_res) */
    if (vr_pssr_rung(p) && p != s_want)
    {
        if (p > g_vr_pssr_launch)
        {
            if (p != s_refused)
                flog(VR_LOG, "pssr live: %d %% is above this launch's %d %% (its targets are that size): at the next "
                             "launch\n", p, g_vr_pssr_launch);
            s_refused = p;
            return;
        }
        s_want = p;
        s_tries = 0;
        s_next = 0;
        *(volatile float *)(uintptr_t)(GAME_BASE + VR_VA_PSSR_WANT) = vr_pssr_scale(p);
        if (g_vr_ui_known)
            flog(VR_LOG, "pssr live: HUD in view off until the switch is done (the UI layer moves with the scale)\n");
        g_vr_ui_known = false;
        uiauto_rescan(); /* the UI layer moves with the scale: re-find it for base PS5 / non-rung scales (no VR_UI_PSSR entry) */
        s_ui = s_ui_said = 0;
        g_vr_pssr_switched = true; /* AUTO turns the heat haze off from here on (vr_haze_poll) */
        flog(VR_LOG, "pssr live: %d %% wanted (%dx%d; launched at %d %%)\n", p, (int)(3840.0f * vr_pssr_scale(p) + 0.5f),
             (int)(2160.0f * vr_pssr_scale(p) + 0.5f), g_vr_pssr_launch);
    }
    if (!s_want)
        return;
    const float applied = *(volatile float *)(uintptr_t)(GAME_BASE + VR_VA_PSSR_APPLIED);
    const float now_scale = applied != 0.0f ? applied : vr_pssr_scale(g_vr_pssr_launch);
    if (fabsf(now_scale - vr_pssr_scale(s_want)) < 0.001f)
    {
        g_vr_pssr_now = s_want;
        if (s_tries)
        {
            /* the reset that carried this switch has landed: bump the heat-haze reset count so the render thread
             * re-zeroes the haze input even if the game reused the same object / descriptor (haze_reset.inc) */
            __atomic_add_fetch(&g_hz_reset_req, 1u, __ATOMIC_RELEASE);
            flog(VR_LOG, "pssr live: %d %% running (after %d reset request%s)\n", s_want, s_tries, s_tries > 1 ? "s" : "");
        }
        s_tries = 0;
        /* HUD in view again: this scale's UI layer, once all of it is mapped (asked each poll, said once) */
        if (!g_vr_ui_known && s_ui != s_want)
        {
            char from[32];
            snprintf(from, sizeof(from), "the PSSR %d %% table", s_want);
            const uint32_t *const w = vr_ui_pssr_words(s_want);
            if (w && vr_ui_offer(w, from, s_ui_said != s_want))
                s_ui = s_want;
            s_ui_said = s_want;
        }
        return;
    }
    const uint64_t now = tsc();
    if (s_tries >= 8 || now < s_next)
        return;
    const uint8_t up = *(volatile uint8_t *)(uintptr_t)VR_RENDERER_UP;
    const uint8_t pend = *(volatile uint8_t *)(uintptr_t)VR_RESET_PENDING;
    const uint8_t inr = *(volatile uint8_t *)(uintptr_t)VR_IN_RESET;
    const uint32_t kind = *(volatile uint32_t *)(uintptr_t)VR_UPSCALER_KIND;
    if (up != 1 || pend || inr || kind != 5u)
    {
        s_next = now + NS_TO_TSC(500000000ull);
        return;
    }
    *(volatile uint8_t *)(uintptr_t)VR_RESET_PENDING = 1; /* what the game's 0x852f9a0 does */
    s_tries++;
    s_next = now + NS_TO_TSC(3000000000ull);
    flog(VR_LOG, "pssr live: the game's reset requested for %d %% (try %d of 8; running %.0f %%)\n", s_want, s_tries,
         (double)(now_scale * 100.0f));
    if (s_tries == 8)
        flog(VR_LOG, "pssr live: %d %% did not take after 8 resets - giving up until the row changes\n", s_want);
}

/* THE HEAT HAZE (make_xml.py heat_haze_live's byte): the VR patches page's Heat haze row, read each poll. OFF (1) and
 * ON (2): at once, whatever the switches. AUTO (no file): on. c97 turned it off after this launch's first live PSSR
 * switch (a switch could leave the haze drawn over everything beyond ~30 m until a restart, and turning it off and on
 * again did not clear that; console 2026-12-04). Since v0.2.2 the heat-haze reset fix (haze_reset.inc; #194) zeroes the
 * haze input after every reset, which clears that shimmer, so AUTO now keeps the haze ON - unless that fix is switched
 * off (ps5-fg-haze-reset-off -> g_hz_off), when AUTO falls back to c97's off-after-the-first-switch. */
#define VR_HAZE_FLAG VIVR_DIR "ps5-fg-vr-haze"
static void vr_haze_poll(void)
{
    if (!g_vr_haze_live)
        return;
    const int mode = (int)(vr_read_number(VR_HAZE_FLAG, 0.0f, 0.0f, 2.0f) + 0.5f);
    const uint8_t off = mode == 1 || (mode == 0 && g_vr_pssr_switched && g_hz_off);
    volatile uint8_t *const b = (volatile uint8_t *)(uintptr_t)(GAME_BASE + VR_VA_HAZE_OFF);
    if (*b == off)
        return;
    *b = off;
    flog(VR_LOG, "heat haze %s (%s)\n", off ? "off" : "on",
         mode == 1   ? "menu: OFF"
         : mode == 2 ? "menu: ON"
         : off       ? "AUTO: off after a live PSSR switch (the heat-haze reset fix is off), which can leave it over "
                       "everything far away"
                     : "AUTO: on (the heat-haze reset fix zeroes the haze input after each reset)");
}

/* VR wanted: VR_OFF_FLAG absent. VR_FLAG's content, a number = the window's half-width tangent, `auto` (also no file) =
 * the game's field of view (vr_record). The baseline file's, the eye baseline in mm (0 = flat). */
static bool vr_poll_flag(void)
{
    if (sw_on(VR_OFF_FLAG))
        return false;
    char text[32];
    int n = vr_read_text(VR_FLAG, text, sizeof(text));
    if (n < 0)
        n = snprintf(text, sizeof(text), "auto");
    const bool autosize = strncmp(text, "auto", 4) == 0;
    if (autosize != g_vr_tan_auto)
    {
        g_vr_tan_auto = autosize;
        flog(VR_LOG, "window: %s\n", autosize ? "auto (the game's field of view: true size)" : "a fixed size");
    }
    if (autosize)
    {
        const float v = n > 4 ? strtof(text + 4, nullptr) : 1.0f;
        const float sc = v >= 0.5f && v <= 2.0f ? v : 1.0f;
        if (sc != g_vr_tan_scale)
        {
            g_vr_tan_scale = sc;
            flog(VR_LOG, "window: auto, %.3f x the game's field of view\n", (double)sc);
        }
    }
    if (!autosize)
    {
        const float v = n > 0 ? strtof(text, nullptr) : VR_TAN_DEFAULT;
        const float tan = v >= 0.1f && v <= 3.0f ? v : VR_TAN_DEFAULT;
        if (tan != g_vr_tan)
        {
            g_vr_tan = tan;
            flog(VR_LOG, "window: half-width tangent %.3f (%.0f degrees wide)\n", (double)tan,
                 (double)(2.0f * atanf(tan) * 57.29578f));
        }
    }
    const float ipd = vr_read_number(VR_IPD_FLAG, VR_IPD_DEFAULT, 0.0f, 1000.0f);
    if (ipd != g_vr_ipd_mm)
    {
        g_vr_ipd_mm = ipd;
        flog(VR_LOG, "stereo: baseline %.1f mm%s\n", (double)ipd, ipd > 0.0f ? "" : " (flat: the TV's frame in both eyes)");
    }
    const float cp = vr_read_number(VR_CAP_FLAG, VR_CAP_DEFAULT, 4.0f, 192.0f);
    if (cp != g_vr_cap)
    {
        g_vr_cap = cp;
        flog(VR_LOG, "stereo: largest disparity %.0f eye px\n", (double)cp);
    }
    const float sh = vr_read_number(VR_SHARP_FLAG, VR_SHARP_DEFAULT, 0.0f, 1.0f);
    if (sh != g_vr_sharp)
    {
        g_vr_sharp = sh;
        flog(VR_LOG, "stereo: sharpening %.2f\n", (double)sh);
    }
    const float wh = vr_read_number(VR_WHITE_FLAG, VR_WHITE_DEFAULT, 40.0f, 2000.0f);
    if (wh != g_vr_white)
    {
        g_vr_white = wh;
        flog(VR_LOG, "stereo: HDR white at %.0f nits\n", (double)wh);
    }
    const float gv = vr_read_number(VR_GAMMA_FLAG, VR_GAMMA_DEFAULT, 1.0f, 2.5f);
    if (gv != g_vr_gamma)
    {
        g_vr_gamma = gv;
        flog(VR_LOG, "stereo: gamma %.2f\n", (double)gv);
    }
    if (g_vr_warp_on)
    {
        const float wv = vr_read_number(VR_WARP_FLAG, VR_WARP_DEFAULT, 0.0f, 1.5f);
        if (wv != g_vr_warp)
        {
            vr_warp_fill(wv);
            g_vr_warp = wv;
            flog(VR_LOG, "stereo: lens matching %.2f\n", (double)wv);
        }
    }
    const float fv = vr_read_number(VR_EDGE_FADE_FLAG, VR_EDGE_FADE_DEFAULT, 0.0f, 25.0f);
    if (fv != g_vr_edge_fade)
    {
        g_vr_edge_fade = fv;
        flog(VR_LOG, "stereo: window edges fade over %.1f degrees\n", (double)fv);
    }
    {
        const bool fine = !sw_on(VR_BILINEAR_FLAG);
        if (fine != g_vr_fine)
        {
            g_vr_fine = fine;
            flog(VR_LOG, "stereo: frame read %s\n", fine ? "Catmull-Rom" : "bilinear (VR_BILINEAR_FLAG)");
        }
    }
    const float sv = vr_read_number(VR_STEADY_FLAG, VR_STEADY_DEFAULT, 0.02f, 1.0f);
    if (sv != g_vr_steady)
    {
        g_vr_steady = sv;
        flog(VR_LOG, "stereo: depth steadied over frames, this frame's share %.2f%s\n", (double)sv,
             sv >= 1.0f ? " (off: each frame's own)" : "");
    }
    const uint32_t hv = (uint32_t)(vr_read_number(VR_HOLD_FLAG, (float)VR_HOLD_DEFAULT, 0.0f, 8.0f) + 0.5f);
    if (hv != g_vr_hold)
    {
        g_vr_hold = hv;
        flog(VR_LOG, "stereo: a thin line's depth held through %u missed frames%s\n", (unsigned)hv, hv ? "" : " (off)");
    }
    const bool mirror = sw_on(VR_FILL_MIRROR_FLAG);
    if (mirror != g_vr_fill_mirror)
    {
        g_vr_fill_mirror = mirror;
        flog(VR_LOG, "stereo: holes beside near objects %s\n", mirror ? "mirror the background" : "blur the background");
    }
    { /* the gap fill on trial: the first switch present (VR_FILL_CONEXL_FLAG's comment) */
        static const struct
        {
            const char *path, *name;
            uint32_t fill;
        } fills[] = {{VR_FILL_CONEXL_FLAG, "cone-xl", 1u},
                     {VR_FILL_CONEWIDE_FLAG, "cone-wide", 2u},
                     {VR_FILL_GRADE_FLAG, "grade", 3u},
                     {VR_FILL_MIX50_FLAG, "mix50", 4u},
                     {VR_FILL_CONEROT_FLAG, "cone-rot", 5u}};
        static int logged = -1;
        uint32_t fill = 0u;
        const char *name = mirror ? "mirror" : "blur";
        for (const auto &f : fills)
            if (sw_on(f.path))
            {
                fill = f.fill;
                name = f.name;
                break;
            }
        char et[SW_TEXT_MAX];
        const uint32_t edges = vr_edges_width(vr_read_text(VR_FILL_EDGES_FLAG, et, sizeof(et)), et);
        const uint32_t band = vr_band_width(vr_read_text(VR_FILL_BAND_FLAG, et, sizeof(et)), et);
        g_vr_fill = fill;
        g_vr_edges = edges;
        if (band != g_vr_band)
        {
            g_vr_band = band;
            if (band)
                flog(VR_LOG, "fill band: %u eye px beside depth steps filled with the gap\n", (unsigned)band);
            else
                flog(VR_LOG, "fill band: off\n");
        }
        /* the fill drawn and its edges, logged once a change */
        const int key = (fill != 0u ? (int)fill + 1 : (mirror ? 1 : 0)) | (int)(edges << 8);
        if (key != logged)
        {
            logged = key;
            if (edges)
                flog(VR_LOG, "fill: %s, edges soft (%u eye px)\n", name, (unsigned)edges);
            else
                flog(VR_LOG, "fill: %s, edges hard\n", name);
        }
    }
    vrhist_poll();
    vrgapaa_poll();
    if (!g_vr_grab_armed && sw_on(VR_GRAB_FLAG))
        vr_grab_arm();
    char lt[16];
    const long lv = vr_read_text(VR_HEAD_LAG_FLAG, lt, sizeof(lt)) > 0 ? strtol(lt, nullptr, 10) : 0;
    const int32_t lg = lv < -2 ? -2 : lv > 3 ? 3 : (int32_t)lv;
    if (lg != g_vr_head_lag)
    {
        g_vr_head_lag = lg;
        flog(VR_LOG, "head tracking: submitting the pose %d camera calls %s the tag's\n", lg < 0 ? -lg : lg,
             lg < 0 ? "after" : "before");
    }
    const bool raw = sw_on(VR_HEAD_RAW_FLAG);
    if (raw != g_vr_head_raw)
    {
        g_vr_head_raw = raw;
        flog(VR_LOG, "head tracking: generated frames %s\n",
             raw ? "interpolate the head's turn (raw)" : "keep the real frame's head orientation");
    }
    const float dzr = vr_read_number(VR_HEAD_DEAD_FLAG, VR_HEAD_DEAD_DEFAULT, 0.0f, 10.0f) * 0.017453293f;
    if (dzr != g_vr_head_dead)
    {
        g_vr_head_dead = dzr;
        flog(VR_LOG, "head tracking: the game camera holds still within %.2f degrees of the head%s\n",
             (double)(dzr / 0.017453293f), dzr > 0.0f ? "" : " (off: it follows every movement)");
    }
    const bool freeze = sw_on(VR_FREEZE_FLAG);
    if (freeze != g_vr_freeze)
    {
        g_vr_freeze = freeze;
        flog(VR_LOG, "freeze: %s\n", freeze ? "on (the last pair stays, Hmd2's correction alone moves it)" : "off");
    }
    const bool direct = sw_on(VR_HEAD_DIRECT_FLAG);
    if (direct != g_vr_head_direct)
    {
        g_vr_head_direct = direct;
        flog(VR_LOG, "head tracking: the camera's pose %s\n",
             direct ? "asked of the tracker in the game's thread" : "published by the VR thread");
    }
    g_vr_timing_on = sw_on(VR_TIMING_FLAG);
    g_vr_menu_scale = vr_read_number(VR_MENU_SCALE_FLAG, VR_MENU_SCALE_DEFAULT, 0.3f, 1.0f);
    g_vr_gaze_on = sw_on(VR_GAZE_FLAG);
    g_vr_turn_mode = (uint32_t)(vr_read_number(VR_TURN_FLAG, 1.0f, 0.0f, 2.0f) + 0.5f);
    g_vr_bike_raise = vr_read_number(VR_BIKE_RAISE_FLAG, VR_BIKE_RAISE_DEFAULT, -30.0f, 80.0f) * 0.01f;
    g_vr_car_raise = vr_read_number(VR_CAR_RAISE_FLAG, 0.0f, -30.0f, 40.0f) * 0.01f;
    g_vr_gaze_dx = vr_read_number(VR_GAZE_DX_FLAG, 0.0f, -15.0f, 15.0f) * 0.017453293f;
    g_vr_gaze_dy = vr_read_number(VR_GAZE_DY_FLAG, 0.0f, -15.0f, 15.0f) * 0.017453293f;
    g_vr_foveate_deg = (uint32_t)(vr_read_number(VR_FOVEATE_FLAG, VR_FOVEATE_DEFAULT, 0.0f, 90.0f) + 0.5f);
    g_vr_foveate_fixed = sw_on(VR_FOVEATE_FIXED_FLAG);
    g_vr_fovea_show = sw_on(VR_FOVEATE_SHOW_FLAG);
    g_vr_tilt = !sw_on(VR_TILT_OFF_FLAG);
    g_vr_fp_start = !sw_on(VR_FP_START_OFF_FLAG);
    g_vr_hud = !sw_on(VR_HUD_OFF_FLAG);
    g_vr_edge_guide = vr_read_number(VR_EDGE_GUIDE_FLAG, 0.0f, 0.0f, 1.0f) >= 0.5f;
    g_vr_ui_depth = !sw_on(VR_UI_DEPTH_OFF_FLAG);
    g_vr_ui_show = sw_on(VR_UI_DEPTH_SHOW_FLAG);
    vr_pssr_live_poll();
    vr_haze_poll();
    vr_ui_poll(g_vr_hud);
    vr_ui_search_poll(); /* the UI layer search: install / re-find the HUD-in-view descriptor (dcbprobe.inc uiauto_*) */
    g_vr_hud_pull = (uint32_t)(vr_read_number(VR_HUD_PULL_FLAG, VR_HUD_PULL_DEFAULT, 0.3f, 0.95f) * 100.0f + 0.5f);
    g_vr_aim_zoom = vr_read_number(VR_AIM_ZOOM_FLAG, 0.0f, 0.0f, 1.0f) > 0.5f;
    g_vr_move_head = sw_on(VR_MOVE_HEAD_FLAG);
    g_vr_pitch_hold = sw_on(VR_PITCH_HOLD_OFF_FLAG) ? 0.0f
                      : sw_on(VR_PITCH_HOLD_FLAG) ? vr_read_number(VR_PITCH_HOLD_FLAG, 1.0f, 0.1f, 1.0f)
                                                   : 1.0f;
    g_vr_comfort_thr = sw_on(VR_COMFORT_OFF_FLAG)
                           ? 0.0f
                           : vr_read_number(VR_COMFORT_FLAG, VR_COMFORT_DEFAULT, 30.0f, 2000.0f) * 0.017453293f;
    g_vr_car_exit_delay = vr_read_number(VR_CAR_EXIT_DELAY_FLAG, VR_CAR_EXIT_DELAY_DEFAULT, 0.0f, 4.0f);
    g_vr_6dof = sw_on(VR_6DOF_OFF_FLAG) ? 0.0f : vr_read_number(VR_6DOF_FLAG, 1.0f, 0.1f, 3.0f);
    g_vr_snap_deg = vr_read_number(VR_SNAP_FLAG, VR_SNAP_DEFAULT, 0.0f, 90.0f);
    g_vr_snap_cut = !sw_on(VR_SNAP_NOCUT_FLAG);
    {
        const int m = (int)(vr_read_number(VR_6DOF_PHONE_FLAG, 1.0f, 0.0f, 4.0f) + 0.5f); /* absent: 1 */
        if (m != g_vr_6dof_phone)
            flog(VR_LOG, "6dof with the phone out: %s\n",
                 m == 1   ? "the drawn frame alone moves (1)"
                 : m == 2 ? "the drawn frame and the copies move, in the camera function (2)"
                 : m == 3 ? "the drawn frame alone, all the time (3, a test)"
                 : m == 4 ? "the drawn frame and the copies in the camera function, all the time (4, a test)"
                          : "as everywhere else (0)");
        g_vr_6dof_phone = m;
    }
    g_vr_phone_back = vr_read_number(VR_PHONE_BACK_FLAG, VR_PHONE_BACK_DEFAULT, 0.0f, 30.0f) * 0.01f;
    g_vr_idle_hold = vr_read_number(VR_IDLE_HOLD_FLAG, VR_IDLE_HOLD_DEFAULT, 0.0f, 0.1f);
    {
        const float mf = sw_on(VR_MIN_FOV_FLAG) ? vr_read_number(VR_MIN_FOV_FLAG, VR_MIN_FOV_DEFAULT, 0.0f, 100.0f)
                                                : VR_MIN_FOV_DEFAULT;
        if (mf != g_vr_min_fov)
        {
            if (mf > 1.0f)
                flog(VR_LOG, "field of view: third person and cut scenes at least %.0f degrees tall\n", (double)mf);
            else
                flog(VR_LOG, "field of view: third person and cut scenes the game's own\n");
        }
        g_vr_min_fov = mf;
    }
    g_vr_aim_fov = vr_read_number(VR_AIM_FOV_FLAG, VR_AIM_FOV_DEFAULT, 0.0f, 90.0f);
    if (!vr_active()) /* no blocks to clear it: the wrapper leaves the game's aiming alone */
        *(volatile float *)(uintptr_t)(GAME_BASE + VR_VA_FOV_AIM) = 0.0f;
    {
        char t[SW_TEXT_MAX];
        const int n = sw_text(VR_AIM_EYE_FLAG, t, sizeof(t));
        const int eye = n < 0 ? 1 : !strcmp(t, "left") ? -1 : !strcmp(t, "both") ? 0 : 1;
        if (eye != g_vr_aim_eye)
        {
            g_vr_aim_eye = eye;
            flog(VR_LOG, "aim eye: %s\n", eye > 0 ? "right" : eye < 0 ? "left" : "both (off)");
        }
    }
    g_vr_aim_back = vr_read_number(VR_AIM_BACK_FLAG, VR_AIM_BACK_DEFAULT, 0.0f, 40.0f) * 0.01f;
    g_vr_scope = sw_on(VR_SCOPE_FLAG);
    { /* the aim mode of the view now: in third person VR_HEAD_AIM_3P_FLAG's - absent = OFF (owner 2026-12-06: the
       * default since v0.2.0), "same" = VR_HEAD_AIM_FLAG's; in first person VR_HEAD_AIM_FLAG's */
        const bool third = !g_vr_view_fp; /* vr_record_begin's view: aiming in first person stays first person */
        char t3[SW_TEXT_MAX];
        const int n3 = third ? sw_text(VR_HEAD_AIM_3P_FLAG, t3, sizeof(t3)) : -1;
        const bool own = third && !(n3 > 0 && strncmp(t3, "same", 4) == 0);
        bool want = false;
        int mode = 2;
        if (own)
        { /* absent or empty = OFF */
            const int m = n3 > 0 ? (int)(strtof(t3, nullptr) + 0.5f) : 0;
            want = m >= 1 && m <= VR_AIM_MODE_MAX;
            mode = want ? m : 2;
        }
        else
        { /* absent: SMOOTH (owner 2026-12-11: "it should be the default"); "0" = OFF; empty = AIM (2) */
            const int na = sw_text(VR_HEAD_AIM_FLAG, t3, sizeof(t3));
            const int m = na < 0 ? VR_AIM_LATE : na == 0 ? 2 : (int)(strtof(t3, nullptr) + 0.5f);
            want = m >= 1 && m <= VR_AIM_MODE_MAX;
            mode = want ? m : 2;
        }
        static int s_said = -1; /* the effective mode last logged: 0 = no aim */
        if ((want ? mode : 0) != s_said)
        {
            s_said = want ? mode : 0;
            flog(VR_LOG, "head tracking: %s view - aim mode %d%s\n", third ? "third-person" : "first-person", s_said,
                 own ? " (its own, VR_HEAD_AIM_3P_FLAG)" : "");
        }
        /* GUN (mode 6: the head drives the game's own look input) not in a vehicle: slow there (owner 2026-12-10 "bad
         * performance especially when I get in a vehicle"). AIM instead while seated, GUN again on foot */
        const bool seat_drop = want && mode == VR_AIM_LOOK && vr_seated();
        if (seat_drop)
            mode = 2;
        static bool s_seat_drop = false;
        if (seat_drop != s_seat_drop)
        {
            s_seat_drop = seat_drop;
            flog(VR_LOG, "head tracking: %s\n", seat_drop ? "in a vehicle - GUN aim off, AIM until on foot" : "GUN aim again");
        }
        g_vr_aim_mode = mode;
        g_vr_aim_want = want;
    }
    const uint32_t ph = (uint32_t)vr_read_number(VR_PHASE_FLAG, (float)VR_BEGIN_PHASE_US, 0.0f, 11000.0f);
    if (ph != g_vr_phase_us)
    {
        g_vr_phase_us = ph;
        flog(VR_LOG, "pacing: each frame begins %u us after the VR port's vblank\n", ph);
    }
    const uint32_t gph = (uint32_t)vr_read_number(VR_GAME_PHASE_FLAG, (float)VR_GAME_PHASE_US, 0.0f, 11000.0f);
    if (gph != g_vr_game_phase_us)
    {
        g_vr_game_phase_us = gph;
        flog(VR_LOG, "pacing: the game's frames due %u us after a VR vblank\n", gph);
    }
    return true;
}

static void vr_counters(const char *why)
{
    flog(VR_LOG,
         "%s: state %d output %d starts %llu | frames %llu ok %llu (eye pairs %llu) begin fails %llu (last 0x%08x) queue "
         "full %llu no frame %llu submit fails %llu (param 0x%08x flip 0x%08x) | latest %d device restarts %llu | "
         "stereo blocks %llu (depth steadied %llu, from scratch %llu), ring releases %llu | pose fails %llu (last "
         "0x%08x), window %.1f %.1f deg | head %d: camera "
         "hooks %llu, poses found %llu missing %llu, camera calls behind at flip 0/1/2/3+ %llu %llu %llu %llu, pose "
         "offset %d (not there %llu) | %u Hz, vblank "
         "%llu late %llu, queue drops %llu holds %llu trims %llu stale %llu | plans 1/2/3 frames %llu %llu %llu, "
         "resets %llu skips %llu shed %llu locked %llu, rounds+ %llu | flips vs game frame time %.2f ms, one behind %.2f ms (%llu)\n",
         why, g_vr_state, (int)g_vr_output, (unsigned long long)g_vr_starts, (unsigned long long)g_vr_frames,
         (unsigned long long)g_vr_ok, (unsigned long long)g_vr_stereo_frames, (unsigned long long)g_vr_begin_fails,
         (unsigned)g_vr_last_begin_rc, (unsigned long long)g_vr_queue_full, (unsigned long long)g_vr_no_frame,
         (unsigned long long)g_vr_submit_fails, (unsigned)g_vr_last_param_rc, (unsigned)g_vr_last_submit_rc,
         (int)g_vr_latest, (unsigned long long)g_vr_device_restarts, (unsigned long long)g_vr_stereo_blocks,
         (unsigned long long)g_fg_stab_blocks, (unsigned long long)g_fg_stab_fresh,
         (unsigned long long)g_vr_releases, (unsigned long long)g_vr_pose_fails, (unsigned)g_vr_pose_rc,
         (double)(g_vr_win_yaw * 57.29578f), (double)(g_vr_win_pitch * 57.29578f), (int)g_vr_head_on,
         (unsigned long long)g_vr_cam_calls, (unsigned long long)g_vr_cam_found, (unsigned long long)g_vr_cam_missing,
         (unsigned long long)g_vr_cam_lag[0], (unsigned long long)g_vr_cam_lag[1],
         (unsigned long long)g_vr_cam_lag[2], (unsigned long long)g_vr_cam_lag[3], (int)g_vr_head_lag,
         (unsigned long long)g_vr_cam_off_miss,
         (unsigned)g_vr_hz,
         (unsigned long long)g_vr_vblank, (unsigned long long)g_vr_late,
         (unsigned long long)g_vr_q_dropped, (unsigned long long)g_vr_q_holds, (unsigned long long)g_vr_q_trims,
         (unsigned long long)g_vr_q_stale,
         (unsigned long long)g_vr_plan_n[1], (unsigned long long)g_vr_plan_n[2], (unsigned long long)g_vr_plan_n[3],
         (unsigned long long)g_vr_plan_resets, (unsigned long long)g_vr_plan_skips, (unsigned long long)g_vr_plan_shed,
         (unsigned long long)g_vr_plan_locked,
         (unsigned long long)g_fg_extra_rounds,
         g_fg_clock_n ? (double)g_fg_clock_err_us[0] / 1000.0 / (double)g_fg_clock_n : 0.0,
         g_fg_clock_n ? (double)g_fg_clock_err_us[1] / 1000.0 / (double)g_fg_clock_n : 0.0,
         (unsigned long long)g_fg_clock_n);
    flog(VR_LOG, "turn: %llu blocks with the camera's turn taken out of the motion (mode %u), the largest %.1f degrees; "
         "%llu over 29 degrees (left to the motion)\n", (unsigned long long)g_vr_turn_blocks, (unsigned)g_vr_turn_mode,
         (double)(g_vr_turn_max * 57.29578f), (unsigned long long)g_vr_turn_big);
    flog(VR_LOG, "snap: %.0f degrees a step, %llu steps (%llu dropped), %llu marked cuts%s; the upscaler's cuts %llu\n",
         (double)g_vr_snap_deg, (unsigned long long)g_vr_snaps, (unsigned long long)g_vr_snap_dropped,
         (unsigned long long)g_vr_snap_cuts, g_vr_snap_cut ? "" : " (marking off: ps5-fg-vr-snap-nocut)",
         (unsigned long long)g_mv_cuts);
    g_vr_turn_max = 0.0f;
}

/* HDR in the headset, once a session (the VR thread's half-second poll). The eye pass reads the frame as packed 10-bit
 * words only when the detector (mvfg_detect_hdr) has said HDR; when it cannot tell, or misjudges, the headset shows the
 * words as rainbow colours (issue #1, 2026-12-07: PS5 Pro, HDR on; gone with HDR off). The banner draws over the eye
 * images, so it reads even then. A flag forcing either format is the user's own choice: nothing is said. HDR has to
 * hold VR_HDR_HINT_NS first: the game's buffers turned 10-bit for a moment, twice, when a DualSense was switched off
 * mid-game (console 2026-12-07, SDR output), and the banner said HDR was on */
#define VR_HDR_HINT_NS 5000000000ull
static void vr_hdr_hint(void)
{
    static uint64_t s_since = 0, s_hdr_since = 0;
    static bool s_said_hdr = false, s_said_unsure = false;
    if (!g_vr_output || !g_vr_say)
    {
        s_since = s_hdr_since = 0;
        return;
    }
    const uint64_t t = tsc();
    if (!s_since)
        s_since = t;
    if (sw_on(VIVR_DIR "ps5-fg-hdr") || sw_on(VIVR_DIR "ps5-fg-sdr"))
        return;
    if (!g_fg_hdr)
        s_hdr_since = 0;
    else if (!s_hdr_since)
        s_hdr_since = t;
    if (g_fg_hdr && !s_said_hdr && t - s_hdr_since >= NS_TO_TSC(VR_HDR_HINT_NS))
    {
        s_said_hdr = true;
        flog(VR_LOG, "VR: the game outputs HDR - the headset is told it shows sharper with HDR off\n");
        vr_say_show("HDR is on. The headset can't show HDR: VR is sharper and lighter with it off|"
                    "Settings > Screen and Video > Video Output > HDR",
                    8000000000ull);
    }
    else if (!g_fg_hdr_voted && !s_said_unsure && t - s_since >= NS_TO_TSC(10000000000ull))
    {
        s_said_unsure = true;
        flog(VR_LOG, "VR: 10 s in VR and the HDR detector has no answer yet (%u / %u of 4096) - the headset is told\n",
             g_fg_hdr_ge_c0, g_fg_hdr_ff);
        vr_say_show("Rainbow colours? VIVR can't tell if HDR is on. Turn HDR off:|"
                    "Settings > Screen and Video > Video Output > HDR",
                    10000000000ull);
    }
}
static void sense_tick(void); /* sense.inc: the Sense controllers' diagnostics, once a refresh after the flip */

static void *vr_thread(void *arg)
{
    (void)arg;
    {
        int old = -1;
        (void)scePthreadGetprio(pthread_self(), &old);
        const int prio = (int)vr_read_number(VR_PRIO_FLAG, (float)VR_PRIO_DEFAULT, 256.0f, 767.0f);
        const int src = scePthreadSetprio(pthread_self(), prio);
        flog(VR_LOG, "thread: priority %d -> %d (0x%08x)\n", old, prio, (unsigned)src);
    }
    {
        uint64_t mask = 0;
        const int grc = scePthreadGetaffinity(pthread_self(), &mask);
        flog(VR_LOG, "thread: cores 0x%llx (0x%08x), now on %d\n", (unsigned long long)mask, (unsigned)grc,
             sceKernelGetCurrentCpu());
    }
    uint64_t period_ns = 1000000000ull / 90u;
    uint64_t next_poll = 0, next_log = 0, next_try = 0, frame = 0, next_timing = 0;
    uint64_t last_begin_us = 0, vblank_us = 0; /* the last frame's begin, the VR port's last vblank (process time) */
    bool want = false;
    for (;;)
    {
        const uint64_t now = tsc();
        { /* a view switch (first <-> third person): the aim mode of the new view at once (vr_poll_flag), not at the
           * next half-second poll. Its handover (vr_head_arm) takes the facing and the 6DoF position again as straight
           * ahead: with the switch's own camera cut that jump is hidden; 0 - 1 s after it, it was a snap (owner
           * 2026-12-06: "a slight snapping that happens about a half a second to a second afterwords", either way;
           * read live: the game's cut flag within 60 ms of the view word changing, the log's aim / look handover after) */
            static bool s_view_fp = false;
            const bool vfp = g_vr_view_fp;
            if (vfp != s_view_fp)
            {
                s_view_fp = vfp;
                next_poll = now;
            }
        }
        if (now >= next_poll)
        {
            const bool flag = vr_poll_flag();
            const bool hmd = vr_hmd_present();
            static bool s_waiting = false;
            if (flag && !hmd && !s_waiting)
                flog(VR_LOG, "VR: waiting for the PS VR2 (none on USB): frame generation on the TV meanwhile, the headset "
                             "libraries stay unloaded\n");
            s_waiting = flag && !hmd;
            want = flag && hmd;
            g_fg_vr_wants = want;
            vr_head_arm(want);
            vr_say_poll();
            vr_hdr_hint();
            if (want)
                vr_fp_tick(now);
            next_poll = now + NS_TO_TSC(500000000ull);
        }
        if (!want || g_vr_state == VR_FAILED)
        {
            vr_output_stop();
            usleep(100000);
            continue;
        }
        if (g_vr_state == VR_IDLE)
        {
            if (now < next_try)
            {
                usleep(100000);
                continue;
            }
            g_vr_state = vr_init();
            startup_stamp(g_vr_state == VR_READY ? "VR: headset libraries ready" : "VR: headset libraries not ready");
            next_try = tsc() + NS_TO_TSC(5000000000ull);
            if (g_vr_state != VR_READY)
                continue;
        }
        if (!g_vr_output)
        {
            const bool started = vr_output_start();
            startup_stamp(started ? "VR: headset output started" : "VR: headset output failed");
            if (!started)
            {
                g_vr_state = VR_FAILED;
                vr_counters("output failed");
                continue;
            }
            last_begin_us = 0;
            vblank_us = 0;
            next_log = tsc() + NS_TO_TSC(2000000000ull);
        }
        /* One frame a refresh, begun VR_BEGIN_PHASE_US after a vblank of the VR port: the grid from its last vblank
         * time, carried on a period at a time when that is stale. Period - 300 us after the last begin, BeginFrame not
         * holding, began 1.35% more frames than the headset showed (console 2026-12-01: 20977 for 20698 made; Hmd2
         * drops the extra, as HLA found, and the queue ran dry). HLA's cure, at most one frame ahead of the port's
         * vblank count, fed back on itself here: the count rose 74 .. 81 a second for 40 s, the queue overflowed (477
         * drops) and stayed full. */
        period_ns = 1000000000ull / g_vr_hz;
        {
            const uint64_t period_us = period_ns / 1000u, now_us = sceKernelGetProcessTime();
            uint64_t vst[32] = {};
            if (sceVideoOutGetVblankStatus(g_vr_vh, vst) == 0 && vst[0] && vst[1])
            {
                g_vr_vblank = vst[0];
                vblank_us = vst[1];
                const uint64_t t_us = sceKernelGetProcessTime(), t_tsc = tsc();
                g_vr_vb_tsc = t_tsc - NS_TO_TSC((t_us > vst[1] ? t_us - vst[1] : 0ull) * 1000ull);
                g_vr_vb_period_tsc = NS_TO_TSC(period_ns);
            }
            /* the first grid point half a period or more after the last begin */
            const uint64_t earliest = last_begin_us ? last_begin_us + period_us / 2u : now_us;
            uint64_t due = vblank_us ? vblank_us + g_vr_phase_us : earliest;
            if (due < earliest)
                due += (earliest - due + period_us - 1u) / period_us * period_us;
            if (due > now_us)
            {
                usleep((unsigned)(due - now_us < 3u * period_us ? due - now_us : 3u * period_us));
                const uint64_t woke = sceKernelGetProcessTime();
                const uint64_t lag = woke > due ? woke - due : 0u;
                g_vr_wake_max_us = lag > g_vr_wake_max_us ? lag : g_vr_wake_max_us;
                g_vr_wake_slow += lag > 2000u;
            }
            else if (now_us - due > 1000u)
                g_vr_late++;
        }
        last_begin_us = sceKernelGetProcessTime();
        vr_frame(++frame);
        vr_gaze_poll();
        if (g_vr_head_on && !g_vr_head_direct)
            vr_head_publish(); /* the camera hook's pose (step 3), after the flip */
        sense_tick();
        if (g_vr_timing_on && tsc() >= next_timing)
        {
            vr_timing_log();
            next_timing = tsc() + NS_TO_TSC(1000000000ull);
        }
        if (tsc() >= next_log)
        {
            vr_counters("running");
            if (g_vr_aim_on)
            {
                char tl[512];
                int at = 0;
                for (const vr_aim_target &t : g_vr_aim_tg)
                    if (at < (int)sizeof(tl) - 64)
                        at += snprintf(tl + at, sizeof(tl) - (size_t)at, " %x+%x %llu/%llu", t.ptr_va, t.off,
                                       (unsigned long long)t.turns, (unsigned long long)t.reused);
                flog(VR_LOG, "aim: mode %d | publisher turns %llu, camera calls %llu | look input calls %llu, frames "
                     "%llu | copies turned/left as written:%s\n",
                     g_vr_aim_mode, (unsigned long long)g_vr_aim_calls, (unsigned long long)g_vr_cam_calls,
                     (unsigned long long)g_vr_look_calls, (unsigned long long)g_vr_look_frames, tl);
            }
            next_log = tsc() + NS_TO_TSC(10000000000ull);
        }
    }
    return nullptr;
}

alignas(0x4000) static uint8_t g_vr_stack[256u * 1024u];
static void vr_start(void)
{
    pthread_attr_t attr;
    pthread_t th = {};
    int rc_set = -99, rc_create = -99;
    if (pthread_attr_init(&attr) == 0)
    {
        rc_set = pthread_attr_setstack(&attr, g_vr_stack, sizeof(g_vr_stack));
        if (rc_set == 0)
            rc_create = pthread_create(&th, &attr, vr_thread, nullptr);
        pthread_attr_destroy(&attr);
    }
    flog(VIVR_DIR "ps5-worker.txt", "vr: thread setstack %d create %d (idle while %s or no headset)\n", rc_set, rc_create,
         VR_OFF_FLAG);
}
