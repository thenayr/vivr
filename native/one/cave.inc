/* cave.inc (included by ps5fg.c after patches.inc) - where frame generation's code goes in the game's text padding at
 * this launch (v0.6, 2026-12-01; the rules are cave_layout.h's). Three pieces: m2inj's reghook blob (usually 0x8f6a000),
 * m3b3c's threadblob (usually 0x8f6b000) and the two world-wait counting stubs (usually 0x8f6af80). Decided once a
 * game process, when m2inj is about to hook it - after the built-in and the players' XML patches are written - so our
 * code goes around everything already there. Before v0.6 any byte in 0x8f6a000..0x8f6c000 made frame generation
 * refuse ("code cave NOT EMPTY"): game packages with VI-Patch fixes baked in (Blossy's 13.60 Pro: the Weather fix at
 * 0x8f6a400) could not use it at all. */
#include "cave_layout.h"
#include "../vivr_dir.h"

unsigned one_reghook_len(void);    /* part_m2inj.c */
unsigned one_threadblob_len(void); /* part_m3b3c.c */
#define CL_STUBS_LEN (VA_STUB_PSSR - VA_STUB + STUB_LEN) /* both stubs, one after the other */

static int g_cl_pid = -1, g_cl_ok = 0;
static uint8_t g_cl_pad = 0; /* the padding byte of this game process (cl_pad_byte) */
/* the three frame generation needs, then the VR camera stub (reg_shared.h VR_CAM_STUB_PREF): placed last, so no room
 * for it only turns head tracking off */
static struct cl_piece g_cl[4];
/* the no-room reason, by name, for the why: line and the notification (ps5fg.c); empty when there was room */
static char g_cl_why[320];

/* what wrote a used run of the padding: a switched-on PS Patch System entry, an entry of the Your XML patches page, a
 * built-in patch, a known VI-Patch piece (its payload, or an XML entry with the same code under another name) - or
 * nothing known. *name: the short form for the no-room reason. */
static void cl_run_who(uint32_t va, uint32_t len, char *who, size_t cap, char *name, size_t ncap) {
    const char *s;
    if (up_psp_touches(va, va + len, name, ncap)) {
        snprintf(who, cap, "\"%s\" (switched on in the PS Patch System)", name);
        return;
    }
    if ((s = up_written_at(va, va + len))) {
        snprintf(name, ncap, "%s", s);
        snprintf(who, cap, "\"%s\" (your XML patches page)", s);
        return;
    }
    if ((s = gp_written_at(va, va + len))) {
        snprintf(name, ncap, "%s", s);
        snprintf(who, cap, "\"%s\" (VIVR's game patches)", s);
        return;
    }
    for (size_t k = 0; k < CL_NKNOWN; k++)
        if (CL_KNOWN[k].va < va + len && CL_KNOWN[k].va + CL_KNOWN[k].len > va) {
            snprintf(name, ncap, "%s", CL_KNOWN[k].who);
            snprintf(who, cap, "%s (VI-Patch's payload, or a patch XML entry with the same code)", CL_KNOWN[k].who);
            return;
        }
    snprintf(name, ncap, "a patch not known here");
    snprintf(who, cap, "not known (another mod, or patches built into the game package)");
}
/* name into g_cl_why's list unless it is there already */
static void cl_why_add(const char *name, int *n) {
    if (strstr(g_cl_why, name))
        return;
    const size_t used = strlen(g_cl_why);
    snprintf(g_cl_why + used, sizeof(g_cl_why) - used, "%s%s", *n ? ", " : "", name);
    (*n)++;
}

/* 1 = every piece has a place in this game process (computed once a pid); 0 = no room, or the code is not readable
 * yet (then not remembered: asked again at the next try) */
static int one_cave_compute(pid_t pid, uintptr_t base) {
    if (g_cl_pid == (int)pid)
        return g_cl_ok;
    static uint8_t area[CL_HI - CL_LO];
    if (rd(pid, base + CL_LO, area, sizeof(area)) != 0)
        return 0;
    g_cl_pid = (int)pid;
    static struct cl_range extra[CL_MAX_EXTRA];
    const uint8_t pad = cl_pad_byte(area);
    g_cl_pad = pad;
    const int nk = cl_known_present(area, pad, extra, (int)CL_NKNOWN, NULL);
    int ne = nk;
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int nx = up_written_ranges(CL_LO, CL_HI, va, len, CL_MAX_EXTRA - ne);
        for (int i = 0; i < nx; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
        /* the built-in patches in place (patches.inc gp_written_ranges: the first-person ones' code is here) */
        const int ng = gp_written_ranges(CL_LO, CL_HI, va, len, CL_MAX_EXTRA - ne);
        for (int i = 0; i < ng; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
        /* and what the PS Patch System writes after us (user_patches.inc up_psp_ranges) */
        const int np = up_psp_ranges(CL_LO, CL_HI, va, len, CL_MAX_EXTRA - ne);
        for (int i = 0; i < np; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
        if (ne >= CL_MAX_EXTRA)
            out("code area: WARNING - %d patch lines in the code padding fill the taken list: lines past it are not kept "
                "clear of frame generation's code\n", ne);
    }
    /* test switch /data/vivr/ps5-fg-test-cavemove: the launch hook's usual place counts as taken, so it moves as it does
     * around a baked-in mod - the moved hook can be tried on a console without one */
    {
        struct stat st;
        if (stat(VIVR_DIR "ps5-fg-test-cavemove", &st) == 0 && ne < CL_MAX_EXTRA) {
            extra[ne].va = 0x8f6a000u, extra[ne].len = 0x40u, ne++;
            out("code area: TEST " VIVR_DIR "ps5-fg-test-cavemove - the launch hook's usual place counts as taken\n");
        }
    }
    g_cl[0] = (struct cl_piece){"the launch hook (m2inj)", 0x8f6a000u, one_reghook_len(), 0};
    g_cl[1] = (struct cl_piece){"the module loader (m3b3c)", 0x8f6b000u, one_threadblob_len(), 0};
    g_cl[2] = (struct cl_piece){"the world-wait counters", VA_STUB, CL_STUBS_LEN, 0};
    g_cl[3] = (struct cl_piece){"the VR camera stub", VR_CAM_STUB_PREF, VR_CAM_STUB_LEN, 0};
    /* what already uses the padding: the used runs as fwprobe reports them, each with what wrote it */
    uint32_t used = 0;
    for (uint32_t i = 0; i < sizeof(area); i++)
        used += area[i] != pad;
    char who_s[192], name[96];
    if (used) {
        out("code area: %u bytes of the game's code padding are already in use (other patches)\n", used);
        uint32_t at = 0, rva, rlen;
        while (cl_next_run(area, pad, &at, &rva, &rlen)) {
            cl_run_who(rva, rlen, who_s, sizeof(who_s), name, sizeof(name));
            out("  %#x..%#x = %s\n", rva, rva + rlen, who_s);
        }
    }
    const int bad = cl_place(area, pad, extra, ne, g_cl, 4);
    if (bad >= 0 && bad < 3) {
        /* the reason by name: the PS Patch System's entries in the padding (written already or after us), then
         * whatever else wrote a used run */
        snprintf(g_cl_why, sizeof(g_cl_why), "no room for its code at the end of the game's code - switch some of these "
                                             "off: ");
        int n = 0;
        char psp[256];
        if (up_psp_names(CL_LO, CL_HI, psp, sizeof(psp)))
            cl_why_add(psp, &n);
        uint32_t at = 0, rva, rlen;
        while (cl_next_run(area, pad, &at, &rva, &rlen)) {
            cl_run_who(rva, rlen, who_s, sizeof(who_s), name, sizeof(name));
            char quoted[100];
            snprintf(quoted, sizeof(quoted), "\"%s\"", name);
            if (!strstr(g_cl_why, quoted))
                cl_why_add(name, &n);
        }
        out("code area: NO ROOM for frame generation's %s (%u bytes) between the other patches in the game's code "
            "padding. Turn some of them off (the PS Patch System, your XML patches page, or the mod that added them) "
            "and launch again.\n",
            g_cl[bad].name, g_cl[bad].len);
        g_cl_ok = 0;
        return 0;
    }
    if (bad == 3)
        out("code area: no room for the VR camera stub (%u bytes): head tracking stays off\n", g_cl[3].len);
    for (int k = 0; k < 4; k++)
        if (g_cl[k].va && (g_cl[k].va != g_cl[k].pref || used))
            out("code area: %s at %#x..%#x%s\n", g_cl[k].name, g_cl[k].va, g_cl[k].va + g_cl[k].len,
                g_cl[k].va == g_cl[k].pref ? " (its usual place)" : " (moved: its usual place is taken)");
    g_cl_ok = 1;
    return 1;
}

/* part_m2inj.c / part_m3b3c.c (M2INJ_CAVE / M3B3C_CAVE): the runtime address, 0 = no room */
uintptr_t one_cave_reghook(int pid, uintptr_t base);
uintptr_t one_cave_reghook(int pid, uintptr_t base) {
    return one_cave_compute((pid_t)pid, base) ? base + g_cl[0].va : 0;
}
uintptr_t one_cave_thread(int pid, uintptr_t base);
uintptr_t one_cave_thread(int pid, uintptr_t base) {
    if (!one_cave_compute((pid_t)pid, base))
        return 0;
    /* written only now, at the world: make sure nothing landed there since the launch hook (still padding) */
    static uint8_t now[0x1000];
    const uint32_t n = g_cl[1].len < sizeof(now) ? g_cl[1].len : (uint32_t)sizeof(now);
    if (rd((pid_t)pid, base + g_cl[1].va, now, n) != 0)
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (now[i] != g_cl_pad) {
            out("code area: the module loader's place %#x is no longer empty (written since the launch hook)\n",
                g_cl[1].va);
            return 0;
        }
    return base + g_cl[1].va;
}
/* the world-wait counters (ps5fg.c wait_for_world): the first stub; the second follows at VA_STUB_PSSR - VA_STUB */
static uintptr_t one_cave_stubs(pid_t pid, uintptr_t base) {
    return one_cave_compute(pid, base) ? base + g_cl[2].va : 0;
}
/* the VR camera stub (ps5fg.c install_cam_hook): its place, 0 = none. Written at the world: still padding then? */
static uintptr_t one_cave_cam(pid_t pid, uintptr_t base) {
    if (!one_cave_compute(pid, base) || !g_cl[3].va)
        return 0;
    uint8_t now[VR_CAM_STUB_LEN];
    if (rd(pid, base + g_cl[3].va, now, sizeof(now)) != 0)
        return 0;
    for (uint32_t i = 0; i < sizeof(now); i++)
        if (now[i] != g_cl_pad) {
            out("code area: the VR camera stub's place %#x is no longer empty (written since the launch hook)\n",
                g_cl[3].va);
            return 0;
        }
    return base + g_cl[3].va;
}
