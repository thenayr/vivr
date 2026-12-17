/* ps5fg.c - the one payload (2026-11-29, AI-assisted; HANDOFF item 54): m2inj + wait for the world + m3b3c.
 *
 * Owner flow: close the game, send ps5-fg.elf, launch the game, play. Frame generation comes on by itself once the game
 * draws its world (~5 s of it), the same moment the two-payload flow used ("in scene, send the module").
 *
 *   1. refuse if the game is already running: m2inj must catch the launch, and one module per launch (a second module
 *      wedges the console, HANDOFF operational rules);
 *   2. m2inj_main (part_m2inj.c = m2inj.c unchanged): hook the launch, append our 4 display buffers;
 *   3. check the combined registration succeeded (reg_shared.expanded) - else stop, nothing loaded;
 *   4. wait for the world: a 22-byte counting stub on the fallback upscaler's apply slot (vtable slot 13) - the game
 *      calls it only while it draws the world (not in menus or loading, HANDOFF item 53). ~16 calls/s for 5 s in a row
 *      = in the world. Then the slot is put back (mvview checks it holds the original) - the stub stays, unused;
 *   5. m3b3c_main (part_m3b3c.c = m3b3c.c unchanged): load the module into the same pid.
 * Progress: stdout/klog ("ps5-fg:") and /data/vivr/ps5-fg-loader.txt.
 */
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>

#include "reg_shared.h"
#include "alloc_shared.h"
#include "proc_write.h"

#include "../vivr_dir.h"
#include "../vivr_dirs.inc"

int m2inj_main(void);
extern int m2inj_wait_launch_s; /* m2inj.c: seconds to wait for the launch, < 0 = no limit */
int m3b3c_main(void);

#define TITLE_ID "PPSA38500"
#define AUTHID_DEBUGGER UINT64_C(0x4800000000010003)
#define VA_REG_DATA 0xe7c6000u            /* m2inj's reg_shared */
#define VA_APPLY_SLOT (0xa34c4e0u + 13u * 8u)      /* the fallback upscaler's vtable, slot 13 = apply (mvview.inc) */
#define VA_APPLY_ORIG 0x62eae60u
#define VA_APPLY_SLOT_PSSR (0xa34c440u + 13u * 8u) /* PSSR upscaler's vtable, slot 13 = apply (mvview.inc) */
#define VA_APPLY_ORIG_PSSR 0x62e6c60u
#define VA_STUB 0x8f6af80u                         /* fallback counting stub in the cave's gap after the reghook blob (0x8f6a000 + 3877 bytes; m2r/build.sh checks it ends before here) */
#define VA_STUB_PSSR 0x8f6afa0u                    /* PSSR counting stub in the cave's gap */
#define VA_STUB_END 0x8f6b000u                     /* m3b3c's threadblob starts here */
#define VA_ALLOC_DATA 0xe7c7000u          /* m3b3c's alloc_shared */
#define VA_EBOOT_END 0xe7c8000u
/* the stubs' call counter: in our own .bss between the published upscaler inputs and the VR camera slot. Not the
 * image's last 8 bytes: the PS Patch System's patches keep their data there (Weather cycle + menu, Prone, First person
 * FOV use 0xe7c7fe8..0xe7c7ffc), and their writes there kept the world wait from ever seeing the calls climb. */
#define VA_COUNT 0xe7c5fe8u
_Static_assert(0xe7c5500u + 0xd8u <= VA_COUNT && VR_VA_AIM_OK + 8u <= VA_COUNT && VA_COUNT + 8u <= VR_VA_CAM_SLOT,
               "the world-wait counter is not between the aim hook's marker and the VR camera slot");
#define LOG_PATH VIVR_DIR "ps5-fg-loader.txt"
#define LOG_PREV VIVR_DIR "ps5-fg-loader-prev.txt" /* the last report, kept when a new one starts (a crash before the module
                                                   * loaded leaves its code-area lines there) */
/* the auto-launcher (native/auto) writes AUTOARM_FLAG right before it sends this payload with the game closed: then the
 * launch is awaited with no time limit. ARMED_LOCK holds the pid of the payload that is waiting, so a second one (a
 * manual send while the launcher has one armed) refuses instead of hooking the same launch twice. */
#define AUTOARM_FLAG VIVR_DIR "ps5-fg-autoarm"
#define ARMED_LOCK VIVR_DIR "ps5-fg-armed.pid"
#ifndef ONE_60
#define ONE_60 0 /* build.sh VARIANT=60: the 30->60 Lossless Scaling module (m3b3c.elf 9ee710a7) */
#endif
#ifndef ONE_TESTER
#define ONE_TESTER 0 /* build.sh TESTER=1: no Lossless.dll inside (the player brings their own) */
#endif
/* ONE_DIAG (build.sh DIAG=1, item 58): the fingerprint mismatch is a logged warning, not a stop, so a run on a
 * tester's different build still produces logs; the per-write guards stay hard (checks.inc). */
#ifndef ONE_CONTROL
#define ONE_CONTROL 0 /* build.sh CONTROL=1: the launch hook with no buffers and no memory of ours, no module */
#endif
#ifndef ONE_DIAG
#define ONE_DIAG 0 /* build.sh DIAG=1: a fingerprint mismatch is a warning, not a stop */
#endif
#if ONE_60
#define ONE_NAME_V "30->60, Lossless Scaling (the module of m3b3c.elf 9ee710a7)"
#else
#define ONE_NAME_V "40->120, motion-vector frame generation"
#endif
#if ONE_TESTER
#define ONE_NAME_T ONE_NAME_V ", tester build"
#else
#define ONE_NAME_T ONE_NAME_V
#endif
#if ONE_DIAG
#define ONE_NAME ONE_NAME_T ", DIAGNOSTIC (version check is a warning)"
#else
#define ONE_NAME ONE_NAME_T
#endif
#define WORLD_SAMPLE_MS 500
#define WORLD_MIN_CALLS 8   /* per sample: >= 16 calls/s (the game runs ~40) */
#define WORLD_SAMPLES 10    /* in a row: 5 s of world */
#define WORLD_MAX_S (30 * 60)

_Static_assert(VA_COUNT + 8u <= VA_REG_DATA, "the stub counter overlaps reg_shared");
#define STUB_LEN 21u /* lock inc [counter] (8) + movabs r11, orig (10) + jmp r11 (3) */
_Static_assert(VA_STUB + STUB_LEN <= VA_STUB_PSSR && VA_STUB_PSSR + STUB_LEN <= VA_STUB_END,
               "stubs do not fit the cave gap");

typedef struct app_info {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char title_id[10];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fputs(line, stdout);
    fflush(stdout);
    klog_printf("ps5-fg: %s", line);
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0777);
    if (fd >= 0) {
        (void)write(fd, line, strlen(line));
        close(fd);
    }
}
/* THE REASON, SHORT (upstream 922c712): each stop that leaves the game without frame generation writes one "why: "
 * line - a sentence for the screen - before its full report. The auto-launcher (auto/ps5fg_auto.c loader_reason) puts
 * the latest one in its "could not arm" notification; stops the launcher misses (the game is already running, so it is
 * past its pre-launch wait) notify from here too. */
static void why(const char *reason) { out("why: %s\n", reason); }
/* the module loader's first warning or failure in this report (its "module:" lines, one_log_module above): the cause,
 * before what followed from it. " 0 failed" is a count, not a failure (issue #5, 2026-12-08: "relocations: 11058
 * RELATIVE, 351 imports resolved, 0 failed" was put on the screen as the reason). None, but the game went away during
 * start-up ("module: game gone"): that, with the module's last start-up step. Empty when there is neither. Unused in a
 * CONTROL build (it never loads the module). */
static __attribute__((unused)) void module_reason(char *res, size_t cap) {
    static char buf[1 << 17];
    res[0] = 0;
    const int fd = open(LOG_PATH, O_RDONLY);
    if (fd < 0 || cap < 2)
        return;
    const ssize_t got = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    buf[got > 0 ? got : 0] = 0;
    int gone = 0;
    char step = 0;
    for (const char *l = buf; *l; l += strcspn(l, "\n") + (l[strcspn(l, "\n")] ? 1 : 0)) {
        const size_t len = strcspn(l, "\n");
        if (strncmp(l, "module:", 7) != 0)
            continue;
        static const char *const keys[] = {"WARNING", "FAILED", " failed"};
        const char *e = l + len;
        int hit = 0;
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
            for (const char *f = l; (f = strstr(f, keys[i])) != NULL && f < e; f++)
                hit |= !(i == 2 && f - l >= 2 && f[-1] == '0' && f[-2] == ' ');
        const char *s = l + 7;
        while (s < e && *s == ' ')
            s++;
        if (!hit) {
            gone |= strncmp(s, "game gone", 9) == 0;
            if (strncmp(s, "last step marker: '", 19) == 0 && s + 19 < e)
                step = s[19];
            continue;
        }
        if (strncmp(s, "WARNING: ", 9) == 0)
            s += 9;
        size_t n = (size_t)(e - s);
        if (n >= cap)
            n = cap - 1;
        memcpy(res, s, n);
        res[n] = 0;
        return;
    }
    if (gone && step >= '0' && step <= '9')
        snprintf(res, cap, "the game closed while frame generation was starting (start-up step %c)", step);
    else if (gone)
        snprintf(res, cap, "the game closed while frame generation was starting");
}
/* m2inj's lines (part_m2inj.c, M2INJ_LOG): into the loader log as well, marked as m2inj's - they used to reach only
 * klog, so "see the m2inj lines" pointed at something most players cannot read */
void one_log_line(const char *line);
void one_log_line(const char *line) {
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0777);
    if (fd < 0)
        return;
    if (strncmp(line, "m2inj:", 6) != 0)
        (void)!write(fd, "m2inj: ", 7);
    (void)!write(fd, line, strlen(line));
    close(fd);
}
/* the module loader's (m3b3c) lines in the loader log too: its verdict used to reach the kernel log only */
void one_log_module(const char *line);
void one_log_module(const char *line) {
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0777);
    if (fd < 0)
        return;
    (void)!write(fd, "module: ", 8);
    (void)!write(fd, line, strlen(line));
    close(fd);
}
/* an on-screen notification (as the auto-launcher's) */
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
static void notify(const char *msg) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg);
    (void)sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}
/* A DEBUGGER PAYLOAD (upstream 6a97aa5 + path fix 0566bcc, adapted to VIVR_DIR). Other tools write into the game through
 * ps5debug (port 744) at the moment the game's world appears - the same moment this payload loads frame generation. Both
 * at once closed the game at launch on a PS5 Pro 13.00, 2 of 2: the debugger's memory request into the game failed and
 * the module's shader-compile thread went on at address 0 right after a write(). Sent after frame generation was on it
 * was fine, and so was the same order with frame generation off. So while the debugger's port is taken, frame generation
 * loads DBG_WAIT_S after the world, when such a tool has finished; VIVR_DIR "ps5-fg-nodbgwait" loads it at once. The
 * port is tested by binding it, not by connecting: the debugger never sees us. */
#define DBG_PORT 744
#define DBG_WAIT_S 25
#define NODBGWAIT_FLAG VIVR_DIR "ps5-fg-nodbgwait"
static __attribute__((unused)) int debugger_port_taken(void) { /* unused in a CONTROL build (it loads no module) */
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(DBG_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    const int r = bind(s, (const struct sockaddr *)&a, sizeof(a));
    const int e = errno;
    close(s);
    return r != 0 && e == EADDRINUSE;
}
static void raise_rights(void) {
    static const uint8_t caps[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    const pid_t self = getpid();
    if (kernel_get_ucred_authid(self) != AUTHID_DEBUGGER) {
        (void)kernel_set_ucred_authid(self, AUTHID_DEBUGGER);
        (void)kernel_set_ucred_caps(self, caps);
    }
}
static pid_t find_game(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0)
        return -1;
    len += len / 4;
    uint8_t *buf = malloc(len);
    if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
        free(buf);
        return -1;
    }
    pid_t found = 0;
    for (uint8_t *p = buf; p + sizeof(int) <= buf + len;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        app_info_t ai;
        memset(&ai, 0, sizeof(ai));
        if (sceKernelGetAppInfo(ki->ki_pid, &ai) == 0 && strstr(ki->ki_comm, "eboot") != NULL)
            for (size_t o = 0; o + 9 <= sizeof(ai); o++)
                if (memcmp((const char *)&ai + o, TITLE_ID, 9) == 0)
                    found = ki->ki_pid;
        p += ki->ki_structsize;
    }
    free(buf);
    return found;
}
static int proc_stopped(pid_t pid) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    static unsigned char buf[8192];
    size_t len = sizeof(buf);
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len == 0 || ((struct kinfo_proc *)buf)->ki_pid != pid)
        return -1; /* gone */
    return ((struct kinfo_proc *)buf)->ki_stat == 4;
}
static int rd(pid_t pid, uintptr_t addr, void *dst, size_t n) {
    memset(dst, 0, n);
    return mdbg_copyout(pid, (intptr_t)addr, dst, n);
}
static int wr(pid_t pid, uintptr_t addr, const void *src, size_t n) {
    uint8_t back[128]; /* the longest write: the VR camera piece (VR_CAM_STUB_LEN) */
    _Static_assert(VR_CAM_STUB_LEN <= sizeof(back), "wr() reads the camera piece back whole");
    if (n > sizeof(back))
        return -1;
    if (proc_copyin_paged(kernel_proc_copyin, pid, src, addr, n) == 0 && rd(pid, addr, back, n) == 0 &&
        memcmp(back, src, n) == 0)
        return 0;
    if (proc_copyin_paged(mdbg_copyin, pid, src, addr, n) == 0 && rd(pid, addr, back, n) == 0 && memcmp(back, src, n) == 0)
        return 0;
    return -1;
}
/* 8-byte values the game reads (GOT / vtable slots, code immediates): written with the game stopped, as m2inj's
 * set_got. Returns 0 when every write went in. If rollback is non-NULL and a later write fails, any earlier writes are
 * restored inside the same stop. If expect is non-NULL, every site is re-read inside the stop first and nothing is
 * written unless each still holds expect[k] (the game may have changed one between the caller's read and the stop). */
static int set_ptrs(pid_t pid, size_t n, const uintptr_t *at, const uint64_t *value, const uint64_t *rollback,
                    const uint64_t *expect) {
    const int stopped = (kill(pid, SIGSTOP) == 0);
    if (stopped)
        for (int i = 0; i < 50 && proc_stopped(pid) != 1; i++)
            sleep_ms(2);
    int r = 0, stale = 0;
    for (size_t k = 0; expect && k < n && !stale; k++) {
        uint64_t now = 0;
        if (rd(pid, at[k], &now, 8) != 0 || now != expect[k]) {
            out("  %#lx holds %#lx under the stop (read %#lx before it): nothing written\n", (unsigned long)at[k],
                (unsigned long)now, (unsigned long)expect[k]);
            stale = 1;
            r = -1;
        }
    }
    size_t done = 0;
    for (size_t k = 0; k < n && !stale; k++) {
        if (wr(pid, at[k], &value[k], 8) != 0) {
            r = -1;
            if (rollback) {
                for (size_t j = 0; j < done; j++)
                    (void)wr(pid, at[j], &rollback[j], 8);
                break;
            }
        } else {
            done++;
        }
    }
    if (stopped)
        for (int i = 0; i < 10; i++) {
            kill(pid, SIGCONT);
            sleep_ms(3);
            if (proc_stopped(pid) == 0)
                break;
        }
    return r;
}

/* item 62: every display-buffer registration the game makes, logged as it appears (read-only, from outside the game).
 * reghook.c appends our 4 buffers to the FIRST RegisterBuffers2 only; in HDR the frame loop's first flip got
 * SCE_VIDEO_OUT_ERROR_INVALID_INDEX, as if the game registered its buffers again and dropped ours. reg_shared counts
 * every call (seen_calls) and keeps the latest one's arguments (last[]); the attribute struct it points at is read
 * right away (it may already be gone - it is often on the caller's stack) because its pixel format says SDR or HDR. */
#ifndef ONE_REG_WATCH_S
#define ONE_REG_WATCH_S 30 /* how long to keep watching after the module is in */
#endif
static uint64_t g_reg_seen = 0;
static void watch_registrations(pid_t pid, uintptr_t base, const char *when) {
    struct reg_shared rs;
    if (rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) != 0 || rs.magic != REG_MAGIC || rs.seen_calls == g_reg_seen)
        return;
    out("registration #%lu (%s): handle %#lx set %lu start %lu count %lu attr %#lx | ours: expanded %lu at index %lu, "
        "total %lu, appended to %lu registration(s) so far (last rc %ld)\n",
        (unsigned long)rs.seen_calls, when, (unsigned long)rs.last[0], (unsigned long)rs.last[1],
        (unsigned long)rs.last[2], (unsigned long)rs.last[3], (unsigned long)rs.last[4], (unsigned long)rs.expanded,
        (unsigned long)rs.our_start, (unsigned long)rs.final_count, (unsigned long)rs.expand_count,
        (long)rs.expand_rc);
    if (rs.seen_calls > g_reg_seen + 1 && g_reg_seen)
        out("  (%lu calls since the last look: only the latest one's arguments are kept)\n",
            (unsigned long)(rs.seen_calls - g_reg_seen));
    uint64_t a[8];
    if (rs.last[4] && rd(pid, (uintptr_t)rs.last[4], a, sizeof(a)) == 0)
        out("  attribute bytes: %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx\n", (unsigned long)a[0],
            (unsigned long)a[1], (unsigned long)a[2], (unsigned long)a[3], (unsigned long)a[4], (unsigned long)a[5],
            (unsigned long)a[6], (unsigned long)a[7]);
    g_reg_seen = rs.seen_calls;
}

#include "locks.inc" /* the lock files, with the owner's start time (shared with the auto-launcher) */
#include "mvfg_coexist.inc" /* a launch left to upstream ps5-mvfg; the PS VR2 on USB (shared with the auto-launcher) */
static int one_cave_compute(pid_t pid, uintptr_t base); /* cave.inc: where our code goes (checks.inc asks it) */
#include "checks.inc"
#include "patches.inc" /* the game patches of patches/PPSA38500.xml, applied at launch when switched on */
#include "cave.inc"    /* v0.6: our code's place in the text padding, around other mods already there */
#if !ONE_60 && !ONE_CONTROL
#include "sensors.inc" /* the stats overlay's readings (the auto-launcher's, or ours: stay_for_sensors) */
#endif

#if !ONE_60 && !ONE_CONTROL
#include "inputs_report.inc"
#endif

/* The launch hook's second-allocator log (reghook.c hook2: every direct-memory request the game makes through that
 * import after its registration, its result and the largest free run left), printed as it grows - if the game dies
 * at start-up, the last lines say on which request. Also the hook's own late allocation (module region + pool).
 * (avail_size / avail_phys are swapped in the struct: see m2inj's dms probe line.) */
static void poll_alloc_log(pid_t pid, uintptr_t base) {
    static struct reg_shared rs;
    static uint64_t shown = 0;
    static int late_shown = 0;
    if (rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) != 0 || rs.magic != REG_MAGIC)
        return;
    const uint64_t n = rs.h2_n > 64 ? 64 : rs.h2_n;
    for (; shown < n; shown++) {
        const struct h2_ent *x = &rs.h2[shown];
        out("  game alloc #%lu: %lu MiB (%#lx) type %d in [%#lx, %#lx) -> rc %#x phys %#lx; then largest free run "
            "%lu MiB at %#lx (rc %#lx)\n",
            (unsigned long)shown, (unsigned long)(x->size >> 20), (unsigned long)x->size, (int)x->type,
            (unsigned long)x->start, (unsigned long)x->end, (unsigned)x->rc, (unsigned long)x->phys,
            (unsigned long)((uint64_t)x->avail_phys >> 20), (unsigned long)x->avail_size,
            (unsigned long)(uint64_t)x->avail_rc);
    }
    if (rs.late_done && !late_shown) {
        late_shown = 1;
        out("  our late allocation (after the game's big block): module region rc %#lx map %#lx at %#lx; pool rc %#lx "
            "map %#lx at %#lx (%lu MiB, phys %#lx)\n",
            (unsigned long)(uint64_t)rs.mod_alloc_rc, (unsigned long)(uint64_t)rs.mod_map_rc,
            (unsigned long)rs.mod_region, (unsigned long)(uint64_t)rs.pool_alloc_rc,
            (unsigned long)(uint64_t)rs.pool_map_rc, (unsigned long)rs.pool_base, (unsigned long)(rs.pool_bytes >> 20),
            (unsigned long)rs.pool_phys);
    }
}

static int install_count_stub(pid_t pid, uintptr_t stub, uintptr_t count, uintptr_t orig) {
    uint8_t gap[STUB_LEN];
    if (rd(pid, stub, gap, sizeof(gap)) != 0) {
        out("could not read the cave gap at %#lx: stopping\n", (unsigned long)stub);
        return -1;
    }
    for (size_t i = 1; i < sizeof(gap); i++)
        if (gap[i] != gap[0]) {
            out("the cave gap at %#lx is not empty padding: stopping\n", (unsigned long)stub);
            return -1;
        }
    /* lock inc qword [rip + (count - (stub + 8))]; movabs r11, orig; jmp r11.
     * The game's code pages are execute-only (m0b/build.sh refuses rip-relative blob code for this reason), so
     * the stub reads no data from them: the first build's jmp [rip + 0] would have faulted at the first call
     * (run 1 never got one - the game was closed first, item 54). The counter is in the data segment.
     * r11 is a scratch register at a call boundary (no arguments in it), so the apply function sees its
     * arguments unchanged. */
    uint8_t code[STUB_LEN] = {0xf0, 0x48, 0xff, 0x05, 0, 0, 0, 0, 0x49, 0xbb, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0xff, 0xe3};
    const int64_t rel = (int64_t)count - (int64_t)(stub + 8);
    if (rel > INT32_MAX || rel < INT32_MIN)
        return -1;
    const int32_t rel32 = (int32_t)rel;
    memcpy(code + 4, &rel32, 4);
    const uint64_t o64 = orig;
    memcpy(code + 10, &o64, 8);
    return wr(pid, stub, code, sizeof(code));
}

/* 1 = the game is drawing its world; 0 = gave up (the game ended, timed out, or the stub could not go in) */
static int wait_for_world(pid_t pid, uintptr_t base) {
    const uintptr_t count = base + VA_COUNT;
    const uintptr_t slots[2] = {base + VA_APPLY_SLOT, base + VA_APPLY_SLOT_PSSR};
    const uintptr_t origs[2] = {base + VA_APPLY_ORIG, base + VA_APPLY_ORIG_PSSR};
    const uintptr_t stub0 = one_cave_stubs(pid, base); /* cave.inc: usually base + VA_STUB */
    if (!stub0) {
        out("no place for the world-wait counters in the game's code area: stopping\n");
        return 0;
    }
    const uintptr_t stubs[2] = {stub0, stub0 + (VA_STUB_PSSR - VA_STUB)};
    const char *names[2] = {"fallback", "PSSR"};
    int hooked[2] = {0, 0};
    const uint64_t zero = 0;
    if (wr(pid, count, &zero, 8) != 0) {
        out("could not zero the counting slot: stopping\n");
        return 0;
    }
    uintptr_t h_at[2];
    uint64_t h_val[2], r_val[2];
    size_t nh = 0;
    for (int k = 0; k < 2; k++) {
        uint64_t cur = 0;
        if (rd(pid, slots[k], &cur, 8) != 0 || cur != origs[k]) {
            out("  %s apply slot holds %#lx (expected %#lx): skipping\n", names[k], (unsigned long)cur,
                (unsigned long)origs[k]);
            continue;
        }
        if (install_count_stub(pid, stubs[k], count, origs[k]) != 0) {
            out("could not write %s counting stub: stopping\n", names[k]);
            return 0;
        }
        h_at[nh] = slots[k];
        h_val[nh] = stubs[k];
        r_val[nh] = origs[k];
        nh++;
        hooked[k] = 1;
    }
    if (nh == 0) {
        out("neither fallback nor PSSR apply slot matched expected original: stopping\n");
        return 0;
    }
    if (set_ptrs(pid, nh, h_at, h_val, r_val, NULL) != 0) {
        out("could not point upscaler apply slot(s) at counting stub(s): stopping\n");
        return 0;
    }
    out("waiting for the game world (counting upscaler calls: fallback=%d PSSR=%d; menus and loading do not call it)...\n",
        hooked[0], hooked[1]);
    uint64_t last = 0, calls = 0;
    int run = 0, world = 0;
    const int samples = WORLD_MAX_S * 1000 / WORLD_SAMPLE_MS;
    for (int i = 0; i < samples; i++) {
        for (int k = 0; k < WORLD_SAMPLE_MS / 25; k++) { /* the allocation log, often: the game may die mid-sample */
            sleep_ms(25);
            poll_alloc_log(pid, base);
        }
        if (proc_stopped(pid) < 0) {
            out("the game closed (or crashed) while waiting, upscaler calls %lu\n", (unsigned long)calls);
            return 0;
        }
        rd(pid, count, &calls, 8);
        watch_registrations(pid, base, "waiting for the world"); /* item 62 */
        run = (calls - last >= WORLD_MIN_CALLS) ? run + 1 : 0;
        last = calls;
        if (run >= WORLD_SAMPLES) {
            world = 1;
            break;
        }
        if (i % 20 == 19)
            out("...still waiting for the world (%d s, upscaler calls so far %lu)\n", (i + 1) * WORLD_SAMPLE_MS / 1000,
                (unsigned long)calls);
    }
    if (set_ptrs(pid, nh, h_at, r_val, NULL, NULL) != 0) {
        out("WARNING: could not put upscaler apply slot(s) back: not loading (mvview would refuse it)\n");
        return 0;
    }
    sleep_ms(200);
    if (!world)
        out("no world after %d min: stopping, nothing loaded (slots restored)\n", WORLD_MAX_S / 60);
    else
        out("in the world (upscaler calls %lu); slots restored -> loading frame generation\n", (unsigned long)calls);
    return world;
}

static pid_t armed_lock_pid(void) {
    char b[16] = {0};
    const int fd = open(ARMED_LOCK, O_RDONLY);
    if (fd < 0)
        return 0;
    (void)!read(fd, b, sizeof(b) - 1);
    close(fd);
    return (pid_t)atoi(b);
}
static void drop_armed_lock(void) {
    if (armed_lock_pid() == getpid())
        (void)unlink(ARMED_LOCK);
}
/* 1 = this payload is the armed one; 0 = another live payload already waits for the launch (locks.inc: a lock left
 * from before a console restart names no owner, even when its pid is in use again) */
static int take_armed_lock(pid_t *other) {
    const pid_t p = lock_owner(ARMED_LOCK, NULL);
    if (p > 0 && p != getpid()) {
        *other = p;
        return 0;
    }
    lock_write(ARMED_LOCK);
    atexit(drop_armed_lock);
    return 1;
}

/* The module's stats overlay needs readings the game process may not take (sensors.inc). The auto-launcher samples them
 * when it runs; sent on its own, this payload stays while the game runs and samples them itself - no longer the armed
 * payload (the lock is dropped, so a later send or the launcher arms the next launch as usual). */
#if !ONE_60 && !ONE_CONTROL
static pid_t g_sensors_pid;
static pthread_t g_sensors_th;
static int g_sensors_on;
static void *sensors_loop(void *arg) {
    (void)arg;
    int logged = 0;
    while (lock_proc_start(g_sensors_pid) >= 0) { /* the game runs (locks.inc: no shared buffer, unlike proc_stopped) */
        sleep_ms(1000);
        if (!sensors_wanted() || sensors_launcher_running()) {
            sensors_reset();
            continue;
        }
        char diag[384];
        sensors_sample(diag, sizeof(diag));
        if (logged++ == 2) /* once, with the CPU use known */
            out("sensors: %s", diag);
    }
    out("stats overlay: the game closed - the sensor readings stop\n");
    return NULL;
}
/* right after a good module load, so the overlay has its readings from the start (a thread: the registration watch
 * below goes on meanwhile) */
static void sensors_start(pid_t pid) {
    if (sensors_launcher_running())
        return;
    drop_armed_lock();
    sensors_resolve();
    g_sensors_pid = pid;
    g_sensors_on = pthread_create(&g_sensors_th, NULL, sensors_loop, NULL) == 0;
    out("stats overlay: no auto-launcher running - this payload %s the sensors while the game runs\n",
        g_sensors_on ? "stays and reads" : "could not start a thread to read");
}
/* then this payload stays until the game closes */
static void sensors_finish(void) {
    if (g_sensors_on)
        pthread_join(g_sensors_th, NULL);
}
#endif

/* The PSVR2 gate's request and answer (av_gate_service below; vr.inc vr_av_gate) */
#define AV_REQ VIVR_DIR "ps5-fg-vr-av"
#define AV_ACK VIVR_DIR "ps5-fg-vr-av-ok"
#if !ONE_CONTROL
/* VR step 3 (reg_shared.h VR_VA_CAM_*): the jump into the camera stub. Inert until the module arms the slot, so it goes
 * in for every launch; a site or stub place not as expected leaves the game untouched (head tracking then stays off).
 * The stub (S = its place in the code area, cave.inc one_cave_cam; code pages are execute-only: it reads only the
 * slot, in our data):
 *   S+0   cmp qword [rip -> slot], 0     48 83 3d rel32 00
 *   S+8   je S+16                        74 06
 *   S+10  jmp qword [rip -> slot]        ff 25 rel32           the module's vr_cam_entry
 *   S+16  mov rax, [rbx+0x258]           48 8b 83 58 02 00 00  the replaced instruction
 *   S+23  jmp site+7                     e9 rel32
 * and the site: jmp S, nop, nop. The aim stub (reg_shared.h VR_VA_AIM_*) follows at S + VR_AIM_STUB_OFF, and the
 * publisher's call at VR_VA_AIM_SITE becomes a call of it; that site not as expected leaves only the aim hook out.
 * Both sites go in with the game stopped (an instruction half-written could run). */
static void install_cam_hook(pid_t pid, uintptr_t base) {
    static const uint8_t ORIG[VR_CAM_SITE_LEN] = {0x48, 0x8b, 0x83, 0x58, 0x02, 0x00, 0x00};
    const uintptr_t stub = one_cave_cam(pid, base);
    if (!stub) {
        out("head tracking: the camera stub has no place in the code area: not installed\n");
        return;
    }
    const uintptr_t site = base + VR_VA_CAM_SITE, slot = base + VR_VA_CAM_SLOT;
    const uintptr_t aim = stub + VR_AIM_STUB_OFF, aim_site = base + VR_VA_AIM_SITE, aim_slot = base + VR_VA_AIM_SLOT;
    uint8_t code[VR_CAM_STUB_LEN] = {0x48, 0x83, 0x3d, 0, 0, 0, 0, 0x00, 0x74, 0x06, 0xff, 0x25, 0, 0, 0, 0,
                                     0x48, 0x8b, 0x83, 0x58, 0x02, 0x00, 0x00, 0xe9, 0, 0, 0, 0,
                                     /* the aim stub */
                                     0x50, 0xe8, 0, 0, 0, 0, 0x59, 0x48, 0x83, 0x3d, 0, 0, 0, 0, 0x00, 0x74, 0x06,
                                     0xff, 0x25, 0, 0, 0, 0, 0xc3,
                                     /* the look stub */
                                     0xc5, 0xf8, 0x10, 0x43, 0x30, 0xc5, 0xf8, 0x59, 0x03, 0xc5, 0xf8, 0x11, 0x03,
                                     0x48, 0x83, 0x3d, 0, 0, 0, 0, 0x00, 0x74, 0x06, 0xff, 0x25, 0, 0, 0, 0,
                                     0xe9, 0, 0, 0, 0};
    _Static_assert(VR_AIM_STUB_OFF + 24u == VR_LOOK_STUB_OFF && VR_LOOK_STUB_OFF + 34u == VR_CAM_STUB_LEN,
                   "the aim stub (24 bytes), then the look stub (34) end the piece");
    static const uint8_t LOOK_ORIG[VR_LOOK_SITE_LEN] = {0xc5, 0xf8, 0x10, 0x43, 0x30, 0xc5, 0xf8,
                                                        0x59, 0x03, 0xc5, 0xf8, 0x11, 0x03};
    const uintptr_t look = stub + VR_LOOK_STUB_OFF, look_site = base + VR_VA_LOOK_SITE,
                    look_slot = base + VR_VA_LOOK_SLOT;
    const int32_t l_cmp = (int32_t)((int64_t)look_slot - (int64_t)(look + 21u));
    const int32_t l_jmp = (int32_t)((int64_t)look_slot - (int64_t)(look + 29u));
    const int32_t l_back = (int32_t)((int64_t)(look_site + VR_LOOK_SITE_LEN) - (int64_t)(look + 34u));
    memcpy(code + VR_LOOK_STUB_OFF + 16, &l_cmp, 4);
    memcpy(code + VR_LOOK_STUB_OFF + 25, &l_jmp, 4);
    memcpy(code + VR_LOOK_STUB_OFF + 30, &l_back, 4);
    uint8_t look_jump[VR_LOOK_SITE_LEN] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    const int32_t r_look = (int32_t)((int64_t)look - (int64_t)(look_site + 5u));
    memcpy(look_jump + 1, &r_look, 4);
    uint8_t now_look[VR_LOOK_SITE_LEN] = {0};
    uint64_t now_look_slot = 0;
    const int look_ok = rd(pid, look_site, now_look, sizeof(now_look)) == 0 &&
                        rd(pid, look_slot, &now_look_slot, 8) == 0 &&
                        memcmp(now_look, LOOK_ORIG, sizeof(LOOK_ORIG)) == 0 && now_look_slot == 0;
    if (!look_ok)
        out("head tracking: the look site (%02x %02x %02x ..) or slot (%#lx) is not as expected (another mod there, "
            "e.g. rawaim?): the look hook stays out\n",
            now_look[0], now_look[1], now_look[2], (unsigned long)now_look_slot);
    uint8_t jump[VR_CAM_SITE_LEN] = {0xe9, 0, 0, 0, 0, 0x90, 0x90};
    const int32_t r_cmp = (int32_t)((int64_t)slot - (int64_t)(stub + 8u));
    const int32_t r_jmp = (int32_t)((int64_t)slot - (int64_t)(stub + 16u));
    const int32_t r_back = (int32_t)((int64_t)(site + VR_CAM_SITE_LEN) - (int64_t)(stub + VR_AIM_STUB_OFF));
    const int32_t r_site = (int32_t)((int64_t)stub - (int64_t)(site + 5u));
    memcpy(code + 3, &r_cmp, 4);
    memcpy(code + 12, &r_jmp, 4);
    memcpy(code + 24, &r_back, 4);
    memcpy(jump + 1, &r_site, 4);
    const int32_t a_cmp = (int32_t)((int64_t)aim_slot - (int64_t)(aim + 15u));
    const int32_t a_jmp = (int32_t)((int64_t)aim_slot - (int64_t)(aim + 23u));
    memcpy(code + VR_AIM_STUB_OFF + 10, &a_cmp, 4);
    memcpy(code + VR_AIM_STUB_OFF + 19, &a_jmp, 4);
    uint8_t aim_call[VR_AIM_SITE_LEN] = {0xe8, 0, 0, 0, 0};
    const int32_t r_aim = (int32_t)((int64_t)aim - (int64_t)(aim_site + 5u));
    memcpy(aim_call + 1, &r_aim, 4);
    uint8_t now_site[VR_CAM_SITE_LEN], now_aim[VR_AIM_SITE_LEN];
    uint64_t now_slot = 0, now_aim_slot = 0;
    if (rd(pid, site, now_site, sizeof(now_site)) != 0 || rd(pid, slot, &now_slot, 8) != 0) {
        out("head tracking: could not read the camera site: not installed\n");
        return;
    }
    if (memcmp(now_site, ORIG, sizeof(ORIG)) != 0 || now_slot != 0) {
        out("head tracking: the camera site (%02x %02x %02x ..) or slot (%#lx) is not as expected (another patch "
            "there?): not installed\n",
            now_site[0], now_site[1], now_site[2], (unsigned long)now_slot);
        return;
    }
    /* the site's call as it is now: the setter, or a patch that took the call over (the PS Patch System's "First
     * person" points it into the code area, console 2026-12-08) - the stub calls whatever it calls, then turns */
    int aim_ok = rd(pid, aim_site, now_aim, sizeof(now_aim)) == 0 && rd(pid, aim_slot, &now_aim_slot, 8) == 0 &&
                 now_aim[0] == 0xe8 && now_aim_slot == 0;
    uintptr_t aim_target = 0;
    if (aim_ok) {
        int32_t r_now;
        memcpy(&r_now, now_aim + 1, 4);
        aim_target = (uintptr_t)((int64_t)(aim_site + 5u) + r_now);
        aim_ok = aim_target >= base && aim_target < base + CL_HI && aim_target != aim;
    }
    if (!aim_ok)
        out("head tracking: the aim site (%02x %02x %02x ..) or slot (%#lx) is not as expected: aim stays the "
            "game's\n",
            now_aim[0], now_aim[1], now_aim[2], (unsigned long)now_aim_slot);
    else {
        const int32_t a_set = (int32_t)((int64_t)aim_target - (int64_t)(aim + 6u));
        memcpy(code + VR_AIM_STUB_OFF + 2, &a_set, 4);
        if (aim_target != base + VR_AIM_SETTER)
            out("head tracking: the aim site's call goes to %#lx, not the setter %#x (a patch took it over): the aim "
                "stub calls that\n",
                (unsigned long)(aim_target - base), VR_AIM_SETTER);
    }
    if (wr(pid, stub, code, sizeof(code)) != 0) {
        out("head tracking: could not write the camera stub: not installed\n");
        return;
    }
    const int stopped = (kill(pid, SIGSTOP) == 0);
    if (stopped)
        for (int i = 0; i < 50 && proc_stopped(pid) != 1; i++)
            sleep_ms(2);
    const int site_ok = wr(pid, site, jump, sizeof(jump)) == 0;
    const int aim_in = aim_ok && wr(pid, aim_site, aim_call, sizeof(aim_call)) == 0;
    const int look_in = look_ok && wr(pid, look_site, look_jump, sizeof(look_jump)) == 0;
    if (stopped)
        for (int i = 0; i < 10; i++) {
            kill(pid, SIGCONT);
            sleep_ms(3);
            if (proc_stopped(pid) == 0)
                break;
        }
    const uint64_t aim_magic = VR_AIM_OK_MAGIC;
    if (aim_in && wr(pid, base + VR_VA_AIM_OK, &aim_magic, 8) == 0)
        out("head tracking: aim hook in (site %#x -> stub %#lx, slot %#x; the module arms it unless "
            "/data/vivr/ps5-fg-vr-head-aim says 0)\n", VR_VA_AIM_SITE, (unsigned long)(aim - base), VR_VA_AIM_SLOT);
    else if (aim_ok)
        out("head tracking: could not write the aim site or its marker: aim stays the game's\n");
    const uint64_t look_magic = VR_LOOK_OK_MAGIC;
    if (look_in && wr(pid, base + VR_VA_LOOK_OK, &look_magic, 8) == 0)
        out("head tracking: look hook in (site %#x -> stub %#lx, slot %#x; armed while /data/vivr/ps5-fg-vr-head-aim "
            "says 6)\n", VR_VA_LOOK_SITE, (unsigned long)(look - base), VR_VA_LOOK_SLOT);
    else if (look_ok)
        out("head tracking: could not write the look site or its marker: the look hook stays out\n");
    const uint64_t magic = VR_CAM_OK_MAGIC;
    if (!site_ok || wr(pid, base + VR_VA_CAM_OK, &magic, 8) != 0) {
        out("head tracking: could not write the camera site%s: off\n", site_ok ? "'s marker" : "");
        return;
    }
    out("head tracking: camera hook in (site %#x -> stub %#lx, slot %#x; the module arms it while "
        "/data/vivr/ps5-fg-vr-head exists)\n", VR_VA_CAM_SITE, (unsigned long)(stub - base), VR_VA_CAM_SLOT);
}

/* The PSVR2 gate (VR-DESIGN.md §6 step 1, "Gate B"): SceSysAvControl.elf (image at VA 0x400000) decides which
 * process may take the headset. EnableVrMode asks it for layout 0 and, for a title whose TV output is not the
 * default format (this game: 4K HDR 120 Hz), the state test at 0x4173fa falls through into "hdmi output is not
 * default format" (0x802a000b, which VideoOut reports as 0x80290019). The route that returns 0 is the "set 2port
 * request" branch, so the test becomes a jump to it. The other two sites are Ghost-VR's for this service on 13.60
 * (ps4/payload/main.c): the PS VR1 flag gate and checkVideoModeForChangeOutput. The module inside the game has no
 * kernel runtime, so it asks here with AV_REQ ("1" = ours, "0" = done with it) and reads AV_ACK ("1" / "0" =
 * answered, "x" = refused). The service is found by name each time; nothing on disk changes, and a reboot gives it
 * its own bytes back. Once ours, they stay until then: each write goes into the service's running code (a thread
 * there can run an instruction half written), and the write-back at the game's close landed while the service
 * switched the headset and TV output back (onAppKill) - the console went down 10-25 s after exits (2026-12-10 15:19,
 * 2026-12-11 22:46), and the room setup was lost each time. */
static const struct {
    uint64_t va;
    uint8_t len, orig[14], patch[14];
} g_av_sites[] = {
    {0x41739b, 6, {0x0f, 0x84, 0xfd, 0x00, 0x00, 0x00}, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}},
    {0x431ed8, 7, {0x4c, 0x89, 0xe7, 0x4c, 0x89, 0xfe, 0xe8}, {0x31, 0xc0, 0xe9, 0x85, 0x00, 0x00, 0x00}},
    {0x4173fa, 14, {0x0f, 0xb6, 0x45, 0xc4, 0x24, 0xfd, 0x3c, 0x01, 0x0f, 0x85, 0x09, 0x02, 0x00, 0x00},
                        {0xe9, 0x12, 0x02, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}},
};
static uint64_t g_av_dmap, g_av_cr3;
static int g_av_state = -1; /* what the service holds: 1 ours, -1 not written by us (or a write failed) */

static pid_t av_pid(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0)
        return -1;
    sz += sz / 4;
    uint8_t *buf = malloc(sz);
    if (!buf)
        return -1;
    pid_t found = -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0) == 0)
        for (uint8_t *p = buf; p < buf + sz;) {
            const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
            if (ki->ki_structsize <= 0)
                break;
            p += ki->ki_structsize;
            if (strcmp(ki->ki_comm, "SceSysAvControl.elf") == 0) {
                found = ki->ki_pid;
                break;
            }
        }
    free(buf);
    return found;
}

/* the service's page tables, read through the kernel's direct map of physical memory */
static int av_rw(uint64_t va, uint8_t *buf, uint64_t len, int write) {
    uint64_t e = g_av_cr3;
    for (int shift = 39; shift >= 12; shift -= 9) {
        const uint64_t idx = (va >> shift) & 511;
        if (kernel_copyout((intptr_t)(g_av_dmap + (e & PG_FRAME) + idx * 8), &e, 8))
            return -1;
        if (!(e & PG_V))
            return -1;
        if ((e & PG_PS) || shift == 12) {
            const uint64_t size = 1ull << shift;
            const uint64_t pa = (e & PG_FRAME & ~(size - 1)) | (va & (size - 1));
            if (size - (va & (size - 1)) < len)
                return -1;
            return write ? kernel_copyin(buf, (intptr_t)(g_av_dmap + pa), len)
                         : kernel_copyout((intptr_t)(g_av_dmap + pa), buf, len);
        }
    }
    return -1;
}

/* 0 when every site holds our bytes (patch) or the service's own. Every site must hold one of the two before
 * any is written. */
static int av_set(int patch) {
    const pid_t pid = av_pid();
    const intptr_t proc = pid > 0 ? kernel_get_proc(pid) : 0;
    uint64_t vmspace = 0, pml4u = 0, cr3 = 0;
    if (!proc || kernel_copyout(proc + KERNEL_OFFSET_PROC_P_VMSPACE, &vmspace, 8) ||
        kernel_copyout(vmspace + KERNEL_OFFSET_VMSPACE_VM_PMAP + 0x20, &pml4u, 8) ||
        kernel_copyout(vmspace + KERNEL_OFFSET_VMSPACE_VM_PMAP + 0x28, &cr3, 8) || !pml4u || !cr3)
        return -1;
    g_av_dmap = pml4u - cr3;
    g_av_cr3 = cr3;
    for (size_t i = 0; i < 3; i++) { /* look before leaping */
        uint8_t cur[14];
        const uint8_t *mine = g_av_sites[i].patch, *own = g_av_sites[i].orig;
        if (av_rw(g_av_sites[i].va, cur, g_av_sites[i].len, 0) != 0 ||
            (memcmp(cur, own, g_av_sites[i].len) != 0 && memcmp(cur, mine, g_av_sites[i].len) != 0))
            return -1;
    }
    for (size_t i = 0; i < 3; i++) {
        uint8_t bytes[14], cur[14];
        const uint8_t *want = patch ? g_av_sites[i].patch : g_av_sites[i].orig;
        if (av_rw(g_av_sites[i].va, cur, g_av_sites[i].len, 0) == 0 && memcmp(cur, want, g_av_sites[i].len) == 0)
            continue; /* already so: no write into running code */
        memcpy(bytes, want, g_av_sites[i].len);
        if (av_rw(g_av_sites[i].va, bytes, g_av_sites[i].len, 1) != 0 || av_rw(g_av_sites[i].va, cur, g_av_sites[i].len, 0) != 0 ||
            memcmp(cur, want, g_av_sites[i].len) != 0)
            return -1;
    }
    return 0;
}

static void av_ack(char c) {
    const int fd = open(AV_ACK, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd >= 0) {
        (void)!write(fd, &c, 1);
        close(fd);
    }
}

/* the game running: answer the module's AV_REQ once each time it asks (it sets AV_ACK to 'w' first). "1": the
 * service takes our bytes; "0": answered, the bytes stay (above). Not running: a request from a session that is over
 * may not patch the service */
static void av_gate_service(int game_running) {
    if (!game_running) {
        (void)unlink(AV_REQ);
        return;
    }
    char c = 0, a = 0;
    int fd = open(AV_REQ, O_RDONLY);
    if (fd < 0)
        return;
    if (read(fd, &c, 1) != 1)
        c = 0;
    close(fd);
    fd = open(AV_ACK, O_RDONLY);
    if (fd >= 0) {
        if (read(fd, &a, 1) != 1)
            a = 0;
        close(fd);
    }
    if ((c != '0' && c != '1') || a == c || a == 'x')
        return; /* nothing asked, or answered */
    if (c == '0') {
        av_ack('0');
        out("ps5-fg: PSVR2 gate: VR off - the service keeps our bytes until a reboot (no write into its running code)\n");
        return;
    }
    const int rc = g_av_state == 1 ? 0 : av_set(1);
    g_av_state = rc == 0 ? 1 : -1;
    av_ack(rc == 0 ? '1' : 'x');
    out("ps5-fg: PSVR2 gate (SceSysAvControl) patched -> %s\n", rc == 0 ? "ok" : "FAILED");
}

/* THE PS VR2 ROOM SETUP (owner 2026-12-11: each console crash on a game's exit meant the room setup again): the
 * tracker's files, kept aside in VR_ROOM_DST at each start when they changed. After the crash of 2026-12-11 the system
 * emptied their folder (its time 3 minutes before the new files' at the next room setup). Copied only; nothing is
 * written back (a restore would be a separate step). A set the tracker writes during the copy is not kept */
#define VR_ROOM_SRC "/system_data/priv/vrtracker2/nobackup"
#define VR_ROOM_DST VIVR_DIR "ps5-fg-vr-room"
static void vr_room_backup(void) {
    static const char *const F[] = {"SceMapDb.bin", "SceBoundaryDb.bin", "SceBoundaryMeta.bin"};
    enum { N = sizeof(F) / sizeof(F[0]) };
    struct stat s[N], d;
    char src[96], dst[96], tmp[104];
    for (int i = 0; i < N; i++) {
        snprintf(src, sizeof(src), VR_ROOM_SRC "/%s", F[i]);
        if (stat(src, &s[i]) != 0 || s[i].st_size <= 0)
            return; /* no room set up (or no PS VR2): nothing to keep */
    }
    int same = 1;
    for (int i = 0; i < N && same; i++) {
        snprintf(dst, sizeof(dst), VR_ROOM_DST "/%s", F[i]);
        same = stat(dst, &d) == 0 && d.st_size == s[i].st_size && d.st_mtime >= s[i].st_mtime;
    }
    if (same)
        return;
    (void)mkdir(VR_ROOM_DST, 0777);
    static uint8_t buf[1 << 16];
    for (int i = 0; i < N; i++) {
        snprintf(src, sizeof(src), VR_ROOM_SRC "/%s", F[i]);
        snprintf(dst, sizeof(dst), VR_ROOM_DST "/%s", F[i]);
        snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
        const int in = open(src, O_RDONLY);
        const int o = in >= 0 ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
        long long n = 0;
        ssize_t r = -1;
        while (o >= 0 && (r = read(in, buf, sizeof(buf))) > 0 && write(o, buf, (size_t)r) == r)
            n += r;
        if (in >= 0)
            close(in);
        if (o >= 0)
            close(o);
        struct stat after;
        const int changed = stat(src, &after) != 0 || after.st_mtime != s[i].st_mtime || after.st_size != s[i].st_size;
        if (o < 0 || r != 0 || n != (long long)s[i].st_size || changed || rename(tmp, dst) != 0) {
            (void)unlink(tmp);
            out("vr room: the PS VR2 room setup not kept: %s (%lld of %lld bytes%s)\n", F[i], n,
                (long long)s[i].st_size, changed ? ", written meanwhile" : "");
            return;
        }
    }
    char when[24] = "?";
    struct tm tmv;
    if (localtime_r(&s[0].st_mtime, &tmv))
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tmv);
    out("vr room: the PS VR2 room setup of %s kept in " VR_ROOM_DST " (map %lld KiB)\n", when,
        (long long)s[0].st_size / 1024);
}

/* the PS VR2 on USB, for the module (vr.inc VR_HMD_FILE): "1" connected, "0" not. The module's VR thread calls Hmd2
 * only while it reads "1": Hmd2 in a game marked as a PS VR2 title with no headset brings up the system's "you need
 * PlayStation VR2" screen (console 2026-12-04, a launch with the headset unplugged). A game not marked as a PS VR2 app
 * (patches.inc gp_vr_launch) is "0" too: Hmd2 refuses it. Written at the launch and every 2 s while the game runs, so
 * plugging it in mid-game still starts VR */
#define VR_HMD_FILE VIVR_DIR "ps5-fg-vr-hmd"
static void vr_hmd_note(void) {
    static int last = -1;
    static uint64_t next_ms = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const uint64_t now_ms = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    if (last >= 0 && now_ms < next_ms)
        return;
    next_ms = now_ms + 2000u;
    char where[24];
    const int on = g_gp_vr_app != 0 && gp_psvr2(where, sizeof(where));
    if (on == last)
        return;
    last = on;
    const int fd = open(VR_HMD_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd >= 0) {
        (void)!write(fd, on ? "1" : "0", 1);
        close(fd);
    }
    out("headset: %s\n", on                 ? "the PS VR2 is connected"
                         : g_gp_vr_app == 0 ? "no VR - the game is not marked as a PS VR2 app"
                                            : "the PS VR2 is not connected (VR waits for it)");
}
#endif
/* the live switches in /data that are not the normal settings: diagnostics that change what frame generation does
 * (nohudextra, hidegens, off, testpad, keep-pssr, ...). A forgotten one cost several test rounds (an 11.60 session's HUD
 * rules were off for days), so they are listed at every start. Not listed (v0.5.1): what the in-game menu writes - the
 * players' own settings - and the files the launcher and the payload keep there. */
static int switch_is_normal(const char *sw) {
    /* the menu's own rows (menu.inc flag_set, MVR_NUM / MVR_ON: the wheel's), and files the launcher, this payload and
     * the module write themselves (disclaimer-ok, game-patches.txt, events-prev.txt, pad.txt): listed as diagnostic
     * switches on every player's console until 2026-12-07 (issue #2's log) */
    static const char *const SAME[] = {"mvfg", "lsfg", "gens0", "gens1", "huddetect", "hudalways", "nostale", "nocut",
                                       "nohudmask", "lsfg-hdr", "stats", "nosuspend", "patches", "loader.txt",
                                       "loader-prev.txt", "auto.txt", "auto.pid", "autoarm", "armed.pid", "events.txt",
                                       "sensors.txt", "m2inj.txt", "preset-list.txt", "presets", "fsr3", "hybrid",
                                       "noguard", "rcas-low", "rcas-med", "rcas-high", "color-subtle", "color-vivid",
                                       "color-cinema", "wheel-rumble", "wheel-spring", "wheel-deadzone",
                                       "wheel-push-start-off", "wheel-windows", "disclaimer-ok", "game-patches.txt",
                                       "events-prev.txt", "pad.txt", "mvfg-autokill", "mvfg-paused.pid"};
    static const char *const START[] = {"flow", "patch-", "xml-"};
    for (size_t i = 0; i < sizeof(SAME) / sizeof(SAME[0]); i++)
        if (!strcmp(sw, SAME[i]))
            return 1;
    for (size_t i = 0; i < sizeof(START) / sizeof(START[0]); i++)
        if (!strncmp(sw, START[i], strlen(START[i])))
            return 1;
    return 0;
}
static void report_switches(void) {
    DIR *d = opendir(VIVR_DIR_NAME);
    if (!d)
        return;
    char list[512];
    size_t n = 0;
    list[0] = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        const char *name = e->d_name;
        if (strncmp(name, "ps5-fg-", 7) != 0)
            continue;
        const char *sw = name + 7;
        if (switch_is_normal(sw) || !strncmp(sw, "vr", 2)) /* the headset's settings (vr.inc) */
            continue;
        const int k = snprintf(list + n, sizeof(list) - n, " %s", sw);
        if (k > 0 && (size_t)k < sizeof(list) - n)
            n += (size_t)k;
    }
    closedir(d);
    if (n)
        out("NOTE: diagnostic switches are set in " VIVR_DIR_NAME " (ps5-fg-*):%s - remove them with setup_console.py --flags clear "
            "<name> unless you mean to test them\n", list);
}

int main(void) {
    (void)rename(LOG_PATH, LOG_PREV); /* the last report kept aside, this one starts fresh */
    vivr_dirs(); /* VIVR_DIR and the FM radio's marker (vivr_dirs.inc) */
    proc_set_name(ONE_PROC_NAME); /* listed (and endable) in a payload manager; how a newer send finds this one */
    signal(SIGPIPE, SIG_IGN); /* a dropped 9021 client must not kill us mid-run */
    (void)unlink(AV_REQ); /* no request from an earlier session */
#if !ONE_CONTROL
    (void)unlink(VR_HMD_FILE); /* a session's own: written once its game launches */
#endif
    out("ps5-fg: one payload (" ONE_NAME ") - catch the launch, wait for the game world, load frame generation\n");
    raise_rights();
    report_switches();
#if !ONE_CONTROL
    vr_room_backup();
#endif
#if ONE_TESTER
    if (!tester_dll_ok()) {
#if ONE_60
        why("Lossless Scaling's frame generation needs its Lossless.dll (3.2.2.0) in " VIVR_DIR "ps5-lsfg");
        out("Lossless Scaling's frame generation needs it: nothing done.\nps5-fg: done\n");
        return 1;
#else
        out("Going on without it: motion-vector frame generation and VR need none; the menu's LSFG generator stays "
            "unavailable.\n");
#endif
    }
#endif
    if (find_game() > 0) {
        why("the game was already running - close it, send this again, then launch it");
        out("the game is already running. Close it first, send this again, then launch it (the extra display buffers can "
            "only be added at launch). Nothing done.\nps5-fg: done\n");
        notify("VIVR: close the game first, then send VIVR again and launch it.\nThe extra display buffers can only be "
               "added at launch.");
        return 1;
    }
    /* a payload from an earlier send still waiting for the launch: this newer one replaces it (the game is closed,
     * checked above, so it has written nothing into the game yet) */
    if (kill_named(ONE_PROC_NAME) > 0) {
        usleep(300000);
        out("replaced an earlier payload that was waiting for the launch\n");
    }
    pid_t other = 0;
    if (!take_armed_lock(&other)) {
        why("another frame generation payload is already waiting for the launch");
        out("another ps5-fg payload (pid %d) is already waiting for the launch: nothing done\nps5-fg: done\n", (int)other);
        return 1;
    }
    if (unlink(AUTOARM_FLAG) == 0) {
        m2inj_wait_launch_s = -1;
        out("armed by the auto-launcher: launch the game whenever you like\n");
    }
    const int m2 = m2inj_main();
    if (m2 == 4) { /* the launch is upstream ps5-mvfg's (patches.inc gp_mvfg_has_launch said why): nothing written */
        out("ps5-fg: done\n");
        return 0;
    }
    if (m2 == 3) { /* m2inj: no profile - the firmware version could not be read (or a FW_REFUSE_UNKNOWN build) */
        const uint32_t fw = kernel_get_fw_version();
        char msg[160];
        if (!(fw & 0xffff0000u)) {
            out("The firmware version could not be read (%#x), so nothing was written into the game. Please report it "
                "with this file.\nps5-fg: done\n", fw);
            snprintf(msg, sizeof(msg), "Frame generation: the firmware version could not be read.\nNothing was changed.");
        } else {
            out("This build refuses untested firmware (%#x has no row in fw_profiles.h). Nothing was written into the "
                "game. To help add it, run fwprobe.elf twice and post both " VIVR_DIR "ps5-fwprobe-*.txt files (README, \"To "
                "add one\").\nps5-fg: done\n", fw);
            snprintf(msg, sizeof(msg), "Frame generation: firmware %x.%02x is not supported by this build.\nNothing was "
                     "changed.", (fw >> 24) & 0xff, (fw >> 16) & 0xff);
        }
        notify(msg);
        return 1;
    }
    if (m2 == 2 && g_cl_why[0]) { /* no room for our code (cave.inc): what uses it, by name - a relaunch alone does
                                   * not help */
        why(g_cl_why);
        out("The game check refused it: no room for frame generation's code at the end of the game's code (the \"code "
            "area\" lines above name what uses it). Nothing was written.\nSwitch some of those patches off, close the "
            "game and launch it again.\nps5-fg: done\n");
        char msg[400];
        const char *list = strstr(g_cl_why, "off: ");
        snprintf(msg, sizeof(msg), "VIVR could not load: other patches fill the space its code needs. Switch some off:\n%s",
                 list ? list + 5 : g_cl_why);
        notify(msg);
        return 1;
    }
    if (m2 == 2) {
        why("the game check refused this launch (a site we change is not as expected)");
        out("The game check refused it (the \"game check\" and \"code area\" lines above say why; on 13.60 with the\n"
            "game's own eboot, also a site to change that is not as expected): nothing was written.\n"
            "Close the game and send this again after a fresh launch.\nps5-fg: done\n");
        notify("VIVR: frame generation could not load - the game check refused this launch.\nClose the game and launch it "
               "again.");
        return 1;
    }
    if (m2 != 0) {
        why("the launch hook did not complete");
        out("the launch hook did not complete (see the m2inj lines). Close the game and send this again.\n"
            "ps5-fg: done\n");
        notify("VIVR: frame generation could not load - the launch hook did not complete.\nClose the game and launch it "
               "again.");
        return 1;
    }
    const pid_t pid = find_game();
    const uintptr_t base = pid > 0 ? (uintptr_t)kernel_dynlib_mapbase_addr(pid, 0) : 0;
    struct reg_shared rs;
    /* the hook finishes the combined registration on the game's thread; give it a moment instead of a single read */
    for (int i = 0; base && i < 400; i++) {
        if (rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) == 0 && rs.magic == REG_MAGIC && rs.expanded)
            break;
        sleep_ms(25);
    }
    if (!base || rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) != 0 || rs.magic != REG_MAGIC || !rs.expanded) {
        why("the extra display buffers were not registered - frame generation has nowhere to show its frames");
        out("the extra display buffers are not registered (pid %d, expanded %lu): frame generation cannot show its "
            "frames. Close the game and send this again.\nps5-fg: done\n",
            (int)pid, (unsigned long)(base ? rs.expanded : 0));
        notify("VIVR: frame generation could not load - the extra display buffers were not registered.\nClose the game "
               "and launch it again.");
        return 1;
    }
    out("launch hooked: pid %d, %lu display buffers\n", (int)pid, (unsigned long)rs.final_count);
    watch_registrations(pid, base, "at launch"); /* item 62: the first one, as a baseline */
    if (!wait_for_world(pid, base)) {
        why("the game never reached its world - the loader gave up before loading frame generation");
        notify("VIVR: frame generation did not load - the game never reached its world.\nClose the game and launch it "
               "again.");
        out("ps5-fg: done\n");
        return 1;
    }
    if (find_game() != pid) {
        out("the game restarted (pid changed): its new instance has no extra buffers. Close it, send this again.\n"
            "ps5-fg: done\n");
        return 1;
    }
#if ONE_CONTROL
    out("CONTROL BUILD: the game reached its world with the launch hook in and none of our memory taken. Watching it "
        "for 60 s more; nothing is loaded.\n");
    for (int i = 0; i < 60 * 40 && proc_stopped(pid) >= 0; i++) {
        sleep_ms(25);
        poll_alloc_log(pid, base);
    }
    out("control: the game is %s\nps5-fg: done\n", proc_stopped(pid) >= 0 ? "still running" : "gone");
    return 0;
#else
    if (debugger_port_taken()) {
        struct stat st;
        if (stat(NODBGWAIT_FLAG, &st) == 0) {
            out("a debugger payload is running (port %d taken): loading at once (" NODBGWAIT_FLAG ")\n", DBG_PORT);
        } else {
            out("a debugger payload is running (port %d taken, ps5debug): frame generation loads %d s after the world, so "
                "a tool that writes into the game when the world appears has finished first (" NODBGWAIT_FLAG ": load at "
                "once)\n", DBG_PORT, DBG_WAIT_S);
            notify("VIVR: a debugger is running - frame generation loads in 25 seconds.\nKeep playing, do not close the "
                   "game.");
            for (int i = 0; i < DBG_WAIT_S * 40; i++) {
                sleep_ms(25);
                poll_alloc_log(pid, base);
                if (i % 40 == 39 && proc_stopped(pid) < 0) {
                    why("the game closed while frame generation waited for the debugger's tool");
                    out("the game closed while frame generation waited for the debugger's tool\nps5-fg: done\n");
                    return 1;
                }
            }
            if (find_game() != pid) {
                why("the game restarted while frame generation waited for the debugger's tool");
                out("the game restarted while frame generation waited: close it and send this again\nps5-fg: done\n");
                return 1;
            }
            out("waited %d s for the debugger's tool -> loading frame generation\n", DBG_WAIT_S);
        }
    }
    watch_registrations(pid, base, "before the module load");
    if (rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) != 0 || !rs.expanded) {
        why("the game dropped the extra display buffers and re-registered only its own");
        out("the game re-registered its display buffers without ours (registrations %lu): frame generation cannot "
            "show its frames. Close the game and send this again.\nps5-fg: done\n",
            (unsigned long)rs.seen_calls);
        notify("VIVR: frame generation could not load - the game dropped the extra display buffers.\nClose the game and "
               "launch it again.");
        return 1;
    }
    install_cam_hook(pid, base); /* VR step 3: inert until the module arms it */
    vr_hmd_note();               /* before the module: its VR thread reads it */
    const int r = m3b3c_main();
    watch_registrations(pid, base, "during the module load");
    /* the loader's verdict, in words (its own lines above are marked "module:") */
    if (r == 5)
        out("The module started in the game, but its marker file in /data is missing: on this console the game seems unable "
            "to WRITE /data. Frame generation may still run, but its log (ps5-worker.txt), the menu's settings and the "
            "overlay need /data. Please report your jailbreak / HEN with this file.\n");
    else if (r == 4)
        out("The module started in the game but its start-up failed (see the module_start line above): frame generation "
            "is not running.\n");
    else if (r == 6)
        out("The module did not finish starting within 6 minutes: frame generation is not running.\n");
    else if (r != 0)
        out("The module was not started (see the module: lines above): frame generation is not running.\n");
    if (r != 0 && r != 5) {
        /* the reason in words (upstream 922c712), not only "the log says why" - the module never loaded, so the
         * auto-launcher is past its pre-launch wait and will not notify: do it here */
        char reason[200] = "", msg[400];
        if (r == 4)
            snprintf(reason, sizeof(reason), "its start-up failed inside the game");
        else if (r == 6)
            snprintf(reason, sizeof(reason), "it did not finish starting within 6 minutes");
        else
            module_reason(reason, sizeof(reason));
        why(reason[0] ? reason : "the module did not start (see the module: lines)");
        if (reason[0])
            snprintf(msg, sizeof(msg), "VIVR: frame generation did not start -\n%s.\nClose the game and launch it again.",
                     reason);
        else
            snprintf(msg, sizeof(msg), "VIVR: frame generation did not start.\nClose the game and launch it again; the "
                     "loader log says why.");
        notify(msg);
    }
#if !ONE_60 /* the 30->60 module has no overlay */
    if (r == 0 || r == 5)
        sensors_start(pid);
#endif
#if !ONE_60 /* the 30->60 module has no apply hook to publish the inputs */
    if (r == 0 || r == 5)
        report_inputs(pid, base);
#endif
    /* item 62: keep watching while the frame loop starts flipping our buffers; the module's PSVR2 thread starts
     * with the module and asks for the AV service within a second or two */
    for (int i = 0; i < ONE_REG_WATCH_S * 2 && proc_stopped(pid) >= 0; i++) {
        watch_registrations(pid, base, "after the module load");
        av_gate_service(1);
        vr_hmd_note();
        sleep_ms(500);
    }
    {
        struct reg_shared rs;
        if (rd(pid, base + VA_REG_DATA, &rs, sizeof(rs)) == 0 && rs.magic == REG_MAGIC)
            out("registrations seen in total: %lu, ours appended to %lu of them (last rc %ld)\n",
                (unsigned long)rs.seen_calls, (unsigned long)rs.expand_count, (long)rs.expand_rc);
    }
    out("module loader returned %d\nps5-fg: done\n", r);
    /* the PSVR2 gate, served while the game runs (the module asks for it whenever the VR flag turns on; the service
     * keeps it until a reboot), and the headset's presence. The armed lock goes first: the auto-launcher arms the next
     * launch meanwhile */
    if (r == 0 || r == 5) {
        drop_armed_lock();
        while (lock_proc_start(pid) >= 0) {
            av_gate_service(1);
            vr_hmd_note();
            sleep_ms(250);
        }
        av_gate_service(0);
    }
#if !ONE_60
    sensors_finish();
#endif
    return r;
#endif
}
