/* ps5fg_auto.c - the resident auto-launcher for the one payload (native/one). Send it once (or put it in the payload
 * manager's autoload): it stays running and arms frame generation for every game launch, so there is no
 * "send, then launch within 2 minutes" any more. Idea and loop shape from LPZ Framegen's auto launcher (Lilpez,
 * GPL-3.0); written for this project.
 *
 * Each cycle, with the game closed:
 *   1. the crash fallback: if the last session loaded frame generation but ended before it ran properly (the marker
 *      GUARD is still there), this launch is left alone - the game starts without it - and the next one tries again;
 *   2. otherwise it writes AUTOARM_FLAG and sends the embedded payload to the local ELF loader (127.0.0.1:9021). The
 *      payload sees the flag and waits for the launch with no time limit (m2inj), hooks it, and loads the module once
 *      the game is in the world;
 *   3. while the game runs: when the payload reports the module loaded, GUARD is created; when the module's run log
 *      (/data/vivr/ps5-lsfg-run.txt, rewritten by both the 120 and the 30 -> 60 module) shows HEALTHY_GEN generated
 *      frames, GUARD is removed again;
 *   4. when the game closes, the next cycle starts.
 * One launcher at a time (AUTO_LOCK); one armed payload at a time (the payload's own lock, ps5fg.c ARMED_LOCK). */
#include <errno.h>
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
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#include "../vivr_dir.h"
#include "../vivr_dirs.inc"

#define TITLE_ID "PPSA38500"
#define AUTHID_DEBUGGER UINT64_C(0x4800000000010003)
#define LOG_PATH VIVR_DIR "ps5-fg-auto.txt"
#define AUTO_LOCK VIVR_DIR "ps5-fg-auto.pid"
#define AUTOARM_FLAG VIVR_DIR "ps5-fg-autoarm"   /* read and removed by the payload (ps5fg.c) */
#define LOADER_LOG VIVR_DIR "ps5-fg-loader.txt"  /* the payload's report */
#define LOADER_PREV VIVR_DIR "ps5-fg-loader-prev.txt" /* the last session's report, kept when the launcher arms again */
#define RUN_LOG VIVR_DIR "ps5-lsfg-run.txt"      /* the module's counters: "flips=N gen=N ..." on the first line */
#define GUARD VIVR_DIR "ps5-fg-guard"            /* frame generation loaded, not yet seen running properly */
#define AUTO_STOP VIVR_DIR "ps5-fg-auto-stop"     /* a newer launcher asks this one to exit */
#define ARMED_LOCK VIVR_DIR "ps5-fg-armed.pid"   /* the payload that waits for the launch (ps5fg.c) */
/* /data's root (ps5-fg-auto.pid, -auto-stop, -armed.pid, -autoarm) is upstream ps5-mvfg's (v0.8, the same file names):
 * not touched - until v0.2.2 the handover wrote its stop file there and ended its launcher by name */
#define HEALTHY_GEN 300                       /* generated frames that count as "running properly" (5-10 s) */

/* the payload, embedded at build time (build.sh copies it to a path without spaces) */
#ifndef PAYLOAD_ELF
#error "build with -DPAYLOAD_ELF=\"<path to ps5-fg.elf>\" (native/auto/build.sh)"
#endif
__asm__(".section .rodata\n.balign 16\n.global g_payload\ng_payload:\n.incbin \"" PAYLOAD_ELF "\"\n"
        ".global g_payload_end\ng_payload_end:\n.previous\n");
extern const unsigned char g_payload[], g_payload_end[];

typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char title_id[10];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

/* on-screen notification (ps5-payload-sdk samples/hello_world, as native/m2r/fwprobe.c) */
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

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    klog_printf("ps5-fg-auto: %s", line);
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0777);
    if (fd >= 0) {
        char stamp[32];
        const time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        const int n = (int)strftime(stamp, sizeof(stamp), "%H:%M:%S ", &tm);
        (void)!write(fd, stamp, (size_t)n);
        (void)!write(fd, line, strlen(line));
        close(fd);
    }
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

/* the game's eboot process (title PPSA38500), or 0 */
static pid_t find_game(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0)
        return 0;
    len += len / 4;
    uint8_t *buf = malloc(len);
    if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
        free(buf);
        return 0;
    }
    pid_t found = 0;
    for (uint8_t *p = buf; p + sizeof(int) <= buf + len;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        app_info_t ai;
        memset(&ai, 0, sizeof(ai));
        /* as native/one/ps5fg.c: the title ID's offset in the app-info record is not fixed, so search all of it */
        if (sceKernelGetAppInfo(ki->ki_pid, &ai) == 0 && strstr(ki->ki_comm, "eboot") != NULL)
            for (size_t o = 0; o + 9 <= sizeof(ai); o++)
                if (memcmp((const char *)&ai + o, TITLE_ID, 9) == 0)
                    found = ki->ki_pid;
        p += ki->ki_structsize;
    }
    free(buf);
    return found;
}

static int exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}
static void touch(const char *path) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd >= 0)
        close(fd);
}
/* the first `cap` bytes of a small text file, NUL-terminated; 0 = not readable */
static int read_text(const char *path, char *buf, size_t cap) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    buf[n > 0 ? n : 0] = 0;
    return n > 0;
}
static int file_has(const char *path, const char *needle) {
    static char buf[65536];
    return read_text(path, buf, sizeof(buf)) && strstr(buf, needle) != NULL;
}
/* why the payload stopped before the launch, for the notification (upstream 922c712: "could not arm. See ..." said
 * nothing): its last "why: " line (one/ps5fg.c why()), else - a payload from before that line existed - the line right
 * before its "ps5-fg: done", which is where every stop writes what happened. Empty when neither is there. */
static void loader_reason(char *res, size_t cap) {
    static char buf[65536];
    res[0] = 0;
    if (cap < 2 || !read_text(LOADER_LOG, buf, sizeof(buf)))
        return;
    const char *w = NULL;
    for (const char *p = buf; (p = strstr(p, "why: ")) != NULL; p += 5)
        if (p == buf || p[-1] == '\n')
            w = p + 5;
    if (!w) {
        const char *d = strstr(buf, "\nps5-fg: done");
        if (!d)
            return;
        w = d;
        while (w > buf && w[-1] != '\n')
            w--;
    }
    size_t n = strcspn(w, "\r\n");
    if (n >= cap)
        n = cap - 1;
    while (n > 0 && (w[n - 1] == '.' || w[n - 1] == ' '))
        n--; /* the notification adds its own full stop */
    memcpy(res, w, n);
    res[n] = 0;
}
/* the loader report's last non-empty line (where it got to), for a session it never stopped in */
static void loader_last_line(char *res, size_t cap) {
    static char buf[65536];
    res[0] = 0;
    if (cap < 2 || !read_text(LOADER_LOG, buf, sizeof(buf)))
        return;
    size_t end = strlen(buf);
    while (end > 0 && (buf[end - 1] == '\n' || buf[end - 1] == '\r' || buf[end - 1] == ' '))
        end--;
    size_t start = end;
    while (start > 0 && buf[start - 1] != '\n')
        start--;
    const size_t n = end - start < cap - 1 ? end - start : cap - 1;
    memcpy(res, buf + start, n);
    res[n] = 0;
}
/* real frames the module handled so far ("flips=N" starts the run log's first line); -1 = not there yet */
static long run_flips(void) {
    char buf[1024];
    if (!read_text(RUN_LOG, buf, sizeof(buf)) || strncmp(buf, "flips=", 6) != 0)
        return -1;
    return strtol(buf + 6, NULL, 10);
}
/* generated frames so far, from the module's run log ("... gen=N ..." on its first line); -1 = not there yet */
static long run_generated(void) {
    char buf[1024];
    if (!read_text(RUN_LOG, buf, sizeof(buf)))
        return -1;
    const char *g = strstr(buf, " gen=");
    return g ? strtol(g + 5, NULL, 10) : -1;
}

/* send the embedded payload to the local ELF loader */
static int send_payload(void) {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -errno;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(9021);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        const int e = errno;
        close(s);
        return -e;
    }
    int rc = 0;
    for (const unsigned char *p = g_payload; p < g_payload_end;) {
        const size_t n = (size_t)(g_payload_end - p) > 65536 ? 65536 : (size_t)(g_payload_end - p);
        const ssize_t w = write(s, p, n);
        if (w <= 0) {
            rc = -EIO;
            break;
        }
        p += w;
    }
    close(s);
    return rc;
}

#include "../one/locks.inc" /* the lock files, with the owner's start time (shared with the one payload) */
#include "../one/mvfg_coexist.inc" /* VIVR next to upstream ps5-mvfg: who takes a launch */

static int alive(pid_t p) {
    return p > 0 && p != getpid() && (kill(p, 0) == 0 || errno == EPERM);
}
static pid_t pid_in(const char *path) {
    char b[16] = {0};
    return read_text(path, b, sizeof(b)) ? (pid_t)atoi(b) : 0;
}
/* one launcher at a time: a newer one replaces the running one (asks it to exit; one that does not is ended after
 * 6 s - only when its lock's start time proves the pid is still that launcher). By its lock in VIVR_DIR, which an older
 * VIVR named like ps5-mvfg (locks.inc) keeps too, and by VIVR's own process name. */
static void take_auto_lock(void) {
    int verified = 0;
    pid_t p = lock_owner(AUTO_LOCK, &verified);
    if (p == getpid())
        p = 0;
    /* the lock names this launcher first: the old one exits when it sees AUTO_STOP and a lock that is not its own */
    lock_write(AUTO_LOCK);
    if (p > 0) {
        touch(AUTO_STOP);
        for (int i = 0; i < 12 && alive(p); i++)
            usleep(500000);
        if (alive(p)) {
            if (verified) {
                (void)kill(p, SIGKILL);
                usleep(300000);
            } else
                logf_("the old launcher (pid %d, an older build's lock) did not exit; not forced\n", (int)p);
        }
        logf_("replaced the running launcher (pid %d)\n", (int)p);
    }
    /* any other launcher by name: one whose lock was overwritten or could not be verified */
    if (kill_named(AUTO_PROC_NAME) > 0) {
        usleep(300000);
        logf_("ended an older launcher found by name\n");
    }
    {
        /* a payload an older launcher armed carries the old build: with the game closed it is only waiting - end it,
         * so this launcher arms its own (with the game running it may be loading: leave it). By a verified lock, or by
         * name. */
        int armed_verified = 0;
        const pid_t armed = lock_owner(ARMED_LOCK, &armed_verified);
        if (armed > 0 && armed_verified && find_game() <= 0) {
            (void)kill(armed, SIGKILL);
            usleep(300000);
            (void)unlink(ARMED_LOCK);
            (void)unlink(AUTOARM_FLAG);
            logf_("stopped the payload the old launcher had armed (pid %d)\n", (int)armed);
        }
        /* an armed payload found by name, with the game closed: it carries an older build */
        if (find_game() <= 0 && kill_named(ONE_PROC_NAME) > 0) {
            usleep(300000);
            (void)unlink(ARMED_LOCK);
            (void)unlink(AUTOARM_FLAG);
            logf_("stopped an armed payload found by name\n");
        }
    }
    (void)unlink(AUTO_STOP);
}
/* a newer launcher took over: exit (checked in every wait) */
static void check_stop(void) {
    if (exists(AUTO_STOP) && pid_in(AUTO_LOCK) != getpid()) {
        logf_("a newer launcher took over - exiting\n");
        exit(0);
    }
}
static void nap(unsigned s) {
    sleep(s);
    check_stop();
}

/* VIVR next to upstream ps5-mvfg (mvfg_coexist.inc), every second while the game is closed: the autokill switch ends
 * ps5-mvfg; otherwise its armed loader is paused while a PS VR2 is connected and VR is on (the next launch is VIVR's),
 * and resumed once not (the next launch is ps5-mvfg's). Every step checks the game is still closed. Within
 * MVFG_SETTLE_S of the game closing nothing is ended or resumed, and no ps5-mvfg process that was there while the game
 * ran is paused (it may still be finishing with the game); a loader ps5-mvfg's launcher armed since then has touched
 * nothing and is paused right away - else a flat session followed by a VR launch within 20 s went to ps5-mvfg. */
static long long g_game_closed_at = -1; /* mono_s() when the game last closed; -1 = not seen running */
static pid_t g_mvfg_session[8];         /* ps5-mvfg's loaders seen while the game ran */
static int g_mvfg_session_n;
static void mvfg_note_session(void) { /* while the game runs */
    pid_t pid[8];
    const int n = proc_named(MVFG_ONE_NAME, pid, NULL, 8);
    for (int i = 0; i < n; i++) {
        int known = 0;
        for (int j = 0; j < g_mvfg_session_n; j++)
            known |= g_mvfg_session[j] == pid[i];
        if (!known && g_mvfg_session_n < 8)
            g_mvfg_session[g_mvfg_session_n++] = pid[i];
    }
}
/* ps5-mvfg's loader that may be paused now: running, and while settling not one from the session that just ended */
static pid_t mvfg_pausable(int settling) {
    pid_t pid[8];
    int state[8];
    const int n = proc_named(MVFG_ONE_NAME, pid, state, 8);
    for (int i = 0; i < n; i++) {
        int session = 0;
        for (int j = 0; settling && j < g_mvfg_session_n; j++)
            session |= g_mvfg_session[j] == pid[i];
        if (state[i] != MVFG_SSTOP && !session)
            return pid[i];
    }
    return 0;
}
static long long mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec;
}
static int proc_state(pid_t pid) { /* ki_stat, or -1 when gone */
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    unsigned char buf[8192]; /* the kernel's kinfo_proc can be larger than the SDK's (locks.inc) */
    size_t len = sizeof(buf);
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len < sizeof(struct kinfo_proc))
        return -1;
    const struct kinfo_proc *kp = (const struct kinfo_proc *)buf;
    return kp->ki_pid == pid ? kp->ki_stat : -1;
}
/* sig (SIGSTOP / SIGCONT) to pid until its state says it took (a pending stop can stick: Swordpdf/PS5SX2
 * disc_speed8.c retries the same way); 1 = it did */
static int mvfg_signal(pid_t pid, int sig) {
    for (int i = 0; i < 10; i++) {
        if (kill(pid, sig) != 0)
            return 0;
        for (int j = 0; j < 10; j++) {
            const int st = proc_state(pid);
            if (st < 0)
                return 0;
            if ((st == MVFG_SSTOP) == (sig == SIGSTOP))
                return 1;
            usleep(10000);
        }
    }
    return 0;
}
static void mvfg_resume(pid_t pid, const char *why) {
    if (mvfg_signal(pid, SIGCONT))
        logf_("ps5-mvfg's loader (pid %d) resumed: %s - the next launch is ps5-mvfg's\n", (int)pid, why);
    else
        logf_("ps5-mvfg's loader (pid %d) could not be resumed (%s); end it and send ps5-mvfg again\n", (int)pid, why);
    (void)unlink(MVFG_PAUSED);
}
static void mvfg_watch(void) {
    const int settling = g_game_closed_at >= 0 && mono_s() - g_game_closed_at < MVFG_SETTLE_S;
    int verified = 0;
    pid_t paused = lock_owner(MVFG_PAUSED, &verified);
    if (paused > 0 && (!verified || proc_state(paused) != MVFG_SSTOP))
        paused = 0; /* gone, a pid reused, or resumed by someone else */
    if (paused <= 0 && exists(MVFG_PAUSED))
        (void)unlink(MVFG_PAUSED);
    if (exists(MVFG_AUTOKILL)) {
        if (settling)
            return;
        /* the launcher first: it would send a new loader */
        const int n = kill_named(MVFG_AUTO_NAME) + kill_named(MVFG_ONE_NAME);
        if (n > 0) {
            (void)unlink(MVFG_PAUSED);
            logf_("ended ps5-mvfg (%d process%s; %s is there): VIVR takes every launch\n", n, n == 1 ? "" : "es",
                  MVFG_AUTOKILL);
            notify("VIVR: ps5-mvfg ended (" MVFG_AUTOKILL ").\nVIVR starts the game, with or without the PS VR2.");
        }
        return;
    }
    char where[24];
    const int vr = !exists(VIVR_DIR "ps5-fg-vr-off") && gp_psvr2(where, sizeof(where));
    if (!vr) {
        if (paused > 0 && !settling && find_game() <= 0)
            mvfg_resume(paused, exists(VIVR_DIR "ps5-fg-vr-off") ? "VR is off" : "no PS VR2 connected");
        return;
    }
    const pid_t mvfg = mvfg_pausable(settling);
    if (mvfg <= 0 || find_game() > 0)
        return;
    if (!mvfg_signal(mvfg, SIGSTOP)) {
        logf_("ps5-mvfg's loader (pid %d) could not be paused: a launch now is ps5-mvfg's, flat\n", (int)mvfg);
        return;
    }
    if (find_game() > 0) { /* the game started meanwhile: ps5-mvfg may be writing into it - let it finish */
        (void)mvfg_signal(mvfg, SIGCONT);
        logf_("the game started while pausing ps5-mvfg's loader (pid %d): resumed, this launch is ps5-mvfg's\n",
              (int)mvfg);
        return;
    }
    if (paused > 0 && paused != mvfg) /* an older paused one (ps5-mvfg sent again): it stays paused, untracked */
        logf_("ps5-mvfg's loader pid %d stays paused (a newer one, pid %d, is tracked now)\n", (int)paused, (int)mvfg);
    lock_write_pid(MVFG_PAUSED, mvfg);
    logf_("ps5-mvfg's loader (pid %d) paused: a PS VR2 is connected (%s) - the next launch is VIVR's\n", (int)mvfg,
          where);
    notify("VIVR: PS VR2 connected - ps5-mvfg paused, VIVR starts the game in VR.\n"
           "Unplug the headset to give the launch back to ps5-mvfg.");
}

#include "../one/sensors.inc" /* the stats overlay's readings (shared with the one payload, ps5fg.c) */
#include "wheel_usb.inc" /* a Logitech wheel's centring spring over USB through usbfs, as OmniPad-PS5 talks to USB pads */

/* the readings, once a second while the overlay is on and the game runs */
static void *sensors_thread(void *arg) {
    (void)arg;
    sensors_resolve();
    int logged = 0;
    for (;;) {
        sleep(1);
        if (!sensors_wanted() || find_game() <= 0) {
            sensors_reset();
            continue;
        }
        char diag[384];
        sensors_sample(diag, sizeof(diag));
        if (logged++ == 2) /* once, with the CPU use known */
            logf_("sensors: %s", diag);
    }
    return NULL;
}

int main(void) {
    vivr_dirs(); /* VIVR_DIR and the FM radio's marker (vivr_dirs.inc) */
    proc_set_name(AUTO_PROC_NAME); /* listed (and endable) in a payload manager; how a newer launcher finds this one */
    signal(SIGPIPE, SIG_IGN); /* the sender of this payload may disconnect at any time */
    raise_rights();
    (void)unlink(LOG_PATH);
    take_auto_lock();
    {
        pthread_t th;
        if (pthread_create(&th, NULL, sensors_thread, NULL) == 0) /* the stats overlay's readings */
            pthread_detach(th);
    }
    {
        pthread_t th;
        if (pthread_create(&th, NULL, wheel_usb_thread, NULL) == 0) /* the wheel's spring over USB (wheel_usb.inc) */
            pthread_detach(th);
    }
    logf_("resident (payload %zu bytes embedded)\n", (size_t)(g_payload_end - g_payload));
    printf("ps5-fg-auto: resident. Launch the game whenever you like; frame generation comes on by itself.\n"
           "Log: %s\n", LOG_PATH);
    fflush(stdout);
    notify("VIVR is running.\nStart the game whenever you like.");
    /* the disclaimer (README), until it is accepted in the in-game menu (owner 2026-12-05: "disclaimer on first launch") */
    if (!exists(VIVR_DIR "ps5-fg-disclaimer-ok"))
        notify("VIVR is an unofficial fan mod, not affiliated with Rockstar Games, Take-Two or Sony.\n"
               "Use at your own risk: the authors are not responsible for your console, saves or account.");
    for (unsigned cycle = 1;; cycle++) {
        if (find_game() > 0) {
            logf_("cycle %u: the game is running - waiting for it to close (frame generation arms with the game closed)\n",
                  cycle);
            g_mvfg_session_n = 0;
            while (find_game() > 0) {
                mvfg_note_session();
                nap(2);
            }
            g_game_closed_at = mono_s();
            nap(2);
        }
        if (exists(GUARD)) {
            (void)unlink(GUARD);
            logf_("cycle %u: the last session loaded frame generation but ended before it ran properly - this launch "
                  "runs without it, the next one tries again\n", cycle);
            notify("Frame generation did not start properly last time.\nThis launch runs without it; the next one "
                   "tries again.");
            pid_t pid = 0;
            while ((pid = find_game()) <= 0)
                nap(2);
            g_mvfg_session_n = 0;
            while (find_game() == pid) {
                mvfg_note_session();
                nap(2);
            }
            g_game_closed_at = mono_s();
            continue;
        }
        (void)unlink(RUN_LOG); /* this session's counters only */
        const pid_t armed = lock_owner(ARMED_LOCK, NULL);
        if (armed > 0 && armed != getpid()) {
            logf_("cycle %u: a payload is already armed (pid %d) - waiting for the game launch\n", cycle, (int)armed);
        } else {
            /* the payload writes a new report; never read the last session's - but keep it: a game that crashed before
             * frame generation loaded has only those lines (where our code went, what was refused) */
            if (rename(LOADER_LOG, LOADER_PREV) == 0)
                logf_("cycle %u: the last session's loader report is kept as %s\n", cycle, LOADER_PREV);
            touch(AUTOARM_FLAG);
            const int rc = send_payload();
            if (rc != 0) {
                (void)unlink(AUTOARM_FLAG);
                logf_("cycle %u: could not reach the ELF loader on 127.0.0.1:9021 (%d) - retrying in 10 s\n", cycle, rc);
                nap(10);
                continue;
            }
            logf_("cycle %u: frame generation armed - waiting for the game launch\n", cycle);
        }
        pid_t pid = 0;
        int reported = 0;
        while ((pid = find_game()) <= 0) {
            /* the payload stopped before the game started (e.g. no Lossless.dll for a tester build): say so once */
            if (!reported && file_has(LOADER_LOG, "has no profile in fw_profiles.h")) { /* m2inj's line */
                /* no row for this firmware: re-arming at every launch can never work (the payload already showed
                 * a notification saying so) - stop instead of failing again each time */
                logf_("cycle %u: this firmware has no profile in this build - the launcher stops (see %s)\n", cycle,
                      LOADER_LOG);
                exit(0);
            }
            if (!reported && file_has(LOADER_LOG, "ps5-fg: done")) {
                reported = 1;
                char reason[240], msg[400];
                loader_reason(reason, sizeof(reason));
                logf_("cycle %u: the payload stopped before the launch%s%s - see %s\n", cycle, reason[0] ? ": " : "",
                      reason, LOADER_LOG);
                if (reason[0])
                    snprintf(msg, sizeof(msg), "VIVR: frame generation could not arm -\n%s.", reason);
                else
                    snprintf(msg, sizeof(msg), "VIVR: frame generation could not arm.\nSee " VIVR_DIR
                             "ps5-fg-loader.txt.");
                notify(msg);
            }
            mvfg_watch();
            nap(1);
        }
        logf_("cycle %u: the game started (pid %d)\n", cycle, (int)pid);
        int loaded = 0, healthy = 0, off = 0;
        g_mvfg_session_n = 0;
        while (find_game() == pid) {
            mvfg_note_session();
            if (!loaded && file_has(LOADER_LOG, "module loader returned 0")) {
                loaded = 1;
                touch(GUARD);
                logf_("cycle %u: frame generation loaded\n", cycle);
            }
            if (loaded && !healthy) {
                /* generation switched off in the menu (gens0): no generated frames is expected, so judge the session
                 * by real frames - the module still counts them, and a bring-up crash still leaves the guard */
                const int gen_off = exists(VIVR_DIR "ps5-fg-gens0");
                const long n = gen_off ? run_flips() : run_generated();
                if (n >= HEALTHY_GEN) {
                    healthy = 1;
                    off = gen_off;
                    (void)unlink(GUARD);
                    logf_("cycle %u: frame generation running (%ld %s)\n", cycle, n,
                          gen_off ? "real frames, generation switched off" : "generated frames");
                }
            }
            nap(2);
        }
        g_game_closed_at = mono_s();
        /* not loaded: the reason into this log too, from the loader's report while it is still this session's (the
         * next arming moves it to LOADER_PREV) - issue #2: both reporters sent the next cycle's 6-line header. Its
         * why: line, else (no stop: e.g. still waiting for the game world) the report's last line. The loader notices
         * the exit on its own poll and writes its why: line then: up to 5 s for its end first (issue #5, 2026-12-08: read
         * as the game went, the reason was its last line so far, "mprotect ... RWX -> 0", a step that had worked) */
        char reason[240] = "";
        if (!loaded) {
            for (int w = 0; w < 5 && !file_has(LOADER_LOG, "ps5-fg: done"); w++)
                nap(1);
            loader_reason(reason, sizeof(reason));
            if (!reason[0])
                loader_last_line(reason, sizeof(reason));
        }
        logf_("cycle %u: the game closed (frame generation %s%s%s)\n", cycle,
              healthy ? (off ? "ran, generation switched off" : "ran")
              : loaded ? "loaded but never ran properly - the next launch runs without it"
                       : "not loaded - its loader report stays as " LOADER_PREV " after the next arming",
              reason[0] ? "; the loader: " : "", reason);
        nap(2);
    }
    return 0;
}
