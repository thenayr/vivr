/* vivr_dirs.inc - the folders VIVR needs, made at the start of the launcher (native/auto/ps5fg_auto.c) and the loader
 * (native/one/ps5fg.c). Only libc/POSIX.
 *
 * Nothing in /data's root is moved or read (2026-12-07, issue #2): VIVR has kept everything in VIVR_DIR since before
 * its first public release, so on other consoles the root's ps5-fg-* / ps5-lsfg entries are upstream ps5-mvfg's own
 * (same names). Until v0.2.2 a migration moved them in here as "an older install", taking ps5-mvfg's Lossless.dll and
 * switches and breaking it on consoles that run both. */
#pragma once
#include <sys/stat.h>

/* The FM radio mod (mastersword64/GTA6-FM) tells frame generation is running only by /data/ps5-fg-auto.pid or a
 * /data/ps5-lsfg/ folder at /data's root (its game.c game_init). Not seeing either, it writes its own station struct at
 * eboot +0xe7c6000 - our reg_shared (native/m2r/reg_shared.h) - and its code caves at 0x8f6b600.. / 0xe7c6f00.., over
 * our VR camera stub and alloc_shared. Seeing one, it changes a station in place, talks through the bridge
 * (m3b3/fmradio.inc) and places its caves elsewhere. So /data/ps5-lsfg/ exists in the root (empty unless ps5-mvfg
 * keeps its Lossless.dll there): nothing of ours reads it (the module's folder is VIVR_DIR "ps5-lsfg"), and the radio
 * may attach as the game starts, before the module, so the launcher and the loader make it here, before any launch.
 * Not /data/ps5-fg-auto.pid: that is upstream ps5-mvfg v0.8's launcher lock (the same file name). */
static void vivr_dirs(void) {
    (void)mkdir(VIVR_DIR_NAME, 0777);
    (void)mkdir(VIVR_DIR "ps5-lsfg", 0777);
    (void)mkdir("/data/ps5-lsfg", 0777);
}
