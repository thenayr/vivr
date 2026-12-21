# AGENTS.md - working on ps5-vi-vr with a coding agent

For AI coding agents (and people) helping someone install, operate, debug or change this mod. Read this first, then
[README.md](README.md) (install, settings, logs), [BUILD.md](BUILD.md) (toolchains) and [VR-DESIGN.md](VR-DESIGN.md)
(why things are the way they are, with the console measurements behind them).

## What this is

A payload for a **jailbroken PS5 on firmware 13.60** (tested on a PS5 Pro) that adds frame generation (from
[Swordpdf/ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg)) and **PS VR2 output** to the game PPSA38500 **v01.002.001**.
Every game address and every system-library offset in the code is for that game version and that firmware. Other
versions need new addresses: never "try" this on another version.

Runtime pieces, in the order they run:

1. `ps5-vi-vr-auto.elf` (`native/auto/`): resident auto-launcher, sent once per boot. It arms the loader for every game
   launch and logs to `/data/vivr/ps5-fg-auto.txt`.
2. The loader (`native/one/ps5fg.c` + `*.inc`): catches the launch, decides **VR or flat** (`launch:` line), applies
   the built-in game patches (`native/one/patches.inc`, generated table `game_patches.h`), injects the module, patches
   the PS VR2 output gate in `SceSysAvControl` when VR starts, writes whether a PS VR2 is on USB to
   `/data/vivr/ps5-fg-vr-hmd`, and backs up the PS VR2 room setup. Log `/data/vivr/ps5-fg-loader.txt` (the previous session's
   is `-prev`).
3. The module inside the game (`native/m3b3/`): frame generation (`mvfg.inc`, `loop_label_inline.inc`), the VR thread
   (`vr.inc`: Hmd2 init, stereo eye images, head tracking, timing), the in-game menu (`menu.inc`, `menu_draw.h`).
   Logs `/data/vivr/ps5-worker.txt` and `/data/vivr/ps5-vr.txt` (VR: this launch; the one before is `/data/vivr/ps5-vr-prev.txt`).
4. `vr-enable.elf` (`native/vr-enable/`): one-time tool that marks the game as a PS VR2 app in the system's app
   database. Without it Hmd2 refuses the game with `0x8a72001f`.

Settings are files in `/data/vivr/` (`ps5-fg-*`, every one in `docs/SETTINGS.md`); the menu writes the same files.

## Safety rules (the console is someone's real machine)

- **Ask the owner before any write outside `/data`.** In particular never write `/system_data/priv/**` by hand: the
  app database (`mms/appinfo.db`) is changed only through `vr-enable.elf`, which backs it up first; the PS VR2 room
  setup (`vrtracker2/`) is only copied (to `/data/vivr/ps5-fg-vr-room/`), never written back without the owner's OK.
- **Game memory:** read-only inspection is fine when the owner agrees. Don't write to the running game's memory and
  don't call functions in it with a debugger (`PROC_CALL`): addresses of system libraries differ per process and a
  stale one crashes the game. Game changes belong in `patches/make_xml.py` (applied at launch by the loader).
- **Don't kill the game or the payloads while the game runs**, and after the game closes wait ~20 s before killing or
  replacing payloads: the console tears down the headset and TV output for a while after the process is gone, and a
  payload killed a second after exit crashed the console. A newly sent `ps5-vi-vr-auto.elf` replaces the old one by
  itself when the game is closed.
- **The output gate stays patched until reboot.** Writing `SceSysAvControl`'s bytes back while the game closed was the
  likely cause of crashes 10-25 s after exit. Don't reintroduce a write-back.
- **No Hmd2 call without a headset.** In a game marked as a PS VR2 app, calling the headset library with no PS VR2
  connected brings up the system's "you need PlayStation VR2" screen. The VR thread waits for the loader's
  `/data/vivr/ps5-fg-vr-hmd` = `1`; keep that gate in front of any new Hmd2 use.
- **Never commit or ship `Lossless.dll`** (paid, third-party). Builds without it use `TESTER=1`.
- Don't run unknown third-party binaries on the console for the owner; read their source instead.
- **Our files live in `/data/vivr/`** (owner, 2026-12-04), never in `/data`'s root: the launcher, loader and module
  create and use that one folder, under the names the files had in `/data` before. A new settings file, log or backup
  of ours goes there too.

## Build

Follow [BUILD.md](BUILD.md) ("Building on macOS (Apple silicon)" has a tested environment). The full chain, from the
repo root, with the BUILD.md environment exported:

```bash
(bash native/m3b3/setup.sh && bash native/m3b3/build-lsfg.sh) > build-module.log 2>&1 &&
(bash native/m3b3/build-m3b3c.sh && VARIANT=120 bash native/one/build.sh &&
 TESTER=1 VARIANT=120 bash native/one/build.sh &&
 PAYLOAD=native/one/ps5-fg-tester.elf OUT=ps5-vi-vr-auto.elf bash native/auto/build.sh) > build-payload.log 2>&1
```

- Output: `native/auto/ps5-vi-vr-auto.elf`. The build scripts stage intermediates in `/tmp` (recreated each build);
  keep the toolchains, the PS5_Vulkan checkout (`NAT`) and the Vulkan headers somewhere persistent - macOS empties
  `/tmp` and a vanished `NAT` fails the module link with "cannot find linker script .../ps5-pie.ld".
- The module build prints hundreds of warnings from third-party code; compare the count with the previous build rather
  than expecting zero.
- Builds are not byte-reproducible: two builds of one commit have different checksums.
- **Releases** (`thenayr/vivr`): bump `MD_VERSION` in `native/m3b3/menu_draw.h` (the menu's `V0.2.0`), build the
  payload **and** `vr-enable.elf` (`native/vr-enable/build.sh`; the v0.1.x releases shipped a Dec 2 build still on the
  old `/data/ps5-vi-vr/` paths), check `strings` for `/data/vivr/`, then `gh release create vr-vX.Y.Z` with a title,
  notes, `native/auto/ps5-vi-vr-auto.elf` and `native/vr-enable/vr-enable.elf`. Tags are `vr-vX.Y.Z`; the README's
  release badge reads the newest one by semver
  from GitHub (shields.io), so it needs no edit, but it shows only while the repo is public. Publishing the release
  posts it, notes included, to the Discord server's `#releases` (`.github/workflows/discord-release.yml`, webhook in
  the repo secret `DISCORD_RELEASES_WEBHOOK`; Actions › Run workflow with a tag posts one again).
- **Game patches** are generated, never hand-edited: change `patches/make_xml.py`, then
  `python3 patches/make_xml.py <decrypted eboot of 01.002.001> patches/PPSA38500.xml native/one/game_patches.h` and
  `bash native/one/tests/run_user_patches_test.sh`. Commit the regenerated `patches/PPSA38500.xml` and
  `native/one/game_patches.h` with the script change. The same goes for `native/m3b3/vrstereo_spv.h` (from
  `vrstereo.comp`). A new game patch also gets its findings in `docs/game-patches.md`: the symptom, the evidence,
  the bytes and risk, and what was ruled out.
- Host tests: `native/one/tests/run_*.sh`.

## Install and operate

README "Install" is the procedure: `vr-enable.elf` once → send `ps5-vi-vr-auto.elf` each boot (or autoload it) →
start the game with the headset on. VR and head tracking are on by default (since v0.2.0; off = `ps5-fg-vr-off`,
`ps5-fg-vr-head-off`).
Payloads go to the console's ELF loader, typically `nc -w 3 <PS5_IP> 9021 < file.elf`, or through a payload manager.

- **VR launch vs flat launch:** VR needs no `/data/vivr/ps5-fg-vr-off`, a PS VR2 on USB when the game starts, and the
  game marked as a PS VR2 app (`vr-enable.elf`; unmarked = flat with a notification, patches.inc gp_vr_launch). Without
  the headset the game launches flat: TV frame generation and the normal menu, no VR patches. Plugging the headset in
  mid-game starts VR, but the VR patches only go in at launch.
- **In-game menu:** hold the touchpad 0.6 s (or L1 + R1 + touchpad). In VR it shows in the headset.
- **Talking to the player in the headset** (useful for guided tests): write text to `/data/vivr/ps5-fg-vr-say` (`|` = new
  line). It shows in the headset until the player answers (L1 + R1 + ✕ yes / L1 + R1 + ◯ no, logged with a unix time
  in `/data/vivr/ps5-fg-vr-answers.txt`; an answer deletes the file) or until you delete the file. **Delete it when the
  step is done** - a plain message ("thanks", "test done") has no answer, so it stays up until you do. A file left
  from an earlier session is removed when frame generation loads (`say: an earlier session's message removed`).
- **Headset messages cost frame time** (owner, 2026-12-04: everything slows until the banner has fully faded). For any
  performance measurement: show the message, delete the file, wait at least 6 s, measure, stop measuring, and only
  then send the next message. An answer also shows a "YES/NO - sent" banner for 2.5 s. Countdowns are fine between
  measurements, never during one. Read `/data/vivr/ps5-fg-vr-answers.txt` after every prompt: the player answers there.

### How flat and VR differ (what decides each)

The VR flag alone decides nothing: every VR choice is "flag AND headset connected". The loader writes
`/data/vivr/ps5-fg-vr-hmd` (`1`/`0`) at launch and every 2 s; the module reads it through `vr_hmd_present()` (`vr.inc`).

| What | Flat (TV) | VR (headset) | Where |
|---|---|---|---|
| Game patches | the player's own (`/data/vivr/ps5-fg-patch-*`, menu Game patches); with 120 Hz forced (the AUTO preset) and no frame-rate patch, "Locked 40 FPS" goes on by itself | those plus the VR set (`launch: VR` in the loader log; a PS5 Pro leaves `vol-low` (the menu's Volumetrics) out, and the four GPU headroom patches under the Pro graphics tier (QUALITY), unless `ps5-fg-patch-<id>-on`, `patches.inc gp_vr_pro_out`); never the automatic 40 lock (the headset holds the game at 30, which the stock game is timed for) | `native/one/patches.inc` |
| Render resolution | `/data/vivr/ps5-fg-patch-res-*` (menu Game patches > Graphics). **None = the game's 1440p on a PS5 Pro** (1080p on a base PS5 unless `res-1440`) | `/data/vivr/ps5-fg-vr-res` (menu in the headset: VR graphics > Upscaler + Render resolution; flat: Game patches > VR settings > VR graphics), absent = AUTO: PSSR 45 % on a Pro (`GP_VR_PSSR_DEFAULT`, `vr.inc VR_PSSR_DEFAULT`; the menu's TAA pick writes `1296` there), 1116p on a base PS5, 1296p on a console not known. `35` / `40` / `45` / `52` = PSSR kept at that scale (Pro; a saved `50` is `52`): `pssr-NN` with the base PS5's preset (`ps5-preset`; the VR graphics page's Pro settings - `ps5-fg-vr-pro-tier`, `-rt-sun`, `-bvh-pro`, `patches.inc gp_vr_pro_*` - put the Pro's back: the tier drops `ps5-preset`, the rows patch their readers; owner 2026-12-05, the beach club), TileHeap 4060 MiB (`checks.inc` `PSSR_SHRINK_DEFAULT_MIB`); live switches down from the launch's value (`vr.inc vr_pssr_live_poll`); the UI layer built in for each value (`vr.inc VR_UI_PSSR`) | `patches.inc` (`gp_vr_res`, `g_gp_keep_pssr` for `checks.inc`) |
| Frame generator | upstream's `mvfg.comp` at 2560x1440; below that, the size-aware `mvfg_classic.comp` | `mvfg_classic.comp` (unless `/data/vivr/ps5-fg-vr-gen92`) | `mvfg.inc` `mvfg_record`, log `live: mvfg generator ...` |
| Generated frames | by the TV's refresh: 120 Hz → 2 per real (40 → 120), 60 Hz → 1 (30 → 60); the menu's Mode / Preset | the headset's: the game held at 30 fps, frames placed on the 90 Hz grid | `loop_label_inline.inc` `measure_refresh`, `vr_plan_block` |
| LSFG (`Lossless.dll`) | loaded at start when present | not loaded (saves ~7 s and memory; VR never uses it) | `lsfg_test.cpp`, log `lsfg: ...` |
| Menu main page | Preset, Mode, Generator, ... ; the VR row on Game patches | the VR rows, shown in the headset | `menu_draw.h` `md_build_pages` |
| Head tracking, Hmd2 | off, never called | on | `vr.inc` VR thread |

Two traps behind this table, both found the hard way:

- **Upstream's generator is built for a 2560x1440 render.** Its compute passes use fixed `FG_RW x FG_RH`. The Render
  resolution rows (1296p, 1080p, 720p) are this repo's, not upstream's; upstream's generator at 1296p read motion and
  depth at the wrong size (outlines round the player, rectangles toward the edges). So anything below 1440p runs
  `mvfg_classic.comp`, which reads the live render size from the motion texture's descriptor. Keep that rule if you
  add resolutions or merge upstream's live render size work (upstream #157).
- **The refresh measurement can misread.** At start-up it waits for 240 vblanks; on one console the readings came out
  138 / 111 / 55 Hz for a 120 Hz screen and the fallback took 60 Hz (1 generated per real: "30 real, 30 gen" in the
  menu header). An implausible reading is now a guess, measured again 10 s later (up to 3 times); the running
  tracker (`refresh: tracked ... ms`) then follows the true rate. A correct reading is never re-measured.

## Reaching the console from the computer

You need file access to `/data` (FTP from the owner's jailbreak setup, or a file-manager app's API such as PS5Upload's
local API: list a folder, read a byte range of a file, write, delete, list and kill processes, drain the kernel log).
Use whatever the owner has; ask, don't install new console software on your own. Useful habits:

- Read big logs by their tail (`/data/vivr/ps5-vr.txt`); for a game that just closed read `ps5-fg-loader-prev.txt` (the
  loader log is rotated when the next launch is armed) and, once the next launch has started, `ps5-vr-prev.txt`.
- Keep a kernel-log capture running while testing exits (poll it every second into a file: each read only returns new
  lines). Look near the exit time for `panic`, `SYSTEM_XO_VIOLATION`, `SceSysAvControl`.
- Optional live memory reads: [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG) on port 744
  (`PROC_LIST`, `PROC_MAPS`, `PROC_READ`; protocol in its `PROTOCOL.md`). Read-only, and only with the owner's OK.
  Addresses: runtime = the eboot ELF's virtual address + `0x400000` (no ASLR on this eboot; the XML uses runtime
  addresses too); the eboot's text VA 0 is at file offset `0x4000`.

## Debugging guide (symptom → where to look)

| Symptom | Look at | Meaning / fix |
|---|---|---|
| Nothing happens at launch | `/data/vivr/ps5-fg-auto.txt` | Each cycle logs armed / game started / loaded / closed. No "armed": the launcher isn't running (send it again) |
| Frame generation doesn't load | loader log, `module loader returned N` and the line before it | 0 = fine; 4 = module start-up failed (see `module_start`); 5 = the game can't write `/data`; 6 = timeout |
| Game started without VIVR, notification "ps5-mvfg.elf present" | loader `launch: left to ps5-mvfg`, auto log `paused` / `resumed` lines | Upstream ps5-mvfg is also armed and no PS VR2 was connected (or it was plugged in after the launcher's last check, or the pause failed): the launch is ps5-mvfg's by design. `ps5-fg-mvfg-autokill` makes VIVR end it instead |
| Launch went flat though VR was wanted | loader `launch:` and `headset:` lines | `no PS VR2 is connected`: the headset was off or unplugged when the game started (it scans `/dev/ugen*` for Sony 054c:0cde) |
| "You need PlayStation VR2" screen | VR log near the start | Something called Hmd2 with no headset; the VR thread must stay behind `vr_hmd_present()` |
| VR doesn't start | `/data/vivr/ps5-vr.txt`: `init 0x… open 0x…` | `sceHmd2Initialize 0x8a72001f` = the PS VR2 app bit is missing (send `vr-enable.elf` again: a database refresh can undo it); `open` < 0 = no headset; `EnableVrMode` failure = the output gate (loader line `PSVR2 gate (SceSysAvControl) patched`) |
| Judder / doubled images in VR | VR log `timing:` (flips should be ~90 per second at 90 Hz), `hmd2 catch-ups`, `block:` GPU times | GPU over budget: lower the VR render resolution (Graphics > Render resolution in the headset; PSSR 45 % default on a Pro) or draw distance |
| Hitches only while turning the head (fine when still), no drop counter moves | VR log `game:` `over 0.5 ms in N of 30` and its `max`, `block:` and `stages` warp ms; profile while panning, not standing | The game's frame grows while the head pans and runs into our block. Foveation (on by default since c104) was smoother in 4 of 4 owner A/Bs; the headroom patches made no measurable difference; PSSR 45 % (a Pro's default since c107) had 0-6 overruns a 20 s pan where 52 % had 130-140, and the owner saw no hitches. The count is noisy: compare over several 20 s pans. Method and numbers: `docs/vr-tests.md` |
| A patch seems not applied | loader `game patches:` lines, `code area:` lines | The PS Patch System can own the same site (its entry wins or ours is skipped; the line says which) |
| Console crash after closing the game | kernel log capture around the exit; `/data/vivr/ps5-fg-loader-prev.txt` | Report the timing (seconds after exit) and the last lines; check nothing writes system processes at exit |
| Menu shows VR pages on the TV | `/data/vivr/ps5-fg-vr-hmd` | Should be `0` without a headset; an old loader doesn't write it |
| Menu header "30 real, 30 gen" on a 120 Hz screen | worker log `refresh:` lines | A misread refresh (see "two traps" above); look for `measured again in 10 s` and the corrected `refresh: handle ... -> 2 generated` |
| Outlines round the player / rectangles at the edges on the TV | worker log `live: mvfg generator` (it names the render size) | At a sub-1440p flat render it must say the VR one (`mvfg_classic.comp`). Some of this is normal for motion-vector generation: Character guard (the player from the real frame) and HUD boxes; compare with Tuning > Character guard OFF / HUD SOFT, or the CLEAN UI / LIGHT presets (LSFG) |
| LSFG presets look like MOTION | worker log `lsfg:` lines | `not loaded (VR on at start, headset connected ...)` is expected in VR only; in flat check `Lossless.dll` (7,521,280 bytes, Lossless Scaling 3.2.2.0) in `/data/vivr/ps5-lsfg/` |

Log lines are written as sentences on purpose: grep them for the quoted text above.

## Changing code

- Firmware/game facts in comments carry where they came from (e.g. "console 2026-12-04, read live"). Keep that habit
  when you add a measured constant; VR-DESIGN.md is the long form.
- `native/one/*.inc` are included into `ps5fg.c` (the loader); `native/m3b3/*.inc` into the module. Build flags:
  `G6_MVFG=1` (VR built in), `TESTER=1` (no `Lossless.dll`), `VARIANT=120`.
- Test changes on the console with the owner: deploy with the game closed, then ask for one specific action per step
  and read the matching log line, rather than asking whether "it works".
- Parallel work: one git worktree and branch per workstream (the release line here; larger features on their own
  branch, merged in when done). Commit only your own files, by path. The build scripts stage sources at fixed `/tmp`
  paths (`setup.sh`: `/tmp/sense.inc`, `/tmp/vr.inc`, `/tmp/g6mod/...`), so two builds at once mix each other's files
  into one ELF: run one build at a time across all worktrees (a lock around the build command). The console holds one
  build: deploys go one at a time, and a staged ELF's name says which branch it came from.
- Open work and where it stands: `TODO.md` (rain streaks, the room setup backup known issue, the v0.9 merge, start-up refresh
  noise). Upstream changes that could buy VR frame time, with a test plan: `docs/upstream-v09-frame-time.md`. A/B
  tests run with the owner in the headset (method, what the logs miss, results): `docs/vr-tests.md`. How each game
  patch was found, the game addresses learned on the way, and the dead ends: `docs/game-patches.md`.

## Upstream

- Upstream is [Swordpdf/ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg). This repo carries its v0.8 release
  (`d7a103e`) merged, plus the native 13.60 support from upstream PR #26 and the VR work, and single changes taken
  from v0.9 / v0.10 TEST by hand (TODO.md, v0.2.2: `922c712`, `6a97aa5`, `fbf7729`, `8d4b78c`, `759bda8`,
  `1957880`). A full merge with upstream main was ~450 conflict hunks on 2026-12-07 (most in `loop_label_inline.inc`,
  `menu.inc`, `mvfg.inc`); merge upstream releases, not its work in progress, and re-check the two traps above when
  you do: our fixes overlap #157 and #166.
- Upstream keeps `/data/ps5-fg/` (v0.10) where VIVR keeps `/data/vivr/`. Other mods find frame generation by
  upstream's paths: the FM radio mod checks only `/data/ps5-fg-auto.pid` and `/data/ps5-lsfg/`, which is why
  `vivr_dirs.inc` makes `/data/ps5-lsfg/` (unseen, the radio writes over `reg_shared`). Upstream ps5-mvfg up to v0.8
  keeps its own files in `/data`'s root under the same names, and its process names are `ps5-mvfg.elf` and
  `auto-ps5-mvfg.elf` (v0.8 and v0.10): VIVR never moves or reads root files (until c123 a migration took ps5-mvfg's
  Lossless.dll and switches, issue #2). VIVR used ps5-mvfg's process names until v0.2.2, so the two launchers ended
  each other; now VIVR's are `ps5-vi-vr-auto.elf` / `ps5-vi-vr.elf` and the two share launches
  (`native/one/mvfg_coexist.inc`): no PS VR2 = ps5-mvfg's launch (VIVR's loader writes nothing, loader log
  `launch: left to ps5-mvfg`); a PS VR2 connected with the game closed = VIVR's launcher SIGSTOPs ps5-mvfg's armed
  loader (auto log `ps5-mvfg's loader (pid N) paused`) and SIGCONTs it once the headset is gone, never while the game
  runs or within 20 s of it closing. The pausing is one-sided and not ideal: the proper fix is a shared "launch
  claimed" check in both projects, to be proposed upstream.
- **Defaults v0.2.2 changed, with the switch that restores the old behaviour** (a regression after v0.2.1: flip
  these one at a time, the live ones first, before reading code):

  | Since | Change (upstream) | Old behaviour back | Live | Evidence / log |
  |---|---|---|---|---|
  | c117 | GPU frame copy-in (`a788fb3`, `copyin.inc`) | `ps5-fg-gpucopy-off` | yes | `docs/vr-tests.md` 2026-12-07; worker `live: frame copy-in on the ...` |
  | c116 | heat-haze input zeroed after resets, Heat haze AUTO stays on (#194, `haze_reset.inc`) | `ps5-fg-haze-reset-off` | yes | worker `haze reset:` |
  | c116 | UI layer search for HUD in view (`1b241ee` + 5N, `dcbprobe.inc` `uiauto_*`) | `ps5-fg-vr-uifind-off` | yes | VR log `hud:` |
  | c116 | PSSR jitter 128 phases; -1 texture bias dropped at 35 / 40 % (`0d8af16`) | `ps5-fg-patch-pssr-jitter-off`, `-pssr-lodbias-off` | next launch | loader `PSSR jitter ...` |
  | c115c | skip intro logos on | `ps5-fg-patch-skipintro-off` | next launch | loader `"Skip intro logos" on by default` |
  | c115 | 25 s load delay with ps5debug running (`6a97aa5`) | `ps5-fg-nodbgwait` | next launch | loader `a debugger payload is running` |
  | c115 | the menu re-reads every row when it opens (`8d4b78c`) | none (code) | - | - |
  | c115 | `/data/ps5-lsfg/` made for the FM radio mod (`vivr_dirs.inc`) | none (code) | - | - |
  | mvfg-coexist | own process names; a launch without PS VR2 left to ps5-mvfg when its loader is armed; ps5-mvfg's loader paused while a PS VR2 is connected (`mvfg_coexist.inc`) | `ps5-fg-mvfg-autokill` (VIVR ends ps5-mvfg, takes every launch) | yes (launcher) | loader `launch: left to ps5-mvfg`; auto `ps5-mvfg's loader ... paused` / `resumed` |
  | c123 | nothing in `/data`'s root moved into `/data/vivr` any more (the migration took ps5-mvfg's files, issue #2) | none (code) | - | - |
  | c122 | the loader report rotated before anything logs into it (`-prev` kept the session's report) | none (code) | - | - |
  | c121 | the launcher logs the loader's reason when the game closes without frame generation | none (code) | - | `ps5-fg-auto.txt` `the game closed (...; the loader: ...)` |
- Keep VR-only changes out of anything sent upstream unless the owner wants them sent.
