/* mvfg_coexist.inc - VIVR next to upstream ps5-mvfg (Swordpdf/ps5-mvfg) on one console. Included after locks.inc by
 * native/one/ps5fg.c (the loader) and native/auto/ps5fg_auto.c (the launcher).
 *
 * Both projects arm a loader that catches the game's launch (polling every 30 ms) and injects its own module: two at
 * one launch would collide. Since VIVR has its own process names (locks.inc), ps5-mvfg's names (the same in v0.8 and
 * v0.10) mean ps5-mvfg, and the two share a launch this way:
 *  - no PS VR2 (or VR off): the launch is ps5-mvfg's, with its own settings. VIVR's loader writes nothing when it finds
 *    ps5-mvfg's loader armed and running (patches.inc one_patch_game -> m2inj returns 4).
 *  - a PS VR2 on USB with the game closed: VIVR's launcher pauses ps5-mvfg's armed loader (SIGSTOP), so the launch is
 *    VIVR's, and lets it go on (SIGCONT) once the headset is gone - only with the game closed (MVFG_SETTLE_S after it
 *    closed): a loader resumed while the game runs would hook a launch VIVR already owns. Pausing instead of ending it,
 *    because ps5-mvfg's launcher sends a new loader when its loader is gone (upstream ps5fg_auto.c, the armed lock).
 *    NOT IDEAL: one project pausing the other's process, timed by polling, untested across rest mode. The proper fix is
 *    a shared check both projects honour (e.g. a "this launch is claimed" file taken with O_EXCL before any write) -
 *    to be proposed to ps5-mvfg; this is the one-sided version until then.
 *  - /data/vivr/ps5-fg-mvfg-autokill: the behaviour before: VIVR's launcher ends ps5-mvfg's launcher and loader, and
 *    VIVR takes every launch, flat ones too.
 * Whatever the launcher managed: a launch where ps5-mvfg's loader is armed and running is left to it (a contested
 * launch is the one thing that must not happen). */
#pragma once
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MVFG_AUTO_NAME "auto-ps5-mvfg.elf" /* ps5-mvfg's launcher (upstream locks.inc AUTO_PROC_NAME) */
#define MVFG_ONE_NAME "ps5-mvfg.elf"       /* ps5-mvfg's loader, armed until the launch (ONE_PROC_NAME) */
#define MVFG_AUTOKILL VIVR_DIR "ps5-fg-mvfg-autokill"  /* VIVR ends ps5-mvfg and takes every launch */
#define MVFG_PAUSED VIVR_DIR "ps5-fg-mvfg-paused.pid"  /* the ps5-mvfg loader VIVR's launcher paused (lock format) */
#define MVFG_SETTLE_S 20 /* AGENTS.md: the console tears down the headset and TV output for a while after the game exits */
#define MVFG_SSTOP 4     /* ki_stat of a stopped process */

/* the PS VR2 connected: its USB device, 054c:0cde (read on the console 2026-12-11 through each /dev/ugenB.A's device
 * descriptor - FreeBSD's USB_GET_DEVICE_DESC; a payload may open them), its node into where */
#define GP_USB_GET_DEVICE_DESC 0x40125569ul /* _IOR('U', 105, usb_device_descriptor: 18 bytes) */
static int gp_psvr2(char *where, size_t cap) {
    for (int b = 0; b < 4; b++)
        for (int a = 2; a < 10; a++) { /* .1: the root hubs */
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", b, a);
            const int fd = open(path, O_RDONLY);
            if (fd < 0)
                continue;
            uint8_t dd[18] = {0};
            const int ok = ioctl(fd, GP_USB_GET_DEVICE_DESC, dd) == 0;
            close(fd);
            if (ok && (dd[8] | dd[9] << 8) == 0x054c && (dd[10] | dd[11] << 8) == 0x0cde) {
                snprintf(where, cap, "%s", path);
                return 1;
            }
        }
    return 0;
}
