/* menu_draw.h - the in-game menu's look and its compositing, with no console dependencies: menu.inc runs it on the
 * console, menu_preview.cpp on a PC (the same code, so a preview shows what the TV will).
 *
 * The menu owns a 1024 x 1152 region at the right of the screen, 8 x 9 of the display buffers' 64KB_R_X tiles
 * (128 x 128 texels each, 64 KiB contiguous; a texel's byte offset in its tile is dx(x) ^ dy(y)).
 *   md_render:     draws the menu into a canvas (premultiplied RGBA, 16 bits a channel).
 *   md_convert:    the canvas -> the region in tile order, premultiplied, in the display format: RGBA8 (alpha in the
 *                  top byte) for SDR; packed 2:10:10:10 PQ BT.2020 (1.0 = 203 cd/m2) plus an alpha byte a texel for HDR.
 *   md_copy_frame: a whole frame copied into a display buffer (streaming stores), the region's tiles blended with the
 *                  menu on the way (dst = menu + frame * (1 - alpha)); the display buffer itself is never read.
 * The design follows the approved mock-up (a neon panel: magenta -> violet -> cyan border, glowing selection, pills).
 * Text: DejaVu Sans (menu_font.h, gen_menu_font.py; license third_party/dejavu-fonts/LICENSE). */
#pragma once
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "menu_font.h"

#define MD_W 1024
#define MD_H 1152
#define MD_INSET 34
#define MD_RAD 46
#define MD_L (MD_INSET + 54)
#define MD_ROW_H 98
#define MD_Y0 (MD_INSET + 272)
#define MD_TX0 20u /* the region's first tile column (x 2560) */
#define MD_TY0 4u  /* its first tile row (y 512: the panel centred on the 2160 lines) */
#define MD_TW 8u
#define MD_TH 9u
#define MD_TILES (MD_TW * MD_TH)
#define MD_TILE_TEXELS 16384u
#define MD_BUF_TPR 30u /* tiles in a display-buffer row (3840 / 128) */
#ifndef MD_VERSION
#define MD_VERSION "V0.2.4" /* the mod's release (its vr-vX.Y.Z tag), under the title: bump it with each release */
#endif
#ifndef G6_FSR3
#define G6_FSR3 1 /* PC menu_preview.cpp builds without g6_build_config.h */
#endif
#ifndef G6_VR
#define G6_VR 1 /* the same: the preview shows the VR rows */
#endif

/* ---- the items: each one maps to /data/vivr/ps5-fg-* switches (menu.inc). Three pages of them - the main page, Tuning and
 * Game patches, each showing only the rows that apply now (md_build_pages) - and a fourth with the players' own XML
 * patches (built at run time, menu.inc). Circle goes back a page, or closes the menu on the main page. ---- */
enum
{
    IT_PRESET, /* the main page */
    IT_MODE,
    IT_GEN,
    IT_RCAS,
    IT_COLOR,
    IT_TUNING,  /* -> the tuning page */
    IT_PATCHES, /* -> the game patches page */
    IT_HUD,     /* tuning */
    IT_SCENE,
    IT_GUARD,
    IT_FLOW,
    IT_LSFGHDR,
    IT_SAVE,    /* "Save as preset" */
    IT_OVERLAY, /* game patches */
    IT_BLUR,
    IT_SKIPINTRO,
    IT_GFX,      /* -> the graphics page */
    IT_RES,      /* graphics: render resolution, patch-res-1296 / -1080 / -720 */
    IT_DRAWDIST, /* draw distance: patch-lod-75 / patch-lod-50 */
    IT_PROLOOK,  /* the PS5 Pro look: patch-rt-sun (a Pro only; a flat launch's: VR has the Pro settings page) */
    IT_XML, /* -> the players' own XML patches */
    IT_VR,  /* the headset: on the main page while it is on, else on game patches (G6_VR builds) */
    IT_VRPIC, /* -> the VR picture page */
    IT_VR3D,  /* -> the VR 3D & head page */
    IT_VRSHARP, /* VR picture */
    IT_VRLIFT,
    IT_VRWHITE,
    IT_VRFILTER,
    IT_VREDGE,
    IT_VRSCALE,
    IT_VRLENS,
    IT_VRHUD, /* the HUD pulled into view (vrstereo.comp hud_at): VR_HUD_OFF_FLAG */
    IT_VRUIDEPTH, /* the UI in front (vrstereo.comp ui_disparity): not vr.inc VR_UI_DEPTH_OFF_FLAG */
    IT_VRIPD, /* VR 3D & head */
    IT_VRCAP,
    IT_VRGAPSPG,  /* -> the Gaps page (MD_GAPS_PAGE): the gap rows below */
    IT_VRGAPS,    /* the gap fill: vr.inc VR_FILL_MIRROR_FLAG and the VR_FILL_*_FLAG trial fills (menu.inc mvr_read) */
    IT_VRGAPEDGE, /* the gap edges' blend: vr.inc VR_FILL_EDGES_FLAG */
    IT_VRGAPBAND, /* the gap band: vr.inc VR_FILL_BAND_FLAG */
    IT_VRGAPAA,   /* Gap AA: vrgapaa.inc VR_FILL_AA_FLAG */
    IT_VRGAPROWS, /* Gap rows: vrgapaa.inc VR_FILL_ROWS_FLAG */
    IT_VRHIST,    /* the history gap fill: vrhist.inc VR_FILL_HISTORY_FLAG */
    IT_VRSIZE,
    IT_VRWIDE, /* the least field of view outside first person: VR_MIN_FOV_FLAG (vr.inc vr_cam_hook) */
    IT_VRTURN, /* the camera's turns: VR_TURN_FLAG (vr.inc vr_block_head) */
    IT_VRHEAD,
    IT_VRDEAD,
    IT_VRRAW,
    IT_VRBIKE, /* the eye height on two wheels: VR_BIKE_RAISE_FLAG (vr.inc vr_cam_hook) */
    IT_VRCAR,  /* the eye height in cars, vans, boats: VR_CAR_RAISE_FLAG (vr.inc vr_ride_raise) */
    IT_VRMORE, /* -> the VR head & ride page (9) */
    IT_VREYES,    /* -> the VR eyes page (6) */
    IT_VRFOVEATE, /* VR eyes */
    IT_VRFOVTYPE, /* the foveation's centre: the eyes, or the view's middle (vr.inc VR_FOVEATE_FIXED_FLAG) */
    IT_VRGAZE,
    IT_VRGAZEDY, /* the gaze's height correction: vr.inc VR_GAZE_DY_FLAG */
    IT_VRAIM,
    IT_VRAIM3, /* aim follows head in third person: VR_HEAD_AIM_3P_FLAG */
    IT_VRZOOM,
    IT_VRMOVE,
    IT_VRTILT,
    IT_VRFP,     /* start in first person (vr.inc vr_fp_tick) */
    IT_VRAIMEYE,  /* the eye that sees the sights while L2 is held in first person: vr.inc VR_AIM_EYE_FLAG */
    IT_VRAIMBACK, /* the camera pulled back while aiming in first person: vr.inc VR_AIM_BACK_FLAG */
    IT_VRSCOPE,   /* a scope flat and magnified: vr.inc VR_SCOPE_FLAG */
    IT_VRAIMFOV,  /* the field of view at least while aiming in first person: vr.inc VR_AIM_FOV_FLAG */
    IT_VRHZ, /* the headset's refresh: on the main page while VR is on */
    IT_SPAWN,    /* -> the spawn vehicle page (menu.inc spawn_*) */
    IT_SPAWNHELI,  /* spawn vehicle: Cross spawns the one shown (SPAWN_HELI) */
    IT_SPAWNPLANE, /* the same (SPAWN_PLANE) */
    IT_SPAWNCAR,  /* the same (SPAWN_CAR) */
    IT_SPAWNBIKE, /* the same (SPAWN_BIKE) */
    IT_VRPATCHES, /* -> the VR patches page (10): the payload's VR set (native/one/patches.inc GP_VR_SET) */
    IT_VRPSTATUS, /* VR patches: this launch VR or flat (g_md_vrp_status, from /data/vivr/ps5-fg-vr-launch.txt) */
    IT_VRPFP,     /* AUTO / OFF: patch-<id>-off of its group (menu.inc VRP_GROUPS) */
    IT_VRPCLEAR,
    IT_VRPEXPO,
    IT_VRPPRONE,
    IT_VRPHEAD,
    IT_VRPUPS,  /* the VR upscaler, TAA / PSSR (a PS5 Pro): which of the next two rows the page shows (menu.inc
                 * mvr_upscaler_picked) */
    IT_VRPRES,  /* the VR render resolution with TAA: /data/vivr/ps5-fg-vr-res (menu.inc MVR_NUM; native/one/patches.inc
                 * gp_vr_res) */
    IT_VRPPSSR, /* the same switch with PSSR: 35 / 40 / 45 / 52 / 60 % */
    IT_VRPHAZE, /* the heat haze, live: /data/vivr/ps5-fg-vr-haze (menu.inc MVR_NUM; vr.inc vr_haze_poll) */
    IT_FLY,      /* fly like Superman (menu.inc fly_step / fly_tick): memory only, off at every start */
    IT_VRGFX,     /* -> the VR graphics page (11), from VR settings off the headset; in it, Graphics goes there */
    IT_VRGPRESET, /* VR graphics: PERFORMANCE / BALANCED / QUALITY / EXTREME, from its rows (menu.inc mvr_gpreset) */
    IT_VRPROSET,  /* -> the Pro settings page (12): a PS5 Pro, with PSSR */
    IT_VRPROTIER, /* Pro settings: the game's Pro preset, /data/vivr/ps5-fg-vr-pro-tier (native/one/patches.inc gp_vr_pro) */
    IT_VRRTSUN,   /* ray-traced sun shadows OFF / LOW / PRO: /data/vivr/ps5-fg-vr-rt-sun "1" / "2" */
    IT_VRBVH,     /* BVH quality LOW / BASE / PRO (0 / 2 / 3): /data/vivr/ps5-fg-vr-bvh (none = 0) */
    IT_VRGRESET,  /* VR graphics: Reset to defaults (menu.inc mvr_graphics_reset) */
    IT_VRPVOL,    /* volumetrics AUTO / NORMAL / LOW: the VR set's vol-low, out of GPU headroom (menu.inc VRP_GROUPS) */
    IT_DISC1,     /* the disclaimer page (13): shown at the menu's first opening until accepted (menu.inc) */
    IT_DISC2,
    IT_DISC3,
    IT_DISCOK,    /* its accept row: /data/vivr/ps5-fg-disclaimer-ok */
    IT_VRPHONE,   /* the view eased back while the phone is out: vr.inc VR_PHONE_BACK_FLAG */
    IT_VRAIMPG,   /* -> the VR aim page (MD_AIM_PAGE) */
    IT_WHRUMBLE,  /* the steering wheel's rumble %: /data/vivr/ps5-fg-wheel-rumble (native/auto/wheel_usb.inc) */
    IT_WHSPRING,  /* its centring spring %: /data/vivr/ps5-fg-wheel-spring (the same) */
    IT_WHDEAD,    /* where its smallest turn starts on the stick %: /data/vivr/ps5-fg-wheel-deadzone (wheel.inc) */
    IT_PERIPH,    /* -> the peripherals page (MD_PERIPH_PAGE): the wheel's rows */
    IT_WHPUSH,    /* force push to start ON / OFF: /data/vivr/ps5-fg-wheel-push-start-off (wheel.inc g_eng_push) */
    IT_WHWIN,     /* windows on L3 OFF / ON, unstable: /data/vivr/ps5-fg-wheel-windows (wheel.inc g_win_on) */
    IT_COUNT
};
/* the rows' values (a row's last name, past the ones a press steps through, is shown only: switches set by hand that
 * no value stands for - the menu leaves those switches alone until the row is changed) */
enum
{
    MODE_40_120,
    MODE_60_120,
    MODE_30_60,
    MODE_UNLOCKED,
    MODE_OFF,
    MODE_OTHER
};
enum
{
    GEN_MOTION,
    GEN_LSFG,
    GEN_FSR3,
    GEN_HYBRID
};
enum
{
    HUD_DETECT,
    HUD_ALWAYS,
    HUD_SOFT,
    HUD_OTHER
};
enum
{
    SCENE_REAL,
    SCENE_BLEND,
    SCENE_MIXED
};
enum
{
    GUARD_ON,
    GUARD_OFF
};
enum
{
    BLUR_ON,
    BLUR_OFF
};
enum
{
    OVL_OFF,
    OVL_STATS, /* bit 0: the stats overlay (at once) */
    OVL_GAME,  /* bit 1: the game's own FPS counter (next launch) */
    OVL_BOTH
};
#define MD_PAGES 17 /* 0 main, 1 tuning, 2 game patches, 3 your XML patches, 4 VR picture, 5 VR 3D & head, 6 VR eyes, 7 graphics, 8 spawn vehicle, 9 VR head & ride, 10 VR settings, 11 VR graphics, 12 Pro settings, 13 the disclaimer, 14 VR aim, 15 peripherals, 16 VR gaps */
#define MD_GAPS_PAGE 16
#define MD_PERIPH_PAGE 15
#define MD_DISC_PAGE 13
#define MD_AIM_PAGE 14
#define MD_XML_PAGE 3 /* built at run time (menu.inc); the others from the values (md_build_pages) */
#define MD_MAX_ITEMS 8 /* rows on a page, at most */
#define MD_MAX_VALS 16
struct md_item
{
    const char *icon, *label;
    int nvals;                     /* the values a press steps through; 0: an action row */
    const char *vals[MD_MAX_VALS]; /* vals[nvals], when set: shown only (see above) */
    const char *help;              /* one or two lines ('\n') */
    bool info = false;             /* an action row that only tells something: no chevron */
    bool restart = false;          /* a change applies at the next launch: a red * after the name */
};
#define MD_RESTART_RED (md_rgb{255, 84, 96}) /* the red * after a row with md_item.restart, and its legend */
static const char *const MD_GEN_NAMES[4] = {"MOTION", "LSFG", "FSR3", "HYBRID"};
/* the VR patches page's first row: what this launch was (menu.inc vrp_status) */
static char g_md_vrp_status[64] = "This launch: not known yet";
static const md_item MD_IT[IT_COUNT] = {
    {"★", "Preset", 0, {}, ""}, /* values and help from md_state: the built-in presets and the players' own */
    {"⚡", "Mode", 5, {"40→120", "60→120", "30→60", "UNLOCKED", "OFF", "OTHER"}, ""}, /* help: MD_MODE_HELP */
    {"✦", "Generator", G6_FSR3 ? 4 : 2, {"MOTION", "LSFG", "FSR3", "HYBRID"}, ""},  /* help: MD_GEN_HELP */
    {"◈", "Sharpness", 4, {"OFF", "LOW", "MED", "HIGH"},
     "FidelityFX RCAS sharpening on real & generated frames.\nSkips HUD elements. Applies at once (SDR + HDR)."},
    {"☀", "Color & contrast", 4, {"OFF", "SUBTLE", "VIVID", "CINEMA"},
     "Vibrance & highlight-safe contrast in the RCAS pass.\nApplies at once (SDR + HDR; free when RCAS is on)."},
    {"☰", "Tuning", 0, {}, "The HUD, scene changes, the character guard, LSFG’s\nsettings - and saving your own preset."},
    {"⚙", "Game patches", 0, {}, "The overlay, motion blur, skip intro, graphics and\nyour own XML patches: no PS Patch System needed."},
    {"▣", "HUD", 3, {"DETECT", "ALWAYS", "SOFT", "OTHER"}, ""}, /* help: MD_HUD_HELP */
    {"✂", "Scene changes", 2, {"REAL", "BLEND", "MIXED"},
     "Menus, pauses and camera cuts: REAL shows the real\nframe, BLEND generates frames across them anyway."},
    {"◉", "Character guard", 2, {"ON", "OFF"},
     "The player from the real frame inside their outline:\nno ghosting around them. SDR, MOTION and LSFG."},
    {"≋", "LSFG flow scale", 4, {"AUTO", "50%", "75%", "100%"},
     "LSFG’s optical-flow resolution: lower is faster.", false, true},
    {"☀", "LSFG in HDR", 2, {"OFF", "ON"}, "Lets LSFG run with HDR output.\nExperimental: tested on a base PS5 only."},
    {"✚", "Save as preset", 0, {}, ""}, /* help from md_state */
    {"▤", "Overlay", 4, {"OFF", "STATS", "GAME FPS", "BOTH"},
     "STATS: real & total fps, temperatures, clocks (at once).\nGAME FPS: the game’s own counter (next launch)."},
    {"≈", "Motion blur", 2, {"ON", "OFF"},
     "OFF: less blur in frame generation (every launch).\nIn VR, Clear picture removes it fully.", false, true},
    {"⇥", "Skip intro logos", 2, {"OFF", "ON"},
     "Skips the logo movie at startup (ZiZc3’s patch).", false, true},
    {"▦", "Graphics", 0, {}, "Render resolution, draw distance and the rest of\nwhat the game draws. Most apply at the next launch."},
    {"▦", "Render resolution", 4, {"1440P", "1296P", "1080P", "720P"},
     "Lower: less GPU time, a softer picture. 1440P is the\ngame's own.", false, true},
    {"◷", "Draw distance", 3, {"FULL", "75%", "50%"},
     "Lower: less CPU and GPU time, simpler far models\n(50%: visible pop-in).", false, true},
    {"☀", "PS5 Pro look", 2, {"OFF", "ON"},
     "Ray-traced sun shadows on the TV (VR: Pro settings).\nMore GPU time in busy places.", false, true},
    {"◈", "Your XML patches", 0, {},
     "Your own patches in the PS Patch System's XML format,\nfrom " VIVR_DIR "ps5-fg-patches/ or its xml_prospero folder."},
    {"◉", "VR headset", 2, {"OFF", "ON"},
     "ON: the game starts in your PS VR2 when it is on.\nOFF: always on the TV.", false, true},
    {"◈", "VR picture", 0, {}, "Dark areas, HDR white, the edge fade, the eye\nresolution and the HUD in view."},
    {"▦", "VR 3D & head", 0, {}, "3D strength, the nearest depth, gaps beside near\nthings, the screen's size and head tracking."},
    {"◈", "Sharpening", 4, {"OFF", "LOW", "MED", "HIGH", "OTHER"},
     "The headset's own sharpening (not the TV's Sharpness).\nApplies at once."},
    {"☀", "Dark-area lift", 4, {"OFF", "LOW", "MED", "HIGH", "OTHER"},
     "Lifts the darks the headset's deep blacks swallow\n(dusk, night). Applies at once."},
    {"☀", "HDR white", 5, {"100", "150", "200", "300", "400", "OTHER"},
     "The nits shown as the headset's white: higher is\ndimmer. HDR only. Applies at once."},
    {"≋", "Filtering", 2, {"SHARP", "SOFT"},
     "SHARP: Catmull-Rom. SOFT: bilinear, a little blurrier\nand cheaper. Applies at once."},
    {"▣", "Edge fade", 4, {"OFF", "3°", "6°", "10°", "OTHER"},
     "The picture's edges fade to black over this many\ndegrees. Applies at once."},
    {"▦", "Eye resolution", 5, {"1.00×", "1.10×", "1.25×", "1.40×", "1.50×", "OTHER"},
     "Sharper picture for more GPU time and memory (steps\ndown when it does not fit).", false, true},
    {"◉", "Lens matching", 3, {"OFF", "1.0", "1.3", "OTHER"},
     "How far the picture is pre-warped for the lens. The\nstrength: at once; OFF / back on: next VR start."},
    {"▣", "HUD in view", 4, {"OFF", "NEAR", "MID", "EDGE", "OTHER"},
     "The minimap, bars, money and phone drawn again where\nyou can see them; NEAR is the closest. At once."},
    {"▣", "UI in front", 2, {"ON", "OFF"},
     "Prompts and markers sit in front of what is beside\nthem, so object edges do not cover them. At once."},
    {"▦", "3D strength", 5, {"FLAT", "45 MM", "55 MM", "63 MM", "72 MM", "OTHER"},
     "The eyes' distance the depth is made for; FLAT is the\nTV picture in both eyes. Applies at once."},
    {"◷", "Nearest depth", 4, {"64", "96", "128", "160", "OTHER"},
     "How near things may come out of the screen (eye\npixels): lower is calmer. Applies at once."},
    {"≈", "Gaps", 0, {}, "What fills the gaps beside near things, its edges,\nband, history and smoothing."},
    {"≈", "Fill", 7, {"BLUR", "MIRR", "CONW", "CONX", "CONR", "GRAD", "MIX"}, /* short: the value box (tester) */
     "BLUR, MIRRor, or it softened: CONW cone wide, CONX\ncone XL, CONR cone rotated, GRADed, MIX 50. At once."},
    {"≈", "Gap edges", 3, {"HARD", "SOFT", "SOFTER", "OTHER"},
     "The gaps' ends blended into the picture beside them,\nso they show less as boxes. Applies at once."},
    {"≈", "Gap band", 6, {"OFF", "1 PX", "2 PX", "3 PX", "4 PX", "6 PX", "OTHER"},
     "Pixels beside an outline filled with its gap, so no\nline of edge colour is left there. Applies at once."},
    {"≈", "Gap AA", 2, {"OFF", "ON"},
     "The gaps' boundaries anti-aliased: no small stair\nsteps along them. Applies at once."},
    {"≈", "Gap rows", 2, {"OFF", "ON"},
     "A gap's boundary along a slanted edge kept slanted,\nnot in big steps. Applies at once."},
    {"≈", "History", 2, {"OFF", "ON"},
     "Gaps show the background seen there in earlier\nframes, where it was. More GPU time. At once."},
    {"▣", "Screen size", 3, {"90%", "100%", "110%", "OTHER"},
     "The screen against the game's field of view: 100% is\ntrue size. Applies at once."},
    {"▣", "Wide 3rd person", 4, {"OFF", "60°", "70°", "80°", "OTHER"},
     "Third person and cut scenes drawn at least this wide\n(degrees tall), to fill the headset. At once."},
    {"↻", "Stick turns", 3, {"FRAMEGEN", "ROTATE", "ROTATE ALL", "OTHER"},
     "Turning the camera with the stick: FRAMEGEN interpolates\nit; ROTATE (first person) turns the picture exactly."},
    {"↻", "Head turns camera", 2, {"ON", "OFF"},
     "Turning your head turns the game's camera.\nApplies at once."},
    {"◷", "Head dead zone", 4, {"OFF", "0.5°", "1°", "2°", "OTHER"},
     "How far the head turns before the camera follows:\nsteadier when still. Applies at once."},
    {"⚡", "Head in gen. frames", 2, {"OFF", "ON"},
     "Generated frames follow the head's turn too:\nsmoother turns, more edge artifacts. At once."},
    {"⇥", "Bike eye height", 5, {"OFF", "+10 CM", "+20 CM", "+30 CM", "+40 CM", "OTHER"},
     "Your eyes raised on motorbikes, scooters and bicycles\n(first person). The wheel's + / - adjust one ride."},
    {"⇥", "Car eye height", 7, {"-10 CM", "-5 CM", "OFF", "+5 CM", "+10 CM", "+15 CM", "+20 CM", "OTHER"},
     "Your eyes raised in cars, vans and boats (first\nperson). The wheel's + / - adjust one ride."},
    {"☰", "More head & ride", 0, {}, "Head in generated frames, first-person start, run\ndirection, tilt stereo."},
    {"◉", "VR eyes", 0, {}, "Foveation and its type (eye tracked or the middle),\nthe eye tracker's gaze ring and its height."},
    {"◈", "Foveation", 5, {"OFF", "5°", "10°", "15°", "20°", "OTHER"},
     "Full sharpness this far around where you look (the\nmiddle if untracked); cheaper beyond. Applies at once."},
    {"◎", "Foveation type", 2, {"EYE TRACKED", "STATIONARY"},
     "EYE TRACKED: sharp where you look. STATIONARY: the\nmiddle only, the headset's eye tracking off. At once."},
    {"◉", "Gaze ring", 2, {"OFF", "ON"}, "A green ring where the eye tracker says you look.\nApplies at once."},
    {"↕", "Gaze height", 7, {"-3°", "-2°", "-1°", "0°", "+1°", "+2°", "+3°", "OTHER"},
     "Moves where the eye tracker says you look (the ring,\nthe sharp area) up or down. Applies at once."},
    {"↻", "Aim follows head", 4, {"OFF", "AIM", "GUN", "SMOOTH", "OTHER"},
     "AIM: shots follow your head. SMOOTH: the same, the view\nturned late as OFF. GUN: head turns the game. At once."},
    {"↻", "Aim in 3rd person", 5, {"SAME", "OFF", "AIM", "GUN", "SMOOTH", "OTHER"},
     "SAME: as Aim follows head. OFF (default): head turns\nonly the picture, as plain head tracking. At once."},
    {"▣", "Aim zoom", 2, {"OFF", "ON"},
     "OFF: aiming keeps your view, no zoom. ON: zooms in\nto the Aim field of view, same window. At once."},
    {"⇥", "Run direction", 2, {"BODY", "HEAD"},
     "With Aim follows head GUN: run where your body\nfaces, or where you look (on foot). At once."},
    {"↻", "Tilt stereo", 2, {"ON", "OFF"},
     "ON: the 3D follows your eyes when you tilt your head.\nOFF: it stays level. Applies at once."},
    {"◉", "First-person start", 2, {"ON", "OFF"},
     "ON: on foot in third person, VR switches to first\nperson once (R3 + D-pad right). At once."},
    {"◎", "Aiming eye", 3, {"RIGHT", "LEFT", "BOTH"},
     "Holding L2 in first person, that eye sees the game's\npicture as drawn: sights line up. BOTH: off. At once."},
    {"⇤", "Aim pull-back", 5, {"OFF", "10 CM", "15 CM", "20 CM", "25 CM", "OTHER"},
     "Holding L2 in first person, the camera eases back:\nthe sights sit further from your eye. At once."},
    {"⊕", "Scope view", 2, {"OFF", "ON"},
     "ON: a scope's view is flat and magnified in front of\nyou. OFF: true size (small). At once."},
    {"◐", "Aim field of view", 5, {"30°", "40°", "50°", "60°", "70°", "OTHER"},
     "With Aim zoom ON, aiming narrows the view to this:\nthe zoom (game: ~21°). At once."},
    {"↻", "Headset refresh", 2, {"90 HZ", "120 HZ"},
     "120 HZ holds the game at 40 fps: over the GPU budget\nin busy places. At the next VR start (VR off and on)."},
    {"✚", "Spawn vehicles", 0, {}, "Fly like Superman, and helicopters, planes, cars and\nmotorcycles made next to you by the game's spawner."},
    /* the names of menu.inc SPAWN_HELI / SPAWN_PLANE / SPAWN_CAR, in their order (vals[nvals] is the shown-only slot) */
    {"✦", "Helicopters", 9, {"MAVERICK", "BUZZARD", "SWIFT", "VOLATUS", "SUPERVOLITO", "POLICE MAV", "SEA SPARROW", "CARGOBOB",
                            "VALKYRIE"},
     "Left / right picks one, Cross makes it next to you."},
    {"★", "Planes", 6, {"DUSTER", "MALLARD", "MAMMATUS", "NIMBUS", "SHAMAL", "LAZER"},
     "Left / right picks one, Cross makes it next to you.\nPlanes need room: an airfield or a long road."},
    {"⚡", "Cars", 12, {"INFERNUS", "CHEETAH", "EMERUS", "ITALI RSX", "BANSHEE", "COQUETTE", "ELEGY", "SULTAN",
                       "DOMINATOR", "PHOENIX", "KAMACHO", "MESA"},
     "Left / right picks one, Cross makes it next to you.\nThe last one made stays when you make another."},
    {"⚙", "Motorcycles", 3, {"SANCHEZ", "ENDURO", "SFB1000"},
     "Left / right picks one, Cross makes it next to you.\nThe last one made stays when you make another."},
    {"◉", "VR settings", 0, {},
     "What this launch was, first person, prone, bike and\ncar eye height, the clear picture and exposure."},
    {"◉", g_md_vrp_status, 0, {},
     "VR rows apply when the game starts with the PS VR2\nconnected and VR on.", true},
    {"◈", "First person", 2, {"AUTO", "OFF", "MIXED"},
     "The first person toggle and its VR field of view.", false, true},
    {"✦", "Clear picture", 2, {"AUTO", "OFF", "MIXED"},
     "No vignette, dark edges, depth of field, motion blur\nor camera-cut blink.", false, true},
    {"☀", "Exposure", 2, {"AUTO", "OFF", "MIXED"},
     "Eyes adapt in 0.2 s, not 1.5 s; crouching leaves the\nexposure alone.", false, true},
    {"⇥", "Prone", 2, {"AUTO", "OFF"},
     "Stand still and double-tap Circle to lie down; again\nto get up.", false, true},
    {"▦", "GPU headroom", 3, {"AUTO", "OFF", "ON", "MIXED"},
     "Lowers RT shadows, shadow maps and reflections; BVH\ntoo without PSSR. AUTO: on, off at QUALITY.", false, true},
    {"▦", "Upscaler", 2, {"TAA", "PSSR"},
     "TAA: the game's own upscaling. PSSR (Pro default): AI\nupscaling, with live render resolution switches.", false, true},
    {"▦", "Render resolution", 8, {"AUTO", "1440P", "1368P", "1344P", "1296P", "1116P", "1080P", "720P", "OTHER"},
     "In VR only (Graphics' is for the TV). AUTO: PSSR 45%\non a Pro, 1116P base.", false, true},
    {"▦", "Render resolution", 5, {"35%", "40%", "45%", "52%", "60%", "OTHER"},
     "4K times the share, upscaled by PSSR; 45% the default.\nLive after the launch, up to the launch's value.", false, true},
    {"☀", "Heat haze", 3, {"AUTO", "OFF", "ON", "OTHER"},
     "AUTO: on until a live PSSR switch, then off (a switch\ncan leave it wrong). OFF / ON apply at once."},
    {"↻", "Fly like Superman", 3, {"OFF", "ON", "NO CLIP"},
     "Left stick flies where you look, right stick turns,\nR1 up, L1 down, L3 fast. NO CLIP: through walls."},
    {"▦", "VR graphics", 0, {},
     "The VR preset, render resolution, Pro settings,\nvolumetrics and GPU headroom. Next VR launch."},
    {"★", "Preset", 4, {"PERFORMANCE", "BALANCED", "QUALITY", "EXTREME", "CUSTOM"}, "", false, true}, /* help: MD_VRGPRESET_HELP */
    {"☀", "Pro settings", 0, {},
     "The PS5 Pro's graphics one at a time, on the PS5's\npreset. Apply at the next launch."},
    {"☀", "Pro graphics tier", 2, {"OFF", "ON"},
     "ON: the game's own Pro preset (GI, RT local shadows\nand more); the rows below still apply.", false, true},
    {"☀", "RT sun shadows", 3, {"OFF", "LOW", "PRO"},
     "Ray-traced sun shadows. GPU time in busy places: LOW\nabout 3 ms a frame, PRO (the Pro's) 10.", false, true},
    {"▦", "RT detail", 3, {"LOW", "BASE", "PRO", "OTHER"},
     "The ray-tracing geometry's detail (BVH): LOW is the\nleast GPU time, PRO the Pro's.", false, true},
    {"↻", "Reset to defaults", 0, {},
     "Cross: back to BALANCED (PSSR 45%, no Pro settings),\nfull draw distance, volumetrics and headroom AUTO."},
    {"▦", "Volumetrics", 3, {"AUTO", "NORMAL", "LOW"},
     "Fog, clouds and light shafts. LOW saves GPU time;\nAUTO: NORMAL on a Pro, LOW on a base.", false, true},
    {"◉", "Unofficial fan mod", 0, {},
     "Not affiliated with or endorsed by Rockstar Games,\nTake-Two or Sony. The game and its content are theirs.", true},
    {"◉", "Use at your own risk", 0, {},
     "It patches the running game. Crashes, lost saves or\nconsole faults can happen; you run it at your risk.", true},
    {"◉", "No liability", 0, {},
     "The authors are not responsible for anything that\nhappens to your console, saves or account.", true},
    {"✦", "I understand - continue", 0, {},
     "Cross: accept (not shown again). The README has the\nfull disclaimer. Circle: close for now."},
    {"⇤", "Phone distance", 5, {"OFF", "5 CM", "10 CM", "15 CM", "20 CM", "OTHER"},
     "With the phone out in first person, the view eases\nback: the phone sits further from you. At once."},
    {"◎", "VR aim", 0, {}, "Aiming with your head, aim zoom, aim field of view,\naiming eye, pull-back, phone distance, scopes."},
    {"≋", "Wheel rumble", 7, {"OFF", "10%", "20%", "30%", "50%", "75%", "100%", "OTHER"},
     "A steering wheel buzzes with the game's controller\nhaptics (road, crashes). Applies at once."},
    {"⊙", "Wheel spring", 7, {"OFF", "10%", "20%", "25%", "35%", "50%", "100%", "OTHER"},
     "How hard a steering wheel pulls back to centre.\nOFF: it turns freely. Applies at once."},
    {"◌", "Wheel dead zone", 7, {"OFF", "5%", "10%", "15%", "20%", "25%", "30%", "OTHER"},
     "Small wheel turns start this far along the stick,\npast the game's own dead zone. OFF: as the wheel reads."},
    {"☸", "Peripherals", 0, {}, "The steering wheel's rumble, centring spring, dead\nzone, push to start and windows."},
    {"⚡", "Force push to start", 2, {"ON", "OFF"},
     "An engine turned off with the wheel's R2 button stays\noff until R2: the gas can't restart it. At once."},
    {"▤", "Windows (unstable)", 2, {"OFF", "ON"},
     "L3 rolls the windows down / up. Unstable: the game\ncrashed after it twice, cause unknown. At once."},
};
/* the help of the rows whose values differ most: one a value */
static const char *const MD_MODE_HELP[6] = {
    "40 real fps, 2 generated after each: 120 Hz output.\nA 120 Hz screen. The frame rate: at the next launch.",
    "60 real fps, 1 generated after each: 120 Hz output. A\n120 Hz screen; dips in busy places. Rate: next launch.",
    "The game’s own 30 fps, 1 generated after each: 60 Hz.\nAny screen. The frame rate: at the next launch.",
    "No 30 fps cap and no frame generation: real frames\nonly, as fast as the game runs. At the next launch.",
    "No frame generation: the game’s own 30 fps, real\nframes only. The frame rate: at the next launch.",
    "Your /data switches make a mix no mode stands for.\nLeft / right picks a mode."};
static const char *const MD_GEN_HELP[4] = {
    "The game’s own motion vectors: the sharpest picture.\nThe character guard (Tuning) keeps the player clean.",
    "Lossless Scaling’s frame generation: the cleanest HUD\nand menus. Its flow scale (Tuning) sets its cost.",
    "AMD FidelityFX FSR 3.1 frame generation: sharp, and\nnative in HDR.",
    "FSR3’s picture with LSFG’s HUD and menus on top.\nSDR only: in HDR it runs as FSR3."};
static const char *const MD_HUD_HELP[4] = {
    "The minimap and HUD from the real frame while they\nare seen, their rectangles kept sharp.",
    "The minimap and HUD boxes always from the real frame.\nBest in HDR, where seeing them is harder.",
    "As DETECT, but the HUD rectangles are generated with\nthe rest instead of taken from the real frame.",
    "ALWAYS with generated HUD rectangles (set in /data).\nLeft / right picks one of the three."};
static const char *const MD_VRGPRESET_HELP[5] = {
    "PSSR 35% on the PS5's preset, low RT detail: the most\nGPU time to spare.",
    "PSSR 45% on the PS5's preset, low RT detail, the\ndefault: detail and smooth frames.",
    "PSSR 52% with the PS5 Pro's own graphics, ray tracing\nincluded: busy places can stutter.",
    "PSSR 60% with the PS5 Pro's own graphics: sharpest,\nheaviest; for light places.",
    "Your own mix of Render resolution and Pro settings.\nLeft / right picks a preset."};

/* what the pages are built from */
struct md_state
{
    int v[IT_COUNT]; /* the values; v[IT_PRESET] indexes preset_names */
    bool hdr;
    bool pro; /* a PS5 Pro: the PS5 Pro look row */
    bool no_headset; /* VR on but no PS VR2 connected (vr.inc vr_hmd_present): the flat main page */
    int vr_pssr_launch; /* this launch's VR PSSR scale in % (vr.inc g_vr_pssr_launch), 0: none */
    int npresets;                          /* the presets a press steps through */
    const char *preset_names[MD_MAX_VALS]; /* [npresets]: the shown-only name (CUSTOM / STOCK) */
    const char *preset_help, *save_help;
};
/* the built pages (all but 3): the rows that apply now (md_build_pages), with the item each one is */
static md_item g_md_rows[MD_PAGES][MD_MAX_ITEMS];
static int g_md_rowid[MD_PAGES][MD_MAX_ITEMS];
static volatile int g_md_rcount[MD_PAGES] = {};
/* page 3, the players' own XML patches: rows built at run time from the list the payload writes at launch (menu.inc
 * mx_build_rows; menu_preview.cpp fills samples). Every vals[] slot always points at a string. */
static md_item g_md_xitems[MD_MAX_ITEMS];
static volatile int g_md_xcount = 0;

/* a VR PSSR row value (menu.inc MVR_NUM) that switches live this launch: at or below the scale the game started with
 * (vr.inc vr_pssr_live_poll); 0: no PSSR launch, nothing live */
static bool md_pssr_live(int v, int launch)
{
    static const int PCT[5] = {35, 40, 45, 52, 60};
    const int pct = v >= 0 && v < 5 ? PCT[v] : 0;
    return pct && pct <= launch;
}
/* a row marked restart (md_item.restart) set to other than its value at the launch: "* Restart required" shows on
 * every page */
static volatile bool g_md_restart_pending = false;

static void md_page_set(int page, const int *ids, int n, const md_state &s)
{
    for (int i = 0; i < n && i < MD_MAX_ITEMS; i++)
    {
        const int id = ids[i];
        md_item it = MD_IT[id];
        const int v = s.v[id];
        if (id == IT_PRESET)
        {
            it.nvals = s.npresets;
            for (int j = 0; j < MD_MAX_VALS; j++)
                it.vals[j] = j <= s.npresets && s.preset_names[j] ? s.preset_names[j] : "";
            it.help = s.preset_help ? s.preset_help : "";
        }
        else if (id == IT_MODE)
            it.help = MD_MODE_HELP[v >= 0 && v <= MODE_OTHER ? v : 0];
        else if (id == IT_GEN)
            it.help = MD_GEN_HELP[v >= 0 && v <= GEN_HYBRID ? v : 0];
        else if (id == IT_HUD)
            it.help = MD_HUD_HELP[v >= 0 && v <= HUD_OTHER ? v : 0];
        else if (id == IT_SAVE)
            it.help = s.save_help ? s.save_help : "";
        else if (id == IT_VRGPRESET)
            it.help = MD_VRGPRESET_HELP[v >= 0 && v <= 4 ? v : 4];
        else if (id == IT_VRPPSSR && s.vr_pssr_launch)
        {
            /* a PSSR launch: values up to the launch's switch live, the rest wait for the next launch (vr.inc
             * vr_pssr_live_poll): only those are marked RESTART REQUIRED. The two lines are made once a launch, so
             * the drawing never reads one half rewritten. */
            static char s_live[128], s_next[128];
            static int s_for = 0;
            if (s_for != s.vr_pssr_launch)
            {
                s_for = s.vr_pssr_launch;
                snprintf(s_live, sizeof(s_live),
                         "Live: this launch started at PSSR %d%%; lower values\nswitch at once, higher ones need a restart.",
                         s_for);
                snprintf(s_next, sizeof(s_next),
                         "Above this launch's PSSR %d%%: live switches only\ngo up to the value the game started with.", s_for);
            }
            it.restart = !md_pssr_live(v, s.vr_pssr_launch);
            it.help = it.restart ? s_next : s_live;
        }
        else if (!s.pro && (id == IT_VRGFX || id == IT_VRGRESET || id == IT_VRPRES))
            /* a base PS5 (or a console not known): no Preset, Upscaler or Pro settings rows to name */
            it.help = id == IT_VRGFX
                          ? "Render resolution, draw distance, volumetrics and\nGPU headroom for VR. Next VR launch."
                      : id == IT_VRGRESET
                          ? "Cross: render resolution AUTO, full draw distance,\nvolumetrics and headroom AUTO."
                          : "In VR only (Graphics' is for the TV). AUTO: 1116P\non a base PS5.";
        g_md_rows[page][i] = it;
        g_md_rowid[page][i] = id;
    }
    g_md_rcount[page] = n < MD_MAX_ITEMS ? n : MD_MAX_ITEMS;
}
/* the built pages from the values: rows that do not apply now are left out (the character guard runs with MOTION and
 * LSFG in SDR, LSFG's rows show with LSFG, "LSFG in HDR" in HDR only). While VR is on, the main page is the VR rows,
 * Tuning and Game patches: no Preset, Mode, generator, Sharpness or Color (the headset holds the game at 30 fps and has
 * its own generator and picture; a preset's or Mode's 40 -> 120 is not for it) */
static void md_build_pages(const md_state &s)
{
    /* off the headset, a VR build's main page opens on the VR switch (owner 2026-12-06, the first-install test: a new
     * player could not find it under Game patches); Color & contrast makes the room - on no page, its switches and
     * the presets' colour still work */
#if G6_VR
    static const int MAIN[] = {IT_VR, IT_PRESET, IT_MODE, IT_GEN, IT_RCAS, IT_TUNING, IT_PATCHES, IT_SPAWN};
#else
    static const int MAIN[] = {IT_PRESET, IT_MODE, IT_GEN, IT_RCAS, IT_COLOR, IT_TUNING, IT_PATCHES, IT_SPAWN};
#endif
    const int gen = s.v[IT_GEN];
    int tuning[MD_MAX_ITEMS], n = 0;
    tuning[n++] = IT_HUD;
    tuning[n++] = IT_SCENE;
    if ((gen == GEN_MOTION || gen == GEN_LSFG) && !s.hdr)
        tuning[n++] = IT_GUARD;
    if (gen == GEN_LSFG || gen == GEN_HYBRID)
        tuning[n++] = IT_FLOW;
    if (gen == GEN_LSFG && s.hdr)
        tuning[n++] = IT_LSFGHDR;
    tuning[n++] = IT_SAVE;
    const bool vr = G6_VR && s.v[IT_VR] != 0 && !s.no_headset;
    /* the VR render resolution row of the Upscaler's list (both are /data/vivr/ps5-fg-vr-res: menu.inc MVR_NUM) */
    const int vr_res = s.pro && s.v[IT_VRPUPS] == 1 ? IT_VRPPSSR : IT_VRPRES;
    int patches[MD_MAX_ITEMS] = {IT_OVERLAY, IT_BLUR, IT_SKIPINTRO}, np = 3;
    int gfx[MD_MAX_ITEMS], ng = 0;
    int vrs[MD_MAX_ITEMS], nvrs = 0;
    vrs[nvrs++] = IT_VRPSTATUS;
    /* Graphics: the TV's (a flat launch's) rows; the headset's are on VR graphics (11), where Graphics goes in VR */
    gfx[ng++] = IT_RES;
    gfx[ng++] = IT_DRAWDIST;
    if (s.pro)
        gfx[ng++] = IT_PROLOOK;
    if (vr)
    {
        /* the headset: no Preset or Mode (their frame rates, 40 -> 120, are not for it: it holds the game at 30), no
         * Tuning (the generator's rows stay as they are); Graphics and VR settings on the main page, the VR switch
         * and the headset's refresh on VR settings */
        /* Game patches are on no page in the headset for now (owner 2026-12-05: Peripherals in their place); their
         * switches still work */
        static const int MAIN_VR[] = {IT_VRPIC, IT_VR3D, IT_VREYES, IT_VRAIMPG, IT_VRPATCHES, IT_GFX, IT_PERIPH, IT_SPAWN};
        md_page_set(0, MAIN_VR, (int)(sizeof(MAIN_VR) / sizeof(MAIN_VR[0])), s);
        patches[np++] = IT_XML;
    }
    else
    {
        md_page_set(0, MAIN, (int)(sizeof(MAIN) / sizeof(MAIN[0])), s);
        patches[np++] = IT_GFX;
        patches[np++] = IT_XML;
        if (G6_VR)
            patches[np++] = IT_VRPATCHES;
        patches[np++] = IT_PERIPH; /* off the headset: on game patches (the main page is full) */
        vrs[nvrs++] = IT_VRGFX; /* off the headset: to set them before a VR launch (or after one failed) */
    }
    vrs[nvrs++] = IT_VRPFP;
    vrs[nvrs++] = IT_VRPPRONE;
    vrs[nvrs++] = IT_VRBIKE;
    vrs[nvrs++] = IT_VRCAR;
    vrs[nvrs++] = IT_VRPCLEAR;
    vrs[nvrs++] = IT_VRPEXPO;
    vrs[nvrs++] = IT_VRPHAZE;
    /* VR graphics (11): a Pro's preset and Upscaler, the render resolution, the Pro settings with PSSR, then the game's
     * and the VR set's rows that cost GPU time */
    int vgfx[MD_MAX_ITEMS], nvg = 0;
    if (s.pro)
    {
        vgfx[nvg++] = IT_VRGPRESET;
        vgfx[nvg++] = IT_VRPUPS;
    }
    vgfx[nvg++] = vr_res;
    if (s.pro && s.v[IT_VRPUPS] == 1)
        vgfx[nvg++] = IT_VRPROSET;
    vgfx[nvg++] = IT_DRAWDIST;
    vgfx[nvg++] = IT_VRPVOL;
    vgfx[nvg++] = IT_VRPHEAD;
    vgfx[nvg++] = IT_VRGRESET;
    static const int PROSET[] = {IT_VRPROTIER, IT_VRRTSUN, IT_VRBVH};
    /* Headset refresh (90 Hz; its switch still works) is on no page, and the VR switch only on game patches without
     * the headset: in it, OFF would also make the next launch flat */
    md_page_set(1, tuning, n, s);
    md_page_set(2, patches, np, s);
    /* VR picture: Sharpening (HIGH), Filtering (SHARP) and Lens matching (1.3) stay at their defaults, on no page;
     * their /data switches still work */
    int pic[MD_MAX_ITEMS], npic = 0;
    pic[npic++] = IT_VRLIFT;
    if (s.hdr)
        pic[npic++] = IT_VRWHITE;
    pic[npic++] = IT_VREDGE;
    pic[npic++] = IT_VRSCALE;
    pic[npic++] = IT_VRHUD;
    pic[npic++] = IT_VRUIDEPTH;
    /* eight rows at most (MD_MAX_ITEMS): the rest of the head's on page 9, the gap rows on MD_GAPS_PAGE */
    static const int VR3D[] = {IT_VRIPD, IT_VRCAP, IT_VRGAPSPG, IT_VRSIZE, IT_VRWIDE, IT_VRTURN, IT_VRHEAD, IT_VRMORE};
    /* Head dead zone stays OFF, on no page (its /data switch still works); Bike eye height is on VR settings */
    static const int RIDE[] = {IT_VRRAW, IT_VRFP, IT_VRMOVE, IT_VRTILT};
    static const int GAPS[] = {IT_VRGAPS, IT_VRGAPEDGE, IT_VRGAPBAND, IT_VRHIST, IT_VRGAPAA, IT_VRGAPROWS};
    static const int PERIPH[] = {IT_WHRUMBLE, IT_WHSPRING, IT_WHDEAD, IT_WHPUSH, IT_WHWIN};
    /* STATIONARY foveation: no eye tracking, so no gaze rows */
    int eyes[4], neyes = 0;
    eyes[neyes++] = IT_VRFOVEATE;
    eyes[neyes++] = IT_VRFOVTYPE;
    if (s.v[IT_VRFOVTYPE] != 1)
    {
        eyes[neyes++] = IT_VRGAZE;
        eyes[neyes++] = IT_VRGAZEDY;
    }
    static const int AIM[] = {IT_VRAIM,    IT_VRAIM3,    IT_VRZOOM,  IT_VRAIMFOV,
                              IT_VRAIMEYE, IT_VRAIMBACK, IT_VRPHONE, IT_VRSCOPE};
    md_page_set(4, pic, npic, s);
    md_page_set(5, VR3D, (int)(sizeof(VR3D) / sizeof(VR3D[0])), s);
    md_page_set(6, eyes, neyes, s);
    md_page_set(MD_AIM_PAGE, AIM, (int)(sizeof(AIM) / sizeof(AIM[0])), s);
    md_page_set(7, gfx, ng, s);
    static const int SPAWN[] = {IT_FLY, IT_SPAWNHELI, IT_SPAWNPLANE, IT_SPAWNCAR, IT_SPAWNBIKE};
    md_page_set(8, SPAWN, (int)(sizeof(SPAWN) / sizeof(SPAWN[0])), s);
    md_page_set(9, RIDE, (int)(sizeof(RIDE) / sizeof(RIDE[0])), s);
    md_page_set(MD_GAPS_PAGE, GAPS, (int)(sizeof(GAPS) / sizeof(GAPS[0])), s);
    md_page_set(MD_PERIPH_PAGE, PERIPH, (int)(sizeof(PERIPH) / sizeof(PERIPH[0])), s);
    md_page_set(10, vrs, nvrs, s);
    md_page_set(11, vgfx, nvg, s);
    md_page_set(12, PROSET, (int)(sizeof(PROSET) / sizeof(PROSET[0])), s);
    static const int DISC[] = {IT_DISC1, IT_DISC2, IT_DISC3, IT_DISCOK};
    md_page_set(MD_DISC_PAGE, DISC, (int)(sizeof(DISC) / sizeof(DISC[0])), s);

    /* the values at the launch: the first build's (menu_install, right after the switches are read as the module
     * loads). A restart is pending while a marked row differs from its launch value; set back, it is not. */
    static int s_launch_v[IT_COUNT];
    static bool s_have_launch = false;
    if (!s_have_launch)
    {
        memcpy(s_launch_v, s.v, sizeof(s_launch_v));
        s_have_launch = true;
    }
    bool pending = false;
    for (int id = 0; id < IT_COUNT && !pending; id++)
        pending = MD_IT[id].restart && id != IT_VRGPRESET /* only its rows: a preset that just lowers PSSR is live */ &&
                  s.v[id] != s_launch_v[id] && !(id == IT_VRPPSSR && md_pssr_live(s.v[id], s.vr_pssr_launch));
    g_md_restart_pending = pending;
}
/* the row an item is on (-1: not on that page now) */
static inline int md_row_of(int page, int id)
{
    for (int i = 0; page >= 0 && page < MD_PAGES && page != MD_XML_PAGE && i < g_md_rcount[page]; i++)
        if (g_md_rowid[page][i] == id)
            return i;
    return -1;
}

/* what one picture of the menu shows */
struct md_view
{
    int page; /* 0 the main page, 1 tuning, 2 game patches, 3 your XML patches, 4 VR picture, 5 VR 3D & head */
    int sel;
    int vals[MD_MAX_ITEMS]; /* the page's values, a row each */
    int real_fps, gen_fps;  /* < 0: still measuring */
    bool pro;              /* a PS5 Pro (menu.inc g_menu_model): the green PRO chip */
    int pssr;              /* the PSSR scale running in %, 0 = none (vr.inc g_vr_pssr_now): its chip */
    bool vr;               /* the headset shows the game (vr.inc vr_panel_wanted): the green VR chip */
    bool hotas;            /* a flight stick connected (hotas.inc): the HOTAS chip */
    bool wheel;             /* a steering wheel connected (wheel.inc): the chip says WHEEL (both: HOTAS AND WHEEL) */
    const char *hotas_name; /* the flight stick's product name, nullptr / "" = not known */
    const char *wheel_name; /* the wheel's, the same way */
};
static inline const md_item *md_page_items(int page, int *count)
{
    if (page == MD_XML_PAGE)
    {
        *count = g_md_xcount;
        return g_md_xitems;
    }
    const int p = page >= 0 && page < MD_PAGES && page != MD_XML_PAGE ? page : 0;
    *count = g_md_rcount[p];
    return g_md_rows[p];
}

/* ---- small maths without libm ---- */
struct md_rgb
{
    float r, g, b;
};
static const md_rgb MD_MAG = {255, 47, 214}, MD_CYAN = {46, 230, 255}, MD_VIOLET = {150, 90, 255};
static const md_rgb MD_WHITE = {255, 255, 255};

static inline float md_clip01(float v)
{
    return v < 0.f ? 0.f : v > 1.f ? 1.f : v;
}
static inline float md_abs(float v)
{
    return v < 0.f ? -v : v;
}
static inline float md_max(float a, float b)
{
    return a > b ? a : b;
}
static inline float md_min(float a, float b)
{
    return a < b ? a : b;
}
static inline float md_sqrt(float v)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
}
/* e^x for x <= 0 (0 below -30): 2^(x log2 e), a degree-5 polynomial for the fraction */
static inline float md_exp(float x)
{
    if (x < -30.f)
        return 0.f;
    const float t = x * 1.44269504f;
    int i = (int)t;
    if ((float)i > t)
        i--;
    const float f = t - (float)i;
    const float p =
        1.f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    union
    {
        uint32_t u;
        float v;
    } s;
    s.u = (uint32_t)(i + 127) << 23;
    return p * s.v;
}
static inline md_rgb md_mix(md_rgb a, md_rgb b, float t)
{
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}
/* the canvas being drawn: the menu's (MD_W x MD_H) or the stats overlay's (MS_W x MS_H); one drawing thread */
static int g_md_cw = MD_W, g_md_ch = MD_H;
/* signed distance to a rounded rectangle (centre, half extents, corner radius) */
static inline float md_sd_rrect(float px, float py, float cx, float cy, float hw, float hh, float r)
{
    const float qx = md_abs(px - cx) - (hw - r), qy = md_abs(py - cy) - (hh - r);
    const float ox = md_max(qx, 0.f), oy = md_max(qy, 0.f);
    return md_sqrt(ox * ox + oy * oy) + md_min(md_max(qx, qy), 0.f) - r;
}
/* the border gradient: magenta top-left -> violet -> cyan bottom-right */
static inline md_rgb md_grad(float px, float py)
{
    const float t = md_clip01(px / (float)g_md_cw * 0.55f + py / (float)g_md_ch * 0.45f);
    return t < 0.5f ? md_mix(MD_MAG, MD_VIOLET, t / 0.5f) : md_mix(MD_VIOLET, MD_CYAN, (t - 0.5f) / 0.5f);
}

/* ---- the canvas: MD_W x MD_H, premultiplied RGBA, 0..65535 = 0..1 ---- */
static inline void md_over(uint16_t *c, md_rgb k, float a)
{
    if (!(a > 0.0004f))
        return;
    if (a > 1.f)
        a = 1.f;
    const float s = a * (65535.f / 255.f), t = 1.f - a;
    c[0] = (uint16_t)(k.r * s + (float)c[0] * t + 0.5f);
    c[1] = (uint16_t)(k.g * s + (float)c[1] * t + 0.5f);
    c[2] = (uint16_t)(k.b * s + (float)c[2] * t + 0.5f);
    c[3] = (uint16_t)(a * 65535.f + (float)c[3] * t + 0.5f);
}
static inline uint16_t *md_px(uint16_t *cv, int x, int y)
{
    return cv + ((size_t)y * (size_t)g_md_cw + (size_t)x) * 4u;
}
static inline void md_box(int &x0, int &y0, int &x1, int &y1)
{
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > g_md_cw)
        x1 = g_md_cw;
    if (y1 > g_md_ch)
        y1 = g_md_ch;
}

/* ---- text ---- */
static uint32_t md_utf8(const char *&s)
{
    const uint8_t c = (uint8_t)*s++;
    if (c < 0x80)
        return c;
    int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
    uint32_t cp = more == 1 ? (c & 0x1Fu) : more == 2 ? (c & 0x0Fu) : (c & 0x07u);
    while (more-- > 0 && (*s & 0xC0) == 0x80)
        cp = (cp << 6) | ((uint8_t)*s++ & 0x3Fu);
    return cp;
}
static const mf_glyph *md_glyph(int font, uint32_t cp)
{
    const mf_font &f = g_mf_fonts[font];
    for (uint32_t i = f.first; i < (uint32_t)f.first + f.count; i++)
        if (g_mf_glyphs[i].cp == cp)
            return &g_mf_glyphs[i];
    return nullptr;
}
/* a string's width: advances plus the letter spacing between them (one line) */
static float md_text_w(int font, const char *s, float sp)
{
    float w = 0.f;
    int n = 0;
    while (*s && *s != '\n')
    {
        const mf_glyph *g = md_glyph(font, md_utf8(s));
        if (g)
            w += g->adv, n++;
    }
    return w + (n > 1 ? sp * (float)(n - 1) : 0.f);
}
/* s if it fits w px (one line, no letter spacing), else its start with "..." in out (cut between characters) */
static const char *md_fit(int font, const char *s, float w, char *out, size_t cap)
{
    if (md_text_w(font, s, 0.f) <= w)
        return s;
    size_t n = strlen(s);
    while (n > 0)
    {
        do /* back to a character's first byte */
            n--;
        while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80);
        if (n + 4 > cap)
            continue;
        memcpy(out, s, n);
        memcpy(out + n, "...", 4);
        if (md_text_w(font, out, 0.f) <= w)
            return out;
    }
    return "...";
}
enum
{
    MD_PLAIN,
    MD_TITLE_GRAD /* white -> pink downwards (the title) */
};
static float g_md_text_a = 1.f; /* text opacity (md_stext's shadow) */
static void md_glyph_blit(uint16_t *cv, const mf_glyph *g, int ox, int oy, md_rgb k, int style)
{
    for (int j = 0; j < g->h; j++)
    {
        const int y = oy + g->yoff + j;
        if (y < 0 || y >= g_md_ch)
            continue;
        md_rgb kk = k;
        if (style == MD_TITLE_GRAD)
            kk = md_mix(MD_WHITE, md_rgb{255, 170, 235}, md_clip01(((float)y + 0.5f - (MD_INSET + 50)) / 80.f));
        for (int i = 0; i < g->w; i++)
        {
            const int x = ox + g->xoff + i;
            if (x < 0 || x >= g_md_cw)
                continue;
            const uint32_t n = (uint32_t)(j * g->w + i);
            const uint32_t v = (g_mf_bits[g->off + (n >> 1)] >> ((n & 1u) * 4u)) & 15u;
            if (v)
                md_over(md_px(cv, x, y), kk, (float)v * (g_md_text_a / 15.f));
        }
    }
}
/* one line of text with its pen at (x, y) (left, ascender); returns the pen's end */
static float md_text(uint16_t *cv, int font, float x, float y, const char *s, md_rgb k, float sp, int style = MD_PLAIN)
{
    float pen = x;
    while (*s && *s != '\n')
    {
        const mf_glyph *g = md_glyph(font, md_utf8(s));
        if (!g)
            continue;
        if (g->w)
            md_glyph_blit(cv, g, (int)(pen + 0.5f), (int)(y + 0.5f), k, style);
        pen += g->adv + sp;
    }
    return pen;
}
static void md_image(uint16_t *cv, const mf_image &im, int x, int y, md_rgb k, float amul)
{
    for (int j = 0; j < im.h; j++)
    {
        const int py = y + im.yoff + j;
        if (py < 0 || py >= g_md_ch)
            continue;
        for (int i = 0; i < im.w; i++)
        {
            const int px = x + im.xoff + i;
            const uint8_t v = im.a[j * im.w + i];
            if (v && px >= 0 && px < g_md_cw)
                md_over(md_px(cv, px, py), k, (float)v * (amul / 255.f));
        }
    }
}

/* ---- shapes ---- */
static void md_dot(uint16_t *cv, float cx, float cy, md_rgb k, float r)
{
    int x0 = (int)(cx - r - 2), y0 = (int)(cy - r - 2), x1 = (int)(cx + r + 3), y1 = (int)(cy + r + 3);
    md_box(x0, y0, x1, y1);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
        {
            const float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
            md_over(md_px(cv, x, y), k, md_clip01(r + 0.5f - md_sqrt(dx * dx + dy * dy)));
        }
}
/* a horizontal hairline at y (anti-aliased over w px), between x0 and x1 (exclusive, pixel centres) */
static void md_hline(uint16_t *cv, float yl, float w, float xa, float xb, md_rgb k, float amul, bool grad)
{
    int x0 = (int)xa, y0 = (int)(yl - w - 1), x1 = (int)xb + 1, y1 = (int)(yl + w + 2);
    md_box(x0, y0, x1, y1);
    for (int y = y0; y < y1; y++)
    {
        const float a = md_clip01(1.f - md_abs((float)y + 0.5f - yl) / w) * amul;
        if (a <= 0.f)
            continue;
        for (int x = x0; x < x1; x++)
        {
            const float px = (float)x + 0.5f;
            if (px > xa && px < xb)
                md_over(md_px(cv, x, y), grad ? md_grad(px, (float)y + 0.5f) : k, a);
        }
    }
}
/* a rounded "pill" shape: outer glow (glow_a * e^(-d / glow_r)), fill, stroke - each optional (0) */
static void md_capsule(uint16_t *cv, float cx, float cy, float hw, float hh, float r, md_rgb k, float glow_a,
                       float glow_r, float fill_a, float stroke_a, float stroke_w)
{
    const float m = glow_a > 0.f ? glow_r * 7.f : 3.f;
    int x0 = (int)(cx - hw - m), y0 = (int)(cy - hh - m), x1 = (int)(cx + hw + m + 1), y1 = (int)(cy + hh + m + 1);
    md_box(x0, y0, x1, y1);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
        {
            const float d = md_sd_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hw, hh, r);
            uint16_t *c = md_px(cv, x, y);
            if (glow_a > 0.f && d > 0.f)
                md_over(c, k, glow_a * md_exp(-d / glow_r));
            if (fill_a > 0.f)
                md_over(c, k, md_clip01(0.5f - d) * fill_a);
            if (stroke_a > 0.f)
                md_over(c, k, md_clip01(1.f - md_abs(d + stroke_w) / stroke_w) * stroke_a);
        }
}

/* ---- the menu ---- */
static void md_render(uint16_t *cv, const md_view &v)
{
    /* the panel, in one pass from transparent: outer glow, translucent body, top sheen, gradient border */
    g_md_cw = MD_W, g_md_ch = MD_H;
    const float cx = MD_W / 2.f, cy = MD_H / 2.f, hw = MD_W / 2.f - MD_INSET, hh = MD_H / 2.f - MD_INSET;
    const md_rgb BODY0 = {27, 15, 51}, BODY1 = {10, 18, 34};
    for (int y = 0; y < MD_H; y++)
    {
        const float py = (float)y + 0.5f;
        const md_rgb body = md_mix(BODY0, BODY1, py / MD_H);
        const float sheen = md_clip01(1.f - (py - MD_INSET) / 220.f) * 0.05f;
        /* well inside the border (d < -3.5: no glow, no stroke) a row is one colour: worked out once */
        uint16_t in[4] = {0, 0, 0, 0};
        md_over(in, body, 0.88f);
        md_over(in, MD_WHITE, sheen);
        uint16_t *c = md_px(cv, 0, y);
        for (int x = 0; x < MD_W; x++, c += 4)
        {
            const float px = (float)x + 0.5f;
            const float d = md_sd_rrect(px, py, cx, cy, hw, hh, MD_RAD);
            if (d < -3.5f)
            {
                memcpy(c, in, 8);
                continue;
            }
            c[0] = c[1] = c[2] = c[3] = 0;
            if (d > 100.f)
                continue;
            const md_rgb gr = md_grad(px, py);
            if (d > 0.f)
                md_over(c, gr, 0.55f * md_exp(-d / 11.f));
            const float inside = md_clip01(0.5f - d);
            if (inside > 0.f)
            {
                md_over(c, body, inside * 0.88f);
                md_over(c, MD_WHITE, inside * sheen);
            }
            md_over(c, gr, md_clip01(1.f - md_abs(d + 1.5f) / 1.5f));
        }
    }

    /* header: title, subtitle, sparkle */
    const float L = MD_L;
    md_text(cv, MF_TITLE, L, MD_INSET + 34, "VIVR", MD_WHITE, 3.f, MD_TITLE_GRAD);
    md_text(cv, MF_SUB, L + 2, MD_INSET + 136,
            v.page == MD_GAPS_PAGE ? "VR GAPS"
            : v.page == MD_AIM_PAGE ? "VR AIM"
            : v.page == MD_PERIPH_PAGE ? "PERIPHERALS"
            : v.page == MD_DISC_PAGE ? "DISCLAIMER"
            : v.page == 12 ? "PRO SETTINGS"
            : v.page == 11 ? "VR GRAPHICS"
            : v.page == 10 ? "VR SETTINGS"
            : v.page == 9 ? "VR HEAD & RIDE"
            : v.page == 8 ? "SPAWN VEHICLES"
            : v.page == 7 ? "GRAPHICS"
            : v.page == 6 ? "VR EYES"
            : v.page == 5 ? "VR 3D & HEAD"
            : v.page == 4 ? "VR PICTURE"
            : v.page == 3 ? "YOUR XML PATCHES"
            : v.page == 2 ? "GAME PATCHES"
            : v.page == 1 ? "TUNING"
                          : MD_VERSION,
            MD_MAG, 7.f);
    const int sx = MD_W - MD_INSET - 150, sy = MD_INSET + 26;
    md_image(cv, g_mf_glow, sx, sy, MD_MAG, 0.9f);
    md_text(cv, MF_SPARK, (float)sx, (float)sy, "✦", md_rgb{255, 120, 230}, 0.f);

    /* status chips: real fps, generated fps, the headset, a PS5 Pro, the PSSR scale running */
    {
        const float y = MD_INSET + 196;
        char s[32];
        float x = L;
        const md_rgb green = {90, 230, 140}, green_ink = {170, 240, 190};
        auto chip = [&](md_rgb dot, const char *text, md_rgb ink) {
            md_dot(cv, x + 8, y + 15, dot, 7);
            x = md_text(cv, MF_STAT, x + 26, y, text, ink, 2.f) + 44.f;
        };
        if (v.real_fps >= 0)
            snprintf(s, sizeof(s), "%d REAL", v.real_fps);
        else
            snprintf(s, sizeof(s), "-- REAL");
        chip(MD_CYAN, s, md_rgb{200, 230, 245});
        if (v.gen_fps >= 0)
            snprintf(s, sizeof(s), "%d GEN", v.gen_fps);
        else
            snprintf(s, sizeof(s), "-- GEN");
        chip(MD_MAG, s, md_rgb{245, 205, 235});
        if (v.vr) /* the headset shows the game */
            chip(green, "VR", green_ink);
        if (v.pro)
            chip(green, "PRO", green_ink);
        if (v.pssr > 0)
        {
            snprintf(s, sizeof(s), "PSSR %d%%", v.pssr);
            chip(md_rgb{255, 196, 90}, s, md_rgb{250, 225, 170});
        }
        x -= 44.f; /* the last chip's gap */
        const char *const hn = v.hotas && v.hotas_name ? v.hotas_name : "";
        const char *const wn = v.wheel && v.wheel_name ? v.wheel_name : "";
        char names[136];
        snprintf(names, sizeof(names), "%s%s%s", hn, hn[0] && wn[0] ? " / " : "", wn);
        if (names[0])
        { /* the special controllers' names under their chip, right-aligned (MF_HELP: all of ASCII; MF_STAT has
           * capitals) */
            char cut[64];
            const char *n = md_fit(MF_HELP, names, MD_W - L - x - 30.f, cut, sizeof(cut));
            md_text(cv, MF_HELP, MD_W - L - md_text_w(MF_HELP, n, 0.f), y + 2, n, md_rgb{150, 215, 170}, 0.f);
        }
    }
    md_hline(cv, MD_INSET + 252, 1.2f, L - 10, MD_W - L + 10, MD_WHITE, 0.7f, true);
    if (v.hotas || v.wheel)
    { /* a flight stick (hotas.inc), a wheel (wheel.inc) or both: a green dot and what is DETECTED, right-aligned on
       * the subtitle's line (the status chips' line is full) */
        const char *h = v.hotas && v.wheel ? "HOTAS AND WHEEL" : v.wheel ? "WHEEL DETECTED" : "HOTAS DETECTED";
        const float hx = MD_W - L - md_text_w(MF_STAT, h, 2.f), hy = MD_INSET + 140;
        md_dot(cv, hx - 18, hy + 15, md_rgb{90, 230, 140}, 7);
        md_text(cv, MF_STAT, hx, hy, h, md_rgb{170, 240, 190}, 2.f);
    }

    /* the rows (eight fit at 80 px a row, seven at 90, six at the mock-up's 98) */
    int count = 0;
    const md_item *items = md_page_items(v.page, &count);
    if (count > MD_MAX_ITEMS)
        count = MD_MAX_ITEMS;
    const float row_h = count > 7 ? 80.f : count > 6 ? 90.f : (float)MD_ROW_H;
    for (int i = 0; i < count; i++)
    {
        const md_item &it = items[i];
        const float ry = MD_Y0 + (float)i * row_h, rc = ry + row_h / 2.f;
        const bool sel = i == v.sel;
        if (sel) /* a glowing magenta capsule */
        {
            const float chw = MD_W / 2.f - MD_INSET - 22, chh = row_h / 2.f - 8, cr = (row_h - 16) / 2.f;
            md_capsule(cv, MD_W / 2.f, rc, chw, chh, cr, MD_MAG, 0.45f, 8.f, 0.f, 0.f, 1.f);
            md_capsule(cv, MD_W / 2.f, rc, chw, chh, cr, MD_MAG, 0.f, 1.f, 0.16f, 1.f, 1.f);
        }
        else if (i < count - 1) /* separators */
            md_hline(cv, ry + row_h, 0.8f, L, MD_W - L, MD_WHITE, 0.07f, false);
        const md_rgb ic = sel ? MD_MAG : (i % 2 == 0 ? md_rgb{120, 200, 255} : md_rgb{200, 140, 255});
        md_text(cv, MF_ICON, L + 4, rc - 30, it.icon, ic, 0.f);
        const int lf = sel ? MF_ROWB : MF_ROW;
        const md_rgb lc = sel ? MD_WHITE : md_rgb{226, 230, 242};
        const float rx_end = MD_W - L + 6, lx = L + 82;
        char cut[128];
        if (!it.nvals)
        {
            const bool chev = !it.info && strcmp(it.icon, "←") != 0; /* "Back" and information rows have none */
            md_text(cv, lf, lx, rc - 26, md_fit(lf, it.label, rx_end - (chev ? 48.f : 0.f) - lx, cut, sizeof(cut)), lc,
                    0.f);
            if (chev)
                md_text(cv, MF_CHEV, rx_end - 28, rc - 34, "›", md_rgb{220, 226, 240}, 0.f);
            continue;
        }
        int vi = v.vals[i];
        const bool shown_only = vi == it.nvals && vi < MD_MAX_VALS && it.vals[vi] && it.vals[vi][0];
        if (vi < 0 || (vi >= it.nvals && !shown_only))
            vi = 0;
        const char *s = it.vals[vi] ? it.vals[vi] : "";
        const bool on = !shown_only && strcmp(s, "OFF") != 0 && strcmp(s, "UNAVAILABLE") != 0;
        const md_rgb col = on ? MD_CYAN : md_rgb{138, 144, 168};
        const float tw = md_text_w(MF_PILL, s, 2.f);
        float pw = (float)(int)(tw + 70.f + (sel ? 36.f : 0.f));
        if (pw < 150.f)
            pw = 150.f;
        /* a row whose change waits for the next launch: a red * after its name, the name fitted into what is left */
        const float tagw = it.restart ? md_text_w(MF_ROWB, "*", 0.f) + 4.f : 0.f;
        /* a long name stays whole on its selected row (upstream 759bda8; e.g. "Story Mode Weather Fix"): the regular
         * face in place of the bold one, and the selected pill only as wide as its knob and value need. Rows that fit
         * are drawn as before. */
        int lfw = lf;
        if (sel && md_text_w(lf, it.label, 0.f) + tagw > rx_end - pw - 20.f - lx)
        {
            lfw = MF_ROW;
            const float need = md_text_w(MF_ROW, it.label, 0.f) + tagw;
            if (need > rx_end - pw - 20.f - lx)
                pw = (float)(int)md_max(tw + 82.f, rx_end - 20.f - lx - need);
        }
        const float pcx = rx_end - pw / 2.f;
        const float lend =
            md_text(cv, lfw, lx, rc - 26, md_fit(lfw, it.label, rx_end - pw - 20.f - lx - tagw, cut, sizeof(cut)), lc, 0.f);
        if (it.restart)
            md_text(cv, lfw, lend + 3.f, rc - 26, "*", MD_RESTART_RED, 0.f);
        md_capsule(cv, pcx, rc, pw / 2.f, 30.f, 30.f, col, on ? 0.35f : 0.f, 7.f, on ? 0.14f : 0.06f, 1.f, 1.f);
        float tx;
        if (sel) /* the knob */
        {
            md_capsule(cv, pcx, rc, pw / 2.f, 30.f, 30.f, MD_MAG, 0.f, 1.f, 0.22f, 0.f, 1.f);
            md_dot(cv, pcx - pw / 2.f + 30.f, rc, MD_MAG, 13.f);
            tx = pcx - pw / 2.f + 56.f;
        }
        else
            tx = pcx - tw / 2.f;
        md_text(cv, MF_PILL, tx, rc - 19, s, on ? md_rgb{235, 252, 255} : col, 2.f);
    }

    if (g_md_restart_pending)
    { /* a marked row changed since the launch (md_build_pages): on the title's line, left of the sparkle - the
       * subtitle's line has the controllers' chip on its right, the footer no room beside CLOSE */
        const char *const legend = "* Restart required";
        md_text(cv, MF_HELP, (float)sx - 34.f - md_text_w(MF_HELP, legend, 0.f), MD_INSET + 88, legend, MD_RESTART_RED,
                0.f);
    }
    /* help (up to two lines), footer: credit with the X logo, what Circle does */
    {
        const char *h = (v.sel >= 0 && v.sel < count && items[v.sel].help) ? items[v.sel].help : "";
        float y = MD_Y0 + (float)count * row_h + 26.f;
        for (int line = 0; line < 2 && *h; line++, y += 36.f)
        {
            md_text(cv, MF_HELP, L, y, h, md_rgb{154, 163, 192}, 0.f);
            while (*h && *h != '\n')
                h++;
            if (*h == '\n')
                h++;
        }
    }
    const float yf = MD_H - MD_INSET - 62;
    const md_rgb FOOT = {125, 132, 163};
    const float xl = L + md_text_w(MF_FOOT, "MENU BY", 4.f) + 18.f;
    md_text(cv, MF_FOOT, L, yf, "MENU BY", FOOT, 4.f);
    md_image(cv, g_mf_xlogo, (int)(xl + 0.5f), (int)yf + 3, md_rgb{200, 206, 225}, 1.f);
    md_text(cv, MF_FOOT, xl + MF_XLOGO_BOX + 14, yf, "@SWORD_PDF", md_rgb{190, 196, 220}, 3.f);
    const char *hint = v.page ? "○  BACK" : "○  CLOSE";
    const float hw_ = md_text_w(MF_FOOT, hint, 2.f) + 36.f;
    md_capsule(cv, MD_W - L - hw_ / 2.f + 6.f, yf + 14.f, hw_ / 2.f, 22.f, 22.f, FOOT, 0.f, 1.f, 0.f, 0.8f, 0.8f);
    md_text(cv, MF_FOOT, MD_W - L - hw_ + 24.f, yf, hint, md_rgb{160, 168, 196}, 2.f);
}

/* ---- the stats overlay (top left): small text only - real and total fps, CPU temperature and use, GPU temperature
 * and clock, fan. The sensors are read the way PrefBar (X1NONs/PrefBar, GPL-3.0) reads them (menu.inc); the fps are
 * our own counts: real = the game's frames shown, total = everything shown (real + generated). ---- */
#define MS_W 384
#define MS_H 256
#define MS_TX0 0u /* the region's first tile: the top-left corner */
#define MS_TY0 0u
#define MS_TW (MS_W / 128u)
#define MS_TH (MS_H / 128u)
struct md_stats_view
{
    int real_fps, total_fps; /* < 0: measuring */
    int cpu_c, gpu_c;        /* temperatures (C); < 0: not available */
    int cpu_pct;             /* CPU use over all 8 cores; < 0: not available */
    int gpu_mhz;             /* GPU clock; < 0: not available */
    int fan_pct;             /* fan duty; < 0: not available */
    int power_w;             /* SoC power; < 0: not available (not shown) */
};
/* white, amber when warm, red when hot */
static md_rgb md_level_col(int v, int warn, int hot)
{
    return v >= hot ? md_rgb{255, 92, 110} : v >= warn ? md_rgb{255, 196, 96} : md_rgb{242, 244, 250};
}
static void md_num(char *s, size_t n, int v, const char *unit)
{
    if (v < 0)
        snprintf(s, n, "--");
    else
        snprintf(s, n, "%d%s", v, unit);
}
/* text with a soft dark shadow (readable over bright scenes); returns the pen's end */
static float md_stext(uint16_t *cv, float x, float y, const char *s, md_rgb k)
{
    g_md_text_a = 0.55f;
    md_text(cv, MF_STAT, x + 2.f, y + 2.f, s, md_rgb{0, 0, 0}, 1.f);
    g_md_text_a = 1.f;
    return md_text(cv, MF_STAT, x, y, s, k, 1.f);
}
static void md_render_stats(uint16_t *cv, const md_stats_view &v)
{
    g_md_cw = MS_W, g_md_ch = MS_H;
    memset(cv, 0, (size_t)MS_W * MS_H * 8u);
    const md_rgb LABEL = {176, 182, 204}, VAL = {242, 244, 250};
    const float x0 = 24.f, gap = 9.f, line = 34.f; /* a small margin from the screen's corner */
    char s[32];
    float y = 18.f;
    /* 40 REAL   120 TOTAL */
    md_num(s, sizeof(s), v.real_fps, "");
    float x = md_stext(cv, x0, y, s, VAL) + gap;
    x = md_stext(cv, x, y, "REAL", LABEL) + 3.f * gap;
    md_num(s, sizeof(s), v.total_fps, "");
    x = md_stext(cv, x, y, s, VAL) + gap;
    md_stext(cv, x, y, "TOTAL", LABEL);
    /* the rows in three columns: label, temperature / duty, use / clock */
    const float c1 = x0 + 80.f, c2 = c1 + 96.f;
    /* CPU 63°C 47% */
    y += line;
    md_stext(cv, x0, y, "CPU", LABEL);
    md_num(s, sizeof(s), v.cpu_c, "°C");
    md_stext(cv, c1, y, s, v.cpu_c < 0 ? LABEL : md_level_col(v.cpu_c, 70, 85));
    md_num(s, sizeof(s), v.cpu_pct, "%");
    md_stext(cv, c2, y, s, VAL);
    /* GPU 71°C 2230 MHZ */
    y += line;
    md_stext(cv, x0, y, "GPU", LABEL);
    md_num(s, sizeof(s), v.gpu_c, "°C");
    md_stext(cv, c1, y, s, v.gpu_c < 0 ? LABEL : md_level_col(v.gpu_c, 70, 85));
    md_num(s, sizeof(s), v.gpu_mhz, " MHZ");
    md_stext(cv, c2, y, s, VAL);
    /* FAN 38% */
    y += line;
    md_stext(cv, x0, y, "FAN", LABEL);
    md_num(s, sizeof(s), v.fan_pct, "%");
    md_stext(cv, c1, y, s, v.fan_pct < 0 ? LABEL : md_level_col(v.fan_pct, 70, 90));
}

/* ---- the display layout ---- */
static uint32_t g_md_dx[128], g_md_dy[128];
static void md_init_tiling(void)
{
    for (uint32_t i = 0; i < 128; i++)
    {
        g_md_dx[i] = ((i << 2) & 0x0Cu) ^ ((i << 5) & 0x380u) ^ ((i << 4) & 0x400u) ^ ((i << 6) & 0x800u) ^
                     ((i << 9) & 0xA000u);
        g_md_dy[i] = ((i << 4) & 0x70u) ^ ((i << 5) & 0xF00u) ^ ((i << 9) & 0x1000u) ^ ((i << 8) & 0x4000u);
    }
}
/* a region texel's index in tile-ordered picture arrays (tw tiles a row, MD_TILE_TEXELS each) */
static inline uint32_t md_tile_index(uint32_t x, uint32_t y, uint32_t tw)
{
    return ((y >> 7) * tw + (x >> 7)) * MD_TILE_TEXELS + ((g_md_dx[x & 127] ^ g_md_dy[y & 127]) >> 2);
}
/* a picture blended into the display buffers: its tiles, and its arrays in the display format (md_convert) */
struct md_layer
{
    uint32_t tx0, ty0, tw, th; /* its first tile and tile counts in the display buffer (30 tiles a row) */
    const uint32_t *col;
    const uint8_t *alpha;
    bool hdr;
};

/* the canvas -> the menu arrays in the display format. col: MD_TILES * MD_TILE_TEXELS texels; alpha: as many bytes
 * (HDR only; SDR keeps alpha in the texel's top byte) */
static void md_convert(const uint16_t *cv, uint32_t *col, uint8_t *alpha, bool hdr, uint32_t w = MD_W,
                       uint32_t h = MD_H)
{
    const uint32_t tw = w / 128u;
    for (uint32_t y = 0; y < h; y++)
    {
        const uint16_t *c = cv + (size_t)y * w * 4u;
        uint64_t last_key = ~0ull; /* the previous texel of the row: most of the panel repeats along a row */
        uint32_t last_col = 0;
        uint8_t last_a = 0;
        for (uint32_t x = 0; x < w; x++, c += 4)
        {
            const uint32_t idx = md_tile_index(x, y, tw);
            if (hdr)
            {
                uint64_t key;
                memcpy(&key, c, 8);
                if (key == last_key)
                {
                    col[idx] = last_col;
                    alpha[idx] = last_a;
                    continue;
                }
                last_key = key;
            }
            const uint32_t a8 = ((uint32_t)c[3] * 255u + 32767u) / 65535u;
            if (!hdr)
            {
                uint32_t r = ((uint32_t)c[0] * 255u + 32767u) / 65535u, g = ((uint32_t)c[1] * 255u + 32767u) / 65535u,
                         b = ((uint32_t)c[2] * 255u + 32767u) / 65535u;
                col[idx] = r | (g << 8) | (b << 16) | (a8 << 24);
                continue;
            }
            if (!a8)
            {
                col[idx] = last_col = 0;
                alpha[idx] = last_a = 0;
                continue;
            }
            /* unpremultiply -> sRGB code -> linear -> BT.2020 -> PQ code, premultiplied again */
            const float inv = 255.f / (float)c[3];
            float lin[3];
            for (int k = 0; k < 3; k++)
            {
                int code = (int)((float)c[k] * inv + 0.5f);
                lin[k] = g_mf_srgb_lin[code < 0 ? 0 : code > 255 ? 255 : code];
            }
            const float l2020[3] = {0.6274f * lin[0] + 0.3293f * lin[1] + 0.0433f * lin[2],
                                    0.0691f * lin[0] + 0.9195f * lin[1] + 0.0114f * lin[2],
                                    0.0164f * lin[0] + 0.0880f * lin[1] + 0.8956f * lin[2]};
            uint32_t pq[3];
            for (int k = 0; k < 3; k++)
            {
                const int i = (int)(md_sqrt(md_clip01(l2020[k])) * 4095.f + 0.5f);
                pq[k] = (uint32_t)g_mf_pq[i > 4095 ? 4095 : i] * a8 / 255u;
            }
            col[idx] = last_col = pq[0] | (pq[1] << 10) | (pq[2] << 20);
            alpha[idx] = last_a = (uint8_t)a8;
        }
    }
}

/* the FM radio mod's picture (fmradio.inc) -> our display format, texel for texel (both in the display buffers' tile
 * order). Its texels: premultiplied 8-bit sRGB, either widened to 10 bits in a 2:10:10:10 word (src_wide; the radio's
 * "HDR", which is still sRGB codes) or RGBA8, with the alpha in its own byte array. Out as md_convert's: RGBA8 with
 * the alpha on top (SDR), or PQ BT.2020 premultiplied + an alpha byte (HDR) - so it shows at our menu's brightness. */
static void md_convert_fm(const uint32_t *src, const uint8_t *src_a, size_t texels, bool src_wide, uint32_t *col,
                          uint8_t *alpha, bool hdr)
{
    uint32_t last_key = 0, last_col = 0;
    uint8_t last_ka = 0;
    bool have_last = false;
    for (size_t i = 0; i < texels; i++)
    {
        const uint32_t a8 = src_a[i];
        if (!a8)
        {
            col[i] = 0;
            if (hdr)
                alpha[i] = 0;
            continue;
        }
        const uint32_t w = src[i];
        const uint32_t r = src_wide ? (w & 0x3ffu) >> 2 : w & 0xffu, g = src_wide ? ((w >> 10) & 0x3ffu) >> 2 : (w >> 8) & 0xffu,
                       b = src_wide ? ((w >> 20) & 0x3ffu) >> 2 : (w >> 16) & 0xffu;
        if (!hdr)
        {
            col[i] = (r > a8 ? a8 : r) | ((g > a8 ? a8 : g) << 8) | ((b > a8 ? a8 : b) << 16) | (a8 << 24);
            continue;
        }
        const uint32_t key = r | (g << 8) | (b << 16);
        if (have_last && key == last_key && (uint8_t)a8 == last_ka) /* text and panels repeat along the rows */
        {
            col[i] = last_col;
            alpha[i] = (uint8_t)a8;
            continue;
        }
        /* unpremultiply -> sRGB code -> linear -> BT.2020 -> PQ code, premultiplied again (as md_convert) */
        const uint32_t c8[3] = {r, g, b};
        float lin[3];
        for (int k = 0; k < 3; k++)
        {
            const uint32_t code = (c8[k] * 255u + a8 / 2u) / a8;
            lin[k] = g_mf_srgb_lin[code > 255u ? 255u : code];
        }
        const float l2020[3] = {0.6274f * lin[0] + 0.3293f * lin[1] + 0.0433f * lin[2],
                                0.0691f * lin[0] + 0.9195f * lin[1] + 0.0114f * lin[2],
                                0.0164f * lin[0] + 0.0880f * lin[1] + 0.8956f * lin[2]};
        uint32_t pq[3];
        for (int k = 0; k < 3; k++)
        {
            const int j = (int)(md_sqrt(md_clip01(l2020[k])) * 4095.f + 0.5f);
            pq[k] = (uint32_t)g_mf_pq[j > 4095 ? 4095 : j] * a8 / 255u;
        }
        col[i] = last_col = pq[0] | (pq[1] << 10) | (pq[2] << 20);
        alpha[i] = (uint8_t)a8;
        last_key = key, last_ka = (uint8_t)a8, have_last = true;
    }
}

/* one tile: dst = menu + src * (1 - alpha), 8 texels at a time, streaming stores */
__attribute__((target("avx2"))) static void md_blend_tile_sdr(uint8_t *dst, const uint8_t *src, const uint32_t *col)
{
    const __m256i z = _mm256_setzero_si256(), k256 = _mm256_set1_epi16(256);
    for (uint32_t i = 0; i < MD_TILE_TEXELS; i += 8)
    {
        const __m256i d = _mm256_load_si256((const __m256i *)(src + i * 4u));
        const __m256i s = _mm256_load_si256((const __m256i *)(col + i));
        if (_mm256_testz_si256(s, s)) /* nothing of the menu here */
        {
            _mm256_stream_si256((__m256i *)(dst + i * 4u), d);
            continue;
        }
        const __m256i slo = _mm256_unpacklo_epi8(s, z), shi = _mm256_unpackhi_epi8(s, z);
        __m256i alo = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(slo, 0xFF), 0xFF);
        __m256i ahi = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(shi, 0xFF), 0xFF);
        alo = _mm256_sub_epi16(_mm256_sub_epi16(k256, alo), _mm256_srli_epi16(alo, 7)); /* 256 - a - a/128 */
        ahi = _mm256_sub_epi16(_mm256_sub_epi16(k256, ahi), _mm256_srli_epi16(ahi, 7));
        const __m256i dlo = _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_unpacklo_epi8(d, z), alo), 8);
        const __m256i dhi = _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_unpackhi_epi8(d, z), ahi), 8);
        _mm256_stream_si256((__m256i *)(dst + i * 4u), _mm256_adds_epu8(_mm256_packus_epi16(dlo, dhi), s));
    }
}
__attribute__((target("avx2"))) static void md_blend_tile_hdr(uint8_t *dst, const uint8_t *src, const uint32_t *col,
                                                               const uint8_t *alpha)
{
    const __m256i m10 = _mm256_set1_epi32(0x3ff), k256 = _mm256_set1_epi32(256),
                  top = _mm256_set1_epi32((int)0xC0000000u);
    for (uint32_t i = 0; i < MD_TILE_TEXELS; i += 8)
    {
        const __m256i d = _mm256_load_si256((const __m256i *)(src + i * 4u));
        const __m256i a = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(alpha + i)));
        if (_mm256_testz_si256(a, a))
        {
            _mm256_stream_si256((__m256i *)(dst + i * 4u), d);
            continue;
        }
        const __m256i s = _mm256_load_si256((const __m256i *)(col + i));
        const __m256i ia = _mm256_sub_epi32(_mm256_sub_epi32(k256, a), _mm256_srli_epi32(a, 7));
        __m256i out = _mm256_and_si256(d, top);
        for (int sh = 0; sh < 30; sh += 10)
        {
            const __m256i dc = _mm256_and_si256(_mm256_srli_epi32(d, sh), m10);
            const __m256i sc = _mm256_and_si256(_mm256_srli_epi32(s, sh), m10);
            const __m256i c =
                _mm256_min_epu32(_mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(dc, ia), 8), sc), m10);
            out = _mm256_or_si256(out, _mm256_slli_epi32(c, sh));
        }
        _mm256_stream_si256((__m256i *)(dst + i * 4u), out);
    }
}
__attribute__((target("avx2"))) static void md_copy_tile(uint8_t *dst, const uint8_t *src)
{
    for (uint32_t o = 0; o < 65536u; o += 128)
    {
        const __m256i a = _mm256_load_si256((const __m256i *)(src + o));
        const __m256i b = _mm256_load_si256((const __m256i *)(src + o + 32));
        const __m256i c = _mm256_load_si256((const __m256i *)(src + o + 64));
        const __m256i e = _mm256_load_si256((const __m256i *)(src + o + 96));
        _mm256_stream_si256((__m256i *)(dst + o), a);
        _mm256_stream_si256((__m256i *)(dst + o + 32), b);
        _mm256_stream_si256((__m256i *)(dst + o + 64), c);
        _mm256_stream_si256((__m256i *)(dst + o + 96), e);
    }
}
/* a whole frame (bytes: whole tiles, 30 to a row) into a display buffer, each layer blended into its tiles on the way
 * (layers do not overlap) */
static void md_copy_frame(void *dst, const void *src, size_t bytes, const md_layer *ly, int nly)
{
    const size_t tiles = bytes / 65536u;
    for (size_t t = 0; t < tiles; t++)
    {
        uint8_t *d = (uint8_t *)dst + t * 65536u;
        const uint8_t *s = (const uint8_t *)src + t * 65536u;
        const uint32_t tx = (uint32_t)(t % MD_BUF_TPR), ty = (uint32_t)(t / MD_BUF_TPR);
        const md_layer *l = nullptr;
        for (int i = 0; i < nly && !l; i++)
            if (ly[i].col && tx >= ly[i].tx0 && tx < ly[i].tx0 + ly[i].tw && ty >= ly[i].ty0 &&
                ty < ly[i].ty0 + ly[i].th)
                l = &ly[i];
        if (l)
        {
            const size_t k = (size_t)(ty - l->ty0) * l->tw + (tx - l->tx0);
            if (l->hdr)
                md_blend_tile_hdr(d, s, l->col + k * MD_TILE_TEXELS, l->alpha + k * MD_TILE_TEXELS);
            else
                md_blend_tile_sdr(d, s, l->col + k * MD_TILE_TEXELS);
        }
        else
            md_copy_tile(d, s);
    }
    if (tiles * 65536u < bytes)
        memcpy((uint8_t *)dst + tiles * 65536u, (const uint8_t *)src + tiles * 65536u, bytes - tiles * 65536u);
    _mm_sfence();
}
