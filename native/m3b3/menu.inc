/* menu.inc - the in-game menu (loop_label_inline.inc). Idea after LPZ Framegen's menu (Lilpez, GPL-3.0); written for
 * this project. Its look and compositing are menu_draw.h (previewed on a PC with menu_preview.py).
 *
 * Open / close: hold L1 + R1 and click the touchpad. In the menu: Up / Down select, Left / Right / Cross change,
 * Circle goes back a page (closes the menu on the main page). While it is open (and while the shortcut's buttons stay
 * held) the game gets a neutral pad.
 * VR answers (vr.inc vr_say_poll; a development aid): only while the headset shows a tester's question
 * (/data/vivr/ps5-fg-vr-say) and the menu is shut, hold L1 + R1 and press Cross = YES or Circle = NO; otherwise the game
 * gets those presses. Triangle recentres the view at any time (the head's facing becomes straight ahead). The game gets
 * a neutral pad from the chord until L1 / R1 are let go.
 * In VR (G6_VR builds): while the headset shows our pairs the menu shows there too, as a panel in both eyes (vr.inc
 * vr_panel_show); its main page is then the VR rows (VR on / off with Cross only, the headset refresh, the VR picture and
 * VR 3D & head pages: vr.inc's switches), Tuning and Game patches - no Preset or Mode. Opening it reads the VR switches
 * again.
 *
 * Input: the game's scePadReadState GOT slot (eboot+0xa3ea780, libScePad NID YndgXqQVV7c) points to menu_pad_hook,
 * which calls the original and runs the menu on the buttons - on the game's input thread, memory only. The menu only
 * opens while our loop is putting frames on screen (a frame in the last 0.3 s), so it can never be open unseen.
 * Settings: every row is one or more of the /data/vivr/ps5-fg-* switches the module already reads; the worker writes them
 * (menu_poll, from poll_live_switches), so they apply live and stay for the next launch. A row whose switches were set
 * by hand to a mix no value stands for shows OTHER / MIXED and leaves them alone until it is changed.
 * Presets: the Preset row sets the frame-generation and picture rows together (Mode, Generator, Sharpness, Color, Motion
 * blur, HUD, Scene changes, Character guard, LSFG flow scale) - never the overlay, skip intro or the XML patches. Four
 * are built in and worked out for this console and screen (AUTO, SHARP, CLEAN UI, LIGHT); the players' own are .txt
 * files of key=value lines in /data/vivr/ps5-fg-presets/ (listed by the payload at launch in /data/vivr/ps5-fg-preset-list.txt -
 * the module cannot list a folder), and "Save as preset" writes one. The row shows the preset the rows match: CUSTOM
 * when they match none, STOCK at the shipped defaults.
 * Drawing: a low-priority thread renders the menu when something on it changes (md_render, ~20-40 ms) and converts it
 * into the display format (md_convert) in one of two buffers; the present thread blends the finished one into every
 * frame it shows, during the copy show() makes anyway (md_copy_frame: the region's 72 tiles blended, the rest copied).
 * The stats overlay (top left, small text: real / total fps, CPU and GPU temperature, CPU use, GPU clock, fan) is a
 * second picture the same way, drawn into every shown frame while /data/vivr/ps5-fg-stats is on (Game patches: Overlay).
 * Memory: ~22 MiB of CPU-mapped memory from the driver's pool, taken at bring-up (menu_alloc_vma, lsfg_test.cpp) - the
 * module's own direct-memory heap gets no chunks late in the game (2026-11-30: 79 tries, 0 chunks); direct memory at the
 * first opening is only the fallback. */
#include "menu_draw.h"
#define G6_HAS_MENU 1 /* lsfg_test.cpp: give the menu its memory at bring-up */

#define MENU_PAD_GOT (GAME_BASE + 0xa3ea780ull) /* scePadReadState */
#define MB_OPTIONS 0x8u
#define MB_UP 0x10u
#define MB_RIGHT 0x20u
#define MB_DOWN 0x40u
#define MB_LEFT 0x80u
#define MB_L1 0x400u
#define MB_R1 0x800u
#define MB_TRIANGLE 0x1000u
#define MB_CIRCLE 0x2000u
#define MB_CROSS 0x4000u
#define MB_TOUCHPAD 0x100000u
#define VR_RECENTER_HOLD_NS 600000000ull /* holding Options this long recentres the view (menu_pad_hook) */
#define MENU_TP_HOLD_NS 600000000ull /* holding the touchpad alone this long opens / shuts the menu (no L1: it draws a gun) */
static bool g_menu_tp_used = false; /* this touchpad press opened / shut the menu (menu_input): not replayed to the game */
#define MENU_COMBO (MB_L1 | MB_R1 | MB_TOUCHPAD)
#define MENU_FRAME_BYTES (3840ull * 2176ull * 4ull) /* the layout menu_draw.h places its region in */

static volatile int g_ival[IT_COUNT] = {}; /* every row's value (menu_draw.h IT_*) */
static volatile bool g_menu_open = false;
static volatile int g_menu_page = 0;
static volatile int g_menu_sel = 0;
static volatile uint32_t g_menu_change = 1; /* bumped on every visible change (the menu is drawn again) */
static volatile uint32_t g_menu_values = 0; /* bumped on every value change (the worker writes the switches) */
static uint32_t g_menu_values_applied = 0;
static bool g_menu_was_open = false;
static uint64_t g_menu_orig_pad = 0;
static int g_menu_hook_rc = -1; /* 0 = hooked */
static volatile uint64_t g_menu_pad_calls = 0, g_menu_masked = 0, g_menu_opens = 0;
static volatile uint64_t g_menu_last_show = 0; /* tsc of the last frame show() put on screen that could carry it */
static uint64_t g_menu_install_t = 0;
static bool g_menu_pad_logged = false;

/* input state (game thread). The game reads more than one pad handle a frame (2026-11-30: ~77 reads a second at
 * 40 fps): presses taken read-to-read across handles fired on nearly every read (the selection raced, the shortcut
 * toggled the menu on and off while held). So each handle keeps its last buttons and the menu works on all of them
 * together (a handle not read for 0.1 s drops out). */
#define MPAD_MAX 8
struct mpad_slot
{
    int32_t handle;
    uint32_t b;
    uint64_t t, reads;
};
static mpad_slot g_mpads[MPAD_MAX];
static int g_mnpads = 0;
static volatile int g_mpad_lock = 0; /* the pad hook's; the worker takes it too while it rebuilds the pages */
static uint32_t g_mpad_prev = 0;     /* the handles' buttons together, at the previous read */
static uint64_t g_mpad_repeat_t = 0;
static bool g_mpad_hold = false; /* the shortcut toggled: the game gets nothing until its buttons are released */
#if G6_VR
/* the chord's keys: Triangle (recentre) always; Cross / Circle (answers) only while a tester's question shows */
static inline uint32_t vr_chord_keys(void)
{
    return MB_TRIANGLE | (__atomic_load_n(&g_vr_say_from_file, __ATOMIC_RELAXED) ? MB_CROSS | MB_CIRCLE : 0u);
}
static inline bool vr_answer_chord(uint32_t b) /* the answer / recentre buttons held (vr.inc vr_answer_push) */
{
    return g_vr_mode_on && !g_menu_open && (b & (MB_L1 | MB_R1)) == (MB_L1 | MB_R1) && (b & vr_chord_keys()) != 0u;
}
#endif

static void mpad_lock(void)
{
    while (__atomic_exchange_n(&g_mpad_lock, 1, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void mpad_unlock(void)
{
    __atomic_store_n(&g_mpad_lock, 0, __ATOMIC_RELEASE);
}

static bool flag_on(const char *name)
{
    char p[64];
    snprintf(p, sizeof(p), VIVR_DIR "ps5-fg-%s", name);
    return sw_on(p); /* loop_label_inline.inc's switch cache: the worker never waits on /data */
}
static void flag_set(const char *name, bool on)
{
    char p[64];
    snprintf(p, sizeof(p), VIVR_DIR "ps5-fg-%s", name);
    sw_set(p, on); /* at once in the cache; the housekeeping thread writes it */
}
static bool menu_stats_on(void)
{
    return (g_ival[IT_OVERLAY] & OVL_STATS) != 0;
}
static bool menu_hdr_now(void)
{
#if G6_MVFG
    return g_fg_hdr;
#else
    return false;
#endif
}

/* ---- the console and the screen, for the presets: the console by its direct memory (as the payload tells them
 * apart, native/one/patches.inc), the screen by sceVideoOutIsOutputSupported(15) at bring-up or the measured
 * refresh ---- */
extern "C" int64_t sceKernelGetDirectMemorySize(void);
static int g_menu_model = 0; /* 0 not known, 1 base PS5, 2 PS5 Pro */
static int64_t g_menu_dms_mib = 0;
static volatile int g_hz_offered = -1; /* 120 Hz output offered: 1 yes, 0 no, -1 not asked yet */
static bool menu_screen_120(void)
{
    if (g_hz_offered > 0)
        return true;
    return g_vblank_ticks && (double)g_tsc_hz / (double)g_vblank_ticks >= 100.0;
}

/* ---- page 3, the players' own XML patches. The payload lists every entry it found at launch in
 * /data/vivr/ps5-fg-xml-list.txt (native/one/user_patches.inc: id, state, file, name, note, detail, psp, tab-separated); an
 * entry is switched on by /data/vivr/ps5-fg-xml-<id> and applied at the next launch. An entry of the PS Patch System's file
 * that is switched on in the PS Patch System is its to write: its row shows that, read-only, from the PS Patch System's
 * own switches file (MX_PSP_SETTINGS, the entry's hash from the list), read again each time the menu opens - so the
 * page never shows such a patch as off (owner 2026-12-11: "it's not reading in the live status of patches enabled by
 * ps-patch-system"). The worker reads the list once (menu_read_switches); the pad hook only moves pointers
 * (mx_build_rows, mx_pad). ---- */
#define MX_LIST VIVR_DIR "ps5-fg-xml-list.txt"
#define MX_PSP_SETTINGS "/data/user/patches/xml_prospero/!_settings.xml"
#define MX_MAX 64
#define MX_FIT 7 /* entries on one screen; more than that: MX_PER a screen and "More patches" */
#define MX_PER 6
struct mx_entry
{
    char id[9];
    char label[96];
    char help[3][200]; /* switched [off, on], [2]: on in the PS Patch System */
    bool usable;
    uint32_t psp;         /* its switch in the PS Patch System; 0: not its entry */
    volatile bool psp_on; /* switched on there (mx_psp_refresh) */
};
static mx_entry g_mx[MX_MAX];
static int g_mx_n = 0;
static volatile int g_mx_on[MX_MAX] = {};
static volatile int g_mx_off = 0; /* the first entry on the screen */
static const char *const MX_ONOFF[4] = {"OFF", "ON", "", ""};
static const char *const MX_NA[4] = {"UNAVAILABLE", "", "", ""};
static const char *const MX_PSP[4] = {"ON - PS PATCH", "", "", ""}; /* the help says "PS Patch System" whole */
static const char *const MX_NONE[4] = {"", "", "", ""};

static int mx_shown(void)
{
    if (g_mx_n <= MX_FIT)
        return g_mx_n;
    return g_mx_n - g_mx_off < MX_PER ? g_mx_n - g_mx_off : MX_PER;
}
static void mx_row(int r, const char *icon, const char *label, int nvals, const char *const *vals, const char *help,
                   bool info)
{
    md_item &it = g_md_xitems[r];
    it.icon = icon, it.label = label, it.nvals = nvals, it.help = help, it.info = info;
    for (int j = 0; j < MD_MAX_VALS; j++)
        it.vals[j] = j < 4 ? vals[j] : "";
}
static void mx_build_rows(void)
{
    int r = 0;
    if (!g_mx_n)
        mx_row(r++, "◈", "No XML patches found", 0, MX_NONE,
               "Put .xml files in " VIVR_DIR "ps5-fg-patches/ (or use the PS\nPatch System's file), then launch the game again.",
               true);
    const int shown = mx_shown();
    for (int i = 0; i < shown; i++)
    {
        const int k = g_mx_off + i;
        const mx_entry &e = g_mx[k];
        if (e.usable && e.psp_on)
            mx_row(r++, "◈", e.label, 1, MX_PSP, e.help[2], false);
        else
            mx_row(r++, "◈", e.label, e.usable ? 2 : 1, e.usable ? MX_ONOFF : MX_NA,
                   e.help[e.usable && g_mx_on[k] ? 1 : 0], false);
    }
    if (g_mx_n > MX_FIT)
        mx_row(r++, "↻", "More patches", 0, MX_NONE, "The next patches in the list.\nCircle goes back.", false);
    g_md_xcount = r;
}
/* the value page 3's row i shows */
static int mx_row_val(int i)
{
    const int k = g_mx_off + i;
    return g_mx_n && i < mx_shown() && g_mx[k].usable && !g_mx[k].psp_on ? g_mx_on[k] : 0;
}
static int mx_count_on(void)
{
    int n = 0;
    for (int k = 0; k < g_mx_n; k++)
        n += g_mx[k].usable && !g_mx[k].psp_on && g_mx_on[k];
    return n;
}
/* the help's second line for an entry: what the last launch did with it, and what the switch now means */
static void mx_state_line(char *s, size_t n, const char *state, const char *detail, bool on)
{
    if (strcmp(state, "na") == 0)
        snprintf(s, n, "Cannot be used: %s", detail[0] ? detail : "see ps5-fg-loader.txt");
    else if (strcmp(state, "applied") == 0 || strcmp(state, "already") == 0)
        snprintf(s, n, on ? "Applied at this launch." : "Switched off: gone at the next launch.");
    else if (strcmp(state, "skipped") == 0)
        snprintf(s, n, on ? "Not applied at this launch: %s" : "Switched off (it was not applied: %s)", detail);
    else if (strcmp(state, "psp") == 0)
        snprintf(s, n, on ? "Switched on here: applies at the next launch."
                          : "The PS Patch System wrote it at this launch; off here.");
    else
        snprintf(s, n, on ? "Switched on: applies at the next launch." : "Off. ON applies it at the next launch.");
}
/* a small file, whole (the worker); its length, -1 when it cannot be opened */
static ssize_t menu_read_file(const char *path, char *buf, size_t cap)
{
    ssize_t n = 0;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        buf[0] = 0;
        return -1;
    }
    ssize_t r;
    while (n < (ssize_t)cap - 1 && (r = read(fd, buf + n, cap - 1 - (size_t)n)) > 0)
        n += r;
    close(fd);
    buf[n > 0 ? n : 0] = 0;
    return n;
}
static bool mx_psp_read(void);
static bool mx_psp_apply(bool have);
/* the payload's list -> g_mx (the worker, once) */
static void mx_load(void)
{
    static char buf[48 * 1024];
    g_mx_n = 0;
    const ssize_t got = menu_read_file(MX_LIST, buf, sizeof(buf));
    const float hw = (float)(MD_W - 2 * MD_L);
    char *next = nullptr;
    for (char *line = buf; line && *line && g_mx_n < MX_MAX; line = next)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        if (line[0] == '#')
            continue;
        const char *f[7] = {"", "", "", "", "", "", ""};
        int nf = 0;
        for (char *p = line; p && nf < 7;)
        {
            f[nf++] = p;
            p = strchr(p, '\t');
            if (p)
                *p++ = 0;
        }
        if (nf < 4 || strlen(f[0]) != 8)
            continue;
        mx_entry &e = g_mx[g_mx_n];
        memcpy(e.id, f[0], 9);
        e.usable = strcmp(f[1], "na") != 0;
        e.psp = strlen(f[6]) == 8 ? (uint32_t)strtoul(f[6], nullptr, 16) : 0u;
        e.psp_on = false;
        snprintf(e.label, sizeof(e.label), "%s", f[3]);
        char l1[256], l2[256], c1[256], c2[256];
        if (f[4][0])
            snprintf(l1, sizeof(l1), "%s", f[4]);
        else
            snprintf(l1, sizeof(l1), "From %s.", f[2]);
        const char *a = md_fit(MF_HELP, l1, hw, c1, sizeof(c1));
        for (int v = 0; v < 2; v++)
        {
            mx_state_line(l2, sizeof(l2), f[1], f[5], v == 1);
            snprintf(e.help[v], sizeof(e.help[v]), "%s\n%s", a, md_fit(MF_HELP, l2, hw, c2, sizeof(c2)));
        }
        snprintf(e.help[2], sizeof(e.help[2]), "%s\n%s", a,
                 md_fit(MF_HELP, "Switched on in the PS Patch System: change it there.", hw, c2, sizeof(c2)));
        g_mx_n++;
    }
    for (int k = 0; k < g_mx_n; k++)
    {
        char name[24];
        snprintf(name, sizeof(name), "xml-%s", g_mx[k].id);
        g_mx_on[k] = g_mx[k].usable && flag_on(name);
    }
    g_mx_off = 0;
    mx_psp_apply(mx_psp_read());
    mx_build_rows();
    flog(VIVR_DIR "ps5-worker.txt", "menu: %d XML patch entr%s from %s\n", g_mx_n, g_mx_n == 1 ? "y" : "ies",
         got >= 0 ? MX_LIST : "nowhere (no list: the payload writes it at launch)");
}
/* the PS Patch System's switches, read again (the worker: at the list's load, and each time the menu opens - the file
 * read before the pad lock, applied under it: the game's pad thread waits on that lock): which of its entries it has on */
static char g_mx_psp_sw[64 * 1024];
static bool mx_psp_read(void)
{
    return menu_read_file(MX_PSP_SETTINGS, g_mx_psp_sw, sizeof(g_mx_psp_sw)) > 0;
}
/* true when that changed */
static bool mx_psp_apply(bool have)
{
    const char *const sw = g_mx_psp_sw;
    bool changed = false;
    for (int k = 0; k < g_mx_n; k++)
    {
        bool on = false;
        if (have && g_mx[k].psp)
        { /* <Patch hash="xxxxxxxx" enabled="true" /> (user_patches.inc up_psp_enabled) */
            char key[32];
            snprintf(key, sizeof(key), "hash=\"%08x\"", g_mx[k].psp);
            const char *h = strstr(sw, key), *en = h ? strstr(h, "enabled=\"") : nullptr, *end = h ? strchr(h, '>') : nullptr;
            on = en && !(end && en > end) && en[9] && strchr("tT1yY", en[9]);
        }
        changed |= on != g_mx[k].psp_on;
        g_mx[k].psp_on = on;
    }
    return changed;
}
/* the VR patches' rows: their patch groups - each row's AUTO / OFF is /data/vivr/ps5-fg-patch-<id>-off of every id in
 * its group (native/one/patches.inc GP_VR_SET, applied at a VR launch only); a row with a third value (GPU headroom,
 * Volumetrics: a PS5 Pro leaves their patches out by default, patches.inc gp_vr_pro_out) writes
 * /data/vivr/ps5-fg-patch-<id>-on for each. Volumetrics' NORMAL is its OFF (vol-low out), LOW its ON. A group whose
 * switches differ (one removed by hand: owner 2026-12-06 kept GPU headroom ON without reflections-half) shows MIXED
 * (nvals, shown only) and keeps its switches until a value is picked */
static const struct
{
    int it;
    const char *ids[5];
} VRP_GROUPS[] = {
    {IT_VRPFP, {"fp-toggle", "fp-fov-vr"}},
    {IT_VRPCLEAR, {"vignette-off", "darkedges-off", "dof-off", "noblur-full", "blink-off"}},
    {IT_VRPEXPO, {"exposure-fast", "stealth-expo-off"}},
    {IT_VRPPRONE, {"prone"}},
    {IT_VRPVOL, {"vol-low"}},
    {IT_VRPHEAD, {"rtshadows-off", "bvh-low", "shadows-1280", "reflections-half"}},
};
/* its first row: this launch VR or flat, as the payload decided it (/data/vivr/ps5-fg-vr-launch.txt: "vr" or "flat", then
 * why - read by the caller, before the pad lock; nullptr: none). Returns whether it changed */
static bool vrp_status(const char *buf)
{
    const char *s = "This launch: not known yet";
    if (buf)
        s = strncmp(buf, "vr", 2) == 0          ? "This launch: VR, the patches are in"
            : strstr(buf, "no PS VR2") != nullptr ? "This launch: flat, no headset connected"
            : strstr(buf, "not marked") != nullptr ? "This launch: flat, send vr-enable.elf"
                                                  : "This launch: flat, VR is off";
    if (strcmp(s, g_md_vrp_status) == 0)
        return false;
    snprintf(g_md_vrp_status, sizeof(g_md_vrp_status), "%s", s);
    return true;
}
/* the pad on page 3 (the game's input thread: memory only) */
static void mx_pad(int s, uint32_t pressed)
{
    const int shown = mx_shown();
    if (s < shown)
    {
        const int k = g_mx_off + s;
        if (g_mx[k].usable && !g_mx[k].psp_on && (pressed & (MB_LEFT | MB_RIGHT | MB_CROSS)))
        {
            g_mx_on[k] = !g_mx_on[k];
            g_md_xitems[s].help = g_mx[k].help[g_mx_on[k] ? 1 : 0];
            g_menu_values++, g_menu_change++;
        }
        return;
    }
    if (g_mx_n > MX_FIT && s == shown && (pressed & (MB_CROSS | MB_RIGHT)))
    {
        g_mx_off = g_mx_off + MX_PER < g_mx_n ? g_mx_off + MX_PER : 0;
        mx_build_rows();
        g_menu_sel = mx_shown(); /* still on "More patches" */
        g_menu_change++;
    }
}

/* ---- presets ---- */
#define MP_BUILTIN 4
#define MP_USER_MAX 10
#define MP_AUTO_VAL -2 /* a player's "key=auto": what AUTO picks on this console */
#define MP_DIR VIVR_DIR "ps5-fg-presets"
#define MP_LIST VIVR_DIR "ps5-fg-preset-list.txt"
struct mp_preset
{
    char name[16];      /* as the row shows it: capitals, digits, spaces, - . % */
    char file[48];      /* a player's: its file in MP_DIR */
    int8_t v[IT_COUNT]; /* -1: the row is left as it is */
};
static mp_preset g_mp[MP_BUILTIN + MP_USER_MAX];
static volatile int g_mp_n = MP_BUILTIN;
static volatile int g_mp_pick = -1; /* the preset picked last: shown while the rows match it (presets can be alike) */
static volatile uint32_t g_mp_save_req = 0;
static uint32_t g_mp_save_done = 0;
static char g_mp_help[2][400];
static int g_mp_help_i = 0;
static char g_mp_save_help[240] =
    "Saves these settings as a .txt file in " VIVR_DIR "ps5-fg-\npresets/: it joins the Preset row. Share it with others.";
/* the keys of a preset file, and the values each one takes (in the row's order) */
struct mp_key
{
    const char *key;
    int id;
    const char *names[5];
};
static const mp_key MP_KEYS[] = {
    {"mode", IT_MODE, {"40-120", "60-120", "30-60", "unlocked", "off"}},
    {"generator", IT_GEN, {"motion", "lsfg", "fsr3", "hybrid", nullptr}},
    {"sharpness", IT_RCAS, {"off", "low", "med", "high", nullptr}},
    {"color", IT_COLOR, {"off", "subtle", "vivid", "cinema", nullptr}},
    {"blur", IT_BLUR, {"on", "off", nullptr, nullptr, nullptr}},
    {"hud", IT_HUD, {"detect", "always", "soft", nullptr, nullptr}},
    {"scenes", IT_SCENE, {"real", "blend", nullptr, nullptr, nullptr}},
    {"guard", IT_GUARD, {"on", "off", nullptr, nullptr, nullptr}},
    {"flow", IT_FLOW, {"auto", "50", "75", "100", nullptr}},
};
#define MP_NKEYS ((int)(sizeof(MP_KEYS) / sizeof(MP_KEYS[0])))

/* the built-in presets, worked out for this console, screen and output (memory only) */
static void mp_builtin(int k, mp_preset &p)
{
    static const char *const NAMES[MP_BUILTIN] = {"AUTO", "SHARP", "CLEAN UI", "LIGHT"};
    const bool pro = g_menu_model == 2, hdr = menu_hdr_now();
    snprintf(p.name, sizeof(p.name), "%s", NAMES[k]);
    p.file[0] = 0;
    memset(p.v, -1, sizeof(p.v));
    p.v[IT_MODE] = pro && menu_screen_120() ? MODE_40_120 : MODE_30_60; /* 60 -> 120 dips in busy places */
    p.v[IT_GEN] = GEN_MOTION;
    p.v[IT_RCAS] = pro ? 1 : 0; /* LOW on a Pro; a base PS5 keeps its GPU time */
    p.v[IT_COLOR] = 0;
    p.v[IT_BLUR] = BLUR_OFF;
    p.v[IT_HUD] = hdr ? HUD_ALWAYS : HUD_DETECT; /* in HDR the HUD is harder to see: always from the real frame */
    p.v[IT_SCENE] = SCENE_REAL;
    p.v[IT_GUARD] = GUARD_ON;
    p.v[IT_FLOW] = 0;
    if (k == 1) /* SHARP: the best picture */
        p.v[IT_GEN] = G6_FSR3 && pro ? GEN_FSR3 : GEN_MOTION, p.v[IT_RCAS] = 2, p.v[IT_COLOR] = 1;
    else if (k == 2) /* CLEAN UI: LSFG's HUD and menus (over FSR3's picture; the hybrid runs as FSR3 in HDR) */
        p.v[IT_GEN] = G6_FSR3 ? GEN_HYBRID : GEN_LSFG;
    else if (k == 3) /* LIGHT: the least GPU time */
        p.v[IT_GEN] = GEN_LSFG, p.v[IT_FLOW] = 1, p.v[IT_RCAS] = 0;
}
static void mp_builtins(void)
{
    for (int k = 0; k < MP_BUILTIN; k++)
        mp_builtin(k, g_mp[k]);
}
/* the shipped defaults (no switches): shown as STOCK, never picked */
static void mp_stock(mp_preset &p)
{
    memset(p.v, -1, sizeof(p.v));
    p.v[IT_MODE] = MODE_30_60, p.v[IT_GEN] = GEN_MOTION, p.v[IT_RCAS] = 0, p.v[IT_COLOR] = 0, p.v[IT_BLUR] = BLUR_ON;
    p.v[IT_HUD] = HUD_DETECT, p.v[IT_SCENE] = SCENE_REAL, p.v[IT_GUARD] = GUARD_ON, p.v[IT_FLOW] = 0;
}
static int mp_val(const mp_preset &p, int id)
{
    return p.v[id] == MP_AUTO_VAL ? g_mp[0].v[id] : p.v[id];
}
static bool mp_matches(const mp_preset &p)
{
    for (int id = 0; id < IT_COUNT; id++)
        if (p.v[id] != -1 && g_ival[id] != mp_val(p, id))
            return false;
    return true;
}
/* a preset picked (the pad: memory only) */
static void mp_apply(int k)
{
    mp_builtins();
    const mp_preset &p = g_mp[k];
    for (int id = 0; id < IT_COUNT; id++)
        if (p.v[id] != -1)
            g_ival[id] = mp_val(p, id);
    g_mp_pick = k;
}
static const char *mp_vname(int id, int v)
{
    return v >= 0 && v < MD_MAX_VALS && MD_IT[id].vals[v] ? MD_IT[id].vals[v] : "?";
}
/* "40→120 · MOTION · sharp LOW · blur OFF": what a preset sets, short */
static void mp_summary(char *s, size_t n, const mp_preset &p)
{
    size_t o = 0;
    auto add = [&](const char *a, const char *b) {
        if (o < n)
            o += (size_t)snprintf(s + o, n - o, "%s%s%s", o ? " · " : "", a, b);
    };
    int v;
    if ((v = mp_val(p, IT_MODE)) >= 0)
        add("", mp_vname(IT_MODE, v));
    if ((v = mp_val(p, IT_GEN)) >= 0)
        add("", mp_vname(IT_GEN, v));
    if ((v = mp_val(p, IT_RCAS)) >= 0)
        add("sharp ", mp_vname(IT_RCAS, v));
    if ((v = mp_val(p, IT_COLOR)) > 0)
        add("color ", mp_vname(IT_COLOR, v));
    if ((v = mp_val(p, IT_FLOW)) > 0)
        add("flow ", mp_vname(IT_FLOW, v));
    if ((v = mp_val(p, IT_BLUR)) >= 0)
        add("blur ", mp_vname(IT_BLUR, v));
}
/* the Preset row's help for what it shows (two buffers: the menu thread may be drawing the other) */
static const char *mp_make_help(int shown, bool stock)
{
    char l1[200], l2[200], c1[200], c2[200], sum[160];
    if (shown >= 0)
        mp_summary(sum, sizeof(sum), g_mp[shown]);
    if (shown == 0)
        snprintf(l1, sizeof(l1), "Recommended for this %s and %s:",
                 g_menu_model == 2 ? "PS5 Pro" : g_menu_model == 1 ? "base PS5" : "console",
                 menu_screen_120() ? "its 120 Hz screen" : "a 60 Hz screen");
    else if (shown == 1)
        snprintf(l1, sizeof(l1), "The sharpest picture (FSR3 on a Pro, MOTION on a base):");
    else if (shown == 2)
        snprintf(l1, sizeof(l1), G6_FSR3 ? "The cleanest HUD and menus: LSFG’s, over FSR3’s picture:"
                                         : "The cleanest HUD and menus: LSFG:");
    else if (shown == 3)
        snprintf(l1, sizeof(l1), "The lightest on the GPU: LSFG at half flow, no sharpening:");
    else if (shown > 3)
        snprintf(l1, sizeof(l1), "Yours, from " VIVR_DIR "ps5-fg-presets/%s:", g_mp[shown].file);
    else if (stock)
        snprintf(l1, sizeof(l1), "The shipped defaults: nothing set yet. AUTO is the");
    else
        snprintf(l1, sizeof(l1), "Your own mix. Left / right picks a preset (presets");
    if (shown >= 0)
        snprintf(l2, sizeof(l2), "Sets %s", sum);
    else if (stock)
        snprintf(l2, sizeof(l2), "recommended setup for this console and screen.");
    else
        snprintf(l2, sizeof(l2), "leave the overlay, skip intro and XML patches alone).");
    const float hw = (float)(MD_W - 2 * MD_L);
    g_mp_help_i ^= 1;
    char *h = g_mp_help[g_mp_help_i];
    snprintf(h, sizeof(g_mp_help[0]), "%s\n%s", md_fit(MF_HELP, l1, hw, c1, sizeof(c1)),
             md_fit(MF_HELP, l2, hw, c2, sizeof(c2)));
    return h;
}
#if G6_VR
static int mvr_gpreset(void);
#endif
/* the Preset row's value and the pages, from the values as they are now (the pad thread on a change; the worker,
 * holding the pad lock, when the output or the presets change) */
static void menu_refresh(void)
{
    mp_builtins();
    const int n = g_mp_n;
    int shown = -1;
    const int pick = g_mp_pick;
    if (pick >= 0 && pick < n && mp_matches(g_mp[pick]))
        shown = pick;
    for (int k = 0; shown < 0 && k < n; k++)
        if (mp_matches(g_mp[k]))
            shown = k;
    mp_preset stock;
    mp_stock(stock);
    const bool is_stock = shown < 0 && mp_matches(stock);
    g_ival[IT_PRESET] = shown >= 0 ? shown : n;
#if G6_VR
    g_ival[IT_VRGPRESET] = mvr_gpreset();
#endif
    md_state s = {};
    for (int id = 0; id < IT_COUNT; id++)
        s.v[id] = g_ival[id];
    s.hdr = menu_hdr_now();
    s.pro = g_menu_model == 2;
#if G6_VR
    s.no_headset = !vr_hmd_present();
    s.vr_pssr_launch = g_vr_pssr_launch;
#endif
    s.npresets = n;
    for (int k = 0; k < n && k < MD_MAX_VALS - 1; k++)
        s.preset_names[k] = g_mp[k].name;
    s.preset_names[n < MD_MAX_VALS - 1 ? n : MD_MAX_VALS - 1] = is_stock ? "STOCK" : "CUSTOM";
    s.preset_help = mp_make_help(shown, is_stock);
    s.save_help = g_mp_save_help;
    md_build_pages(s);
    g_menu_change++;
}

/* a preset's name as the row can show it: capitals, digits, spaces, - . % (the pill's letters) */
static void mp_set_name(mp_preset &p, const char *src, size_t len)
{
    size_t o = 0;
    bool space = true;
    for (size_t i = 0; i < len && src[i] && o < sizeof(p.name) - 1; i++)
    {
        char c = src[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '%'))
            c = ' ';
        if (c == ' ' && space)
            continue;
        space = c == ' ';
        p.name[o++] = c;
    }
    while (o && p.name[o - 1] == ' ')
        o--;
    p.name[o] = 0;
}
static char *mp_trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r')
        s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
        s[--n] = 0;
    return s;
}
/* one of the players' presets (the worker): true when it sets anything */
static bool mp_parse(const char *file, mp_preset &p)
{
    char path[112], buf[4096];
    snprintf(path, sizeof(path), MP_DIR "/%s", file);
    if (menu_read_file(path, buf, sizeof(buf)) < 0)
    {
        flog(VIVR_DIR "ps5-worker.txt", "presets: %s cannot be opened\n", path);
        return false;
    }
    memset(p.v, -1, sizeof(p.v));
    snprintf(p.file, sizeof(p.file), "%s", file);
    const char *dot = strrchr(file, '.');
    mp_set_name(p, file, dot ? (size_t)(dot - file) : strlen(file));
    int set = 0, line_no = 0;
    char *next = nullptr;
    for (char *line = buf; line && *line; line = next)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        line_no++;
        char *t = mp_trim(line);
        char *eq = strchr(t, '=');
        if (!*t || *t == '#' || !eq)
            continue;
        *eq = 0;
        char *hash = strchr(eq + 1, '#'); /* a comment after the value */
        if (hash)
            *hash = 0;
        char *key = mp_trim(t), *val = mp_trim(eq + 1);
        for (char *c = key; *c; c++)
            *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        if (strcmp(key, "name") == 0)
        {
            mp_set_name(p, val, strlen(val));
            continue;
        }
        char lv[32];
        size_t o = 0;
        for (const char *c = val; *c && o < sizeof(lv) - 1; c++)
        {
            if ((uint8_t)c[0] == 0xe2 && (uint8_t)c[1] == 0x86 && (uint8_t)c[2] == 0x92) /* "→" */
            {
                lv[o++] = '-', c += 2;
                continue;
            }
            if (*c != '%' && *c != ' ')
                lv[o++] = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        }
        lv[o] = 0;
        int ki = -1, vi = -1;
        for (int k = 0; k < MP_NKEYS && ki < 0; k++)
            if (strcmp(key, MP_KEYS[k].key) == 0 || (strcmp(key, "colour") == 0 && MP_KEYS[k].id == IT_COLOR))
                ki = k;
        if (ki >= 0)
        {
            for (int j = 0; j < 5 && vi < 0; j++)
                if (MP_KEYS[ki].names[j] && strcmp(lv, MP_KEYS[ki].names[j]) == 0)
                    vi = j;
            if (vi < 0 && strcmp(lv, "auto") == 0)
                vi = MP_AUTO_VAL;
        }
        const int id = ki >= 0 ? MP_KEYS[ki].id : -1;
        if (id >= 0 && vi >= MD_IT[id].nvals) /* FSR3 / HYBRID in a build without FSR3 */
            vi = -1;
        if (id < 0 || vi == -1)
        {
            flog(VIVR_DIR "ps5-worker.txt", "presets: %s line %d: \"%s=%s\" not known - left out\n", file, line_no, key,
                 val);
            continue;
        }
        p.v[id] = (int8_t)vi;
        set++;
    }
    if (!p.name[0])
        snprintf(p.name, sizeof(p.name), "PRESET");
    return set > 0;
}
/* the players' presets, from the list the payload wrote at launch (the worker) */
static void mp_load_user(void)
{
    char buf[2048];
    int n = MP_BUILTIN;
    const ssize_t got = menu_read_file(MP_LIST, buf, sizeof(buf));
    char *next = nullptr;
    for (char *line = buf; got > 0 && line && *line && n < MP_BUILTIN + MP_USER_MAX; line = next)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        char *f = mp_trim(line);
        if (*f && *f != '#' && !strchr(f, '/') && mp_parse(f, g_mp[n]))
            n++;
    }
    g_mp_n = n;
    flog(VIVR_DIR "ps5-worker.txt", "presets: %d of yours from %s\n", n - MP_BUILTIN,
         got >= 0 ? MP_LIST : "nowhere (no list: the payload writes it at launch)");
}
/* "Save as preset" (the worker): the rows a preset sets, to MP_DIR/my-preset-<n>.txt, and into the list at once */
static void mp_save(void)
{
    if (g_mp_n >= MP_BUILTIN + MP_USER_MAX)
    {
        snprintf(g_mp_save_help, sizeof(g_mp_save_help),
                 "The Preset row is full (%d of yours): take one out of\n" VIVR_DIR "ps5-fg-presets/ first.", MP_USER_MAX);
        return;
    }
    (void)mkdir(MP_DIR, 0777);
    int num = 0;
    char file[48], path[112];
    for (int k = 1; k < 100 && !num; k++)
    {
        snprintf(path, sizeof(path), MP_DIR "/my-preset-%d.txt", k);
        struct stat st;
        if (stat(path, &st) != 0)
            num = k;
    }
    snprintf(file, sizeof(file), "my-preset-%d.txt", num);
    snprintf(path, sizeof(path), MP_DIR "/%s", file);
    char text[1024];
    int o = snprintf(text, sizeof(text),
                     "# A preset for the frame generation menu (Tuning: Save as preset). The menu lists the .txt files\n"
                     "# in " VIVR_DIR "ps5-fg-presets/ at launch; \"key=auto\" takes what AUTO picks on the console.\n"
                     "name=My preset %d\n",
                     num);
    mp_preset &p = g_mp[g_mp_n];
    memset(p.v, -1, sizeof(p.v));
    for (int k = 0; k < MP_NKEYS && o < (int)sizeof(text); k++)
    {
        const int id = MP_KEYS[k].id, v = g_ival[id];
        if (v < 0 || v >= MD_IT[id].nvals || v >= 5 || !MP_KEYS[k].names[v]) /* OTHER / MIXED: left out */
            continue;
        o += snprintf(text + o, sizeof(text) - (size_t)o, "%s=%s\n", MP_KEYS[k].key, MP_KEYS[k].names[v]);
        p.v[id] = (int8_t)v;
    }
    const int fd = num ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777) : -1;
    const bool ok = fd >= 0 && write(fd, text, (size_t)o) == (ssize_t)o;
    if (fd >= 0)
        close(fd);
    if (!ok)
    {
        snprintf(g_mp_save_help, sizeof(g_mp_save_help), "Could not write %s.\nIs /data writable?", path);
        flog(VIVR_DIR "ps5-worker.txt", "presets: could not write %s\n", path);
        return;
    }
    snprintf(p.file, sizeof(p.file), "%s", file);
    char name[24];
    snprintf(name, sizeof(name), "MY PRESET %d", num);
    mp_set_name(p, name, strlen(name));
    g_mp_pick = g_mp_n;
    g_mp_n = g_mp_n + 1;
    snprintf(g_mp_save_help, sizeof(g_mp_save_help), "Saved as " VIVR_DIR "ps5-fg-presets/%s: the\nPreset row has it as %s.",
             file, p.name);
    flog(VIVR_DIR "ps5-worker.txt", "presets: saved %s (%s)\n", path, p.name);
}

#if G6_VR
static_assert(VR_PANEL_W == (unsigned)MD_W && VR_PANEL_H == (unsigned)MD_H, "the headset's menu panel is the canvas");
/* ---- the VR rows <-> vr.inc's switches. A number row: the number in its file, the default's value = no file; a
 * number no value stands for shows OTHER and stays until the row is changed. Each row is written only when it changed
 * (the menu reads the switches once, at the game's start: a value set by hand since then stays). ---- */
struct mvr_num
{
    int id;
    const char *path;
    float dflt;
    int n;
    float v[12]; /* the row's values, MD_IT's names in order */
};
#define MVR_RES_FLAG VIVR_DIR "ps5-fg-vr-res" /* the VR render resolution (native/one/patches.inc gp_vr_res) */
static const mvr_num MVR_NUM[] = {
    {IT_VRSHARP, VR_SHARP_FLAG, VR_SHARP_DEFAULT, 4, {0.0f, 0.35f, 0.7f, 1.0f}},
    {IT_VRLIFT, VR_GAMMA_FLAG, VR_GAMMA_DEFAULT, 4, {1.0f, 1.2f, 1.4f, 1.7f}},
    {IT_VRWHITE, VR_WHITE_FLAG, VR_WHITE_DEFAULT, 5, {100.0f, 150.0f, 200.0f, 300.0f, 400.0f}},
    {IT_VREDGE, VR_EDGE_FADE_FLAG, VR_EDGE_FADE_DEFAULT, 4, {0.0f, 3.0f, 6.0f, 10.0f}},
    {IT_VRSCALE, VR_EYE_SCALE_FLAG, VR_EYE_SCALE_DEFAULT, 5, {1.0f, 1.1f, 1.25f, 1.4f, 1.5f}},
    {IT_VRLENS, VR_WARP_FLAG, VR_WARP_DEFAULT, 3, {0.0f, 1.0f, 1.3f}},
    {IT_VRIPD, VR_IPD_FLAG, VR_IPD_DEFAULT, 5, {0.0f, 45.0f, 55.0f, 63.0f, 72.0f}},
    {IT_VRCAP, VR_CAP_FLAG, VR_CAP_DEFAULT, 4, {64.0f, 96.0f, 128.0f, 160.0f}},
    {IT_VRDEAD, VR_HEAD_DEAD_FLAG, VR_HEAD_DEAD_DEFAULT, 4, {0.0f, 0.5f, 1.0f, 2.0f}},
    {IT_VRFOVEATE, VR_FOVEATE_FLAG, VR_FOVEATE_DEFAULT, 5, {0.0f, 5.0f, 10.0f, 15.0f, 20.0f}},
    {IT_VRWIDE, VR_MIN_FOV_FLAG, VR_MIN_FOV_DEFAULT, 4, {0.0f, 60.0f, 70.0f, 80.0f}},
    {IT_VRTURN, VR_TURN_FLAG, 1.0f, 3, {0.0f, 1.0f, 2.0f}},
    {IT_VRBIKE, VR_BIKE_RAISE_FLAG, VR_BIKE_RAISE_DEFAULT, 5, {0.0f, 10.0f, 20.0f, 30.0f, 40.0f}},
    {IT_VRCAR, VR_CAR_RAISE_FLAG, 0.0f, 7, {-10.0f, -5.0f, 0.0f, 5.0f, 10.0f, 15.0f, 20.0f}},
    {IT_VRAIMBACK, VR_AIM_BACK_FLAG, VR_AIM_BACK_DEFAULT, 5, {0.0f, 10.0f, 15.0f, 20.0f, 25.0f}},
    {IT_VRPHONE, VR_PHONE_BACK_FLAG, VR_PHONE_BACK_DEFAULT, 5, {0.0f, 5.0f, 10.0f, 15.0f, 20.0f}},
    /* Aim zoom: absent = OFF, no zoom (vr.inc VR_AIM_ZOOM_FLAG); ON writes "1" */
    {IT_VRZOOM, VR_AIM_ZOOM_FLAG, 0.0f, 2, {0.0f, 1.0f}},
    {IT_VRAIMFOV, VR_AIM_FOV_FLAG, VR_AIM_FOV_DEFAULT, 5, {30.0f, 40.0f, 50.0f, 60.0f, 70.0f}},
    {IT_VRGAZEDY, VR_GAZE_DY_FLAG, 0.0f, 7, {-3.0f, -2.0f, -1.0f, 0.0f, 1.0f, 2.0f, 3.0f}},
    /* the VR render resolution (the Graphics page): two rows on one switch, the Upscaler row shows one of them
     * (mvr_upscaler_picked). TAA: 0 = AUTO, the switch removed. PSSR (kept at that scale; 52: 1984x1116, 60:
     * 2304x1296): its default -1 is none of its values, so no pick there removes the switch (= TAA's AUTO) - but on a
     * PS5 Pro no switch is PSSR VR_PSSR_DEFAULT (native/one/patches.inc gp_vr_res), the PSSR row's default there
     * (mvr_dflt) */
    {IT_VRPRES, MVR_RES_FLAG, 0.0f, 8, {0.0f, 1440.0f, 1368.0f, 1344.0f, 1296.0f, 1116.0f, 1080.0f, 720.0f}},
    {IT_VRPPSSR, MVR_RES_FLAG, -1.0f, 5, {35.0f, 40.0f, 45.0f, 52.0f, 60.0f}},
    /* the heat haze (the VR patches page), live: 0 = AUTO, the switch removed; 1 OFF, 2 ON (vr.inc vr_haze_poll) */
    {IT_VRPHAZE, VIVR_DIR "ps5-fg-vr-haze", 0.0f, 3, {0.0f, 1.0f, 2.0f}},
    /* Pro settings (native/one/patches.inc gp_vr_pro): ray-traced sun shadows OFF (no switch) / LOW "1" / PRO "2" */
    {IT_VRRTSUN, VIVR_DIR "ps5-fg-vr-rt-sun", 0.0f, 3, {0.0f, 1.0f, 2.0f}},
    {IT_VRBVH, VIVR_DIR "ps5-fg-vr-bvh", 0.0f, 3, {0.0f, 2.0f, 3.0f}},
    /* the steering wheel, set by the launcher (native/auto/wheel_usb.inc): no switch = its defaults, 30 % / 20 % */
    {IT_WHRUMBLE, WHEEL_RUMBLE_FLAG, 30.0f, 7, {0.0f, 10.0f, 20.0f, 30.0f, 50.0f, 75.0f, 100.0f}},
    {IT_WHSPRING, WHEEL_SPRING_FLAG, 20.0f, 7, {0.0f, 10.0f, 20.0f, 25.0f, 35.0f, 50.0f, 100.0f}},
    {IT_WHDEAD, WHEEL_DEAD_FLAG, 0.0f, 7, {0.0f, 5.0f, 10.0f, 15.0f, 20.0f, 25.0f, 30.0f}},
};
/* the on / off rows: the switch there = value 1 */
static const struct
{
    int id;
    const char *path;
} MVR_ON[] = {{IT_VRFILTER, VR_BILINEAR_FLAG}, {IT_VRHEAD, VR_HEAD_OFF_FLAG},
              {IT_VRRAW, VR_HEAD_RAW_FLAG},     {IT_VRGAZE, VR_GAZE_FLAG},
              {IT_VRMOVE, VR_MOVE_HEAD_FLAG}, {IT_VRTILT, VR_TILT_OFF_FLAG}, {IT_VRFP, VR_FP_START_OFF_FLAG},
              {IT_VRSCOPE, VR_SCOPE_FLAG}, {IT_VRPROTIER, VIVR_DIR "ps5-fg-vr-pro-tier"},
              {IT_VRUIDEPTH, VR_UI_DEPTH_OFF_FLAG}, {IT_VRGAPAA, VR_FILL_AA_FLAG}, {IT_VRGAPROWS, VR_FILL_ROWS_FLAG},
              {IT_VRHIST, VR_FILL_HISTORY_FLAG},
              {IT_VRFOVTYPE, VR_FOVEATE_FIXED_FLAG}, {IT_WHPUSH, WHEEL_PUSH_OFF_FLAG},
              {IT_WHWIN, WHEEL_WINDOWS_FLAG}};
/* HUD in view: OFF = VR_HUD_OFF_FLAG; NEAR / MID / EDGE = VR_HUD_PULL_FLAG absent (0.55) / "0.7" / "0.85" */
static const char *const MVR_HUD[4] = {nullptr, nullptr, "0.7", "0.85"};
/* Aim follows head: VR_HEAD_AIM_FLAG "0" = OFF, "2" (or empty) = AIM, "6" = GUN (vr.inc vr_look_hook), absent (or "7")
 * = SMOOTH (vr.inc VR_AIM_LATE, the default) */
static const char *const MVR_AIM[4] = {"0", "2", "6", nullptr};
/* Aim in 3rd person: VR_HEAD_AIM_3P_FLAG "same" = SAME (as Aim follows head), absent (or "0") = OFF (the default),
 * "2" = AIM, "6" = GUN, "7" = SMOOTH */
static const char *const MVR_AIM3[5] = {"same", nullptr, "2", "6", "7"};
/* Aiming eye: VR_AIM_EYE_FLAG absent = RIGHT, "left" = LEFT, "both" = BOTH (vr.inc: off) */
static const char *const MVR_AIMEYE[3] = {nullptr, "left", "both"};
/* Gaps: a switch file per fill, the row's value's present and the others removed. BLUR = none, MIRROR =
 * VR_FILL_MIRROR_FLAG (as before); the trial fills' files win over it in vr.inc's order (vr_poll_flag), which reading
 * them back follows, so a file made by hand shows as the fill drawn */
static const char *const MVR_GAPS[7] = {nullptr,
                                        VR_FILL_MIRROR_FLAG,
                                        VR_FILL_CONEWIDE_FLAG,
                                        VR_FILL_CONEXL_FLAG,
                                        VR_FILL_CONEROT_FLAG,
                                        VR_FILL_GRADE_FLAG,
                                        VR_FILL_MIX50_FLAG};
static const int MVR_GAPS_ORDER[5] = {3, 2, 5, 6, 4}; /* vr.inc's: cone-xl, cone-wide, grade, mix50, cone-rot */
/* Gap edges: as vr.inc draws them (vr_edges_width): HARD (absent or 0), SOFT / SOFTER = their widths (eye px); another
 * width = OTHER */
static int mvr_gaps_read(void)
{
    for (const int v : MVR_GAPS_ORDER)
        if (sw_on(MVR_GAPS[v]))
            return v;
    return sw_on(VR_FILL_MIRROR_FLAG) ? 1 : 0;
}
static int mvr_edges_read(void)
{
    char t[SW_TEXT_MAX];
    const uint32_t w = vr_edges_width(sw_text(VR_FILL_EDGES_FLAG, t, sizeof(t)), t);
    return w == 0u ? 0 : w == VR_FILL_EDGES_SOFT ? 1 : w == VR_FILL_EDGES_SOFTER ? 2 : 3;
}
/* Gap band: VR_FILL_BAND_FLAG absent = OFF, else its width in eye px (empty: vr.inc's default); the rows' widths, the
 * last value (OTHER) any other (5, 7) */
static const uint32_t MVR_BAND[6] = {0u, 1u, 2u, 3u, 4u, 6u};
static int mvr_band_read(void)
{
    char t[SW_TEXT_MAX];
    const uint32_t w = vr_band_width(sw_text(VR_FILL_BAND_FLAG, t, sizeof(t)), t);
    int i = 0;
    while (i < 6 && MVR_BAND[i] != w)
        i++;
    return i;
}
/* Screen size: VR_FLAG's text while VR is on ("auto" and a scale of the game's field of view) */
static const char *const MVR_SIZE[3] = {"auto0.9", "auto", "auto1.1"};
static int g_mvr_last[IT_COUNT]; /* the values last read or written */
static int mvr_index(float x, const float *v, int n)
{
    for (int i = 0; i < n; i++)
        if (x - v[i] < 1e-3f && v[i] - x < 1e-3f)
            return i;
    return n; /* OTHER */
}
/* a row's value with no switch: r.dflt, but the PSSR row's on a PS5 Pro is VR_PSSR_DEFAULT (no switch = PSSR 45 % there) */
static float mvr_dflt(const mvr_num &r)
{
    return r.id == IT_VRPPSSR && g_menu_model == 2 ? (float)VR_PSSR_DEFAULT : r.dflt;
}
/* the Upscaler row picked (the pad thread, before the pages are rebuilt): the Render resolution row it shows gets its
 * value at once and mvr_write writes the switch. TAA: AUTO, but 1296P on a PS5 Pro (no switch is PSSR there). PSSR: the
 * PSSR value it had before TAA was picked (so TAA and back starts no switch), else this launch's, else the default
 * (VR_PSSR_DEFAULT). The other row goes to OTHER, which mvr_write leaves alone. */
static void mvr_upscaler_picked(int v)
{
    static int s_pssr = -1; /* the PSSR row's value when TAA was picked */
    const int other = MD_IT[IT_VRPPSSR].nvals;
    if (v == 1)
    {
        const int p = g_vr_pssr_launch ? g_vr_pssr_launch : VR_PSSR_DEFAULT;
        g_ival[IT_VRPRES] = MD_IT[IT_VRPRES].nvals;
        g_ival[IT_VRPPSSR] = s_pssr >= 0 && s_pssr < other ? s_pssr
                             : p == 35                   ? 0
                             : p == 40                   ? 1
                             : p == 45                   ? 2
                             : p == 60                   ? 4
                                                         : 3;
    }
    else
    {
        if (g_ival[IT_VRPPSSR] >= 0 && g_ival[IT_VRPPSSR] < other)
            s_pssr = g_ival[IT_VRPPSSR];
        g_ival[IT_VRPRES] = g_menu_model == 2 ? 4 : 0; /* 4: 1296P (MVR_NUM), a Pro's TAA default before PSSR 45 % */
        g_ival[IT_VRPPSSR] = other;
    }
}
/* the VR graphics page's presets (a PS5 Pro): PSSR (the PSSR row's value), the Pro graphics tier, ray-traced sun
 * shadows, BVH (the RT detail row: 0 LOW, 1 BASE, 2 PRO). QUALITY and EXTREME (the Pro's in all, at 52 / 60 %) are the
 * game's own Pro preset; the others the PS5 preset with BVH LOW (owner 2026-12-06: "i want bvh turned down again",
 * after BASE on 12-06). EXTREME: owner 2026-12-07, "make it above quality" */
static const struct
{
    int pssr, tier, sun, bvh;
} MVR_GPRESETS[4] = {
    {0 /* 35 % */, 0, 0, 0}, {2 /* 45 % */, 0, 0, 0}, {3 /* 52 % */, 1, 2, 2}, {4 /* 60 % */, 1, 2, 2}};
#define MVR_GPRESET_CUSTOM 4
/* the preset the rows make, CUSTOM when none: a row changed by itself makes it CUSTOM, and only its own setting
 * changes */
static int mvr_gpreset(void)
{
    if (g_ival[IT_VRPUPS] != 1)
        return MVR_GPRESET_CUSTOM;
    for (int k = 0; k < MVR_GPRESET_CUSTOM; k++)
        if (g_ival[IT_VRPPSSR] == MVR_GPRESETS[k].pssr && g_ival[IT_VRPROTIER] == MVR_GPRESETS[k].tier &&
            g_ival[IT_VRRTSUN] == MVR_GPRESETS[k].sun && g_ival[IT_VRBVH] == MVR_GPRESETS[k].bvh)
            return k;
    return MVR_GPRESET_CUSTOM;
}
/* a preset picked (the pad thread: memory only; mvr_write writes the switches) */
static void mvr_gpreset_apply(int k)
{
    if (k < 0 || k >= MVR_GPRESET_CUSTOM)
        return;
    if (g_ival[IT_VRPUPS] != 1)
    {
        g_ival[IT_VRPUPS] = 1;
        mvr_upscaler_picked(1);
    }
    g_ival[IT_VRPPSSR] = MVR_GPRESETS[k].pssr;
    g_ival[IT_VRPROTIER] = MVR_GPRESETS[k].tier;
    g_ival[IT_VRRTSUN] = MVR_GPRESETS[k].sun;
    g_ival[IT_VRBVH] = MVR_GPRESETS[k].bvh;
}
/* Reset to defaults: a Pro's BALANCED (a base PS5's render resolution AUTO), draw distance FULL, volumetrics and GPU
 * headroom AUTO - the VR graphics page's rows */
static void mvr_graphics_reset(void)
{
    if (g_menu_model == 2)
        mvr_gpreset_apply(1);
    else
    {
        g_ival[IT_VRPUPS] = 0;
        g_ival[IT_VRPRES] = 0;
    }
    g_ival[IT_DRAWDIST] = 0;
    g_ival[IT_VRPVOL] = 0;
    g_ival[IT_VRPHEAD] = 0;
}
/* the switch holding text (nullptr: no file), written only if it differs */
static void mvr_put(const char *path, const char *text)
{
    char t[SW_TEXT_MAX];
    const int n = sw_text(path, t, sizeof(t));
    if (!text)
    {
        if (n >= 0)
            sw_set(path, false);
    }
    else if (n < 0 || strcmp(t, text) != 0)
        sw_set_text(path, text);
}
static void mvr_read(void)
{
    char t[SW_TEXT_MAX];
    for (const mvr_num &r : MVR_NUM)
    {
        const int n = sw_text(r.path, t, sizeof(t));
        g_ival[r.id] = mvr_index(n > 0 ? strtof(t, nullptr) : mvr_dflt(r), r.v, r.n);
    }
    /* the Upscaler from the switch: PSSR while it holds a PSSR value (a saved 50 is the 52 % rung, as
     * native/one/patches.inc reads it) */
    if (g_ival[IT_VRPPSSR] == MD_IT[IT_VRPPSSR].nvals && sw_text(MVR_RES_FLAG, t, sizeof(t)) > 0 &&
        fabsf(strtof(t, nullptr) - 50.0f) < 0.5f)
        g_ival[IT_VRPPSSR] = 3;
    g_ival[IT_VRPUPS] = g_ival[IT_VRPPSSR] < MD_IT[IT_VRPPSSR].nvals ? 1 : 0;
    for (const auto &r : MVR_ON)
        g_ival[r.id] = sw_on(r.path) ? 1 : 0;
    const int vn = sw_text(VR_FLAG, t, sizeof(t)); /* no file = "auto" */
    g_ival[IT_VRSIZE] = 1;
    if (vn >= 0 && strcmp(t, "auto") != 0)
    {
        g_ival[IT_VRSIZE] = 3; /* OTHER: a fixed size, or a scale no value stands for */
        if (!strncmp(t, "auto", 4))
        {
            static const float SC[3] = {0.9f, 1.0f, 1.1f};
            g_ival[IT_VRSIZE] = mvr_index(strtof(t + 4, nullptr), SC, 3);
        }
    }
    char h[SW_TEXT_MAX];
    g_ival[IT_VRHZ] = sw_text(VR_HZ_FLAG, h, sizeof(h)) > 0 && strtof(h, nullptr) >= 119.0f ? 1 : 0;
    const int an = sw_text(VR_HEAD_AIM_FLAG, h, sizeof(h));
    g_ival[IT_VRAIM] = an < 0 || !strcmp(h, "7")        ? 3
                       : !strcmp(h, "0")                ? 0
                       : an == 0 || !strcmp(h, "2")     ? 1
                       : !strcmp(h, "6")                ? 2
                                                        : 4;
    const int a3 = sw_text(VR_HEAD_AIM_3P_FLAG, h, sizeof(h));
    g_ival[IT_VRAIM3] = a3 > 0 && !strncmp(h, "same", 4) ? 0
                        : a3 <= 0 || !strcmp(h, "0")    ? 1
                        : !strcmp(h, "2")               ? 2
                        : !strcmp(h, "6")               ? 3
                        : !strcmp(h, "7")               ? 4
                                                        : 5;
    g_ival[IT_VRGAPS] = mvr_gaps_read();
    g_ival[IT_VRGAPEDGE] = mvr_edges_read();
    g_ival[IT_VRGAPBAND] = mvr_band_read();
    const int ae = sw_text(VR_AIM_EYE_FLAG, h, sizeof(h));
    g_ival[IT_VRAIMEYE] = ae < 0 ? 0 : !strcmp(h, "left") ? 1 : !strcmp(h, "both") ? 2 : 0;
    if (sw_on(VR_HUD_OFF_FLAG))
        g_ival[IT_VRHUD] = 0;
    else
    {
        const int pn = sw_text(VR_HUD_PULL_FLAG, h, sizeof(h));
        const float p = pn > 0 ? strtof(h, nullptr) : VR_HUD_PULL_DEFAULT;
        g_ival[IT_VRHUD] = fabsf(p - 0.55f) < 0.01f ? 1 : fabsf(p - 0.7f) < 0.01f ? 2 : fabsf(p - 0.85f) < 0.01f ? 3 : 4;
    }
    g_ival[IT_VR] = sw_on(VR_OFF_FLAG) ? 0 : 1;
    for (int id = IT_VR; id < IT_COUNT; id++)
        g_mvr_last[id] = g_ival[id];
}
static void mvr_write(void)
{
    char s[24];
    for (const mvr_num &r : MVR_NUM)
    {
        const int v = g_ival[r.id];
        if (v == g_mvr_last[r.id])
            continue;
        /* OTHER is remembered too, without a write: the Render resolution rows share a switch, and the one the Upscaler
         * set to OTHER must write again when it gets back the value it had (mvr_upscaler_picked) */
        g_mvr_last[r.id] = v;
        if (v < 0 || v >= r.n)
            continue;
        snprintf(s, sizeof(s), "%g", (double)r.v[v]);
        mvr_put(r.path, r.v[v] == mvr_dflt(r) ? nullptr : s);
    }
    for (const auto &r : MVR_ON)
        if (g_ival[r.id] != g_mvr_last[r.id])
        {
            g_mvr_last[r.id] = g_ival[r.id];
            sw_set(r.path, g_ival[r.id] == 1);
        }
    if (g_ival[IT_VRHZ] != g_mvr_last[IT_VRHZ])
    {
        g_mvr_last[IT_VRHZ] = g_ival[IT_VRHZ];
        mvr_put(VR_HZ_FLAG, g_ival[IT_VRHZ] == 1 ? "120" : nullptr); /* read when the output starts */
    }
    if (g_ival[IT_VRAIM] != g_mvr_last[IT_VRAIM] && g_ival[IT_VRAIM] >= 0 && g_ival[IT_VRAIM] < 4)
    {
        g_mvr_last[IT_VRAIM] = g_ival[IT_VRAIM];
        mvr_put(VR_HEAD_AIM_FLAG, MVR_AIM[g_ival[IT_VRAIM]]);
    }
    if (g_ival[IT_VRAIM3] != g_mvr_last[IT_VRAIM3] && g_ival[IT_VRAIM3] >= 0 && g_ival[IT_VRAIM3] < 5)
    {
        g_mvr_last[IT_VRAIM3] = g_ival[IT_VRAIM3];
        mvr_put(VR_HEAD_AIM_3P_FLAG, MVR_AIM3[g_ival[IT_VRAIM3]]);
    }
    if (g_ival[IT_VRGAPS] != g_mvr_last[IT_VRGAPS] && g_ival[IT_VRGAPS] >= 0 && g_ival[IT_VRGAPS] < 7)
    {
        g_mvr_last[IT_VRGAPS] = g_ival[IT_VRGAPS];
        for (int v = 1; v < 7; v++)
            sw_set(MVR_GAPS[v], v == g_ival[IT_VRGAPS]);
    }
    if (g_ival[IT_VRGAPEDGE] != g_mvr_last[IT_VRGAPEDGE] && g_ival[IT_VRGAPEDGE] >= 0 && g_ival[IT_VRGAPEDGE] < 3)
    {
        g_mvr_last[IT_VRGAPEDGE] = g_ival[IT_VRGAPEDGE];
        snprintf(s, sizeof(s), "%u", g_ival[IT_VRGAPEDGE] == 1 ? VR_FILL_EDGES_SOFT : VR_FILL_EDGES_SOFTER);
        mvr_put(VR_FILL_EDGES_FLAG, g_ival[IT_VRGAPEDGE] == 0 ? nullptr : s);
    }
    if (g_ival[IT_VRGAPBAND] != g_mvr_last[IT_VRGAPBAND] && g_ival[IT_VRGAPBAND] >= 0 && g_ival[IT_VRGAPBAND] < 6)
    {
        g_mvr_last[IT_VRGAPBAND] = g_ival[IT_VRGAPBAND];
        snprintf(s, sizeof(s), "%u", (unsigned)MVR_BAND[g_ival[IT_VRGAPBAND]]);
        mvr_put(VR_FILL_BAND_FLAG, g_ival[IT_VRGAPBAND] == 0 ? nullptr : s);
    }
    if (g_ival[IT_VRAIMEYE] != g_mvr_last[IT_VRAIMEYE] && g_ival[IT_VRAIMEYE] >= 0 && g_ival[IT_VRAIMEYE] < 3)
    {
        g_mvr_last[IT_VRAIMEYE] = g_ival[IT_VRAIMEYE];
        mvr_put(VR_AIM_EYE_FLAG, MVR_AIMEYE[g_ival[IT_VRAIMEYE]]);
    }
    if (g_ival[IT_VRHUD] != g_mvr_last[IT_VRHUD] && g_ival[IT_VRHUD] >= 0 && g_ival[IT_VRHUD] < 4)
    {
        g_mvr_last[IT_VRHUD] = g_ival[IT_VRHUD];
        sw_set(VR_HUD_OFF_FLAG, g_ival[IT_VRHUD] == 0);
        if (g_ival[IT_VRHUD] != 0)
            mvr_put(VR_HUD_PULL_FLAG, MVR_HUD[g_ival[IT_VRHUD]]);
    }
    const int vr = g_ival[IT_VR], size = g_ival[IT_VRSIZE];
    if (vr != g_mvr_last[IT_VR])
    {
        g_mvr_last[IT_VR] = vr;
        sw_set(VR_OFF_FLAG, vr == 0);
    }
    if (size == g_mvr_last[IT_VRSIZE])
        return;
    g_mvr_last[IT_VRSIZE] = size;
    if (size >= 0 && size < 3) /* OTHER: the file as it is */
        mvr_put(VR_FLAG, size == 1 ? nullptr : MVR_SIZE[size]);
}
#endif

/* ---- the rows <-> the switches ---- */
/* Mode from the frame-generation, frame-rate and 120 Hz switches */
static int menu_mode_from_switches(void)
{
    const int g = flag_on("gens0") ? 2 : flag_on("gens1") ? 1 : 0;
    const int fps = flag_on("patch-fps-unlock") ? 1 : flag_on("patch-fps-40") ? 2 : flag_on("patch-fps-full") ? 3 : 0;
    const bool hz = flag_on("patch-120hz");
    if (g == 0 && hz && (fps == 0 || fps == 2)) /* no frame-rate patch with 120 Hz: the payload's 40 LOCK */
        return MODE_40_120;
    if (g == 1 && hz && fps == 3)
        return MODE_60_120;
    if (g == 0 && !hz && fps == 0)
        return MODE_30_60;
    if (g == 2 && !hz && fps == 1)
        return MODE_UNLOCKED;
    if (g == 2 && !hz && fps == 0)
        return MODE_OFF;
    return MODE_OTHER;
}
/* 120 Hz output wanted by the menu (OTHER: the switch as it is) */
static bool menu_hz_wanted(void)
{
    const int m = g_ival[IT_MODE];
    return m == MODE_OTHER ? flag_on("patch-120hz") : m == MODE_40_120 || m == MODE_60_120;
}
/* the rows' values from the switches as they are (at launch, and each time the menu opens: menu_poll) */
static void menu_read_values(void)
{
    g_ival[IT_MODE] = menu_mode_from_switches();
#if G6_FSR3
    g_ival[IT_GEN] = flag_on("fsr3") ? (flag_on("hybrid") ? GEN_HYBRID : GEN_FSR3) : flag_on("lsfg") ? GEN_LSFG : GEN_MOTION;
#else
    g_ival[IT_GEN] = flag_on("lsfg") ? GEN_LSFG : GEN_MOTION; /* MOTION unless /data/vivr/ps5-fg-lsfg (mvfg.inc) */
#endif
    g_ival[IT_RCAS] = flag_on("rcas-high") ? 3 : flag_on("rcas-med") ? 2 : flag_on("rcas-low") ? 1 : 0;
    g_ival[IT_COLOR] = flag_on("color-cinema") ? 3 : flag_on("color-vivid") ? 2 : flag_on("color-subtle") ? 1 : 0;
    const bool always = flag_on("hudalways"), soft = flag_on("nohudmask"); /* DETECT unless hudalways (mvfg.inc) */
    g_ival[IT_HUD] = always ? (soft ? HUD_OTHER : HUD_ALWAYS) : soft ? HUD_SOFT : HUD_DETECT;
    const bool stale = flag_on("nostale"), cut = flag_on("nocut");
    g_ival[IT_SCENE] = stale != cut ? SCENE_MIXED : stale ? SCENE_BLEND : SCENE_REAL;
    g_ival[IT_GUARD] = flag_on("noguard") ? GUARD_OFF : GUARD_ON;
    g_ival[IT_FLOW] = flag_on("flow100") ? 3 : flag_on("flow75") ? 2 : flag_on("flow50") ? 1 : 0;
    g_ival[IT_LSFGHDR] = flag_on("lsfg-hdr") ? 1 : 0;
    g_ival[IT_OVERLAY] = (flag_on("stats") ? OVL_STATS : 0) | (flag_on("patch-fpscounter") ? OVL_GAME : 0);
    g_ival[IT_BLUR] = flag_on("patch-noblur") ? BLUR_OFF : BLUR_ON;
    g_ival[IT_SKIPINTRO] = flag_on("patch-skipintro-off") ? 0 : 1; /* on by default (patches.inc) */
    for (const auto &g : VRP_GROUPS)
    {
        int v = -1;
        for (const char *id : g.ids)
            if (id)
            {
                char f[48], o[48];
                snprintf(f, sizeof(f), "patch-%s-off", id);
                snprintf(o, sizeof(o), "patch-%s-on", id);
                const int w = flag_on(f) ? 1 : flag_on(o) ? 2 : 0; /* 2: ON, the GPU headroom row's */
                v = v < 0 || v == w ? w : MD_IT[g.it].nvals;     /* the switches differ: MIXED */
            }
        g_ival[g.it] = v;
    }
    /* none: the game's 1440p - but a base PS5 gets 1080p unless /data/vivr/ps5-fg-patch-res-1440 (native/one/patches.inc) */
    g_ival[IT_RES] = flag_on("patch-res-1296")   ? 1
                     : flag_on("patch-res-1080") ? 2
                     : flag_on("patch-res-720")  ? 3
                     : g_menu_model == 1 && !flag_on("patch-res-1440") ? 2
                                                                       : 0;
    g_ival[IT_DRAWDIST] = flag_on("patch-lod-75") ? 1 : flag_on("patch-lod-50") ? 2 : 0; /* 75% wins (patches.inc) */
    g_ival[IT_PROLOOK] = flag_on("patch-rt-sun") ? 1 : 0;
#if G6_VR
    mvr_read();
#endif
}
/* at launch: the XML patch list, the rows' values, the player's own presets */
static void menu_read_switches(void)
{
    mx_load();
    menu_read_values();
    mp_load_user();
}
/* the worker: the switches from the rows' values (a row showing OTHER / MIXED leaves its switches alone) */
static void menu_write_switches(void)
{
    const int mode = g_ival[IT_MODE];
    if (mode != MODE_OTHER)
    {
        /* 40 -> 120: no frame-rate patch - with 120 Hz the payload switches 40 LOCK on by itself, unless a frame-rate
         * patch of the player's own XML is on (native/one/patches.inc) */
        flag_set("gens0", mode == MODE_UNLOCKED || mode == MODE_OFF);
        flag_set("gens1", mode == MODE_60_120);
        flag_set("patch-fps-unlock", mode == MODE_UNLOCKED);
        flag_set("patch-fps-40", false);
        flag_set("patch-fps-full", mode == MODE_60_120);
        flag_set("patch-120hz", mode == MODE_40_120 || mode == MODE_60_120);
    }
    const int gen = g_ival[IT_GEN];
#if G6_FSR3
    flag_set("fsr3", gen == GEN_FSR3 || gen == GEN_HYBRID);
    flag_set("hybrid", gen == GEN_HYBRID); /* LSFG's HUD over FSR3's frame (loop_label_inline.inc) */
#endif
    flag_set("lsfg", gen == GEN_LSFG);
    flag_set("mvfg", gen == GEN_MOTION); /* the old opt-in flag, kept in step for older builds */
    flag_set("rcas-low", g_ival[IT_RCAS] == 1);
    flag_set("rcas-med", g_ival[IT_RCAS] == 2);
    flag_set("rcas-high", g_ival[IT_RCAS] == 3);
    flag_set("color-subtle", g_ival[IT_COLOR] == 1);
    flag_set("color-vivid", g_ival[IT_COLOR] == 2);
    flag_set("color-cinema", g_ival[IT_COLOR] == 3);
    const int hud = g_ival[IT_HUD];
    if (hud != HUD_OTHER)
    {
        flag_set("hudalways", hud == HUD_ALWAYS);
        flag_set("huddetect", hud != HUD_ALWAYS); /* the old opt-in, kept in step for older builds */
        flag_set("nohudmask", hud == HUD_SOFT);
    }
    const int scene = g_ival[IT_SCENE];
    if (scene != SCENE_MIXED)
    {
        flag_set("nostale", scene == SCENE_BLEND);
        flag_set("nocut", scene == SCENE_BLEND);
    }
    flag_set("noguard", g_ival[IT_GUARD] == GUARD_OFF);
    flag_set("flow50", g_ival[IT_FLOW] == 1);
    flag_set("flow75", g_ival[IT_FLOW] == 2);
    flag_set("flow100", g_ival[IT_FLOW] == 3);
    flag_set("lsfg-hdr", g_ival[IT_LSFGHDR] == 1);
    flag_set("stats", (g_ival[IT_OVERLAY] & OVL_STATS) != 0); /* at once (the menu thread follows the value) */
    /* the game patches: the one payload applies them at the next launch (native/one/patches.inc). GPU memory and the
     * close game fix are no menu rows any more: GPU memory goes on by itself where it is needed, the close fix is on
     * unless /data/vivr/ps5-fg-patch-closefix-off - the menu leaves both switches alone, and PSSR's */
    flag_set("patch-fpscounter", (g_ival[IT_OVERLAY] & OVL_GAME) != 0);
    flag_set("patch-noblur", g_ival[IT_BLUR] == BLUR_OFF);
    flag_set("patch-skipintro-off", g_ival[IT_SKIPINTRO] == 0);
    flag_set("patch-skipintro", false); /* an older install's ON switch: on is the default now */
    flag_set("patch-res-1296", g_ival[IT_RES] == 1); /* none: the game's 1440p */
    flag_set("patch-res-1080", g_ival[IT_RES] == 2);
    flag_set("patch-res-720", g_ival[IT_RES] == 3);
    flag_set("patch-res-1440", g_ival[IT_RES] == 0 && g_menu_model == 1); /* a base PS5's choice of 1440p */
    flag_set("patch-lod-75", g_ival[IT_DRAWDIST] == 1);
    flag_set("patch-lod-50", g_ival[IT_DRAWDIST] == 2);
    flag_set("patch-rt-sun", g_ival[IT_PROLOOK] == 1); /* the payload applies it on a Pro only */
    for (const auto &g : VRP_GROUPS) /* the VR set: at the next VR launch; MIXED keeps its switches */
        for (const char *id : g.ids)
            if (id && g_ival[g.it] >= 0 && g_ival[g.it] < MD_IT[g.it].nvals)
            {
                char f[48];
                snprintf(f, sizeof(f), "patch-%s-off", id);
                flag_set(f, g_ival[g.it] == 1);
                if (MD_IT[g.it].nvals > 2) /* a row with ON: GPU headroom */
                {
                    snprintf(f, sizeof(f), "patch-%s-on", id);
                    flag_set(f, g_ival[g.it] == 2);
                }
            }
#if G6_VR
    mvr_write(); /* the VR rows (on the VR pages) */
#endif
    /* the players' own XML patches (page 3): applied at the next launch (native/one/user_patches.inc) */
    for (int k = 0; k < g_mx_n; k++)
        if (g_mx[k].usable)
        {
            char name[24];
            snprintf(name, sizeof(name), "xml-%s", g_mx[k].id);
            flag_set(name, g_mx_on[k] != 0);
        }
}

/* ---- 120 Hz output without the PS Patch System: the call its "120 Hz forced" makes (ps-patch-system,
 * host/shellcode/user_videoout_120hz.cpp: IsOutputSupported(handle, 15) > 0, then ConfigureOutput(handle, 15), after
 * the game's sceVideoOutOpen and before each RegisterBuffers). Ours comes later: at bring-up, right before the refresh
 * is measured, and from the menu at once - whether that late call takes is what the logs say. Its error text suggests
 * the PS Patch System may also patch ShellCore for it; IsOutputSupported's answer shows that. ---- */
extern "C" int32_t sceVideoOutIsOutputSupported(int32_t handle, uint32_t request, const void *, const void *,
                                                const void *);
/* the mode is 64-bit (vr.inc passes the VR port's 0x2000c / 0x2000f through the same declaration) */
extern "C" int32_t sceVideoOutConfigureOutput(int32_t handle, uint64_t mode, const void *, const void *, const void *);
#define MENU_OUT_120HZ 15u
static int32_t g_hz_handle = -1;
static uint64_t g_hz_remeasure_t = 0;
static int g_hz_applied = 0;      /* the menu value it was last applied for */
static bool g_hz_vr_launch = false; /* a VR launch: the TV keeps its own refresh until the next one (menu_hz_bringup) */
static void measure_refresh(int32_t handle); /* loop_label_inline.inc */
/* query, and configure when asked; true when the output was configured */
static bool menu_hz_apply(int32_t handle, bool configure, const char *when)
{
    const int32_t sup = sceVideoOutIsOutputSupported(handle, MENU_OUT_120HZ, nullptr, nullptr, nullptr);
    g_hz_offered = sup > 0 ? 1 : 0; /* the presets: is this a 120 Hz screen */
    if (!configure)
    {
        flog(VIVR_DIR "ps5-worker.txt", "120 Hz output (%s): IsOutputSupported(%d, 15) = %#x (AUTO: not configured)\n",
             when, (int)handle, (unsigned)sup);
        return false;
    }
    if (sup <= 0)
    {
        flog(VIVR_DIR "ps5-worker.txt",
             "120 Hz output (%s): IsOutputSupported(%d, 15) = %#x -> not offered (the screen, or ShellCore refuses)\n",
             when, (int)handle, (unsigned)sup);
        return false;
    }
    const int32_t cfg = sceVideoOutConfigureOutput(handle, MENU_OUT_120HZ, nullptr, nullptr, nullptr);
    flog(VIVR_DIR "ps5-worker.txt", "120 Hz output (%s): IsOutputSupported(%d, 15) = %#x -> ConfigureOutput = %#x%s\n",
         when, (int)handle, (unsigned)sup, (unsigned)cfg, cfg == 0 ? " (ok)" : "");
    return cfg == 0;
}
/* bring-up (lsfg_test.cpp), before measure_refresh: always the query (the probe), the call when switched on. Not at a
 * VR launch (the flag and a PS VR2 on USB, as lsfg_test.cpp decides LSFG): the TV keeps its own refresh. At 120 Hz
 * the stock game's 30 fps lock (every second vblank) gave it 60 fps - twice its speed, as it steps its world per
 * frame - for the ~8 s between this switch and the flip hook's limiter (console 2026-12-05: 1.3-1.9x at +27..+33 s
 * after the launch, 1.0x before and after); at 60 Hz that lock is its 30. The headset paces itself, and on a TV under
 * 100 Hz takes 2 generated frames a real one (loop_label_inline.inc vr_low_tv) */
static void menu_hz_bringup(int32_t handle)
{
    g_hz_handle = handle;
    bool want = flag_on("patch-120hz");
#if G6_VR
    struct stat vr_st;
    g_hz_vr_launch = stat(VR_OFF_FLAG, &vr_st) != 0 && vr_hmd_present();
    if (want && g_hz_vr_launch)
    {
        want = false;
        flog(VIVR_DIR "ps5-worker.txt", "120 Hz output (bring-up): a VR launch - the TV keeps its own refresh (at 120 Hz "
                                     "the game ran twice its speed until frame generation's limiter was in)\n");
    }
#endif
    g_hz_applied = want ? 1 : 0;
    if (menu_hz_apply(handle, want, "bring-up"))
    {
        usleep(1500000); /* let the output settle before the refresh is measured */
        g_hz_remeasure_t = tsc() + NS_TO_TSC(5000000000ull); /* and once more later, in case it took longer */
    }
}

/* ---- SPAWN VEHICLE (page 8; owner 2026-12-10: "spawning in some cars or planes in VR"). The game's own cheat-code
 * vehicle spawner, run on the game's pad-read thread (menu_pad_hook) as the GTA VI menus do: the model's archetype
 * looked up, streamed in (request, then two ready checks over the following reads, at most 6 s), the last cheat
 * vehicle's handle set to 0x1ffff so the one before is kept, the spawner called with the model's hash, the request
 * released. Addresses (eboot offsets, + GAME_BASE) from Kuroosh's vice-mod-menu-ps5 (include/offsets.hpp, src/
 * cheats.cpp); checked here 2026-12-10: the five functions' prologues in the 01.002.001 eboot, the cheat table live.
 * The hashes: MurmurHash3 x64-128 of the lower-case model name, seed 0, its low 64 bits (computed for this list) ---- */
#define SPAWN_VA_VEHICLE 0x5378380ull
#define SPAWN_VA_REQUEST 0x1908520ull
#define SPAWN_VA_READY_A 0x693730ull
#define SPAWN_VA_READY_B 0x685df0ull
#define SPAWN_VA_RELEASE 0x6b9da0ull
#define SPAWN_VA_CTX 0xcc64b30ull
#define SPAWN_VA_ARCHETYPES 0xe561800ull
#define SPAWN_VA_LAST_CHEAT 0xa753e4cull
/* MD_IT[IT_SPAWNHELI / IT_SPAWNPLANE / IT_SPAWNCAR / IT_SPAWNBIKE].vals, in their order */
static const uint64_t SPAWN_HELI[9] = {
    0x7261f9eaa39b720eull /* maverick */,  0x964e35f77d2e6f77ull /* buzzard */,     0x82db2b6c2c21a79aull /* swift */,
    0xd1ac77f0e14dbc67ull /* volatus */,   0x1b71d2901009eb57ull /* supervolito */, 0x58fc7079f9a30abaull /* polmav */,
    0xa71a14de62abc578ull /* seasparrow */, 0x27169b29eb40b641ull /* cargobob */,  0x8be72b3190f3264eull /* valkyrie */};
static const uint64_t SPAWN_PLANE[6] = {
    0xa44599a225b944eeull /* duster */,    0xf9c61f0e90752bedull /* mallard */,     0x67a1cbfe0addfd54ull /* mammatus */,
    0xe083106878133705ull /* nimbus */,    0xa12d0adfb58e0bc1ull /* shamal */,      0x6c0088be0b1440a1ull /* lazer */};
static const uint64_t SPAWN_CAR[12] = {
    0x541613f9417c82baull /* infernus2 */, 0xa7f6af9f0637077cull /* cheetah2 */, 0x9132b1fa6b156c7cull /* emerus */,
    0xfc18ef4cce88602dull /* italirsx */,  0x4892be1f9e76de37ull /* banshee */,  0xeaaf21f38026627dull /* coquette */,
    0xd3a19cece719c563ull /* elegy */,     0x17e47fd641c94862ull /* sultan */,   0x01a1ae9ab2380f78ull /* dominator */,
    0x7d409a35dad5745bull /* phoenix */,   0x42dc813eb4c33611ull /* kamacho */,  0xbfb1b6cf400d352aull /* mesa */};
static const uint64_t SPAWN_BIKE[3] = {0x10d323d555ac74dbull /* sanchez */, 0xc63881012176a9d4ull /* enduro */,
                                       0x074c429dde950bc5ull /* sfb1000 */};
typedef void (*spawn_request_fn)(uint16_t *, uint32_t *, void *, int, int, int, int, uint8_t *);
typedef bool (*spawn_req_fn)(uint16_t *);
typedef void (*spawn_vehicle_fn)(uint64_t);
struct spawn_state
{
    bool active;
    uint16_t req; /* the stream request's handle (its low 14 bits: a slot) */
    uint32_t model;
    uint8_t aux[16];
    uint64_t hash, t0;
    const char *name;
};
static spawn_state g_spawn = {};
/* the archetype map (a bucket each hash % count, 0x58 bytes: +4 the count and +8 the keys, +0x18 the values; +0x48 /
 * +0x50 more pairs of 16 bytes; +0x24 / +0x28 excluded values, low 22 bits): the model's value, or false */
static bool spawn_model(uint64_t hash, uint32_t *out)
{
    const uint8_t *const map = (const uint8_t *)(uintptr_t)(GAME_BASE + SPAWN_VA_ARCHETYPES);
    const uint32_t buckets = *(const volatile uint32_t *)(map + 4);
    if (!buckets)
        return false;
    const uint8_t *const b = map + 8 + (hash % buckets) * 0x58u;
    const uint32_t n = *(const uint32_t *)(b + 4);
    const uint64_t *const keys = *(uint64_t *const *)(b + 8);
    const uint32_t *const vals = *(uint32_t *const *)(b + 0x18);
    bool found = false;
    uint32_t v = 0;
    for (uint32_t i = 0; keys && vals && n < 4096u && i < n && !found; i++)
        if (keys[i] == hash)
            v = vals[i], found = true;
    const uint8_t *const more = *(const uint8_t *const *)(b + 0x48);
    const uint16_t nmore = *(const uint16_t *)(b + 0x50);
    for (uint32_t i = 0; more && nmore < 4096u && i < nmore && !found; i++)
        if (*(const uint64_t *)(more + 16u * i) == hash)
            v = *(const uint32_t *)(more + 16u * i + 8u), found = true;
    if (!found)
        return false;
    const uint32_t nex = *(const uint32_t *)(b + 0x24);
    const uint32_t *const ex = *(uint32_t *const *)(b + 0x28);
    for (uint32_t i = 0; ex && nex < 4096u && i < nex; i++)
        if (((v ^ ex[i]) & 0x3fffffu) == 0)
            return false;
    *out = v;
    return true;
}
static void spawn_start(uint64_t hash, const char *name, uint64_t now)
{
    if (g_spawn.active)
        return;
    uint32_t model = 0;
    if (!spawn_model(hash, &model))
    {
        dlog(VIVR_DIR "ps5-worker.txt", "spawn: %s is not one of the game's models (hash %016llx)\n", name,
             (unsigned long long)hash);
        return;
    }
    g_spawn = {};
    g_spawn.active = true, g_spawn.model = model, g_spawn.hash = hash, g_spawn.t0 = now, g_spawn.name = name;
    ((spawn_request_fn)(uintptr_t)(GAME_BASE + SPAWN_VA_REQUEST))(&g_spawn.req, &g_spawn.model,
                                                                   (void *)(uintptr_t)(GAME_BASE + SPAWN_VA_CTX), 0,
                                                                   9, 1, 0, g_spawn.aux);
    dlog(VIVR_DIR "ps5-worker.txt", "spawn: %s (model %08x) requested, stream handle %04x\n", name, model, g_spawn.req);
}
/* each pad read: the model streamed in yet? then the spawner, and the request released */
static void spawn_step(uint64_t now)
{
    if (!g_spawn.active)
        return;
    const bool slot = (g_spawn.req & 0x3fffu) != 0;
    const bool ready = slot && ((spawn_req_fn)(uintptr_t)(GAME_BASE + SPAWN_VA_READY_A))(&g_spawn.req) &&
                       ((spawn_req_fn)(uintptr_t)(GAME_BASE + SPAWN_VA_READY_B))(&g_spawn.req);
    const uint64_t ms = TSC_NS(g_spawn.t0, now) / 1000000ull;
    if (!ready && ms < 6000u)
        return;
    if (ready)
    {
        *(volatile uint32_t *)(uintptr_t)(GAME_BASE + SPAWN_VA_LAST_CHEAT) = 0x1ffffu; /* keep the one before */
        ((spawn_vehicle_fn)(uintptr_t)(GAME_BASE + SPAWN_VA_VEHICLE))(g_spawn.hash);
    }
    if (slot)
        ((spawn_req_fn)(uintptr_t)(GAME_BASE + SPAWN_VA_RELEASE))(&g_spawn.req);
    g_spawn.active = false;
    dlog(VIVR_DIR "ps5-worker.txt", "spawn: %s %s after %llu ms (the vehicle's handle %08x)\n", g_spawn.name,
         ready ? "made" : "NOT made: the model did not stream in", (unsigned long long)ms,
         *(volatile uint32_t *)(uintptr_t)(GAME_BASE + SPAWN_VA_LAST_CHEAT));
}

/* ---- FLY LIKE SUPERMAN (owner 2026-12-10 "a cheat that enables us to fly like superman"; the controls as the Leonida
 * Menu's): the left stick flies where you look (forward along the camera's forward row - looking up climbs - and
 * sideways level), R1 up, L1 down, L3 fast (a click: FLY_FAST times, until the fly ends); nothing held, you hover; the
 * menu open, you hover. Not while seated (the local player's vehicle, set while seated: vr.inc vr_seated).
 * The game moves the player itself: once a game frame the velocity goes in through its own SET_ENTITY_VELOCITY native,
 * on a script thread - the script tick (patches/make_xml.py script_tick: PLAYER_PED_ID chained, it calls fly_tick with
 * the native's context; the loader puts it in at every launch). The pad hook works the velocity out (fly_step), the
 * tick hands it to the game. The first fly (2026-12-10) wrote the player's matrix from the pad thread, as voidgrain's
 * vice-suite no-clip does: after a second the game put the player in its fall state and the left stick locked; and a
 * native called from the pad thread crashed the game (c34).
 * The native context (the handlers' code, 2026-12-04): +0x00 the arguments, +0x08 the result, +0x10 an int, not
 * negative. The arguments in 8-byte slots: an entity 16 bytes (PLAYER_PED_ID's result: two slots), a Vector3 four
 * packed floats (two slots), an int or a BOOL one. The protection - the fall-protection flag (SET_PED_CONFIG_FLAG
 * 0x419, vice-suite's) and SET_ENTITY_INVINCIBLE - is on while flying and until the player's height has held
 * FLY_LANDED_MS after (FLY_PROTECT_MAX_MS at most, FLY_PROTECT_FALL_MS while still falling). The flag alone did not
 * save a landing (owner 2026-12-04: "it still seems to kill me no matter how slowly i touch down"): the fly keeps
 * the game's fall state going, and the game judges a landing by the fall's height [inference, as GTA V], not its
 * speed. Off: gravity again ---- */
#define FLY_VA_PLAYER 0xdcdbcb0ull
#define FLY_VA_VEHICLE 0xdcebce0ull /* vice-mod-menu-ps5 LocalPlayerVeh */
#define FLY_VA_CAMERA 0xd826970ull /* the camera frame: +0x10 its forward row */
#define FLY_VA_TIME_MS 0xe799610ull /* game time, ms (vr.inc VR_CAM_TIME_MS) */
#define FLY_VA_TICK_SLOT 0xe7c5fa0ull /* the .bss qword the script tick's stub calls through (make_xml.py TICK_SLOT) */
static_assert(FLY_VA_TICK_SLOT >= 0xe7c55d8ull && FLY_VA_TICK_SLOT + 8u <= 0xe7c5facull,
              "the free .bss after mvview.inc's mv_pub, below vr.inc VR_VA_HAZE_OFF");
#define FLY_VA_SET_VELOCITY 0x6b61490ull /* SET_ENTITY_VELOCITY's handler (gta6-dump natives.json) */
#define FLY_VA_SET_PED_FLAG 0x6c3ee80ull /* SET_PED_CONFIG_FLAG's */
#define FLY_VA_SET_INVINCIBLE 0x6b63a70ull /* SET_ENTITY_INVINCIBLE's: the entity, a BOOL at +0x10 (its handler) */
#define FLY_FLAG_NO_FALL 0x419u
#define FLY_VA_FREEZE 0x6b721a0ull /* FREEZE_ENTITY_POSITION's: the entity, a BOOL at +0x10 (its handler) */
#define FLY_VA_LOCK 0x1050ull      /* (the lock object): the lock every native handler takes */
#define FLY_VA_UNLOCK 0x1000ull
#define FLY_VA_LOCK_OBJ 0xe6b6f10ull
typedef void (*fly_lock_fn)(void *);
typedef void (*fly_xform_fn)(uint8_t *, uint8_t *, int, int, int);
#define FLY_SPEED 15.0f          /* metres a second, the stick fully over */
#define FLY_CLIMB 10.0f          /* R1 / L1 */
#define FLY_FAST 3.0f            /* L3 */
#define FLY_DEAD 0.18f           /* the sticks' dead zone */
#define FLY_TURN_DEG 120.0f      /* degrees a second, the right stick fully over */
static volatile float g_fly_turn = 0.0f; /* fly_step: the right stick's turn, degrees a second (+ = left) */
#define FLY_EASE 6.0f            /* per second: the velocity eases to the controls' (~0.17 s), no jolt */
#define FLY_HOVER_LIFT 0.16f     /* m/s up: gravity's pull over a 30 fps frame (g dt / 2), so a hover holds */
#define FLY_LANDED_MS 2000u      /* the fall protection ends once the height has held this long after flying */
#define FLY_PROTECT_MAX_MS 60000u
/* still falling a minute after (fly off 3902 m up, owner 2026-12-05: the protection ended 303 m up): until the height
 * holds, five minutes at most */
#define FLY_PROTECT_FALL_MS 300000u
#define MB_L3 0x2u
struct fly_nctx
{
    void *args;
    void *ret;
    int32_t argc;
    int32_t pad;
    uint64_t more[6];
};
typedef void (*fly_native_fn)(fly_nctx *);
static volatile bool g_fly_tick_seen = false; /* fly_tick has been called: the loader's script-tick stub is in */
static volatile bool g_fly_on = false;     /* fly_step: flying (the tick puts g_fly_v in each game frame) */
static volatile int g_fly_mode = 1;        /* fly_step: the row's value while flying - 1 ON, 2 NO CLIP */
static volatile float g_fly_v[3];          /* fly_step: the velocity, world m/s */
static volatile int g_fly_protect = 0;     /* fly_step: the fall-protection flag wanted (1) or not (0) */
static int g_fly_flag_set = 0;             /* fly_tick: the flag as last set */
static uint32_t g_fly_tick_ms = 0;         /* fly_tick: the game time it last worked at */
static volatile uint32_t g_fly_frames = 0; /* fly_tick: game frames the velocity went in */
static bool g_fly_frozen = false;          /* fly_tick: NO CLIP froze the player */
static float g_fly_clip_pos[3];            /* fly_tick: NO CLIP's position, world metres */
static uint64_t g_fly_clip_ped = 0;
static uint32_t g_fly_clip_ms = 0;
#define FLY_HOLD_GAIN 2.0f /* ON, no vertical input: m/s of correction per metre off the height held */
#define FLY_HOLD_MAX 3.0f
static volatile bool g_fly_hold = false;  /* fly_step: no vertical input - ON holds the height */
static volatile uint32_t g_fly_lifts = 0; /* fly_tick: ON frames it lifted the player off the ground itself */
static uint32_t g_fly_log_lifts = 0;      /* fly_step: g_fly_lifts at the last log line */
static float g_fly_last_z = 0.0f, g_fly_hold_z = 0.0f; /* fly_tick, ON: the height a frame ago, the height held */
static uint32_t g_fly_last_ms = 0;
static uint64_t g_fly_last_ped = 0;
static bool g_fly_holding = false;
static void fly_native(uint64_t va, void *args, int32_t argc)
{
    alignas(16) uint8_t ret[32] = {};
    fly_nctx c = {};
    c.args = args, c.ret = ret, c.argc = argc;
    ((fly_native_fn)(uintptr_t)(GAME_BASE + va))(&c);
}
static void fly_world_pos(uint64_t e, float *w)
{
    w[0] = (float)*(volatile int16_t *)(uintptr_t)(e + 0x7c) * 32.0f + *(volatile float *)(uintptr_t)(e + 0x70);
    w[1] = (float)*(volatile int16_t *)(uintptr_t)(e + 0x7e) * 32.0f + *(volatile float *)(uintptr_t)(e + 0x74);
    w[2] = *(volatile float *)(uintptr_t)(e + 0x78);
}
/* NO CLIP (owner 2026-12-04: holding R1 on the ground "keeps pulling me down over and over again and then puts me in
 * the falling animation that locks my camera" - on the ground the game's walking sets the velocity every physics
 * step, and once off it the game starts its fall state): the player frozen (FREEZE_ENTITY_POSITION) and placed each
 * frame - the entity's transform method (vtable +0x178: entity, its 0x40-byte matrix with the new position, 1, 1, 0;
 * voidgrain's vice-suite no-clip, the first fly's), under the natives' lock, on the script thread. The rows (right,
 * forward, up) turned by yaw (radians, counter-clockwise from above: + = left) about the world's z - frozen, the body
 * does not turn with the right stick ("i cant turn my body though", owner 2026-12-04). The position is split by the
 * engine into a 32 m map cell (int16 at +0x7c / +0x7e) and the float within it (+0x70 / +0x74, z at +0x78). No
 * collisions: through walls and the ground */
static void fly_place(uint64_t ped, const float *pos, float yaw)
{
    alignas(16) uint8_t m[0x40];
    memcpy(m, (const void *)(uintptr_t)(ped + 0x40), sizeof(m));
    float *const r = (float *)m;
    if (yaw != 0.0f)
    {
        const float c = cosf(yaw), s = sinf(yaw);
        for (int k = 0; k < 3; k++)
        {
            float *const row = r + 4 * k;
            const float x = row[0], y = row[1];
            row[0] = x * c - y * s, row[1] = x * s + y * c;
        }
    }
    const float cx = floorf(pos[0] * (1.0f / 32.0f)), cy = floorf(pos[1] * (1.0f / 32.0f));
    r[12] = pos[0] - cx * 32.0f, r[13] = pos[1] - cy * 32.0f, r[14] = pos[2];
    *(int16_t *)(m + 0x3c) = (int16_t)cx, *(int16_t *)(m + 0x3e) = (int16_t)cy;
    void *const lk = (void *)(uintptr_t)(GAME_BASE + FLY_VA_LOCK_OBJ);
    ((fly_lock_fn)(uintptr_t)(GAME_BASE + FLY_VA_LOCK))(lk);
    (*(fly_xform_fn *)(*(uintptr_t *)(uintptr_t)ped + 0x178))((uint8_t *)(uintptr_t)ped, m, 1, 1, 0);
    ((fly_lock_fn)(uintptr_t)(GAME_BASE + FLY_VA_UNLOCK))(lk);
}
/* the script tick: a script thread, right after the game's PLAYER_PED_ID ran (its result: the player's ped). The
 * scripts call it many times a frame; the work goes in once a game frame (paused: none). No logging here: fly_step
 * logs, on the pad thread */
static void fly_tick(fly_nctx *ctx)
{
    if (!g_fly_tick_seen)
        g_fly_tick_seen = true;
    win_tick(); /* wheel.inc: the wheel's L3 window roll, R2 engine and L2 Auto Drive (each with its switch) */
    eng_tick();
    ad_tick(ctx ? ctx->ret : nullptr);
    roof_tick(); /* wheel.inc: the read-only convertible roof probe, with its switch */
    const bool on = g_fly_on;
    const int protect = g_fly_protect;
    const bool clip = on && g_fly_mode == 2;
    if ((!on || clip) && g_fly_holding)
        g_fly_holding = false; /* the next ON hold starts from the height then */
    if (!on && protect == g_fly_flag_set && !g_fly_frozen)
        return;
    const uint32_t ms = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + FLY_VA_TIME_MS);
    if (__atomic_exchange_n(&g_fly_tick_ms, ms, __ATOMIC_ACQ_REL) == ms)
        return;
    const uint64_t pp = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_PLAYER);
    if (!ctx || !ctx->ret || !pp)
        return;
    alignas(16) uint8_t a[32] = {};
    memcpy(a, ctx->ret, 16); /* the player's ped */
    if (protect != g_fly_flag_set)
    {
        *(uint64_t *)(a + 16) = FLY_FLAG_NO_FALL, *(uint64_t *)(a + 24) = (uint64_t)protect;
        fly_native(FLY_VA_SET_PED_FLAG, a, 3);
        *(uint64_t *)(a + 16) = (uint64_t)protect, *(uint64_t *)(a + 24) = 0;
        fly_native(FLY_VA_SET_INVINCIBLE, a, 2);
        g_fly_flag_set = protect;
    }
    if (clip != g_fly_frozen || (clip && pp != g_fly_clip_ped))
    { /* NO CLIP on / off: frozen, or physics again (off in the air: it falls, protected) */
        *(uint64_t *)(a + 16) = clip ? 1u : 0u, *(uint64_t *)(a + 24) = 0;
        fly_native(FLY_VA_FREEZE, a, 2);
        g_fly_frozen = clip;
        if (clip)
            fly_world_pos(pp, g_fly_clip_pos), g_fly_clip_ped = pp, g_fly_clip_ms = ms;
    }
    if (clip)
    {
        const uint32_t dms = ms - g_fly_clip_ms;
        g_fly_clip_ms = ms;
        const float dt = dms < 200u ? (float)dms * 0.001f : 0.0f; /* a pause or a load: no jump */
        for (int i = 0; i < 3; i++)
            g_fly_clip_pos[i] += g_fly_v[i] * dt;
        fly_place(pp, g_fly_clip_pos, g_fly_turn * dt * (3.14159265f / 180.0f));
        g_fly_frames++;
    }
    else if (on)
    { /* ON: the game's physics. Held down on the ground (its walking sets the velocity every physics step: "ON still
       * just bounces me back to the ground", owner 2026-12-04), a climb lifts the player itself that frame
       * (fly_place) until the height follows; in the air the game's fall state takes over (with a parachute its
       * skydive pose, console 2026-12-04). No vertical input holds the height it had then: the hover lift alone sank
       * ~0.5 m/s in the fall state */
        float pos[3];
        fly_world_pos(pp, pos);
        float vz = g_fly_v[2];
        const uint32_t dms = ms - g_fly_last_ms;
        const float dt = pp == g_fly_last_ped && g_fly_last_ms && dms < 200u ? (float)dms * 0.001f : 0.0f;
        bool place = false;
        float yaw = 0.0f;
        if (dt > 0.0f && vz > 1.0f && pos[2] - g_fly_last_z < 0.25f * vz * dt)
        {
            pos[2] += vz * dt;
            place = true;
            g_fly_lifts++;
        }
        if (g_fly_turn != 0.0f && dt > 0.0f) /* the right stick: the fall state turns no body (SET_ENTITY_HEADING */
            yaw = g_fly_turn * dt * (3.14159265f / 180.0f), place = true; /* changed nothing, console 2026-12-04) */
        if (place)
            fly_place(pp, pos, yaw);
        if (g_fly_hold)
        {
            if (!g_fly_holding)
                g_fly_hold_z = pos[2], g_fly_holding = true;
            const float c = (g_fly_hold_z - pos[2]) * FLY_HOLD_GAIN;
            vz += c < -FLY_HOLD_MAX ? -FLY_HOLD_MAX : c > FLY_HOLD_MAX ? FLY_HOLD_MAX : c;
        }
        else
            g_fly_holding = false;
        g_fly_last_z = pos[2], g_fly_last_ms = ms, g_fly_last_ped = pp;
        float *const v = (float *)(a + 16);
        v[0] = g_fly_v[0], v[1] = g_fly_v[1], v[2] = vz, v[3] = 0.0f;
        fly_native(FLY_VA_SET_VELOCITY, a, 4);
        g_fly_frames++;
    }
}
/* FALL RAGDOLL, kept out while flying and while the landing is protected (owner 2026-12-04: the flying player flails in
 * the game's high-fall ragdoll and the camera drops to third person). c110o's call trace (2026-12-05, 4 ragdolls in one
 * flight; TODO.md, Fly like Superman) put every activation through the fall event's response - slot FLY_FALL_SLOT of
 * its vtable, FLY_VA_FALL_RESPONSE, void, which returns at once itself when the event has nothing to respond to - and
 * on into the generic ragdoll activator 0x40927c0. From the first fly ON that slot (live RELRO, relocated at load)
 * points through fly_fall_stub: g_fly_no_fall set, it returns (counted); otherwise it jumps on to the game's method
 * with every register as the caller left it. Other ragdoll causes (shot, hit, a car) are left as they are */
#define FLY_VA_FALL_VTBL 0xa3a50c8ull     /* the fall event's vtable */
#define FLY_FALL_SLOT 12u                 /* its response */
#define FLY_VA_FALL_RESPONSE 0x466ea20ull /* the game's method in that slot */
extern "C" int sceKernelMprotect(const void *addr, size_t len, int prot) __attribute__((weak));
static volatile uint8_t g_fly_no_fall __asm__("g_fly_no_fall") __attribute__((used)) = 0;
static volatile uint32_t g_fly_falls_kept __asm__("g_fly_falls_kept") __attribute__((used)) = 0;
static uint64_t g_fly_fall_orig __asm__("g_fly_fall_orig") __attribute__((used)) = 0;
extern "C" const uint8_t fly_fall_stub[] __asm__("fly_fall_stub") __attribute__((visibility("hidden")));
__asm__(".text\n"
        ".p2align 4\n"
        "fly_fall_stub:\n"
        "cmpb $0, g_fly_no_fall(%rip)\n"
        "jne 1f\n"
        "jmpq *g_fly_fall_orig(%rip)\n"
        "1: lock incl g_fly_falls_kept(%rip)\n"
        "ret\n");
static bool g_fly_fall_tried = false;
static uint32_t g_fly_log_falls = 0;
/* the stub in: nullptr, or why not */
static const char *fly_fall_install(int *err)
{
    *err = 0;
    if (!sceKernelMprotect)
        return "no sceKernelMprotect";
    uint64_t *const slot = (uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_FALL_VTBL + 8u * FLY_FALL_SLOT);
    if (*(volatile uint64_t *)slot != GAME_BASE + FLY_VA_FALL_RESPONSE)
        return "the fall event's vtable is not this game version's";
    void *s0 = nullptr, *s1 = nullptr;
    uint32_t prot = 0;
    if ((*err = sceKernelQueryMemoryProtection(slot, &s0, &s1, &prot)) != 0)
        return "the vtable's protection unknown";
    const uint64_t page = (uint64_t)(uintptr_t)slot & ~0x3fffull;
    if ((*err = sceKernelMprotect((const void *)(uintptr_t)page, 0x4000u, (int)(prot | 2u))) != 0)
        return "the vtable not writable (sceKernelMprotect)";
    g_fly_fall_orig = GAME_BASE + FLY_VA_FALL_RESPONSE;
    __atomic_store_n(slot, (uint64_t)(uintptr_t)fly_fall_stub, __ATOMIC_RELEASE);
    *err = sceKernelMprotect((const void *)(uintptr_t)page, 0x4000u, (int)prot);
    return nullptr;
}
static bool g_fly_was = false, g_fly_fast = false, g_fly_l3 = false, g_fly_said = false, g_fly_seen_said = false;
static float g_fly_cur[3]; /* the eased velocity */
static float g_fly_z = 0.0f;
static uint64_t g_fly_t = 0;   /* tsc: the last pad read flying */
static uint64_t g_fly_ped = 0; /* the ped flown, or protected after */
static uint32_t g_fly_off_ms = 0, g_fly_still_ms = 0, g_fly_down_ms = 0, g_fly_log_ms = 0, g_fly_log_frames = 0,
                g_fly_on_frames = 0;
/* ---- FLY TASKS: a diagnostic that logs the player's active task set, to find the task behind the flying flail
 * animation (local://fall-flail.md, task-flytasks, 2026-12-05). Gated on /data/vivr/ps5-fg-fly-tasks (flag_on, the
 * switch cache - zero /data I/O off). Runs on the pad thread (fly_step), at most once a second; a line is written only
 * when the set changes, every 10 s, or on a fly on/off change. The task manager is resolved as the live ps5debug reads
 * found it: the player ped's handle -> a game-map slot -> the ped's brain; M = brain + 0x640, with four tree objects
 * (M+0x10,+0x18,+0x20,+0x28) and direct task pointers (M+0x118, M+0x150..+0x178). The walk is depth 2: a task reached
 * through a tree field or a direct pointer, then its +0x18/+0x20 children (same offsets). Every pointer is checked
 * before it is read - a coarse user-pointer bound, then sceKernelQueryMemoryProtection (cached per 16 KiB page) for a
 * mapped, readable page (game code is execute-only: a page without the read bit is skipped) - and a candidate is only
 * logged as a task if its first qword (the vtable) is in the RELRO band. A task's +0x10 body object tells anim from
 * RAG by its vtable ---- */
#define FLY_TASKS_STRIDE_VA 0xdcece4cull /* *(u32): the game-map stride (live 2026-12-05) */
#define FLY_TASKS_GM_VA 0xdcece58ull     /* *(u64): the game map (slot = *(u16)(gm + (idx*stride + 0x46)*2)) */
#define FLY_TASKS_PD_VA 0xdcece68ull     /* *(u64): the ped directory (brain = *(pd+0x460) + slot * *(pd+0x468)) */
#define FLY_TASKS_M_OFF 0x640u           /* brain + this = the task manager M (vtable at +0) */
#define FLY_TASKS_TYPE_OFF 0xd0u         /* task + this: *(u32) & 0x7ff = the task type */
#define FLY_TASKS_RELRO_LO 0x9ecc000ull  /* image VA: the task vtable band (fly_fall's FLY_VA_FALL_VTBL is in it too) */
#define FLY_TASKS_RELRO_HI 0xa3f0000ull
#define FLY_TASKS_PED_VTBL 0xa15c0b0ull /* image VA: a task's +0x10 animated-body object -> "anim" */
#define FLY_TASKS_RAG_VTBL 0xa3b4f20ull /* image VA: ... the ragdoll body -> "RAG" (snapshot B) */
/* a coarse user-pointer bound - the readability query is the real gate, so this only rejects null, small ints and
 * absurd values; it does not try to pin the exact heap VA range [INFERENCE] */
#define FLY_TASKS_PTR_LO 0x100000ull
#define FLY_TASKS_PTR_HI 0x1000000000000ull
struct fly_tasks_cache /* per-walk: the 16 KiB pages already queried, so the syscall runs once a page */
{
    uint64_t page[64];
    bool ok[64];
    int n;
};
struct fly_tasks_out
{
    char buf[1024]; /* " <path> <va>/<type>" entries, each led by a space */
    int len;
    uint64_t sig; /* FNV-1a over the entries (and the body tag): "the set changed" */
    int anim;     /* 0 none, 1 anim, 2 RAG */
};
static uint64_t g_fly_tasks_t = 0;      /* tsc of the last walk */
static uint64_t g_fly_tasks_sig = 0;    /* the set last logged */
static uint32_t g_fly_tasks_log_ms = 0; /* game ms of the last line */
static bool g_fly_tasks_was = false;    /* the fly state at the last line */
static bool g_fly_tasks_have = false;   /* a line has been written */
static bool fly_tasks_readable(uint64_t p, fly_tasks_cache *c)
{
    if (!sceKernelQueryMemoryProtection || p < FLY_TASKS_PTR_LO || p >= FLY_TASKS_PTR_HI)
        return false;
    const uint64_t pg = p & ~0x3fffull;
    for (int i = 0; i < c->n; i++)
        if (c->page[i] == pg)
            return c->ok[i];
    void *s = nullptr, *e = nullptr;
    uint32_t prot = 0;
    const bool ok = sceKernelQueryMemoryProtection((void *)(uintptr_t)p, &s, &e, &prot) == 0 &&
                    (uint64_t)(uintptr_t)s <= p && (uint64_t)(uintptr_t)e > p && (prot & 0x1u) != 0u;
    if (c->n < (int)(sizeof(c->page) / sizeof(c->page[0])))
        c->page[c->n] = pg, c->ok[c->n] = ok, c->n++;
    return ok;
}
/* copy sz bytes from p into out if both the first and the last byte sit on a mapped, readable page */
static bool fly_tasks_rd(uint64_t p, void *out, int sz, fly_tasks_cache *c)
{
    if (!fly_tasks_readable(p, c) || !fly_tasks_readable(p + (uint64_t)sz - 1u, c))
        return false;
    memcpy(out, (const void *)(uintptr_t)p, (size_t)sz);
    return true;
}
static void fly_tasks_fold(fly_tasks_out *o, const char *s, int n)
{
    for (int i = 0; i < n; i++)
        o->sig = (o->sig ^ (uint8_t)s[i]) * 1099511628211ull;
}
static void fly_tasks_entry(fly_tasks_out *o, const char *path, uint64_t va_img, uint32_t type)
{
    char e[48];
    int n = snprintf(e, sizeof(e), " %s %llx/%u", path, (unsigned long long)va_img, (unsigned)type);
    if (n < 0)
        return;
    if (n > (int)sizeof(e) - 1)
        n = (int)sizeof(e) - 1;
    fly_tasks_fold(o, e, n);
    if (o->len + n < (int)sizeof(o->buf))
        memcpy(o->buf + o->len, e, (size_t)n), o->len += n, o->buf[o->len] = 0;
}
/* is obj a task? - its first qword, less GAME_BASE, is a RELRO-band image VA. On yes, *va_img is that image VA */
static bool fly_tasks_is_task(uint64_t obj, uint64_t *va_img, fly_tasks_cache *c)
{
    uint64_t v = 0;
    if (!fly_tasks_rd(obj, &v, 8, c) || v < GAME_BASE)
        return false;
    const uint64_t img = v - GAME_BASE;
    if (img < FLY_TASKS_RELRO_LO || img >= FLY_TASKS_RELRO_HI)
        return false;
    *va_img = img;
    return true;
}
/* a task's +0x10 body: 2 = ragdoll, 1 = animated ped, 0 = neither / unreadable */
static int fly_tasks_body(uint64_t task, fly_tasks_cache *c)
{
    uint64_t body = 0, v = 0;
    if (!fly_tasks_rd(task + 0x10u, &body, 8, c) || !body || !fly_tasks_rd(body, &v, 8, c) || v < GAME_BASE)
        return 0;
    const uint64_t img = v - GAME_BASE;
    return img == FLY_TASKS_RAG_VTBL ? 2 : img == FLY_TASKS_PED_VTBL ? 1 : 0;
}
static void fly_tasks_visit(uint64_t task, const char *path, fly_tasks_out *o, fly_tasks_cache *c, int depth)
{
    uint64_t vimg = 0;
    if (!fly_tasks_is_task(task, &vimg, c))
        return;
    uint32_t type = 0, t = 0;
    if (fly_tasks_rd(task + FLY_TASKS_TYPE_OFF, &t, 4, c))
        type = t & 0x7ffu;
    fly_tasks_entry(o, path, vimg, type);
    const int body = fly_tasks_body(task, c);
    if (body > o->anim)
        o->anim = body; /* RAG (2) beats anim (1) */
    if (depth <= 0)
        return;
    static const uint16_t child_off[2] = {0x18u, 0x20u};
    for (int k = 0; k < 2; k++)
    {
        uint64_t ch = 0;
        if (!fly_tasks_rd(task + child_off[k], &ch, 8, c) || !ch)
            continue;
        char cp[48];
        snprintf(cp, sizeof(cp), "%s>+%x", path, (unsigned)child_off[k]);
        fly_tasks_visit(ch, cp, o, c, depth - 1);
    }
}
/* resolve the task manager M for ped, as the live reads did (2026-12-05). false: the handle, map or chain did not hold */
static bool fly_tasks_resolve_m(uint64_t ped, uint64_t *M, fly_tasks_cache *c)
{
    uint32_t h = 0;
    if (!fly_tasks_rd(ped + 0x9cu, &h, 4, c) || (h & 0x3e0000u) != 0x60000u)
        return false;
    const uint32_t idx = h & 0x1ffffu;
    const uint32_t stride = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + FLY_TASKS_STRIDE_VA);
    const uint64_t gm = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_TASKS_GM_VA);
    const uint64_t pd = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_TASKS_PD_VA);
    uint16_t slot = 0xffffu;
    const uint64_t slot_at = gm + ((uint64_t)idx * stride + 0x46u) * 2u;
    if (!fly_tasks_rd(slot_at, &slot, 2, c) || slot == 0xffffu)
        return false;
    uint64_t base = 0, step = 0;
    if (!fly_tasks_rd(pd + 0x460u, &base, 8, c) || !fly_tasks_rd(pd + 0x468u, &step, 8, c))
        return false;
    *M = base + (uint64_t)slot * step + FLY_TASKS_M_OFF;
    uint64_t mv = 0;
    return fly_tasks_rd(*M, &mv, 8, c); /* M+0 vtable: M is readable */
}
static void fly_tasks_log(uint64_t ped, float z, bool fly, uint64_t now)
{
    if (!flag_on("fly-tasks"))
        return;
    const bool trans = g_fly_tasks_have && fly != g_fly_tasks_was;
    if (!trans && g_fly_tasks_t && now > g_fly_tasks_t && TSC_NS(g_fly_tasks_t, now) < 1000000000ull)
        return; /* at most once a second, unless a fly on/off change */
    g_fly_tasks_t = now;
    fly_tasks_cache cache;
    cache.n = 0;
    fly_tasks_out o;
    o.len = 0, o.buf[0] = 0, o.sig = 14695981039346656037ull, o.anim = 0;
    uint64_t M = 0;
    if (ped && fly_tasks_resolve_m(ped, &M, &cache))
    {
        static const uint16_t tree_off[4] = {0x10u, 0x18u, 0x20u, 0x28u};
        static const uint16_t field_off[8] = {0x20u, 0x48u, 0x58u, 0x60u, 0x68u, 0x70u, 0x78u, 0x80u};
        for (int ti = 0; ti < 4; ti++)
        {
            uint64_t tree = 0;
            if (!fly_tasks_rd(M + tree_off[ti], &tree, 8, &cache) || !tree)
                continue;
            for (int f = 0; f < 8; f++)
            {
                uint64_t task = 0;
                if (!fly_tasks_rd(tree + field_off[f], &task, 8, &cache) || !task)
                    continue;
                char path[24];
                snprintf(path, sizeof(path), "M+%x>+%x", (unsigned)tree_off[ti], (unsigned)field_off[f]);
                fly_tasks_visit(task, path, &o, &cache, 1);
            }
        }
        static const uint16_t direct_off[7] = {0x118u, 0x150u, 0x158u, 0x160u, 0x168u, 0x170u, 0x178u};
        for (int di = 0; di < 7; di++)
        {
            uint64_t task = 0;
            if (!fly_tasks_rd(M + direct_off[di], &task, 8, &cache) || !task)
                continue;
            char path[16];
            snprintf(path, sizeof(path), "M+%x", (unsigned)direct_off[di]);
            fly_tasks_visit(task, path, &o, &cache, 1);
        }
    }
    const uint8_t ab = (uint8_t)o.anim;
    o.sig = (o.sig ^ ab) * 1099511628211ull;
    const uint32_t ms = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + FLY_VA_TIME_MS);
    const bool force = trans || !g_fly_tasks_have || (uint32_t)(ms - g_fly_tasks_log_ms) >= 10000u;
    if (!force && o.sig == g_fly_tasks_sig)
        return;
    const char *const on = fly ? "on" : "off";
    const char *const bodytag = o.anim == 2 ? "RAG" : o.anim == 1 ? "anim" : "?";
    int off = 0;
    for (int part = 0; part < 4; part++)
    { /* dlog caps a line at 240: carry past it on an entry boundary into "fly tasks+" continuation lines */
        char body[200];
        int bl = 0;
        while (off < o.len)
        {
            int ee = off + 1;
            while (ee < o.len && o.buf[ee] != ' ')
                ee++;
            int w = ee - off;
            if (bl > 0 && bl + w >= (int)sizeof(body))
                break;
            if (w >= (int)sizeof(body))
                w = (int)sizeof(body) - 1;
            memcpy(body + bl, o.buf + off, (size_t)w), bl += w, off = ee;
        }
        body[bl] = 0;
        const char *const more = off < o.len ? " >" : "";
        if (part == 0)
            dlog(VIVR_DIR "ps5-worker.txt", "fly tasks: %s z %.1f %s |%s%s\n", on, (double)z, bodytag, body, more);
        else
            dlog(VIVR_DIR "ps5-worker.txt", "fly tasks+ %s |%s%s\n", on, body, more);
        if (off >= o.len)
            break;
    }
    g_fly_tasks_sig = o.sig, g_fly_tasks_log_ms = ms, g_fly_tasks_was = fly, g_fly_tasks_have = true;
}
/* each pad read, before the pad is masked: true while flying (the left stick, L1, R1 and L3 are then hidden from the
 * game) */
static bool fly_step(const uint8_t *d, uint64_t now)
{
    const uint64_t ped = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_PLAYER);
    const uint32_t ms = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + FLY_VA_TIME_MS);
    const bool seated = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_VEHICLE) != 0;
    const int mode = g_ival[IT_FLY];
    const bool fly = mode != 0 && g_fly_tick_seen && ped && !seated;
    const float z = ped ? *(volatile float *)(uintptr_t)(ped + 0x78) : 0.0f;
    fly_tasks_log(ped, z, fly, now); /* the task-set diagnostic, gated on /data/vivr/ps5-fg-fly-tasks (off: a cache read) */
    if (fly && !g_fly_fall_tried)
    {
        g_fly_fall_tried = true;
        int err = 0;
        const char *const why = fly_fall_install(&err);
        if (why)
            dlog(VIVR_DIR "ps5-worker.txt", "fly: the high-fall ragdoll stays the game's - %s (%#x)\n", why, (unsigned)err);
        else
            dlog(VIVR_DIR "ps5-worker.txt", "fly: no high-fall ragdoll while flying or landing (the fall event's "
                                            "response through our stub)%s\n", err ? " (a protection not restored)" : "");
    }
    if (g_fly_tick_seen && !g_fly_seen_said)
    {
        g_fly_seen_said = true;
        dlog(VIVR_DIR "ps5-worker.txt", "fly: the script tick runs (PLAYER_PED_ID chained)\n");
    }
    if (mode != 0 && !g_fly_tick_seen && !g_fly_said)
    {
        g_fly_said = true;
        dlog(VIVR_DIR "ps5-worker.txt",
             "fly: ON in the menu, but the script tick has not run (the loader's script-tick patch is not in) - no fly\n");
    }
    if (fly && (!g_fly_was || ped != g_fly_ped || mode != g_fly_mode))
    {
        g_fly_cur[0] = g_fly_cur[1] = g_fly_cur[2] = 0.0f;
        g_fly_fast = false, g_fly_t = 0, g_fly_ped = ped, g_fly_mode = mode;
        g_fly_log_ms = ms, g_fly_log_frames = g_fly_on_frames = g_fly_frames;
        g_fly_protect = 1;
        dlog(VIVR_DIR "ps5-worker.txt", "fly: on (%s) at height %.1f m\n", mode == 2 ? "NO CLIP" : "ON", (double)z);
    }
    else if (!fly && g_fly_was)
    {
        g_fly_on = false;
        g_fly_off_ms = g_fly_still_ms = g_fly_down_ms = ms, g_fly_z = z;
        dlog(VIVR_DIR "ps5-worker.txt", "fly: off (%s) at height %.1f m after %u game frames flown\n",
             mode == 0 ? "the menu" : !ped ? "no player" : "seated in a vehicle", (double)z,
             g_fly_frames - g_fly_on_frames);
    }
    g_fly_was = fly;
#if G6_VR
    if (!fly)
        g_vr_fly_turn = 0.0f;
#endif
    if (!fly)
    {
        g_fly_on = false;
        if (g_fly_protect)
        { /* the landing protected: until the height has held FLY_LANDED_MS (the player, the same ped) */
            if (ped == g_fly_ped && fabsf(z - g_fly_z) > 0.05f)
            {
                if (z < g_fly_z)
                    g_fly_down_ms = ms;
                g_fly_z = z, g_fly_still_ms = ms;
            }
            const bool falling = ms - g_fly_down_ms < 1000u;
            const char *why = ped != g_fly_ped                                      ? "another player"
                              : ms - g_fly_still_ms >= FLY_LANDED_MS                ? "landed"
                              : ms - g_fly_off_ms >= FLY_PROTECT_FALL_MS            ? "five minutes after"
                              : ms - g_fly_off_ms >= FLY_PROTECT_MAX_MS && !falling ? "a minute after"
                                                                                    : nullptr;
            if (why)
            {
                g_fly_protect = 0;
                dlog(VIVR_DIR "ps5-worker.txt", "fly: fall protection off (%s, at height %.1f m)\n", why, (double)z);
            }
        }
        g_fly_no_fall = g_fly_protect != 0;
        return false;
    }
    const float dt = g_fly_t && now > g_fly_t ? fminf((float)TSC_NS(g_fly_t, now) * 1e-9f, 0.1f) : 0.0f;
    g_fly_t = now;
    const uint32_t btn = *(const uint32_t *)d;
    const bool l3 = (btn & MB_L3) != 0;
    if (l3 && !g_fly_l3 && !g_menu_open)
    {
        g_fly_fast = !g_fly_fast;
        dlog(VIVR_DIR "ps5-worker.txt", "fly: %s\n", g_fly_fast ? "fast" : "normal speed");
    }
    g_fly_l3 = l3;
    float sx = 0.0f, sy = 0.0f, up = 0.0f, tx = 0.0f;
    if (!g_menu_open)
    { /* stick x right, y down, 0x80 centred */
        sx = ((float)d[4] - 128.0f) * (1.0f / 127.0f), sy = (128.0f - (float)d[5]) * (1.0f / 127.0f);
        const float m = sqrtf(sx * sx + sy * sy);
        const float k = m > FLY_DEAD ? fminf((m - FLY_DEAD) / (1.0f - FLY_DEAD), 1.0f) / m : 0.0f;
        sx *= k, sy *= k;
        up = ((btn & MB_R1) ? 1.0f : 0.0f) - ((btn & MB_L1) ? 1.0f : 0.0f);
        tx = ((float)d[6] - 128.0f) * (1.0f / 127.0f);
        tx = fabsf(tx) > FLY_DEAD ? copysignf(fminf((fabsf(tx) - FLY_DEAD) / (1.0f - FLY_DEAD), 1.0f), tx) : 0.0f;
    }
    g_fly_turn = -tx * FLY_TURN_DEG; /* right = clockwise from above */
#if G6_VR
    g_vr_fly_turn = g_fly_turn * (3.14159265f / 180.0f); /* the camera turns with the body (vr.inc vr_look_hook) */
#endif
    const float *const f = (const float *)(uintptr_t)(GAME_BASE + FLY_VA_CAMERA + 0x10);
    const float h = sqrtf(f[0] * f[0] + f[1] * f[1]);
    const float rx = h > 1e-3f ? f[1] / h : 0.0f, ry = h > 1e-3f ? -f[0] / h : 0.0f; /* level, to the right (z up) */
    const float sp = FLY_SPEED * (g_fly_fast ? FLY_FAST : 1.0f), cl = FLY_CLIMB * (g_fly_fast ? FLY_FAST : 1.0f);
    const float want[3] = {(f[0] * sy + rx * sx) * sp, (f[1] * sy + ry * sx) * sp, f[2] * sy * sp + up * cl};
    const float e = fminf(dt * FLY_EASE, 1.0f);
    for (int i = 0; i < 3; i++)
        g_fly_cur[i] += (want[i] - g_fly_cur[i]) * e;
    g_fly_v[0] = g_fly_cur[0], g_fly_v[1] = g_fly_cur[1];
    g_fly_v[2] = g_fly_cur[2] + (mode == 1 ? FLY_HOVER_LIFT : 0.0f); /* NO CLIP: no gravity to hold up */
    g_fly_hold = fabsf(g_fly_cur[2]) < 0.3f;
    g_fly_on = true;
    g_fly_no_fall = 1;
    if (ms - g_fly_log_ms >= 5000u)
    { /* the tick at work: its frames, the speed, the height; VR: the head's swing the camera hold took out */
        const float s = sqrtf(g_fly_cur[0] * g_fly_cur[0] + g_fly_cur[1] * g_fly_cur[1] + g_fly_cur[2] * g_fly_cur[2]);
#if G6_VR
        const float held = g_vr_fly_cam_dev * 100.0f, jump = g_vr_fly_cam_jump;
        const uint32_t skips = g_vr_fly_cam_skips, restarts = g_vr_fly_cam_restarts;
        const uint32_t rag = g_vr_fly_rag_frames, rag3 = g_vr_fly_rag3;
        g_vr_fly_cam_dev = g_vr_fly_cam_jump = 0.0f, g_vr_fly_cam_skips = g_vr_fly_cam_restarts = 0;
        g_vr_fly_rag_frames = g_vr_fly_rag3 = 0;
#else
        const float held = 0.0f, jump = 0.0f;
        const uint32_t skips = 0, restarts = 0, rag = 0, rag3 = 0;
#endif
        const uint32_t kept = g_fly_falls_kept;
        dlog(VIVR_DIR "ps5-worker.txt",
             "fly: %u game frames in %u ms, %.1f m/s%s, height %.1f m, %u lifted, head swing held %.0f cm (jumps to "
             "%.1f m: %u camera calls left alone, %u restarts), ragdoll %u frames (%u to third person), %u falls kept "
             "from the ragdoll\n",
             g_fly_frames - g_fly_log_frames, ms - g_fly_log_ms, (double)s, g_fly_fast ? " (fast)" : "", (double)z,
             g_fly_lifts - g_fly_log_lifts, (double)held, (double)jump, skips, restarts, rag, rag3, kept - g_fly_log_falls);
        g_fly_log_ms = ms, g_fly_log_frames = g_fly_frames, g_fly_log_lifts = g_fly_lifts, g_fly_log_falls = kept;
    }
    return true;
}

/* ---- the game's scePadReadState, through us ---- */
typedef int32_t (*pad_read_fn)(int32_t, void *);
static uint64_t g_mbtn_seen[31]; /* each button: the last read it was down at */
/* the disclaimer (README "Disclaimer"; owner 2026-12-05: "disclaimer on first launch"): the menu opens on its page
 * until it is accepted - /data/vivr/ps5-fg-disclaimer-ok */
static int menu_first_page(void)
{
    return flag_on("disclaimer-ok") ? 0 : MD_DISC_PAGE;
}
static void menu_input(uint32_t b, uint64_t now)
{
    /* a press: down now and not down at any read in the last 50 ms (an empty read in between is not a release) */
    uint32_t pressed = 0, recent = 0;
    for (int i = 0; i < 31; i++)
    {
        const uint32_t bit = 1u << i;
        const uint64_t seen = g_mbtn_seen[i];
        const bool was = seen && seen <= now && TSC_NS(seen, now) < 50000000ull;
        if (b & bit)
        {
            if (!was)
                pressed |= bit;
            g_mbtn_seen[i] = now;
            recent |= bit;
        }
        else if (was)
            recent |= bit;
    }
    g_mpad_prev = b;
#if G6_VR
    if (vr_answer_chord(b) && (pressed & vr_chord_keys()))
    {
        if (pressed & MB_TRIANGLE)
            __atomic_add_fetch(&g_vr_recenter_w, 1u, __ATOMIC_RELEASE);
        else
            vr_answer_push((pressed & MB_CROSS) != 0u);
        g_mpad_hold = true; /* a neutral pad until L1 / R1 are let go, as after the menu's shortcut */
        return;
    }
#endif
    const uint64_t last = g_menu_last_show;
    const bool live = last && (now < last || TSC_NS(last, now) < 300000000ull);
    if (!live) /* our loop is not on screen (stopped, or not a layout the menu fits): no menu */
    {
        if (g_menu_open)
            g_menu_open = false, g_menu_change++;
        g_mpad_hold = false;
        return;
    }
    { /* not accepted yet: the menu opens on the disclaimer by itself, once a launch, 5 s after the player is first in
       * the world (past the loading screens; the switch cache has read the file by then). A VR launch also waits for
       * the picture in the headset (owner 2026-12-06: with the headset off it showed on the TV at once), unless VR
       * failed for this session */
        static uint64_t s_world_t = 0;
        static bool s_disc_done = false;
        if (!s_disc_done)
        {
            bool seen = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_PLAYER) != 0;
#if G6_VR
            if (g_hz_vr_launch && !g_vr_output && g_vr_state != VR_FAILED)
                seen = false;
#endif
            if (flag_on("disclaimer-ok"))
                s_disc_done = true;
            else if (!seen)
                s_world_t = 0;
            else if (!s_world_t)
                s_world_t = now;
            else if (TSC_NS(s_world_t, now) >= 5000000000ull)
            {
                s_disc_done = true;
                if (!g_menu_open)
                {
                    g_menu_open = true;
                    g_menu_page = MD_DISC_PAGE, g_menu_sel = 0;
                    g_menu_opens++;
                    g_menu_change++;
                }
            }
        }
    }
    /* the shortcut: the press that completes L1 + R1 + touchpad toggles the menu */
    if ((b & MENU_COMBO) == MENU_COMBO && (pressed & MENU_COMBO))
    {
        g_menu_open = !g_menu_open;
        if (g_menu_open)
        {
            g_menu_page = menu_first_page(), g_menu_sel = 0;
            g_menu_opens++;
        }
        g_menu_change++;
        g_mpad_hold = true;
        return;
    }
    /* the menu by holding the touchpad alone (owner 2026-12-11: L1 of the chord draws the gun, and people and police
     * react) - the game never sees that press (menu_pad_hook) */
    static uint64_t s_tph = 0;
    if ((b & MB_TOUCHPAD) && !(b & (MB_L1 | MB_R1)))
    {
        if (!s_tph)
            s_tph = now;
        if (!g_menu_tp_used && TSC_NS(s_tph, now) >= MENU_TP_HOLD_NS)
        {
            g_menu_tp_used = true;
            g_menu_open = !g_menu_open;
            if (g_menu_open)
            {
                g_menu_page = menu_first_page(), g_menu_sel = 0;
                g_menu_opens++;
            }
            g_menu_change++;
            g_mpad_hold = true;
            return;
        }
    }
    else
        s_tph = 0;
    if (g_mpad_hold && !(recent & MENU_COMBO))
        g_mpad_hold = false;
    if (!g_menu_open || g_mpad_hold)
        return;
    uint32_t nav = pressed;
    if (b & (MB_UP | MB_DOWN)) /* held up / down repeats */
    {
        if (pressed & (MB_UP | MB_DOWN))
            g_mpad_repeat_t = now + NS_TO_TSC(350000000ull);
        else if (now >= g_mpad_repeat_t)
        {
            nav |= b & (MB_UP | MB_DOWN);
            g_mpad_repeat_t = now + NS_TO_TSC(120000000ull);
        }
    }
    const int page = g_menu_page >= 0 && g_menu_page < MD_PAGES ? g_menu_page : 0;
    int count = 0;
    const md_item *items = md_page_items(page, &count);
    if (count < 1)
        return;
    if (g_menu_sel >= count) /* the rows of a page can change (the generator, HDR, page 3's list) */
        g_menu_sel = count - 1;
    if (nav & MB_UP)
        g_menu_sel = (g_menu_sel + count - 1) % count, g_menu_change++;
    if (nav & MB_DOWN)
        g_menu_sel = (g_menu_sel + 1) % count, g_menu_change++;
    const int s = g_menu_sel;
    auto go_to = [](int p, int row) {
        g_menu_page = p, g_menu_sel = row > 0 ? row : 0;
        g_menu_change++;
    };
    if (pressed & MB_CIRCLE) /* back a page, or close */
    {
        if (page == MD_XML_PAGE)
            go_to(2, md_row_of(2, IT_XML));
        else if (page == 12) /* Pro settings: from VR graphics */
            go_to(11, md_row_of(11, IT_VRPROSET));
        else if (page == 11) /* VR graphics: from the main page in the headset, from VR settings without it */
            md_row_of(0, IT_GFX) >= 0 ? go_to(0, md_row_of(0, IT_GFX)) : go_to(10, md_row_of(10, IT_VRGFX));
        else if (page == 10) /* VR settings: from the main page in the headset, from game patches without it */
            md_row_of(0, IT_VRPATCHES) >= 0 ? go_to(0, md_row_of(0, IT_VRPATCHES))
                                            : go_to(2, md_row_of(2, IT_VRPATCHES));
        else if (page == 9)
            go_to(5, md_row_of(5, IT_VRMORE));
        else if (page == MD_GAPS_PAGE)
            go_to(5, md_row_of(5, IT_VRGAPSPG));
        else if (page == 8)
            go_to(0, md_row_of(0, IT_SPAWN));
        else if (page == 7) /* Graphics (the TV's): from game patches */
            go_to(2, md_row_of(2, IT_GFX));
        else if (page == 6)
            go_to(0, md_row_of(0, IT_VREYES));
        else if (page == MD_AIM_PAGE)
            go_to(0, md_row_of(0, IT_VRAIMPG));
        else if (page == MD_PERIPH_PAGE) /* from the main page in the headset, from game patches without it */
            md_row_of(0, IT_PERIPH) >= 0 ? go_to(0, md_row_of(0, IT_PERIPH)) : go_to(2, md_row_of(2, IT_PERIPH));
        else if (page == 5)
            go_to(0, md_row_of(0, IT_VR3D));
        else if (page == 4)
            go_to(0, md_row_of(0, IT_VRPIC));
        else if (page == 2)
            go_to(0, md_row_of(0, IT_PATCHES));
        else if (page == 1)
            go_to(0, md_row_of(0, IT_TUNING));
        else
            g_menu_open = false, g_menu_change++;
        return;
    }
    if (page == MD_XML_PAGE) /* your XML patches */
    {
        mx_pad(s, pressed);
        return;
    }
    const int id = g_md_rowid[page][s];
    if (!items[s].nvals) /* the action rows */
    {
        const bool go = (pressed & (MB_CROSS | MB_RIGHT)) != 0;
        if (id == IT_TUNING && go)
            go_to(1, 0);
        else if (id == IT_PATCHES && go)
            go_to(2, 0);
        else if (id == IT_GFX && go) /* in the headset (on the main page): VR graphics */
            go_to(page == 0 ? 11 : 7, 0);
        else if (id == IT_VRGFX && go)
            go_to(11, 0);
        else if (id == IT_VRPROSET && go)
            go_to(12, 0);
        else if (id == IT_DISCOK && (pressed & MB_CROSS))
        { /* accepted: not shown again; off the headset the main page's first row is VR headset (md_build_pages) */
            flag_set("disclaimer-ok", true);
            go_to(0, 0);
        }
#if G6_VR
        else if (id == IT_VRGRESET && (pressed & MB_CROSS))
        {
            mvr_graphics_reset();
            g_menu_values++;
            menu_refresh();
        }
#endif
        else if (id == IT_VRPIC && go)
            go_to(4, 0);
        else if (id == IT_VR3D && go)
            go_to(5, 0);
        else if (id == IT_VRMORE && go)
            go_to(9, 0);
        else if (id == IT_VRGAPSPG && go)
            go_to(MD_GAPS_PAGE, 0);
        else if (id == IT_VRPATCHES && go)
            go_to(10, 1);
        else if (id == IT_VREYES && go)
            go_to(6, 0);
        else if (id == IT_VRAIMPG && go)
            go_to(MD_AIM_PAGE, 0);
        else if (id == IT_SPAWN && go)
            go_to(8, 0);
        else if (id == IT_PERIPH && go)
            go_to(MD_PERIPH_PAGE, 0);
        else if (id == IT_XML && go)
        {
            g_mx_off = 0;
            mx_build_rows();
            go_to(3, 0);
        }
        else if (id == IT_SAVE && (pressed & MB_CROSS))
            g_mp_save_req++; /* the worker writes the file (menu_poll) */
        return;
    }
    if (id == IT_SPAWNHELI || id == IT_SPAWNPLANE || id == IT_SPAWNCAR || id == IT_SPAWNBIKE)
    { /* left / right pick, Cross makes it */
        const int n = items[s].nvals, cur = g_ival[id] >= 0 && g_ival[id] < n ? g_ival[id] : 0;
        if (pressed & MB_CROSS)
            spawn_start((id == IT_SPAWNHELI    ? SPAWN_HELI
                         : id == IT_SPAWNPLANE ? SPAWN_PLANE
                         : id == IT_SPAWNCAR   ? SPAWN_CAR
                                               : SPAWN_BIKE)[cur],
                        MD_IT[id].vals[cur], now);
        else if (pressed & (MB_LEFT | MB_RIGHT))
        {
            g_ival[id] = (cur + n + ((pressed & MB_RIGHT) ? 1 : -1)) % n;
            g_menu_values++;
            menu_refresh();
        }
        return;
    }
    if (id == IT_VR && !(pressed & MB_CROSS)) /* VR on / off: Cross only, so a stray left / right never turns it off */
        return;
    const int d = (pressed & (MB_RIGHT | MB_CROSS)) ? 1 : (pressed & MB_LEFT) ? -1 : 0;
    if (!d || id < 0 || id >= IT_COUNT)
        return;
    const int n = items[s].nvals, cur = g_ival[id];
    const int next = cur < 0 || cur >= n ? (d > 0 ? 0 : n - 1) : (cur + n + d) % n; /* from OTHER / CUSTOM: an end */
    if (id == IT_PRESET)
        mp_apply(next);
#if G6_VR
    else if (id == IT_VRGPRESET)
        mvr_gpreset_apply(next);
#endif
    else
    {
        g_ival[id] = next;
#if G6_VR
        if (id == IT_VRPUPS)
            mvr_upscaler_picked(next);
#endif
    }
    g_menu_values++;
    menu_refresh();
}
/* this handle's buttons in, all handles' buttons out (those read in the last 0.1 s) */
static uint32_t menu_pad_merge(int32_t handle, uint32_t b, uint64_t now)
{
    mpad_slot *s = nullptr;
    for (int i = 0; i < g_mnpads && !s; i++)
        if (g_mpads[i].handle == handle)
            s = &g_mpads[i];
    if (!s)
    {
        s = &g_mpads[g_mnpads < MPAD_MAX ? g_mnpads++ : MPAD_MAX - 1];
        s->handle = handle, s->reads = 0;
    }
    s->b = b, s->t = now, s->reads++;
    uint32_t all = 0;
    for (int i = 0; i < g_mnpads; i++)
        if (g_mpads[i].t <= now && TSC_NS(g_mpads[i].t, now) < 100000000ull)
            all |= g_mpads[i].b;
    return all;
}
static bool fm_pad(uint32_t buttons, bool menu_open, uint64_t now); /* fmradio.inc */
static int32_t menu_pad_hook(int32_t handle, void *data)
{
    const int32_t rc = ((pad_read_fn)(uintptr_t)g_menu_orig_pad)(handle, data);
    g_menu_pad_calls++;
#if G6_VR
    sense_apply(rc, (uint8_t *)data, g_menu_open); /* sense.inc: the Sense controllers added to the DualSense's data */
#endif
    if (rc != 0 || !data)
        return rc;
    uint8_t *d = (uint8_t *)data;
    if (g_pad_on)
        pad_apply(d); /* padhook.inc: a test tool, off unless /data/vivr/ps5-fg-testpad */
    const uint32_t own = *(const uint32_t *)d;
    while (__atomic_exchange_n(&g_mpad_lock, 1, __ATOMIC_ACQUIRE)) /* in case the game reads from two threads */
        __asm__ volatile("pause");
    const uint64_t now = tsc();
    const uint32_t b = menu_pad_merge(handle, own & 0x7fffffffu, now);
    menu_input(b, now);
    spawn_step(now);
    const bool flying = fly_step(d, now);
#if G6_VR
    { /* comfort (vr.inc vr_cf_measure): a Triangle press, the game's enter-a-vehicle button, a D-pad up press, the
       * phone's, and the fly */
        static uint32_t s_prev_b = 0;
        if ((b & ~s_prev_b & MB_TRIANGLE) && !g_menu_open && !flying)
            g_vr_cf_tri_tsc = now;
        if ((b & ~s_prev_b & MB_UP) && !g_menu_open && !flying)
            g_vr_cf_up_tsc = now;
        s_prev_b = b;
        g_vr_cf_flying = flying;
    }
#endif
#if G6_VR
    const bool chord = vr_answer_chord(b);
#else
    const bool chord = false;
#endif
    const bool fm_open = fm_pad(b, g_menu_open, now); /* the FM radio mod's panel (fmradio.inc) */
#if G6_VR
    const bool fm_mask = fm_open && !g_vr_mode_on; /* TV only: never take the pad from VR gameplay or the VR menu */
#else
    const bool fm_mask = fm_open;
#endif
    const bool mask = g_menu_open || g_mpad_hold || fm_mask || (b & MENU_COMBO) == MENU_COMBO || chord;
    /* THE TOUCHPAD held back from the game while it is down (owner 2026-12-11: opening the menu with the chord opened
     * GTA's map too - a touchpad press that landed a read before L1 + R1 reached the game alone): let go within
     * MENU_TP_HOLD_NS, with no L1 / R1 in the press and the menu not opened by it, it is replayed to the game as a
     * short press (a tap opens the map on its release); held that long it is the menu's (menu_input) */
    static uint64_t s_tp_down = 0, s_tp_tap_until = 0;
    static bool s_tp_chord = false;
    bool tp_hide = false;
    if (b & MB_TOUCHPAD)
    {
        if (!s_tp_down)
            s_tp_down = now, s_tp_chord = false;
        if (b & (MB_L1 | MB_R1))
            s_tp_chord = true;
#if G6_VR
        if (g_sense_tp_cancel) /* sense.inc: the L3 + R3 layer's stick went to the D-pad - not a tap */
            s_tp_chord = true;
#endif
        tp_hide = true;
    }
    else
    {
        if (s_tp_down && !s_tp_chord && !g_menu_tp_used && TSC_NS(s_tp_down, now) < MENU_TP_HOLD_NS)
            s_tp_tap_until = now + NS_TO_TSC(120000000ull);
        s_tp_down = 0;
        g_menu_tp_used = false;
    }
    const bool tp_tap = s_tp_tap_until && now < s_tp_tap_until;
    if (!tp_tap)
        s_tp_tap_until = 0;
#if G6_VR
    /* RECENTRE by holding Options (owner 2026-12-11), with VR on and the menu shut: the game does not see Options
     * while it is held; held VR_RECENTER_HOLD_NS, the view recentres (as L1 + R1 + Triangle); let go sooner, the game
     * gets a short Options press then, so a tap still pauses (a fraction of a second later) */
    static uint64_t s_opt_down = 0, s_opt_tap_until = 0;
    static bool s_opt_fired = false;
    const bool opt_on = g_vr_mode_on && !g_menu_open;
    bool opt_hide = false;
    if (opt_on && (b & MB_OPTIONS))
    {
        if (!s_opt_down)
            s_opt_down = now, s_opt_fired = false;
        if (!s_opt_fired && TSC_NS(s_opt_down, now) >= VR_RECENTER_HOLD_NS)
        {
            __atomic_add_fetch(&g_vr_recenter_w, 1u, __ATOMIC_RELEASE);
            s_opt_fired = true;
        }
        opt_hide = true;
    }
    else
    {
        if (s_opt_down && !s_opt_fired && opt_on)
            s_opt_tap_until = now + NS_TO_TSC(120000000ull);
        s_opt_down = 0;
    }
    const bool opt_tap = s_opt_tap_until && now < s_opt_tap_until;
    if (!opt_tap)
        s_opt_tap_until = 0;
    /* SMOOTH aim (vr.inc vr_late_turn): aiming or firing - L2 or R2 past a quarter - turns the shot matrix with the
     * head, until 0.5 s after */
    if (!g_menu_open && (d[8] > 64u || d[9] > 64u))
        __atomic_store_n(&g_vr_aim_until, now + NS_TO_TSC(500000000ull), __ATOMIC_RELAXED);
    /* the aiming eye (vr.inc VR_AIM_EYE_FLAG): L2 past a quarter, read each pad poll; 100 ms covers the gap to the next */
    if (!g_menu_open && d[8] > 64u)
        __atomic_store_n(&g_vr_ads_until, now + NS_TO_TSC(100000000ull), __ATOMIC_RELAXED);
#endif
    __atomic_store_n(&g_mpad_lock, 0, __ATOMIC_RELEASE);
    if (mask)
    {
        *(uint32_t *)d = own & 0x80000000u; /* no buttons (the top bit is not a button) */
        d[4] = d[5] = d[6] = d[7] = 0x80; /* sticks centred */
        d[8] = d[9] = 0;                  /* triggers released */
        d[52] = 0;                        /* ScePadData.touchData.touchNum: no touches */
        g_menu_masked++;
    }
    else if (flying)
    { /* the fly's controls (fly_step): not the game's */
        *(uint32_t *)d &= ~(MB_L1 | MB_R1 | MB_L3);
        d[4] = d[5] = 0x80; /* the left stick centred */
        d[6] = 0x80;        /* the right stick's turn: fly_tick turns the body */
    }
#if G6_VR
    else if (g_vr_look_on && !g_vr_move_head && *(volatile float *)(uintptr_t)(GAME_BASE + 0xd8269d0ull) < 0.25f)
    { /* look mode: the camera's heading carries the head's yaw, and the game moves along the camera - the left stick
       * turned back by it, so running goes where the body faces (console 2026-12-09: "the movement direction also
       * follows my head"). On foot only: the camera frame's vehicle blend (+0x60 of 0xd826970, VI-Patch's First person
       * FOV reads it: 0.2 on foot, read live 2026-12-09; towards 1 in a vehicle) - in a vehicle the left stick steers.
       * Stick x right, y down, 0x80 centred; the head's yaw + = left */
        const float h = g_vr_look_yaw, c = cosf(h), s = sinf(h);
        const float x = (float)d[4] - 128.0f, u = 128.0f - (float)d[5];
        const float x2 = x * c + u * s, u2 = -x * s + u * c;
        const auto to_byte = [](float v) { return (uint8_t)(v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v + 0.5f); };
        d[4] = to_byte(128.0f + x2);
        d[5] = to_byte(128.0f - u2);
    }
    if (!mask && g_vr_fp_press_until && now < g_vr_fp_press_until) /* vr.inc vr_fp_tick: into first person */
        *(uint32_t *)d |= 0x4u | MB_RIGHT;                           /* R3 + D-pad right */
    if (opt_hide)
        *(uint32_t *)d &= ~MB_OPTIONS;
    else if (opt_tap && !mask)
        *(uint32_t *)d |= MB_OPTIONS;
#endif
    if (!mask && !flying)
    {
        hotas_apply(d, now); /* hotas.inc: the flight stick in a helicopter or a plane */
        wheel_apply(d, now); /* wheel.inc: a steering wheel in any other vehicle */
    }
    if (tp_hide && !mask)
    {
        *(uint32_t *)d &= ~MB_TOUCHPAD;
        d[52] = 0; /* ScePadData.touchData.touchNum: no touches */
    }
    else if (tp_tap && !mask)
        *(uint32_t *)d |= MB_TOUCHPAD;
    return rc;
}

/* ---- the pictures: rendered on the menu thread, blended by the present thread. Two of them, each double-buffered:
 * the menu (while open) and the stats overlay (while switched on). The present thread claims a picture (reading) for
 * the length of one frame copy; the menu thread converts into the other one and then swaps (front). ---- */
struct menu_pic
{
    uint16_t *cv;          /* the canvas (md_render / md_render_stats) */
    uint32_t *col[2];      /* two finished pictures in the display format (md_convert) */
    uint8_t *alpha[2];
    volatile bool hdr[2];  /* the format each was converted to */
    volatile int front;    /* the picture to show (-1: none yet) */
    volatile int reading;  /* the picture the present thread is blending from */
};
static menu_pic g_mpic = {nullptr, {}, {}, {}, -1, -1}; /* the menu */
static menu_pic g_spic = {nullptr, {}, {}, {}, -1, -1}; /* the stats overlay */
static volatile int g_mstat_real = -1, g_mstat_gen = -1; /* fps for the status chips and the overlay; -1 measuring */
static volatile uint32_t g_mstat_seq = 0;
static uint64_t g_mstat_t = 0, g_mstat_real0 = 0, g_mstat_gen0 = 0;
static int g_mthread_rc = -99;
static bool g_malloc_failed = false;
static volatile bool g_mmem_ready = false;
static uint64_t g_mrenders = 0, g_mblends = 0, g_srenders = 0;

/* the present thread: claim the picture on show, then make sure it still is (the menu thread may have swapped) */
static int pic_claim(menu_pic &p)
{
    int f = __atomic_load_n(&p.front, __ATOMIC_SEQ_CST);
    for (;;)
    {
        __atomic_store_n(&p.reading, f, __ATOMIC_SEQ_CST);
        const int f2 = __atomic_load_n(&p.front, __ATOMIC_SEQ_CST);
        if (f2 == f)
            return f;
        f = f2;
    }
}
static void pic_release(menu_pic &p)
{
    __atomic_store_n(&p.reading, -1, __ATOMIC_SEQ_CST);
}
/* the menu thread: the picture that is not on screen, once the present thread is not blending from it */
static int pic_back(menu_pic &p)
{
    const int back = __atomic_load_n(&p.front, __ATOMIC_SEQ_CST) == 0 ? 1 : 0;
    while (__atomic_load_n(&p.reading, __ATOMIC_SEQ_CST) == back)
        usleep(200);
    return back;
}
static void pic_publish(menu_pic &p, int i, bool hdr)
{
    p.hdr[i] = hdr;
    __atomic_store_n(&p.front, i, __ATOMIC_SEQ_CST);
}
static void pic_hide(menu_pic &p)
{
    if (__atomic_load_n(&p.front, __ATOMIC_SEQ_CST) >= 0)
        __atomic_store_n(&p.front, -1, __ATOMIC_SEQ_CST); /* the next showing starts from a fresh picture */
}

#include "fmradio.inc" /* the FM radio mod's overlay and pad (uses menu_pic / pic_* above, md_convert_fm in menu_draw.h) */

#define MENU_CV_BYTES ((size_t)MD_W * MD_H * 8u)
#define MENU_COL_BYTES ((size_t)MD_TILES * MD_TILE_TEXELS * 4u)
#define MENU_ALPHA_BYTES ((size_t)MD_TILES * MD_TILE_TEXELS)
#define STATS_CV_BYTES ((size_t)MS_W * MS_H * 8u)
#define STATS_COL_BYTES ((size_t)MS_TW * MS_TH * MD_TILE_TEXELS * 4u)
#define STATS_ALPHA_BYTES ((size_t)MS_TW * MS_TH * MD_TILE_TEXELS)
#define MENU_MEM_BYTES                                                                                                 \
    (MENU_CV_BYTES + 2u * MENU_COL_BYTES + 2u * MENU_ALPHA_BYTES + STATS_CV_BYTES + 2u * STATS_COL_BYTES +             \
     2u * STATS_ALPHA_BYTES + 64u)
/* both canvases and all four pictures out of one block (every part a multiple of 64 bytes) */
static void menu_carve(void *mem)
{
    uint8_t *p = (uint8_t *)(((uintptr_t)mem + 63u) & ~(uintptr_t)63u);
    g_mpic.cv = (uint16_t *)p, p += MENU_CV_BYTES;
    g_mpic.col[0] = (uint32_t *)p, p += MENU_COL_BYTES;
    g_mpic.col[1] = (uint32_t *)p, p += MENU_COL_BYTES;
    g_mpic.alpha[0] = p, p += MENU_ALPHA_BYTES;
    g_mpic.alpha[1] = p, p += MENU_ALPHA_BYTES;
    g_spic.cv = (uint16_t *)p, p += STATS_CV_BYTES;
    g_spic.col[0] = (uint32_t *)p, p += STATS_COL_BYTES;
    g_spic.col[1] = (uint32_t *)p, p += STATS_COL_BYTES;
    g_spic.alpha[0] = p, p += STATS_ALPHA_BYTES;
    g_spic.alpha[1] = p;
    __atomic_store_n(&g_mmem_ready, true, __ATOMIC_RELEASE); /* last: the menu thread starts from it */
}
/* bring-up (lsfg_test.cpp, its own thread, right after mvfg_init - the allocator is externally synchronized): the
 * memory from the driver's pool, CPU-mapped like LSFG's frame images (which show() reads at full speed) */
static void menu_alloc_vma(VmaAllocator allocator)
{
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = MENU_MEM_BYTES;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    VmaAllocationInfo info = {};
    const VkResult r = allocator ? vmaCreateBuffer(allocator, &bci, &aci, &buffer, &alloc, &info) : VK_ERROR_UNKNOWN;
    if (r == VK_SUCCESS && info.pMappedData)
        menu_carve(info.pMappedData);
    flog(VIVR_DIR "ps5-worker.txt", "menu: %llu KiB from the driver's pool -> %d (mapped %p)\n",
         (unsigned long long)(MENU_MEM_BYTES >> 10), (int)r, info.pMappedData);
}
/* the menu thread, only if bring-up had no memory for it: direct memory */
static bool menu_alloc(void)
{
    void *mem = aligned_alloc(64, MENU_MEM_BYTES);
    if (!mem)
        return false;
    menu_carve(mem);
    return true;
}

/* ---- the stats overlay's sensors: the functions the loader resolved in the game's libkernel (alloc_shared), used
 * the way PrefBar (X1NONs/PrefBar, GPL-3.0) uses them. CPU use = 100 % minus the share of each core's idle thread
 * (SceIdleCpu0..7) in the time between two samples. ---- */
static const alloc_shared *g_menu_ash = nullptr; /* lsfg_test.cpp: the loader's struct */
struct ms_ts
{
    int64_t sec, nsec;
};
struct ms_proc_stats
{
    int32_t lo_data;
    uint32_t td_tid;
    ms_ts user, sys;
};
static_assert(sizeof(ms_proc_stats) == 0x28, "sceKernelGetCpuUsage's entry is 0x28 bytes");
#define MS_MAX_THREADS 3072
static ms_proc_stats g_ms_threads[MS_MAX_THREADS];
static uint32_t g_ms_idle_tid[8];
static unsigned g_ms_idle_mask = 0;
static double g_ms_prev_idle[8];
static uint64_t g_ms_prev_t = 0;
static int g_ms_cpu_pct = -1;
static uint64_t g_ms_samples = 0;

static void stats_cpu_use(const alloc_shared *a, int32_t *rc_out, int32_t *n_out)
{
    int32_t n = MS_MAX_THREADS;
    const int32_t rc = ((int32_t(*)(ms_proc_stats *, int32_t *))a->fn_cpu_usage)(g_ms_threads, &n);
    *rc_out = rc, *n_out = n;
    if (rc != 0 || n <= 0)
        return;
    if (n > MS_MAX_THREADS)
        n = MS_MAX_THREADS;
    if (g_ms_idle_mask != 0xffu && a->fn_thread_name) /* find each core's idle thread (until all 8 are known) */
        for (int i = 0; i < n; i++)
        {
            char name[0x40] = {};
            if (((int32_t(*)(uint32_t, char *))a->fn_thread_name)(g_ms_threads[i].td_tid, name) != 0 ||
                strncmp(name, "SceIdleCpu", 10) != 0 || name[10] < '0' || name[10] > '7' || name[11])
                continue;
            const int core = name[10] - '0';
            if (!(g_ms_idle_mask & (1u << core)))
                g_ms_idle_tid[core] = g_ms_threads[i].td_tid, g_ms_idle_mask |= 1u << core;
        }
    if (!g_ms_idle_mask)
        return;
    const uint64_t now = tsc();
    double idle[8] = {};
    unsigned seen = 0;
    for (int core = 0; core < 8; core++)
        if (g_ms_idle_mask & (1u << core))
            for (int i = 0; i < n; i++)
                if (g_ms_threads[i].td_tid == g_ms_idle_tid[core])
                {
                    const ms_proc_stats &t = g_ms_threads[i];
                    idle[core] = (double)(t.user.sec + t.sys.sec) + (double)(t.user.nsec + t.sys.nsec) / 1e9;
                    seen |= 1u << core;
                    break;
                }
    g_ms_idle_mask = seen; /* a core whose idle thread vanished is looked for again */
    if (g_ms_prev_t)
    {
        const double dt = (double)TSC_NS(g_ms_prev_t, now) / 1e9;
        double busy = 0;
        int cores = 0;
        for (int core = 0; core < 8 && dt > 0.1; core++)
            if (seen & (1u << core))
            {
                double f = (idle[core] - g_ms_prev_idle[core]) / dt;
                f = f < 0 ? 0 : f > 1 ? 1 : f;
                busy += 1.0 - f, cores++;
            }
        if (cores)
            g_ms_cpu_pct = (int)(busy * 100.0 / cores + 0.5);
    }
    for (int core = 0; core < 8; core++)
        g_ms_prev_idle[core] = idle[core];
    g_ms_prev_t = now;
}

/* the readings the auto-launcher writes once a second (native/auto/ps5fg_auto.c): the sensor calls are refused inside
 * the game process (2026-11-30, 13.00: temperatures, clock and power 0x80020002, CPU use 0x8002004e, the fan duty not
 * exported there), and work from a payload process - where PrefBar calls them too */
#define SENSORS_PATH VIVR_DIR "ps5-fg-sensors.txt"
static bool g_ms_inproc_dead = false; /* the in-game calls were all refused: only the launcher's file */
static bool stats_from_file(md_stats_view &v)
{
    const int fd = open(SENSORS_PATH, O_RDONLY);
    if (fd < 0)
        return false;
    char b[256];
    const ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0)
        return false;
    b[n] = 0;
    long t = 0;
    int cc = -1, gc = -1, cp = -1, gm = -1, fp = -1, pw = -1;
    if (sscanf(b, "t=%ld cpu_c=%d gpu_c=%d cpu_pct=%d gpu_mhz=%d fan_pct=%d power_w=%d", &t, &cc, &gc, &cp, &gm, &fp,
               &pw) != 7)
        return false;
    const long now = (long)time(nullptr);
    if (now - t > 3 || t - now > 3)
        return false; /* stale: no launcher sampling (sent without it, or stopped) */
    v.cpu_c = cc, v.gpu_c = gc, v.cpu_pct = cp, v.gpu_mhz = gm, v.fan_pct = fp, v.power_w = pw;
    return true;
}

/* the same calls inside the game (other firmwares may allow them) */
static void stats_inproc(md_stats_view &v, char *why, size_t why_n)
{
    const alloc_shared *a = g_menu_ash;
    int32_t rc_ct = -1, rc_st = -1, rc_fan = -1, rc_use = -1, n_use = 0, rc_clk = -1, rc_pw = -1;
    if (a && a->fn_cpu_temp)
    {
        int t = 0;
        rc_ct = ((int32_t(*)(int *))a->fn_cpu_temp)(&t);
        if (rc_ct == 0 && t > 0 && t < 150)
            v.cpu_c = t;
    }
    if (a && a->fn_soc_temp)
    {
        int t = 0;
        rc_st = ((int32_t(*)(int, int *))a->fn_soc_temp)(0, &t);
        if (rc_st == 0 && t > 0 && t < 150)
            v.gpu_c = t;
    }
    if (a && a->fn_fan_duty)
    {
        uint16_t duty = 0;
        uint64_t chassis = 0;
        rc_fan = ((int32_t(*)(uint16_t *, uint64_t *))a->fn_fan_duty)(&duty, &chassis);
        if (rc_fan == 0 && duty <= 1024u)
            v.fan_pct = (int)(((uint32_t)duty * 100u + 512u) / 1024u); /* Q10 duty, not RPM */
    }
    if (a && a->fn_soc_clock)
    {
        uint32_t dom[32] = {};
        rc_clk = ((int32_t(*)(uint32_t *))a->fn_soc_clock)(dom);
        if (rc_clk == 0 && dom[20] >= 100u && dom[20] <= 5000u)
            v.gpu_mhz = (int)dom[20];
    }
    if (a && a->fn_soc_power)
    {
        uint32_t raw[28] = {};
        rc_pw = ((int32_t(*)(uint32_t *))a->fn_soc_power)(raw);
        uint64_t mw = 0;
        for (int lane = 0; lane < 8; lane++)
            mw += raw[lane * 3];
        if (rc_pw == 0 && mw > 0 && mw < 1000000u)
            v.power_w = (int)(mw / 1000u);
    }
    if (a && a->fn_cpu_usage)
        stats_cpu_use(a, &rc_use, &n_use);
    v.cpu_pct = g_ms_cpu_pct;
    if (rc_ct != 0 && rc_st != 0 && rc_fan != 0 && rc_use != 0 && rc_clk != 0 && rc_pw != 0)
        g_ms_inproc_dead = true;
    snprintf(why, why_n,
             "in the game: cpu temp rc %#x | soc temp rc %#x | fan rc %#x | cpu usage rc %#x n %d idle cores %#x | soc "
             "clock rc %#x | power rc %#x",
             (unsigned)rc_ct, (unsigned)rc_st, (unsigned)rc_fan, (unsigned)rc_use, n_use, g_ms_idle_mask,
             (unsigned)rc_clk, (unsigned)rc_pw);
}

static void stats_sample(md_stats_view &v)
{
    v.real_fps = g_mstat_real;
    v.total_fps = g_mstat_real >= 0 && g_mstat_gen >= 0 ? g_mstat_real + g_mstat_gen : -1;
    v.cpu_c = v.gpu_c = v.cpu_pct = v.gpu_mhz = v.fan_pct = v.power_w = -1;
    char why[256] = "from the auto-launcher's readings";
    if (!stats_from_file(v))
    {
        if (!g_ms_inproc_dead)
            stats_inproc(v, why, sizeof(why));
        else
            snprintf(why, sizeof(why), "no readings: the game process may not read the sensors, and no auto-launcher "
                                       "is writing %s", SENSORS_PATH);
    }
    if (++g_ms_samples == 3 || g_ms_samples % 600 == 0) /* at the start, then every ~10 min */
        flog(VIVR_DIR "ps5-worker.txt", "stats: cpu %d C %d %% | gpu %d C %d MHz | fan %d %% | power %d W (%s)\n", v.cpu_c,
             v.cpu_pct, v.gpu_c, v.gpu_mhz, v.fan_pct, v.power_w, why);
}

static void *menu_thread(void *arg)
{
    (void)arg;
    uint32_t drawn_change = 0, drawn_stat = 0, s_drawn_stat = 0;
    int drawn_hdr = -1, s_drawn_hdr = -1, drawn_hotas = -1, drawn_pssr = -1;
    uint64_t s_drawn_t = 0;
    for (;;)
    {
        fm_update(menu_hdr_now()); /* the FM radio mod's picture, converted when it changes - every pass, even with our
                                    * menu and the overlay shut, so the radio shows on its own (fmradio.inc) */
        const bool open = g_menu_open, stats = menu_stats_on();
#if G6_VR
        /* in the headset too, as a panel in both eyes (vr.inc vr_panel_show), while it shows our pairs */
        const bool vr_panel = open && vr_panel_wanted();
        if (!vr_panel)
            vr_panel_hide();
#else
        const bool vr_panel = false;
#endif
        if (!open)
            pic_hide(g_mpic), drawn_hdr = -1;
        if (!stats)
            pic_hide(g_spic), s_drawn_hdr = -1;
        if (!open && !stats)
        {
            usleep(20000);
            continue;
        }
        if (!__atomic_load_n(&g_mmem_ready, __ATOMIC_ACQUIRE))
        {
            const bool first = !g_malloc_failed;
            const bool ok = first && menu_alloc();
            if (first) /* one line, not one per opening */
                flog(VIVR_DIR "ps5-worker.txt", "menu: picture buffers %s\n",
                     ok ? "from direct memory" : "NOT allocated (no pool memory at bring-up, no direct memory): menu off");
            if (!ok)
            {
                g_malloc_failed = true;
                if (g_menu_open)
                    g_menu_open = false, g_menu_change++;
                usleep(20000);
                continue;
            }
        }
        const bool hdr = menu_hdr_now();
        /* the stats overlay: once a second (new fps, new readings), or when the format changes */
        const uint32_t st = g_mstat_seq;
        const uint64_t now = tsc();
        if (stats && (__atomic_load_n(&g_spic.front, __ATOMIC_SEQ_CST) < 0 || st != s_drawn_stat ||
                      (int)hdr != s_drawn_hdr || TSC_NS(s_drawn_t, now) >= 1000000000ull))
        {
            md_stats_view sv = {};
            stats_sample(sv);
            md_render_stats(g_spic.cv, sv);
            const int back = pic_back(g_spic);
            md_convert(g_spic.cv, g_spic.col[back], g_spic.alpha[back], hdr, MS_W, MS_H);
            pic_publish(g_spic, back, hdr);
            s_drawn_stat = st, s_drawn_hdr = hdr, s_drawn_t = now;
            g_srenders++;
        }
        /* the menu: when something on it changed */
        const uint32_t ch = g_menu_change;
#if G6_VR
        const int pssr = g_vr_pssr_now; /* the header's PSSR chip follows a live switch */
#else
        const int pssr = 0;
#endif
        if (open && (__atomic_load_n(&g_mpic.front, __ATOMIC_SEQ_CST) < 0 || ch != drawn_change || st != drawn_stat ||
                     (int)hdr != drawn_hdr || (int)(g_hotas_present | g_wheel_present << 1) != drawn_hotas ||
                     pssr != drawn_pssr ||
                     (vr_panel && !vr_panel_shown())))
        {
            md_view v = {};
            v.page = g_menu_page >= 0 && g_menu_page < MD_PAGES ? g_menu_page : 0;
            v.sel = g_menu_sel;
            int count = 0;
            (void)md_page_items(v.page, &count);
            for (int i = 0; i < count && i < MD_MAX_ITEMS; i++)
            {
                const int id = v.page != MD_XML_PAGE ? g_md_rowid[v.page][i] : -1;
                v.vals[i] = v.page == MD_XML_PAGE ? mx_row_val(i) : id >= 0 && id < IT_COUNT ? g_ival[id] : 0;
            }
            v.real_fps = g_mstat_real, v.gen_fps = g_mstat_gen;
            v.pro = g_menu_model == 2;
            v.pssr = pssr;
            v.vr = vr_panel;
            v.hotas = g_hotas_present;
            v.wheel = g_wheel_present;
            v.hotas_name = g_hotas_name;
            v.wheel_name = g_wheel_name;
            const uint64_t t0 = tsc();
            md_render(g_mpic.cv, v);
#if G6_VR
            if (vr_panel)
                vr_panel_show(g_mpic.cv, MD_W, MD_H);
#endif
            const uint64_t t1 = tsc();
            const int back = pic_back(g_mpic);
            md_convert(g_mpic.cv, g_mpic.col[back], g_mpic.alpha[back], hdr);
            pic_publish(g_mpic, back, hdr);
            const uint64_t t2 = tsc();
            drawn_change = ch, drawn_stat = st, drawn_hdr = hdr, drawn_pssr = pssr;
            drawn_hotas = (int)(v.hotas | v.wheel << 1);
            if (g_mrenders++ < 3)
                flog(VIVR_DIR "ps5-worker.txt", "menu: picture %llu (%s): render %llu ms, convert %llu ms\n",
                     (unsigned long long)g_mrenders, hdr ? "HDR" : "SDR",
                     (unsigned long long)(TSC_NS(t0, t1) / 1000000ull), (unsigned long long)(TSC_NS(t1, t2) / 1000000ull));
        }
        usleep(4000);
    }
    return nullptr;
}

/* the present thread (show()): the frame into our display buffer - with the menu and / or the stats overlay
 * blended in */
static void menu_frame_copy(void *dst, const void *src, size_t bytes, bool gpu_src)
{
    if (bytes != MENU_FRAME_BYTES)
    {
        frame_copy(dst, src, bytes, gpu_src);
        return;
    }
    g_menu_last_show = tsc();
    const bool hdr = menu_hdr_now();
    md_layer ly[3];
    int n = 0;
    bool menu_claimed = false, stats_claimed = false, fm_claimed = false;
    if (g_menu_open)
    {
        const int f = pic_claim(g_mpic);
        menu_claimed = true;
        if (f >= 0 && g_mpic.hdr[f] == hdr)
            ly[n++] = md_layer{MD_TX0, MD_TY0, MD_TW, MD_TH, g_mpic.col[f], g_mpic.alpha[f], hdr};
    }
    if (menu_stats_on())
    {
        const int f = pic_claim(g_spic);
        stats_claimed = true;
        if (f >= 0 && g_spic.hdr[f] == hdr)
            ly[n++] = md_layer{MS_TX0, MS_TY0, MS_TW, MS_TH, g_spic.col[f], g_spic.alpha[f], hdr};
    }
    if (fm_shown()) /* the FM radio mod's picture: last, so ours stay on top where they meet (fmradio.inc) */
    {
        const int f = pic_claim(g_fpic);
        fm_claimed = true;
        if (f >= 0 && g_fpic.hdr[f] == hdr)
            ly[n++] = md_layer{g_fm_geo[f][0], g_fm_geo[f][1], g_fm_geo[f][2], g_fm_geo[f][3], g_fpic.col[f],
                               g_fpic.alpha[f], hdr};
    }
    if (!n)
        frame_copy(dst, src, bytes, gpu_src); /* nothing to blend (yet): the next frame has it */
    else
    {
        const uint64_t t0 = tsc();
        if (gpu_src) /* as frame_copy: drop the source's CPU-cached lines first */
        {
            ps5vk_flush_cpu_cache_nofence(src, bytes);
            _mm_mfence();
        }
        const uint64_t t1 = tsc();
        md_copy_frame(dst, src, bytes, ly, n);
        const uint64_t t2 = tsc();
        g_flush_ns += TSC_NS(t0, t1);
        g_ntcopy_ns += TSC_NS(t1, t2);
        g_copies++;
        g_mblends++;
    }
    if (menu_claimed)
        pic_release(g_mpic);
    if (stats_claimed)
        pic_release(g_spic);
    if (fm_claimed)
        pic_release(g_fpic);
}

/* the present thread, every shown frame: real and generated fps, once a second (while the menu or the overlay shows
 * them) */
static void menu_status(uint64_t real_flips, uint64_t gen_shown)
{
    if (!g_menu_open && !menu_stats_on())
    {
        g_mstat_t = 0;
        g_mstat_real = g_mstat_gen = -1;
        return;
    }
    const uint64_t now = tsc();
    if (!g_mstat_t)
    {
        g_mstat_t = now, g_mstat_real0 = real_flips, g_mstat_gen0 = gen_shown;
        return;
    }
    const uint64_t ns = TSC_NS(g_mstat_t, now);
    if (ns < 1000000000ull)
        return;
    const double s = (double)ns / 1e9;
    g_mstat_real = (int)((double)(real_flips - g_mstat_real0) / s + 0.5);
    g_mstat_gen = (int)((double)(gen_shown - g_mstat_gen0) / s + 0.5);
    g_mstat_seq++;
    g_mstat_t = now, g_mstat_real0 = real_flips, g_mstat_gen0 = gen_shown;
}

/* the worker thread, once: hook the pad (the .got is RELRO: lifted for the store, as for SetFlip), start the menu
 * thread */
alignas(0x4000) static uint8_t g_menu_stack[256u * 1024u];
static bool g_menu_facts_hdr = false, g_menu_facts_120 = false;
static void menu_install(void)
{
    const int64_t dms = sceKernelGetDirectMemorySize();
    g_menu_dms_mib = dms >> 20;
    g_menu_model = dms < (INT64_C(8) << 30) ? 0 : dms < (INT64_C(13056) << 20) ? 1 : 2; /* as native/one/patches.inc */
    menu_read_switches();
    g_menu_facts_hdr = menu_hdr_now(), g_menu_facts_120 = menu_screen_120();
    mpad_lock();
    menu_refresh();
    mpad_unlock();
    flog(VIVR_DIR "ps5-worker.txt", "menu: presets for a %s (direct memory %lld MiB), 120 Hz screen %s - shows %s\n",
         g_menu_model == 2 ? "PS5 Pro" : g_menu_model == 1 ? "base PS5" : "console not known",
         (long long)g_menu_dms_mib, g_hz_offered > 0 ? "yes" : g_hz_offered == 0 ? "no" : "not asked yet",
         g_ival[IT_PRESET] < g_mp_n ? g_mp[g_ival[IT_PRESET]].name : "CUSTOM / STOCK");
    /* the script tick (Fly like Superman): fly_tick into the stub's slot. Not checked here: the game's code pages are
     * execute-only (c110's first try read the stub's bytes and crashed the game); the tick's first call
     * (g_fly_tick_seen) says the stub is in. Without the stub nothing calls the slot (our free .bss) */
    *(volatile uint64_t *)(uintptr_t)(GAME_BASE + FLY_VA_TICK_SLOT) = (uint64_t)(uintptr_t)&fly_tick;
    md_init_tiling();
    g_menu_install_t = tsc();
    const uint64_t cur = *(volatile uint64_t *)(uintptr_t)MENU_PAD_GOT;
    if (!cur || (cur >= GAME_BASE && cur < GAME_BASE + 0xe7c8000ull))
    {
        g_menu_hook_rc = 1; /* not a library address: leave it */
    }
    else
    {
        g_menu_orig_pad = cur;
        const uint64_t page = MENU_PAD_GOT & ~0x3fffull;
        if (mprotect((void *)(uintptr_t)page, 0x4000, 0x3) != 0)
            g_menu_hook_rc = 2;
        else
        {
            *(volatile uint64_t *)(uintptr_t)MENU_PAD_GOT = (uint64_t)(uintptr_t)&menu_pad_hook;
            mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
            g_menu_hook_rc = 0;
        }
    }
    vib_install(); /* vib.inc: scePadSetVibration / scePadSetTriggerEffect, on the same .got page */
    if (g_menu_hook_rc == 0)
    {
        pthread_attr_t attr;
        pthread_t th = {};
        if (pthread_attr_init(&attr) == 0)
        {
            if (pthread_attr_setstack(&attr, g_menu_stack, sizeof(g_menu_stack)) == 0)
                g_mthread_rc = pthread_create(&th, &attr, menu_thread, nullptr);
            pthread_attr_destroy(&attr);
        }
    }
    flog(VIVR_DIR "ps5-worker.txt",
         "menu: %s (scePadReadState %#llx, menu thread %d) - hold L1 + R1 and click the touchpad to open it\n",
         g_menu_hook_rc == 0   ? "ready"
         : g_menu_hook_rc == 1 ? "NOT hooked: the pad slot is not a library address"
                               : "NOT hooked: the .got page could not be lifted",
         (unsigned long long)g_menu_orig_pad, g_mthread_rc);
}

/* the worker (poll_live_switches, twice a second): write changed values to the switches; log opening / closing */
static void menu_poll(void)
{
    const bool open = g_menu_open;
    wheel_poll(); /* wheel.inc: its switches (before hotas_poll, which starts the reader they share) */
    hotas_poll(); /* hotas.inc: the flight stick's reader thread, its off switch */
    vib_poll(); /* vib.inc: the rumble the game asked for, logged while ps5-fg-vib-log is there */
    if (!g_menu_pad_logged && g_menu_install_t && TSC_NS(g_menu_install_t, tsc()) > 20000000000ull)
    {
        g_menu_pad_logged = true; /* one line after 20 s: is the game reading the pad through us? */
        flog(VIVR_DIR "ps5-worker.txt", "menu: %llu pad reads in the first 20 s\n", (unsigned long long)g_menu_pad_calls);
    }
    if (open != g_menu_was_open)
    {
        g_menu_was_open = open;
        /* opened: every row from the switches as they are now (set by hand or another tool since launch), unless a
         * change of the menu's own is still on its way to the switches (that one wins). Before, only the VR rows were
         * re-read, so a save could put a stale TV switch back (upstream 8d4b78c; 2026-12-07: FSR3 set over FTP, then a
         * menu change wrote generator MOTION and turned FSR3 off). menu_read_values re-reads the VR rows too (G6_VR). */
        if (open && g_menu_values == g_menu_values_applied)
        {
            mpad_lock();
            menu_read_values();
            menu_refresh();
            mpad_unlock();
            g_menu_change++;
        }
        /* opened: the PS Patch System's switches as they are now (page 3's rows of its entries), the files read
         * before the pad lock */
        if (open)
        {
            const bool psp = mx_psp_read();
            char launch[160];
            const bool have_launch = menu_read_file(VIVR_DIR "ps5-fg-vr-launch.txt", launch, sizeof(launch)) > 0;
            mpad_lock();
            if (mx_psp_apply(psp) | vrp_status(have_launch ? launch : nullptr))
            {
                mx_build_rows();
                g_menu_change++;
            }
            mpad_unlock();
        }
        char pads[160] = "";
        for (int i = 0, n = 0; i < g_mnpads && n < (int)sizeof(pads) - 40; i++)
            n += snprintf(pads + n, sizeof(pads) - (size_t)n, " %#x:%llu", (unsigned)g_mpads[i].handle,
                          (unsigned long long)g_mpads[i].reads);
        flog(VIVR_DIR "ps5-worker.txt",
             "menu: %s (opens %llu, pad reads %llu, masked %llu, pictures %llu, frames %llu; handle:reads%s)\n",
             open ? "opened" : "closed", (unsigned long long)g_menu_opens, (unsigned long long)g_menu_pad_calls,
             (unsigned long long)g_menu_masked, (unsigned long long)g_mrenders, (unsigned long long)g_mblends, pads);
    }
    /* 120 Hz output switched on from the menu: the call at once, the refresh measured again 2 s later (the generated
     * frames per real one follow it). Back to AUTO: the output stays as it is until the next launch. A VR launch
     * switches nothing (menu_hz_bringup): c110q's first launch had the menu put 120 Hz in at +4.6 s, 4 s before the
     * flip hook's limiter, and the game ran 1.6-1.8x for 10 s */
    if (g_hz_handle >= 0 && (int)menu_hz_wanted() != g_hz_applied)
    {
        g_hz_applied = menu_hz_wanted() ? 1 : 0;
        if (g_hz_applied && g_hz_vr_launch)
            flog(VIVR_DIR "ps5-worker.txt",
                 "120 Hz output (menu): not switched - a VR launch keeps the TV's own refresh until the next launch\n");
        else if (g_hz_applied && menu_hz_apply(g_hz_handle, true, "menu"))
            g_hz_remeasure_t = tsc() + NS_TO_TSC(2000000000ull);
        else if (!g_hz_applied)
            flog(VIVR_DIR "ps5-worker.txt", "120 Hz output: AUTO - the output stays as it is until the next launch\n");
    }
    if (g_hz_remeasure_t && tsc() >= g_hz_remeasure_t)
    {
        /* only when the output had not switched yet: a measurement taken while the game runs is noisy (2026-11-30:
         * 121.01 Hz on a 119.92 Hz screen -> a 40.34 fps limiter against a 39.97 fps cadence = recurring stutter) */
        g_hz_remeasure_t = 0;
        const double hz = g_vblank_ticks ? (double)g_tsc_hz / (double)g_vblank_ticks : 0.0;
        if (hz < 100.0)
            measure_refresh(g_hz_handle); /* logs "refresh: ..." */
        else
            flog(VIVR_DIR "ps5-worker.txt", "refresh: already %.2f Hz - kept, not measured again\n", hz);
    }
    /* the presets follow the output (HDR on / off, the screen's 120 Hz found), and a preset saved */
    const bool hdr = menu_hdr_now(), s120 = menu_screen_120();
    const uint32_t save = g_mp_save_req;
    if (hdr != g_menu_facts_hdr || s120 != g_menu_facts_120 || save != g_mp_save_done)
    {
        if (save != g_mp_save_done)
            g_mp_save_done = save, mp_save();
        g_menu_facts_hdr = hdr, g_menu_facts_120 = s120;
        mpad_lock();
        menu_refresh();
        mpad_unlock();
    }
    const uint32_t v = g_menu_values;
    if (v == g_menu_values_applied)
        return;
    g_menu_values_applied = v;
    menu_write_switches();
    const int pr = g_ival[IT_PRESET];
    flog(VIVR_DIR "ps5-worker.txt",
         "menu: switches written (preset %s | mode %d generator %d sharpness %d color %d | hud %d scenes %d guard %d "
         "flow %d lsfghdr %d | overlay %d noblur %d skipintro %d res %d drawdist %d prolook %d | your XML patches on %d "
         "of %d)\n",
         pr >= 0 && pr < g_mp_n ? g_mp[pr].name : "CUSTOM / STOCK", g_ival[IT_MODE], g_ival[IT_GEN], g_ival[IT_RCAS],
         g_ival[IT_COLOR], g_ival[IT_HUD], g_ival[IT_SCENE], g_ival[IT_GUARD], g_ival[IT_FLOW], g_ival[IT_LSFGHDR],
         g_ival[IT_OVERLAY], g_ival[IT_BLUR], g_ival[IT_SKIPINTRO], g_ival[IT_RES], g_ival[IT_DRAWDIST],
         g_ival[IT_PROLOOK], mx_count_on(), g_mx_n);
}
