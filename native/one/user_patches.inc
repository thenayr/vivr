/* user_patches.inc (included by patches.inc) - the players' own patches, in the PS Patch System's XML format
 * (xml_patches.h), applied by this payload at launch together with the built-in ones, so the PS Patch System is not
 * needed for them either.
 *   Where:   /data/user/patches/xml_prospero/PPSA38500.xml (the PS Patch System's own file, so patches people already
 *            have show up) and every *.xml in /data/vivr/ps5-fg-patches/.
 *   Menu:    this payload lists every entry it found in /data/vivr/ps5-fg-xml-list.txt; the in-game menu's
 *            "Overlay & patches" > "Your XML patches" page shows that list and switches an entry on with
 *            /data/vivr/ps5-fg-xml-<id> (applied at the next launch). The id is a hash of the entry's name and lines, so
 *            an edited entry is a new one and starts switched off.
 *   Safety:  an XML line carries no original bytes, so nothing here can tell a wrong address from a right one. So:
 *            - only entries for this build (AppVer 01.002.001, AppElf eboot.bin), and only when the game's code is
 *              that build's (the fingerprint regions other than the PSSR check match);
 *            - an entry is written whole or not at all: every line is checked first - inside the eboot, readable,
 *              not on one of frame generation's own sites (hook stubs, GOT and vtable slots, the code cave, the
 *              upscaler code the motion vectors come from, the shared data), not on a built-in patch applied at this
 *              launch, not on another of the player's entries - unless it writes the bytes already there;
 *            - every line is logged with the bytes it replaced. */
#include <dirent.h>

#include "xml_patches.h"

#define UP_APPVER "01.002.001" /* the build every address here is for (game_patches.h, fingerprint.h) */
/* the paths: overridable for the host test (tests/user_patches_test.c) */
#ifndef UP_PSP_XML
#define UP_PSP_XML "/data/user/patches/xml_prospero/" TITLE_ID ".xml"
#endif
#ifndef UP_DIR
#define UP_DIR VIVR_DIR "ps5-fg-patches"
#endif
#ifndef UP_LIST
#define UP_LIST VIVR_DIR "ps5-fg-xml-list.txt"
#endif
#ifndef UP_FLAG_PREFIX
#define UP_FLAG_PREFIX VIVR_DIR "ps5-fg-xml-" /* + the entry's id: switched on (the menu writes it) */
#endif
#define UP_MAX_FILES 16
#define UP_MAX_BYTES (1u << 20) /* one file */
#define UP_MAX 96               /* entries kept (64 until 2026-12-08: VIVR's own XML alone has 52 entries) */
#define UP_MAX_RANGES 512       /* lines of the player's entries written at one launch */

/* UP_PSP: switched on in the PS Patch System (its own switches file): it writes the entry, this payload does not */
enum { UP_NA, UP_OFF, UP_WANT, UP_APPLIED, UP_ALREADY, UP_SKIPPED, UP_PSP };
struct up_ent {
    struct xp_entry e;
    int file, state;
    uint32_t psp; /* its switch in the PS Patch System (up_psp_hash); 0: not in its file, or not matched to this build */
    char why[XP_WHY_MAX + 48];
};
static struct {
    char name[96];
    char *buf;
    size_t len;
} up_files[UP_MAX_FILES];
static int up_nfiles, up_n, up_want;
static int up_dropped;     /* entries left out at this launch: the list was full (UP_MAX) */
static int up_dropped_psp; /* of those, the PS Patch System's file's (it alone fills the list: it is read first) */
static uint32_t up_dropped_ids[256]; /* their ids: one entry in two files is counted once */
static int up_ndropped_ids;
static struct up_ent up_ents[UP_MAX];

/* frame generation's own sites in the game (VA): an XML line may not change them */
static const struct {
    uint32_t va, len;
    const char *what;
} UP_KEEP[] = {
    {0x8f678e0u, 0x10u, "frame generation's display-buffer hook (m2inj)"},
    {0xa3eaa28u, 8u, "frame generation's display-buffer hook (m2inj)"},
    {0x8f69210u, 0x10u, "frame generation's flip hook (m3b3c)"},
    {0xa3eb6c0u, 8u, "frame generation's flip hook (m3b3c)"},
    {0xa3ea780u, 8u, "the menu's controller hook (menu.inc)"},
    {0x8f67550u, 0x10u, "the PSSR check (frame generation sets it)"},
    {0xa3ea860u, 8u, "the PSSR check (frame generation sets it)"},
    /* v0.6: no longer the code cave - frame generation's own code goes around the entries written here (cave.inc) */
    {VA_APPLY_SLOT, 8u, "the upscaler hook (mvview)"},
    {VA_APPLY_SLOT_PSSR, 8u, "the upscaler hook (mvview)"},
    {0x2afbfc0u, 0x100u, "the upscaler the motion vectors come from"},
    {0x62e8200u, 0xe00u, "the upscaler the motion vectors come from"},
    {0x62eae60u, 0x800u, "the upscaler the motion vectors come from"},
    {0xa3eb360u, 0x10u, "the early snapshot's hooks on the PSSR library (mvfg.inc)"},
    {0xe7c5500u, VA_EBOOT_END - 0xe7c5500u, "frame generation's shared data"},
};
static int up_overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
    return a < b + blen && b < a + alen;
}

/* the game's code is the build these addresses are for: every fingerprint region but the PSSR check (which the PSSR
 * switch, a backport or the PS Patch System change). The host test has no game code: it sets up_test_gate instead. */
#ifdef UP_HOST_TEST
static int up_test_gate = 1;
static int up_game_is_ours(pid_t pid, uintptr_t base, char *why, size_t cap) {
    (void)pid, (void)base;
    if (!up_test_gate)
        snprintf(why, cap, "the game's code is not " UP_APPVER "'s (host test)");
    return up_test_gate;
}
#else
static int up_game_is_ours(pid_t pid, uintptr_t base, char *why, size_t cap) {
    static uint8_t buf[0x1000];
    for (size_t r = 0; r < sizeof(FP_REGIONS) / sizeof(FP_REGIONS[0]); r++) {
        if (FP_REGIONS[r].va == 0x8f67550u)
            continue;
        const uint32_t n = FP_REGIONS[r].len;
        if (n > sizeof(buf) || rd(pid, base + FP_REGIONS[r].va, buf, n) != 0) {
            snprintf(why, cap, "the game's code at %#x cannot be read", FP_REGIONS[r].va);
            return 0;
        }
        uint64_t h = 0xcbf29ce484222325ull;
        for (uint32_t i = 0; i < n; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
        if (h != FP_REGION_FNV[r]) {
            snprintf(why, cap, "the game's code is not " UP_APPVER "'s (it differs at %#x)", FP_REGIONS[r].va);
            return 0;
        }
    }
    return 1;
}
#endif

/* v0.6 TEST 3: entries known to crash the game with frame generation are unavailable by default. The Weather fix
 * (every variant seen: the PS Patch System's 440-byte one and VI-Patch's 506-byte one at 0x0936a400, #131's moved
 * copy) hooks the game at 0x0191bf25; once frame generation stopped refusing it (TEST 2's code area), the game crashed
 * while loading on two consoles - the owner's Pro 13.00 and a base slim 13.60 - with the fault at the Weather fix's own
 * first instruction (klog rip 0x936a400). /data/vivr/ps5-fg-allow-weather-fix lets it run anyway (for testing it). */
#ifndef UP_ALLOW_WEATHER
#define UP_ALLOW_WEATHER VIVR_DIR "ps5-fg-allow-weather-fix"
#endif
#define UP_WEATHER_HOOK 0x0191bf25u /* XML address of its hook site (a 7-byte cmp turned into a jmp) */
#define UP_CRASH_WHY "crashes the game with frame generation" /* the menu: "Cannot be used: ..." fits one line */
static int up_known_crash(const char *b, const struct xp_entry *e) {
    struct stat st;
    if (stat(UP_ALLOW_WEATHER, &st) == 0)
        return 0;
    static struct xp_line l;
    size_t pos = e->body;
    char lwhy[XP_WHY_MAX];
    while (xp_entry_line(e, b, &pos, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
        if (up_overlaps(l.addr, l.len, UP_WEATHER_HOOK, 7u))
            return 1;
    return 0;
}

/* The PS Patch System writes the entries switched on in its own page (its file, UP_PSP_XML, and its switches,
 * UP_PSP_SETTINGS) into the game after our launch hook is in. Its code entries (VI-Patch's First person, Weather cycle,
 * FOV, Prone, No clothing, ...) use the same text padding as ours, so frame generation's code must keep clear of them
 * too: written over the launch hook, the game ends before it registers its display buffers (console 2026-12-08, the
 * Weather cycle at 0x8f6a000..0x8f6a3f5, twice). Its switch is a hash of the entry (patch-server calc_hash): FNV-1a
 * (signed chars, its stringid.h) of the folder, the file, the entry's Name, Title, AppElf and the AppVer item that
 * matched the game, XOR'ed; an entry not in its switches file is off. */
#ifndef UP_PSP_SETTINGS
#define UP_PSP_SETTINGS "/data/user/patches/xml_prospero/!_settings.xml"
#endif
static uint32_t up_sid(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = 16777619u * (h ^ (uint32_t)(int32_t)(signed char)*s);
    return h;
}
/* the AppVer item the PS Patch System matches this build by (UP_APPVER or "mask", the first in the list), or 0 */
static int up_psp_ver(const char *appver, char *out, size_t cap) {
    for (const char *s = appver; *s;) {
        const char *e = s;
        while (*e && *e != ',')
            e++;
        const char *a = s, *b = e;
        while (a < b && (*a == ' ' || *a == '\t'))
            a++;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t'))
            b--;
        const size_t n = (size_t)(b - a);
        if (n < cap && ((n == strlen(UP_APPVER) && !memcmp(a, UP_APPVER, n)) || (n == 4 && !memcmp(a, "mask", 4)))) {
            memcpy(out, a, n);
            out[n] = 0;
            return 1;
        }
        s = *e ? e + 1 : e;
    }
    return 0;
}
/* the PS Patch System's switches file, whole (a static buffer), or NULL when there is none */
static const char *up_psp_switches(void) {
    static char sw[64 * 1024];
    const int fd = open(UP_PSP_SETTINGS, O_RDONLY);
    if (fd < 0)
        return NULL;
    const ssize_t got = read(fd, sw, sizeof(sw) - 1);
    close(fd);
    if (got <= 0)
        return NULL;
    sw[got] = 0;
    return sw;
}
/* entry e of the PS Patch System's file (buf): its switch hash into *out; 0 when the PS Patch System would not match
 * it to this build (another AppElf or version) */
static int up_psp_hash(const char *buf, const struct xp_entry *e, uint32_t *out) {
    char ver[XP_SHORT_MAX], title[XP_NAME_MAX];
    if (e->bad || strcmp(e->appelf, "eboot.bin") != 0 || !up_psp_ver(e->appver, ver, sizeof(ver)))
        return 0;
    const char *t = buf + e->body; /* back to its <Metadata ...> tag for the Title */
    while (t > buf && memcmp(t, "<Metadata", 9) != 0)
        t--;
    xp_attr_text(t, buf + e->body, "Title", title, sizeof(title));
    const char *name = strcmp(e->name, "(no name)") ? e->name : "";
    *out = up_sid("xml_prospero") ^ up_sid(TITLE_ID ".xml") ^ up_sid(name) ^ up_sid(title) ^ up_sid(e->appelf) ^
           up_sid(ver);
    return 1;
}
/* switch h on in the switches file sw */
static int up_psp_enabled(const char *sw, uint32_t h) {
    char key[32];
    snprintf(key, sizeof(key), "hash=\"%08x\"", h);
    const char *k = strstr(sw, key), *en = k ? strstr(k, "enabled=\"") : NULL, *close = k ? strchr(k, '>') : NULL;
    return en && !(close && en > close) && en[9] && strchr("tT1yY", en[9]);
}
/* the PS Patch System's own Settings (not its switches file above): "120 Hz forced" (apply_120hz_videoout) puts the
 * game's TV output at 120 Hz from its launch */
#define UP_PSP_GLOBAL "/data/user/patches/!_settings.xml"
static int up_psp_forces_120hz(void) {
    char buf[1024];
    const int fd = open(UP_PSP_GLOBAL, O_RDONLY);
    if (fd < 0)
        return 0;
    const ssize_t got = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (got <= 0)
        return 0;
    buf[got] = 0;
    return strstr(buf, "apply_120hz_videoout=\"1\"") != NULL;
}

static void up_load_file(const char *path, const char *shown) {
    if (up_nfiles >= UP_MAX_FILES) {
        out("your patches: more than %d files, %s not read\n", UP_MAX_FILES, shown);
        return;
    }
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return;
    const off_t size = lseek(fd, 0, SEEK_END);
    if (size <= 0 || (uint64_t)size > UP_MAX_BYTES || lseek(fd, 0, SEEK_SET) != 0) {
        out("your patches: %s is %s - not read\n", shown, size <= 0 ? "empty" : "over 1 MiB");
        close(fd);
        return;
    }
    char *b = (char *)malloc((size_t)size + 1);
    size_t got = 0;
    while (b && got < (size_t)size) {
        const ssize_t r = read(fd, b + got, (size_t)size - got);
        if (r <= 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    if (!b || got != (size_t)size) {
        out("your patches: could not read %s\n", shown);
        free(b);
        return;
    }
    b[got] = 0;
    const int t = xp_title_ok(b, got, TITLE_ID);
    if (t == 0) {
        out("your patches: %s is for other games (no " TITLE_ID " in its TitleID list) - skipped\n", shown);
        free(b);
        return;
    }
    const int f = up_nfiles++;
    snprintf(up_files[f].name, sizeof(up_files[f].name), "%s", shown);
    up_files[f].buf = b, up_files[f].len = got;
    size_t pos = 0;
    int listed = 0, dup = 0;
    const int is_psp = strcmp(shown, "xml_prospero/" TITLE_ID ".xml") == 0;
    const char *sw = is_psp ? up_psp_switches() : NULL;
    struct up_ent *u;
    while (up_n < UP_MAX && (u = &up_ents[up_n], xp_next_entry(b, got, &pos, &u->e))) {
        int seen = 0;
        for (int k = 0; k < up_n && !seen; k++)
            seen = up_ents[k].e.id == u->e.id;
        if (seen) { /* the same entry in two files (the PS Patch System's and ours): once */
            dup++;
            continue;
        }
        u->file = f;
        u->psp = 0;
        uint32_t h;
        if (is_psp && up_psp_hash(b, &u->e, &h))
            u->psp = h;
        const struct xp_entry *e = &u->e;
        char why[sizeof(u->why)] = ""; /* built here, then copied: its parts are in *u too */
        u->state = UP_NA;
        if (e->bad || e->unsupported)
            snprintf(why, sizeof(why), "%s%s", e->unsupported ? "not supported here: " : "", e->why);
        else if (!e->nlines)
            snprintf(why, sizeof(why), "it has no lines");
        else if (e->appver[0] && strcmp(e->appver, UP_APPVER) != 0)
            snprintf(why, sizeof(why), "made for version %s (this is " UP_APPVER ")", e->appver);
        else if (e->appelf[0] && strcasecmp(e->appelf, "eboot.bin") != 0)
            snprintf(why, sizeof(why), "it patches %s, not eboot.bin", e->appelf);
        else if (up_known_crash(b, e))
            snprintf(why, sizeof(why), "%s", UP_CRASH_WHY);
        else if (u->psp && sw && up_psp_enabled(sw, u->psp))
            u->state = UP_PSP;
        else {
            char flag[512];
            struct stat st;
            snprintf(flag, sizeof(flag), "%s%08x", UP_FLAG_PREFIX, e->id);
            u->state = stat(flag, &st) == 0 ? UP_WANT : UP_OFF;
            up_want += u->state == UP_WANT;
        }
        memcpy(u->why, why, sizeof(why));
        up_n++;
        listed++;
    }
    int left = 0; /* the list is full: this file's other entries (not those already listed from another file) */
    if (up_n >= UP_MAX) {
        static struct xp_entry rest;
        while (xp_next_entry(b, got, &pos, &rest)) {
            int seen = 0;
            for (int k = 0; k < up_n && !seen; k++)
                seen = up_ents[k].e.id == rest.id;
            for (int k = 0; k < up_ndropped_ids && !seen; k++)
                seen = up_dropped_ids[k] == rest.id;
            if (seen)
                continue;
            left++;
            if (up_ndropped_ids < (int)(sizeof(up_dropped_ids) / sizeof(up_dropped_ids[0])))
                up_dropped_ids[up_ndropped_ids++] = rest.id;
        }
        up_dropped += left;
        if (is_psp)
            up_dropped_psp += left;
    }
    char full[200] = "";
    if (left)
        snprintf(full, sizeof(full), " - THE LIST IS FULL (%d entries): %d more left out, not shown in the menu%s",
                 UP_MAX, left,
                 is_psp ? " (those switched on in the PS Patch System are still written by it)" : " and never applied");
    out("your patches: %s: %d entr%s%s%s\n", shown, listed, listed == 1 ? "y" : "ies",
        dup ? " (some also in another file, listed once)" : "", full);
}

static int up_cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}
/* the files, read once a launch: the PS Patch System's, then ours in name order */
static void up_load(void) {
    for (int f = 0; f < up_nfiles; f++)
        free(up_files[f].buf);
    up_nfiles = up_n = up_want = up_dropped = up_dropped_psp = up_ndropped_ids = 0;
    up_load_file(UP_PSP_XML, "xml_prospero/" TITLE_ID ".xml");
    static char names[UP_MAX_FILES][64];
    int nn = 0;
    DIR *d = opendir(UP_DIR);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && nn < UP_MAX_FILES) {
            const size_t l = strlen(de->d_name);
            if (l > 4 && l < sizeof(names[0]) && strcasecmp(de->d_name + l - 4, ".xml") == 0)
                memcpy(names[nn++], de->d_name, l + 1);
        }
        closedir(d);
    }
    qsort(names, (size_t)nn, sizeof(names[0]), up_cmp);
    for (int i = 0; i < nn; i++) {
        char p[640], shown[96];
        snprintf(p, sizeof(p), "%s/%s", UP_DIR, names[i]);
        snprintf(shown, sizeof(shown), "ps5-fg-patches/%s", names[i]);
        up_load_file(p, shown);
    }
    if (!up_nfiles)
        out("your patches: none found (put .xml files in %s/)\n", UP_DIR);
    else {
        int psp = 0;
        for (int k = 0; k < up_n; k++)
            psp += up_ents[k].state == UP_PSP;
        out("your patches: %d entr%s in %d file(s), %d switched on here, %d on in the PS Patch System (it writes "
            "those)\n",
            up_n, up_n == 1 ? "y" : "ies", up_nfiles, up_want, psp);
    }
    if (up_dropped) {
        /* ps5-mvfg issue #228: a file past the cap stopped applying with only a log line to say so */
        char msg[200];
        snprintf(msg, sizeof(msg), "VIVR: %d XML patch entries left out - the list holds %d.\n%s", up_dropped, UP_MAX,
                 up_dropped_psp ? "The PS Patch System's " TITLE_ID ".xml alone fills it (it still writes its own "
                                  "entries)."
                                : "Remove .xml files you don't use from ps5-fg-patches.");
        out("your patches: %s\n", msg);
#ifndef UP_HOST_TEST
        notify(msg);
#endif
    }
}

static void up_hex(char *s, size_t cap, const uint8_t *b, uint32_t n) {
    s[0] = 0;
    for (uint32_t i = 0; i < n && i < 8 && 2 * i + 3 <= cap; i++)
        snprintf(s + 2 * i, cap - 2 * i, "%02x", b[i]);
    if (n > 8 && strlen(s) + 4 <= cap)
        strcat(s, "..");
}

/* a line into the game: in pieces of at most 64 bytes (wr() reads each piece back into a 64-byte buffer and refuses
 * anything longer - v0.5 sent whole lines, so every line over 64 bytes failed), then the whole range read back */
#define UP_PIECE 64u
static int up_write(pid_t pid, uintptr_t at, const uint8_t *src, uint32_t n) {
    static uint8_t back[XP_LINE_MAX];
    for (uint32_t off = 0; off < n; off += UP_PIECE)
        if (wr(pid, at + off, src + off, n - off < UP_PIECE ? n - off : UP_PIECE) != 0)
            return -1;
    return n <= sizeof(back) && rd(pid, at, back, n) == 0 && memcmp(back, src, n) == 0 ? 0 : -1;
}

/* what one entry overwrote, so that a failed write puts all of it back (v0.5 left a half-applied entry in place: the
 * jump into a code cave written, the cave's code not - and the game crashed) */
#define UP_UNDO_BYTES (64u * 1024u)
#define UP_UNDO_LINES 256u
static uint8_t up_undo_bytes[UP_UNDO_BYTES];
static struct {
    uint32_t va, len, off;
} up_undo[UP_UNDO_LINES];

/* the entries switched off here whose bytes the game already has (another tool, e.g. the PS Patch System, applied
 * them): logged only, so a log shows which of the player's patches are really active. Reads, never writes. */
static void up_report_present(pid_t pid, uintptr_t base) {
    static struct xp_line l;
    static uint8_t cur[XP_LINE_MAX];
    int present = 0;
    for (int k = 0; k < up_n; k++) {
        struct up_ent *u = &up_ents[k];
        if (u->state != UP_OFF)
            continue;
        const char *b = up_files[u->file].buf;
        char lwhy[XP_WHY_MAX];
        size_t pos = u->e.body;
        int line = 0, same = 0, bad = 0;
        for (int r; (r = xp_next_line(b, u->e.body_end, &pos, &l, lwhy, sizeof(lwhy))) != XP_LINE_NONE; line++) {
            if (r != XP_LINE_OK || l.addr < GP_BASE || l.addr - GP_BASE >= VA_EBOOT_END ||
                l.len > VA_EBOOT_END - (l.addr - GP_BASE) || rd(pid, base + (l.addr - GP_BASE), cur, l.len) != 0) {
                bad = 1;
                break;
            }
            same += memcmp(cur, l.bytes, l.len) == 0;
        }
        if (bad)
            continue;
        if (line > 0 && same == line) {
            out("your patch \"%s\": off here, but in place in the game (a built-in patch or another tool)\n", u->e.name);
            present++;
        } else if (same > 0)
            out("your patch \"%s\": off here, %d of %d lines in place in the game\n", u->e.name, same, line);
    }
    out("your patches: %d switched off here but in place in the game\n", present);
}

/* the switched-on entries, with the game stopped, after the built-in patches (gp_want: the ones applied or kept at
 * this launch, whose sites a player's line may not change) */
/* does a switched-on entry write anywhere in [addr, addr + len) (XML addresses)? Read-only, before anything is applied
 * (patches.inc: a frame-rate entry of the player's own keeps "40 LOCK" from going on by itself) */
static int up_wants_site(uint32_t addr, uint32_t len) {
    static struct xp_line l;
    for (int k = 0; k < up_n; k++) {
        const struct up_ent *u = &up_ents[k];
        if (u->state != UP_WANT)
            continue;
        size_t pos = u->e.body;
        char lwhy[XP_WHY_MAX];
        while (xp_entry_line(&u->e, up_files[u->file].buf, &pos, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
            if (up_overlaps(l.addr, l.len, addr, len))
                return 1;
    }
    return 0;
}

/* the lines of the entries written at this launch (applied, or already in place) that touch [lo, hi), as VA ranges:
 * frame generation's code keeps clear of them, zeros in their data included (cave.inc, v0.6: the code padding; lines
 * elsewhere would only use up its list). Returns how many were filled. */
static int up_written_ranges(uint32_t lo, uint32_t hi, uint32_t *va, uint32_t *len, int cap) {
    static struct xp_line l;
    int m = 0;
    for (int k = 0; k < up_n && m < cap; k++) {
        const struct up_ent *u = &up_ents[k];
        if (u->state != UP_APPLIED && u->state != UP_ALREADY)
            continue;
        size_t pos = u->e.body;
        char lwhy[XP_WHY_MAX];
        while (m < cap && xp_entry_line(&u->e, up_files[u->file].buf, &pos, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
            if (l.addr >= GP_BASE && l.addr - GP_BASE < hi && l.addr - GP_BASE + l.len > lo) {
                va[m] = l.addr - GP_BASE;
                len[m] = l.len;
                m++;
            }
    }
    return m;
}

/* the lines of the PS Patch System's switched-on entries that touch [lo, hi), as VA ranges (cave.inc). Returns how many
 * were filled; logs which entries they are. */
static int up_psp_ranges(uint32_t lo, uint32_t hi, uint32_t *va, uint32_t *len, int cap) {
    const char *sw = up_psp_switches();
    if (!sw)
        return 0; /* no switches file: nothing switched on there */
    const char *psp = "xml_prospero/" TITLE_ID ".xml";
    int f = 0;
    while (f < up_nfiles && strcmp(up_files[f].name, psp) != 0)
        f++;
    if (f == up_nfiles)
        return 0;
    const char *buf = up_files[f].buf;
    const size_t blen = up_files[f].len;
    static struct xp_entry e;
    static struct xp_line l;
    int m = 0;
    size_t pos = 0;
    while (m < cap && xp_next_entry(buf, blen, &pos, &e)) {
        uint32_t h;
        if (!up_psp_hash(buf, &e, &h) || !up_psp_enabled(sw, h))
            continue;
        size_t lp = e.body;
        char lwhy[XP_WHY_MAX];
        int here = 0, r = XP_LINE_NONE;
        while (m < cap && (r = xp_entry_line(&e, buf, &lp, &l, lwhy, sizeof(lwhy))) == XP_LINE_OK)
            if (l.addr >= GP_BASE && l.addr - GP_BASE < hi && l.addr - GP_BASE + l.len > lo) {
                va[m] = l.addr - GP_BASE;
                len[m] = l.len;
                m++, here++;
            }
        if (here || r != XP_LINE_NONE)
            out("code area: the PS Patch System writes \"%s\" after our launch hook: %d line(s) in the code area%s\n",
                e.name, here, r != XP_LINE_NONE && m < cap ? " (some of its lines not understood here)" : "");
    }
    return m;
}
/* a PS Patch System entry switched on there writes inside [lo, hi): 1, its name into name (quiet - patches.inc's VR
 * set leaves such a patch to it); 0: none, or no switches file */
static int up_psp_touches(uint32_t lo, uint32_t hi, char *name, size_t cap) {
    const char *sw = up_psp_switches();
    if (!sw)
        return 0;
    const char *psp = "xml_prospero/" TITLE_ID ".xml";
    int f = 0;
    while (f < up_nfiles && strcmp(up_files[f].name, psp) != 0)
        f++;
    if (f == up_nfiles)
        return 0;
    const char *buf = up_files[f].buf;
    static struct xp_entry e;
    static struct xp_line l;
    size_t pos = 0;
    while (xp_next_entry(buf, up_files[f].len, &pos, &e)) {
        uint32_t h;
        if (!up_psp_hash(buf, &e, &h) || !up_psp_enabled(sw, h))
            continue;
        size_t lp = e.body;
        char lwhy[XP_WHY_MAX];
        while (xp_entry_line(&e, buf, &lp, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
            if (l.addr >= GP_BASE && l.addr - GP_BASE < hi && l.addr - GP_BASE + l.len > lo) {
                snprintf(name, cap, "%s", e.name);
                return 1;
            }
    }
    return 0;
}
/* an entry of the Your XML patches page this payload wrote (or found in place) with a line inside [lo, hi): its name,
 * NULL when none (cave.inc names what uses the code padding) */
static const char *up_written_at(uint32_t lo, uint32_t hi) {
    static struct xp_line l;
    for (int k = 0; k < up_n; k++) {
        const struct up_ent *u = &up_ents[k];
        if (u->state != UP_APPLIED && u->state != UP_ALREADY)
            continue;
        size_t pos = u->e.body;
        char lwhy[XP_WHY_MAX];
        while (xp_entry_line(&u->e, up_files[u->file].buf, &pos, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
            if (l.addr >= GP_BASE && l.addr - GP_BASE < hi && l.addr - GP_BASE + l.len > lo)
                return u->e.name;
    }
    return NULL;
}
/* every PS Patch System entry switched on there with a line inside [lo, hi): their names into out, ", " between them
 * (cut at cap). Returns how many. */
static int up_psp_names(uint32_t lo, uint32_t hi, char *out, size_t cap) {
    out[0] = 0;
    const char *sw = up_psp_switches();
    if (!sw)
        return 0;
    const char *psp = "xml_prospero/" TITLE_ID ".xml";
    int f = 0;
    while (f < up_nfiles && strcmp(up_files[f].name, psp) != 0)
        f++;
    if (f == up_nfiles)
        return 0;
    const char *buf = up_files[f].buf;
    static struct xp_entry e;
    static struct xp_line l;
    size_t pos = 0;
    int n = 0;
    while (xp_next_entry(buf, up_files[f].len, &pos, &e)) {
        uint32_t h;
        if (!up_psp_hash(buf, &e, &h) || !up_psp_enabled(sw, h))
            continue;
        size_t lp = e.body;
        char lwhy[XP_WHY_MAX];
        while (xp_entry_line(&e, buf, &lp, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK)
            if (l.addr >= GP_BASE && l.addr - GP_BASE < hi && l.addr - GP_BASE + l.len > lo) {
                const size_t used = strlen(out);
                snprintf(out + used, cap - used, "%s\"%s\"", n ? ", " : "", e.name);
                n++;
                break;
            }
    }
    return n;
}

static void up_apply(pid_t pid, uintptr_t base, const int *gp_want) {
    char gate[96];
    const int ours = up_game_is_ours(pid, base, gate, sizeof(gate));
    if (ours)
        up_report_present(pid, base);
    if (!up_want)
        return;
    static struct xp_line l;
    static uint8_t cur[XP_LINE_MAX];
    static struct {
        uint32_t va, len;
        int ent;
    } done[UP_MAX_RANGES];
    int ndone = 0, applied = 0;
    for (int k = 0; k < up_n; k++) {
        struct up_ent *u = &up_ents[k];
        if (u->state != UP_WANT)
            continue;
        const char *b = up_files[u->file].buf;
        if (!ours) {
            u->state = UP_SKIPPED;
            snprintf(u->why, sizeof(u->why), "%s", gate);
            out("your patch \"%s\": SKIPPED - %s\n", u->e.name, gate);
            continue;
        }
        /* pass 1: every line checked, nothing written */
        size_t pos = u->e.body;
        int line = 0, noop = 0;
        uint32_t undo_need = 0; /* bytes the lines that change something will overwrite */
        char lwhy[XP_WHY_MAX] = "";
        u->why[0] = 0;
        for (int r; !u->why[0] && (r = xp_entry_line(&u->e, b, &pos, &l, lwhy, sizeof(lwhy))) != XP_LINE_NONE;
             line++) {
            if (r != XP_LINE_OK) {
                snprintf(u->why, sizeof(u->why), "line %d: %s", line + 1, lwhy);
                break;
            }
            if (l.addr < GP_BASE || l.addr - GP_BASE >= VA_EBOOT_END || l.len > VA_EBOOT_END - (l.addr - GP_BASE)) {
                snprintf(u->why, sizeof(u->why), "line %d: %#x is outside the game's eboot", line + 1, l.addr);
                break;
            }
            const uint32_t va = l.addr - GP_BASE;
            if (rd(pid, base + va, cur, l.len) != 0) {
                snprintf(u->why, sizeof(u->why), "line %d: %#x cannot be read", line + 1, l.addr);
                break;
            }
            const int same = memcmp(cur, l.bytes, l.len) == 0;
            noop += same;
            if (same)
                continue; /* the bytes already there: changes nothing, whoever owns them */
            undo_need += l.len;
            if (undo_need > UP_UNDO_BYTES || line - noop >= (int)UP_UNDO_LINES) {
                snprintf(u->why, sizeof(u->why), "too large to apply safely (over %u bytes or %u lines)", UP_UNDO_BYTES,
                         UP_UNDO_LINES);
                break;
            }
            for (size_t s = 0; s < sizeof(UP_KEEP) / sizeof(UP_KEEP[0]) && !u->why[0]; s++)
                if (up_overlaps(va, l.len, UP_KEEP[s].va, UP_KEEP[s].len))
                    snprintf(u->why, sizeof(u->why), "line %d (%#x) would change %s", line + 1, l.addr, UP_KEEP[s].what);
            for (int i = 0; i < GP_COUNT && !u->why[0]; i++)
                for (uint32_t j = 0; gp_want[i] && j < GP_PATCHES[i].nlines && !u->why[0]; j++)
                    if (up_overlaps(l.addr, l.len, GP_PATCHES[i].lines[j].addr, GP_PATCHES[i].lines[j].len))
                        snprintf(u->why, sizeof(u->why), "line %d (%#x) overlaps the built-in \"%s\" (on)", line + 1,
                                 l.addr, GP_PATCHES[i].name);
            for (int i = 0; i < ndone && !u->why[0]; i++)
                if (up_overlaps(va, l.len, done[i].va, done[i].len)) {
                    char w[sizeof(u->why)]; /* the other entry's name is in up_ents too */
                    snprintf(w, sizeof(w), "line %d (%#x) overlaps your \"%s\"", line + 1, l.addr,
                             up_ents[done[i].ent].e.name);
                    memcpy(u->why, w, sizeof(w));
                }
        }
        if (u->why[0]) {
            u->state = UP_SKIPPED;
            out("your patch \"%s\": SKIPPED - %s\n", u->e.name, u->why);
            continue;
        }
        if (noop == line) {
            u->state = UP_ALREADY;
            out("your patch \"%s\" (%d line%s): already in place\n", u->e.name, line, line == 1 ? "" : "s");
            continue;
        }
        /* pass 2: the writes, each read back; what a line overwrites is kept first, so a failure puts everything back */
        pos = u->e.body;
        int n = 0, failed = 0;
        uint32_t nundo = 0, undo_off = 0;
        out("your patch \"%s\" (%s, %d line%s):\n", u->e.name, up_files[u->file].name, line, line == 1 ? "" : "s");
        if (u->e.imagebase != XP_BASE)
            out("  (its ImageBase is %#x: the addresses below are moved to the usual base %#x)\n", u->e.imagebase,
                XP_BASE);
        while (!failed && xp_entry_line(&u->e, b, &pos, &l, lwhy, sizeof(lwhy)) == XP_LINE_OK) {
            const uint32_t va = l.addr - GP_BASE;
            char was[24], now[24];
            n++;
            if (rd(pid, base + va, cur, l.len) != 0) {
                failed = n;
                out("  %#010x +%u: cannot be read any more\n", l.addr, l.len);
                break;
            }
            if (memcmp(cur, l.bytes, l.len) == 0)
                continue; /* already these bytes */
            up_hex(was, sizeof(was), cur, l.len);
            up_hex(now, sizeof(now), l.bytes, l.len);
            if (nundo >= UP_UNDO_LINES || undo_off + l.len > UP_UNDO_BYTES) { /* pass 1 sized it; never expected */
                failed = n;
                out("  %#010x +%u: no room to keep its old bytes - not written\n", l.addr, l.len);
                break;
            }
            memcpy(up_undo_bytes + undo_off, cur, l.len);
            up_undo[nundo].va = va, up_undo[nundo].len = l.len, up_undo[nundo].off = undo_off;
            nundo++, undo_off += l.len;
            const int w = up_write(pid, base + va, l.bytes, l.len) == 0;
            out("  %#010x +%u: %s -> %s%s\n", l.addr, l.len, was, now, w ? "" : "  WRITE FAILED");
            if (!w)
                failed = n;
        }
        if (failed) {
            /* back to what the game had, newest first (the failed line too: some of its pieces may be in) */
            int back_ok = 1;
            for (uint32_t i = nundo; i-- > 0;)
                back_ok &= up_write(pid, base + up_undo[i].va, up_undo_bytes + up_undo[i].off, up_undo[i].len) == 0;
            u->state = UP_SKIPPED;
            snprintf(u->why, sizeof(u->why), back_ok ? "line %d could not be written - nothing of it was kept"
                                                     : "line %d could not be written, and putting it back FAILED",
                     failed);
            out("  -> %s%s\n", u->why, back_ok ? "" : " - close the game now, it may crash");
            continue;
        }
        for (uint32_t i = 0; i < nundo && ndone < UP_MAX_RANGES; i++) {
            done[ndone].va = up_undo[i].va, done[ndone].len = up_undo[i].len, done[ndone].ent = k;
            ndone++;
        }
        u->state = UP_APPLIED;
        applied++;
        out("  -> applied\n");
    }
    out("your patches: %d applied\n", applied);
}

/* the list the menu reads: "id<TAB>state<TAB>file<TAB>name<TAB>note<TAB>detail<TAB>psp", ASCII, one line an entry; psp:
 * the entry's switch hash in the PS Patch System (8 hex digits; the menu reads its switches file live), "-" for none */
static void up_clean(char *d, size_t cap, const char *s) {
    size_t o = 0;
    for (; *s && o + 1 < cap; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c >= 0x80 && (c & 0xc0) == 0x80)
            continue; /* a UTF-8 continuation byte: its lead byte became one '?' */
        d[o++] = c < 0x20 ? ' ' : c >= 0x7f ? '?' : (char)c;
    }
    d[o] = 0;
}
static void up_write_list(void) {
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s.tmp", UP_LIST);
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    static const char *const ST[] = {"na", "off", "on", "applied", "already", "skipped", "psp"};
    char line[768];
    int n = snprintf(line, sizeof(line), "# your XML patches as found at the last launch (written by the payload; the "
                                         "in-game menu reads it): id state file name note detail psp\n");
    (void)!write(fd, line, (size_t)n);
    for (int k = 0; k < up_n; k++) {
        const struct up_ent *u = &up_ents[k];
        char name[XP_NAME_MAX], note[XP_NOTE_MAX], why[sizeof(u->why)];
        up_clean(name, sizeof(name), u->e.name);
        up_clean(note, sizeof(note), u->e.note);
        up_clean(why, sizeof(why), u->why);
        char psp[12] = "-";
        if (u->psp)
            snprintf(psp, sizeof(psp), "%08x", u->psp);
        n = snprintf(line, sizeof(line), "%08x\t%s\t%s\t%s\t%s\t%s\t%s\n", u->e.id, ST[u->state],
                     up_files[u->file].name, name, note, why, psp);
        if (n > 0)
            (void)!write(fd, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line) - 1));
    }
    close(fd);
    (void)rename(tmp, UP_LIST);
}
