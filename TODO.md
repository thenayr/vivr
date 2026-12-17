# TODO

## v0.2.2 (in progress): upstream v0.10's robustness changes + the 2026-12-07 user reports

Built, not yet run on the console. From upstream (v0.10 TEST, `origin/main` `fbf7729`), adapted to `/data/vivr`:
- the loader says why it stopped (`why:` lines, a notification for every stop after the launch; `922c712`), plus a
  notice for a game version other than 01.002.001 (`param.json` `contentVersion`, read only when the fingerprint
  differs; `checks.inc`);
- ps5debug's port 744 taken: frame generation loads 25 s after the world (`6a97aa5`; `ps5-fg-nodbgwait`);
- the FM radio mod: the bridge (`fbf7729`, `fmradio.inc`, TV only) and a `/data/ps5-lsfg/` (made by `vivr_dirs.inc`)
  so the radio sees VIVR - unseen, it writes its station at eboot `+0xe7c6000`, our `reg_shared`;
- issue #2 (c120-c123): the diagnostic-switch note lists only real diagnostics; the launcher logs why frame
  generation did not load; the loader keeps the last session's report in `-prev`; nothing in `/data`'s root is moved
  into `/data/vivr` any more (it took upstream ps5-mvfg's Lossless.dll and switches).
- the menu re-reads every row when it opens (`8d4b78c`); long row names stay whole (`759bda8`); the 12.02 row.
- skip intro logos on by default (owner 2026-12-07; `ps5-fg-patch-skipintro-off`): the row is on the TV only.

Ours: the HDR detector's answers in the worker log; in VR a headset banner when HDR is on or still undecided after
10 s (issue #1: rainbow colours with HDR on); a notification when the PS VR2 libraries fail the 13.60 check.

Console checks (c115c, 2026-12-07): the module loads (350 imports, 0 failed - the notification import resolves); a VR
launch as before. The club GPU budget measured on c115 and v0.2.1 alike (no regression): the game ~27.4 ms + our block
5.7 ms of 33.3, the game still on the GPU at 12-15 % of our blocks' starts (`~/opt/g6/bench-c115-vs-v021/`). Open: HDR
on in VR (the banner, the detector lines); the menu re-read; the ps5debug wait.

Group 2 (c116, built, not yet run on the console; each has a switch for the A/B):
- PSSR jitter 128 phases at every PSSR launch, PSSR's -1 texture bias dropped at 35 / 40 % (`0d8af16`;
  `ps5-fg-patch-pssr-jitter-off`, `-pssr-lodbias-off`, `-pssr-lodbias-on`). Check: loader lines `PSSR jitter 128
  phases (2 sites): applied`; foliage and sky sparkle at 35 %.
- The heat-haze input zeroed after each game reset (#194, `haze_reset.inc`; `ps5-fg-haze-reset-off`); Heat haze AUTO
  stays on after live switches. Check: worker `haze reset:` lines; a live 45 -> 35 switch, then look past ~30 m.
- The UI layer found from the game's draws for HUD in view (`1b241ee` + 5N, `dcbprobe.inc` `uiauto_*`;
  `ps5-fg-vr-uifind-off`). Check: VR log `hud: the UI layer search found ...`, and after a live switch.
- GPU copy-in (`a788fb3`, `copyin.inc`): the default since c117 (owner, after the 2026-12-07 A/B in `docs/vr-tests.md`:
  late headset flips about a third to a half fewer, 0.14 ms of GPU a block for ~4.6 ms of CPU a frame);
  `ps5-fg-gpucopy-off` (live) brings back the CPU copy - flip it first if a regression appears after c117.
- EXTREME preset (c119, owner 2026-12-07: "above quality"; c118's 67 % - the game's own 2560x1440 - was overkill):
  PSSR 60 % (2304x1296) with the Pro preset; `pssr-60` in `make_xml.py`, the 60 rung in `patches.inc` / `vr.inc` /
  `menu.inc`. No built-in UI layer entry: the search finds it. Check: a 60 % launch (loader `render resolution PSSR
  60 % (2304x1296`, VR log `hud: the UI layer search found`), live 60 -> 52 -> 60, and the beach / club GPU load.
Left out: `spirv-opt -Os` (`6b7212a`: v0.9's larger shader crashed the compiler; ours is v0.8's and VR runs the
classic one).

## v0.2.0: released 2026-12-06 (`vr-v0.2.0` at `b6c57f1`, c114v; the repo public)

The fresh-install test (2026-12-06, `/data/vivr` from scratch, the owner's old one in `~/ps5-backups/vivr-2026-12-06`):
`vr-enable.elf`, the launcher, a first start with the headset (c114r): VR, head tracking on, the disclaimer in the
headset - as the README says. Its findings became c114q-c114v (VR on by default, the PS VR2 app check at launch, Pro
headroom with the PS5 preset, blur, comfort, 6DoF, Nearest depth 160, Aim in 3rd person OFF, scope view off).
Not run yet: a start with the headset off (expect `launch: flat - VR is on, but no PS VR2 is connected` and the TV
main page with VR headset ON first), and one launch on c114v to see its defaults in the loader and VR logs.

Crash 2026-12-06 15:50:52 (Mac; c114v, VR, ~22 min in), right after the owner took the headset off and laid it on the
desk: the game's own `exit(0x8b)` (SIGSYS) on an unnamed game thread, no module address on its stack - a job task
(`0x4e81a9 call [rsi+0x50]`) freeing a list of 16-byte entries (`0x5d80a34 -> 0x1fd51e0`, a release with the stack
check). Events: no game frame for 1.5 periods just before; the VR log healthy (vblank late 0, queue drops 0). One
earlier `exit_value=8b` (18:33:29, an earlier day) went through the module (`0x207fcff95`). Next: try to repeat it -
headset off and set down for a minute in a VR session - with the kernel log running.

## Flight stick and wheel together: the second-user test (owner, the next session)

Console 2026-12-06 (`ps5-hotas.txt`): with both on USB, the foreground user's special port index 0 carries whichever
device's PS button was pressed last; index 1 answers `0x809b0003` (not connected), and no other user was logged in.
Test: log a second user in, press the second device's PS button and pick that user. `hotas_scan` already opens index 0
of every logged-in user, so both should read. Works: the README gets the second-user route. Not: reading the second
device straight off USB (as `native/auto/wheel_usb.inc` talks to the G29) is the fallback, after the release.

## Status 2026-12-05 (night) and the owner's list for 2026-12-06

On the console: c111c (2026-12-06). Volumetrics NORMAL (`ps5-fg-patch-vol-low-off`; owner 2026-12-06: keep NORMAL with
BALANCED, the lights look much nicer - a Pro's AUTO is NORMAL under every preset already); headroom's other four
`-on` flags kept. Confirmed: the c110v Pro-settings loader line, no driver debug files in `/data`, the events file one
launch long, `vol-low` switched off for VR. Not yet seen: the presets / Pro settings rows in the headset, the
high-fall protection past a minute (c110w).

The owner's list (2026-12-05, "what i want to finish tomorrow"):

- **HOTAS L3 recenters the view.** Done in c111b; works (owner 2026-12-06). `hotas.inc` counts L3 (`0x2`) presses in
  the reader thread, `vr.inc` adds them to L1 + R1 + Triangle's recenter.
- **Planes and helicopters do not go to first person on entering.** Done in c111b, untested: an aircraft guard in
  `vr_cf_measure` returned before the seat state machine; aircraft now take the car path (needs `ps5-fg-vr-comfort-3p`,
  as cars do). Test: a helicopter and a plane; the VR log's `comfort: aircraft kind ...` line. If `view mode` stays `0`
  when seated, the first-person toggle does not reach an aircraft's camera (the next lead).
- **Base PS5: settings that make sense, no Pro settings in the VR menu.** Checked: a base PS5's VR graphics page is
  Render resolution (TAA), Draw distance, Volumetrics, GPU headroom, Reset (Preset, Upscaler, Pro settings hidden; the
  loader applies no Pro row without live PSSR); its help lines no longer name Pro rows (c111b, `md_page_set`). Not
  run on a base PS5.
- **Disclaimer on first launch.** Done in c111b / c111c; works (owner 2026-12-06). README "Disclaimer"; the
  launcher's notification while `/data/vivr/ps5-fg-disclaimer-ok` is absent; the menu opens on its disclaimer page
  (13) until "I understand - continue" is accepted, and by itself once a launch 5 s after the player is in the world -
  at a VR launch once the headset shows the picture (c111c).
- **Legal: not responsible for anyone's console; no affiliation with Rockstar or associated entities, all rights
  theirs.** Done in c111b: README "Disclaimer" and the menu page.
- **No third-party content patches referenced in the repo.** Working tree: none (searched names, docs, tests, XML). History:
  one commit message (`8028dae`, 2026-12-02) lists such a third-party PS Patch System entry as switched on during a
  test; removing it means rewriting `main`'s history (force push) - the owner's call.
- **Finish Superman mode** (the flail): not the ragdoll (blocked by c110s, confirmed on the console) but the ped's
  airborne animation task. The task tree is mapped (live, the manager is `brain + 0x640`, `brain` from the component
  pool at `0xdcece4c/58/68`, field 0x46). c111b adds a flag-gated logger (`ps5-fg-fly-tasks`, `fly tasks:` lines in
  `ps5-worker.txt`). Next: create the flag, stand 10 s, fly and hover 10 s; the task only in the flying lines is the
  airborne one; stub its update through its RELRO vtable slot while flying, as `fly_fall_stub` does.

## Driving wheel (Logitech G29): first on-console run

Owner 2026-12-06: wheel support as an option, as the flight stick has. `native/m3b3/wheel.inc` (c112e), written from
shadPS4's pad structures and untested: a steering wheel (device class 6) on the flight stick's special port, folded
into the DualSense in any vehicle but aircraft. With the wheel plugged in (power brick on, PS button, user picked):

1. Done 2026-12-06 (c112f): the foreground user's index 0, device class 6, USB `046d:c260` "G29 Driving Force Racing
   Wheel" (PS4 mode, not compatibility), extended information capability 0xc, full rotation 900. Data valid: the
   +0x08 float is degrees (-83.3 at raw 27757: (raw - 32768) / 32768 x 450), pedals read 65535 before the first valid
   report and 0 at rest after. Its own centring spring is on from power-up (the angle slid back from -83 to -3 by
   itself). Every report after its PS button had buttons bit 31 (intercepted): c112i masks it in `wheel_apply`.
2. Done 2026-12-06: accelerator / brake / clutch at +0x0e / +0x10 / +0x12, 0 at rest and 65535 full (handbrake and
   gear 0: no shifter). Buttons on the DualSense's bits: Cross 0x4000, Circle 0x2000, Square 0x8000, Triangle 0x1000,
   L1 0x400, R1 0x800, L2 0x100 / R2 0x200 (the wheel's own, also 255 on the pad's trigger bytes; masked in
   `wheel_apply`, the pedals are L2 / R2), L3 0x2, R3 0x4, D-pad 0x10..0x80. Options, Share and the red dial / + / -
   not seen. Angle -120 .. +18 in this sweep (no full lock).
3. Force feedback (the wheel's centring spring) - DONE 2026-12-06 (found c112z, feature c113): the launcher sets it over USB,
   `native/auto/wheel_usb.inc`; default 20 % (owner: "feels good for now"), `/data/vivr/ps5-fg-wheel-spring`, log
   `ps5-wheel-usb.txt`. Tested with the switch on PS4 only.

   **How.** OmniPad-PS5's way to USB pads on 13.60 (`src/usb_hotplug.c`): FreeBSD usbfs (USB_FS_INIT / OPEN / START /
   COMPLETE) on `/dev/ugenB.A`, the HID interface's interrupt OUT endpoint only; the console's driver (`usb_hid1`
   "Logitech G29 Driving Force Racing Wheel") keeps the wheel and its input. The packet: byte 0 = **0x30**, then
   Logitech's classic 7-byte command, padded to the output report (32 bytes in PS4 mode). Found by sweeping byte 0
   over 0x00..0xff with the RPM LED command (`f8 12 mask`) and narrowing by how many LEDs lit (c112x/y).

   **Dead ends, for the record.**
   - Report ID 5 as byte 0 (what the descriptor declares, and what ps5-wheel-adapter / GIMX suggest): every transfer
     NORMAL_COMPLETION, the wheel ignores it, 500 packets every 8 ms included. SET_REPORT on the control pipe: EIO
     (stall), in both switch positions. ugen's endpoint node `/dev/usb/B.A.EP` (c112l/m): write() only queues into
     ugen's FIFO and never reports a failed transfer - its "accepted" meant nothing.
   - The console sends the wheel no output reports while idle (USB_DEVICESTATS: 0 interrupt, 1 control transfer a
     second), so nothing overwrites ours. No USB capture is possible: the console has no `/dev/bpf`.
   - In GTA's process: `scePadOutputReport` on the wheel's handle -> 0x80920101, libScePad's own check on the handle's
     table entry (+0x10 in {0, 2, 16} and +0x20 non-zero) before any driver call; `scePadSetProcessPrivilege(1)` -> -1,
     granted (0) only while the launcher raised the game's authid to the debugger's, and the reports still refused
     (c112q..t, removed in c113). Starting libScePad in the launcher hung or killed it (c112n..p).

   **Open.** The PS5 switch position (output report 2, 47 bytes): whether 0x30 + command works there.
4. Rumble (c113e): GTA's own controller rumble (scePadSetVibration) fires only for gunfire (c113a: 13 pulses of 50,
   nothing while riding or crashing); its driving feel is the DualSense haptics, an audio port (sceAudioOut2 port
   0x60002, type 6: c113b/c). `native/m3b3/vib.inc` sends that stream's loudest sample per ~4 ms over UDP to the
   launcher, which plays it as a ~33 Hz constant-force buzz (`ps5-fg-wheel-rumble`, default 30 %). Tuning (strength,
   buzz rate, whether the haptics' constant engine hum should come through) waits on the owner's feel.
5. Drive a car, a bike and a boat; a helicopter still takes the flight stick. Owner 2026-12-06: "driving mostly
   works" (the brake pedal, L2, held reverses).
6. Both plugged in (c112f): `ps5-hotas.txt`'s `special port: user ... index ...` lines show which slot the second
   device took (the foreground user's index 1, or index 0 of the user picked at its PS button); the menu shows
   HOTAS AND WHEEL. If neither slot answers, the second device's user / slot is the lead.

## Sky: little blocky squares (revisit)

Owner 2026-12-05: little blocky squares in the sky when swinging the head, toward the sun. c110z (`b6cca1e`) read
each pixel of a foveated 2x2 block at its own place, on the guess that the periphery's one colour per block made
them; owner 2026-12-06: still there, so c110z is reverted (c111d; the shader and its SPIR-V are back byte for byte).
Not the block's one colour then, nor `vol-low` (NORMAL since c111a); the block's one warp (all four pixels moved as
one) is still possible. Next: whether they are in the game's own frame (the TV) or only in the headset's, and
whether foveation off (`ps5-fg-vr-foveate` `0`) changes them.

## The phone in first person

- c111e: the game narrows its first-person field of view while the phone is out (81 -> 70, read live); held at
  its rest now (`vr_cam_hook`). Confirmed on the console 2026-12-06 (the drawn field of view stayed 81).
- c111f / c111g: 6DoF with the phone out moves the drawn view alone (`ps5-fg-vr-6dof-phone`, default 1), so the
  phone stays in the hand as you lean (owner 2026-12-06: works). **Known, accepted for now:** NPCs' hair near you
  drifts off their heads while you lean with the phone out (the drawn-frame-only move, as on 2026-12-09). A fix
  needs the hair's camera consumer told apart from the phone's (the copies in `g_vr_aim_tg`, one at a time).
- c111g: the view eases back 5 cm while the phone is out (`ps5-fg-vr-phone-back`, menu VR aim > Phone distance;
  owner: "pull the head back a couple inches").
- c111j: running took the phone's switch with it (owner 2026-12-06: the pull-back and the hair offset stayed while
  running). The VR log: walking moves the game's view 81 <-> 79.8, sprinting up to 88 and back, and each drop of
  over a degree under the rest read as the phone. The phone's view is 70 (the patch's floor): now the phone is
  under its rest and at most 72 (`VR_PHONE_FOV_MAX`).
- c111k: phone mode dropped while the phone stayed up (owner: the pull-back "isn't consistent"). The VR log: the
  rest reset to 0 with the phone out (`rest 0.0`) after a hitch over 0.5 s or a moment of the view word reading
  third person, during heavy memory reads that also stalled the game (the flat "paused" window). The rest now
  holds for a second after the phone was last out. A real phone flag in memory: a live diff of the game's globals
  left 2313 candidate bytes; the static search is open.
- c111l: the phone's own state byte (`vr.inc` `VR_VA_PHONE_STATE`, runtime 0xb30a4a8): 3 while the phone is up,
  found by that diff and a light watch over four raises (the same address after a restart; 1 for a few seconds after
  a put-away and once sprinting). Phone mode now needs it as well as the view at 70, and ends as the phone starts
  down. The static search found no phone flag in the code: the phone is its own camera taking over.
- c111v: an app open on the phone reads 2 (owner: opening one "triggers another slight zoom back in": phone mode and
  its pull-back ended; read live: 3 -> 0 for ~0.15 s -> 2, back to 3 out of it). Phone mode takes 2 or 3.
  c111x: an app's loading screen reads 0 for up to 1.17 s (8 loads; owner: "app loading screen (distance zooms back
  in temporarily)"): phone mode rides over 1.5 s of 0, so at a put-away it ends as the view widens. Untested: a call
  may use yet another value.
- c111u: the blackout as the phone comes out (owner: "a black swipe down from top left to bottom right in a couple
  frames, then fades in with a brief blur effect"): the AnimPostFX effect 0xb3bb5c45, kept from playing by the VR-set
  patch `blink-off`. Owner 2026-12-06: "the blink is gone and phone looks good". Findings and dead ends:
  `docs/game-patches.md`.

## Experiment, later: RCAS in the eye pass instead of CAS

Owner 2026-12-07: a later experiment, not planned. The eye pass (`vrstereo.comp`, inside the fovea) sharpens with
FidelityFX CAS's light form (4 cross neighbours one eye pixel away, weight scaled by contrast headroom, clamped; up to
-1/5 at `ps5-fg-vr-sharp` 1). FSR 1's RCAS (already in the repo for the TV picture: `post_rcas.comp`) limits its lobe
so nothing clips and has noise damping. Try: its maths in the same place (eye-pixel neighbours, faded by the fovea
weight), a live switch CAS <-> RCAS, an A/B in the headset on high-contrast edges. Expected [INFERENCE]: subtle at
best (fewer bright halos, a crisper look at full strength). Ruled out: FSR 2/3 upscaling (it would replace PSSR, the
Pro's ML upscaler, in the game's renderer), FSR 1 EASU (the eye pass resamples ~1:1 in the fovea, where Catmull-Rom
does the same), and RCAS on the 4K frame before the eye pass (the resampling softens it again).

## Rain in VR: leave out the falling streaks

The game draws its falling rain streaks without depth, so the stereo picture gives each drop the depth of whatever is
behind it and the drops look flat and large (owner 2026-12-04: falling streaks, not drops on the lens). Plan: a VR-set
patch (`make_xml.py`, VR patches page) that skips drawing the streaks and keeps wet surfaces, puddles and sound.

To do:

- Find the rain streak draw in the eboot (static: names are joaat hashes - try candidate names, as for
  `SPOTMETER_stealth`; then the particle system's update/draw). A read-only memory look while it rains only with the
  owner's OK.
- One patch site, in the VR set (`GP_VR_SET`) with its own row; console test in rain.

## PS VR2 room setup restore

The loader copies the room setup (`/system_data/priv/vrtracker2/nobackup`: map, boundary) to `/data/vivr/ps5-fg-vr-room/`
at each start when it changed. Nothing writes it back. A restore writes a system folder: build it only when the owner
asks, run it only on their word (it may not take if the system discards the files on purpose).

## Merge upstream v0.9 when it is released

Upstream main (v0.8..origin/main, "V0.9 TEST") overlaps our work: live render size (#157) vs our size-aware generator
choice below 1440p (`mvfg.inc` `mvfg_record`); refresh checks (#166) vs our re-measure (`measure_refresh`); its own
Render resolution row (Upscaling page) vs ours (`ps5-fg-patch-res-*`, VR resolution); presets AUTO / QUALITY /
PERFORMANCE (HYBRID gone, LSFG out of the presets); upstream moves its logs to a `ps5-framegen-logs/` folder (the merge keeps ours under `/data/vivr/`, not in `/data`'s root). Candidates for VR frame
time (PSSR at 35 %, its early snapshot, the compile arena): see `docs/upstream-v09-frame-time.md`.

## Head-turn hitches with foveation off

Owner 2026-12-04: hitches every 0.5-1 s while panning the head, foveation off, PSSR 52 %, headroom OFF. In a guided
A/B the game's frame ran into our block 39 times in 21 s of panning with foveation off and once with 5° (our block
7.2 vs 5.4 ms); the owner picked 5° as smoother. Late flip takes were the same in both, so they are not the cause.
Numbers and method: `docs/vr-tests.md`. Over four launches the owner picked foveated over off in 4 of 4 pairs, and
the headroom patches made no measurable difference (the first launch was an outlier). Done in c104: foveation on by
default at 10°. At PSSR 45 % (c106b, 10°) the hitches were gone: 0-6 overruns a 20 s pan against 130-140 at 52 %,
and the owner saw none. Done in c107 / c108 (owner's call): a PS5 Pro's VR defaults are PSSR 45 %, GPU headroom OFF
and the game's own Pro preset (the PS5 preset only with its switch). c110t (owner 2026-12-05, after the beach club
tests): the PS5 preset goes in at every PSSR VR launch; PSSR 45 % and headroom OFF stay. c110v (owner 2026-12-05):
the VR graphics page's Preset (PERFORMANCE 35 % / BALANCED 45 %, the PS5 preset; QUALITY 52 %, the Pro's own) and
Pro settings (the Pro graphics tier, RT sun shadows OFF / LOW / PRO, RT detail) replace `ps5-fg-patch-ps5-preset-off`.
Untested on the console: the Pro settings' new patches (`rt-sun-pro`, `rt-sun-off`, `bvh-pro`, `bvh-base`; BVH 3 on
the base preset's memory pool is the one combination no earlier run had). Open: a base PS5 (1116p TAA, headroom in)
has not had the guided pans.

## VR frame time: PSSR at 35 %

Measured 2026-12-04 (`docs/upstream-v09-frame-time.md`, "Console results"): about 2 ms less GPU wait a block than
1296p in the club, sharper, less stutter; light effects look flatter. Built in as VR resolution `35` (c83). Open:
- **Memory: fixed in c85** (`886d1c5`). With PSSR live the game's blocks outside the TileHeap are ~957 MiB larger
  (Pro-sized, as in pro mode); the TileHeap's own use (counter `0xe55d3a0`) is ~3.2 GiB in both. c85 shrinks the
  TileHeap a further 640 MiB with PSSR kept: 732 MiB free at VR start, eye scale 1.35, owner: picture and HUD right;
  three save loads fine. Open: the counter's peak in busy places (seen 3336 of 4060 in the first minutes; over the
  budget the game only raises a soft flag). E1's 1076 MiB with the old 4700 is still unexplained.
- **Vehicles too fast with PSSR (owner, 2026-12-04, again 2026-12-05): not reproduced.** The game's camera clock
  (`0xe799610`, ms) read every 4 s while driving: PSSR 50 % with the preset off 1.01x real time, with the preset on
  0.998-1.029x (30 game frames a second both); the owner: physics normal both times. 2026-12-05 in VR, driving:
  0.95-1.06x (`~/opt/g6/scripts/clockwatch.py` logs it from a launch); the judder at a car-jack was the game's GPU time
  (our block 11.8 ms late, 4-11 Hmd2 catch-ups a second for 5 s). Later that night (c110r, PSSR 35 % with headroom and
  the PS5 preset), "feel like my game speed is sped up" while driving: 30.00 game frames a second over 89 s seated (the
  VR log's frames a window), the step `0x0afab4a0` read live = 1/30 (`0x3d088889`), the picture at true size (70
  degrees tall -> 102 wide, scale 1.0): real speed. The camera clock stands still in some states (it stopped for 20 s+
  while the owner drove), so the frame count at the fixed step is the better measure. [INFERENCE] heavy scenes had
  dropped the game to 28-29 frames a second since 2026-12-04 (the club regression below), 3-7 % slow, so a held 30 may
  read as fast.
- **Beach club GPU regression (owner, 2026-12-05): the PS5 preset (c110t).** "very choppy at the club scene", PSSR
  35 %, "rock solid here at some point": the game's frame still on the GPU when our block started in 97 % of frames
  (~15.5 ms after the hand-in), 2-6 Hmd2 catch-ups a second, 28-29 game frames a second; our block unchanged. The
  launch had the Pro preset (c108) and no headroom - c107's default, plus the five `-off` flags left from the 12-04
  headroom test (an `-off` flag wins over `-on`). Club tests that night: `docs/vr-tests.md`. c110t: the PS5 preset at
  every PSSR VR launch. Headroom stays OFF on a Pro: with the PS5 preset in it made no difference the club's swing
  could show (why: `docs/vr-tests.md`).
- **Game speed at 120 Hz: c110p + c110q.** The owner, 2026-12-05: "very sped up" on the flat screen at first load,
  new since 2026-12-04 (it had held its speed before VR for most of the project). The stock game's 30 fps lock is a
  flip rate (every second vblank): at 120 Hz it is 60 fps, twice its speed (the game steps its world per frame).
  `3f433e6` (12-01) put "Locked 40 FPS" in at launch with 120 Hz forced; `ffcd71c` (12-04) left it out of VR launches
  (rightly: it makes the game time its world by its measured frame time, which jitters against the headset's even
  30), and the same day PSSR made VR's frames cheap enough to reach 60. clockwatch, PS Patch System's 120 Hz force on:
  1.6-2.6x from the world until the module armed; off (owner's OK, `apply_120hz_videoout="0"`): 1.0x until the
  module's own 120 Hz switch, then 1.3-1.9x for ~8 s until its limiter armed (the game does flip during
  `module_start`). c110q: a VR launch leaves the TV at its own refresh (menu.inc `menu_hz_bringup`; the headset paces
  itself, `vr_low_tv`) - but the menu's switch poll still put 120 Hz in at +4.6 s (1.6-1.8x for 10 s), so c110r keeps
  it out of the menu path too (`g_hz_vr_launch`); the loader warns when the PS Patch System forces 120 Hz with no
  frame-rate patch. c110p: a paused or stopped loop at 120 Hz holds the game to its frame (`g_stopped_period`,
  `held_while_off`).
- **The module's region: 2992 KiB free again (2026-12-05).** c110p filled it (`0x2000000` of `0x2000000`); the trace's
  removal (c110s) left 48 KiB. The shader compiler's archive went in whole with Mesa's format unit-test table
  (`u_format_tests.ps5.o`, `util_format_test_cases`, 2.9 MiB, unreferenced): `native/m3b3/build-lsfg.sh` now drops
  it from its copy of `libpsbc_driver.ps5.a`. The rest is needed: NIR's algebraic tables (6 MiB), the 8 MiB worker
  stack.
- **Default-path diagnostics audit (owner, 2026-12-05: "no profiling or debug code … that would impact the
  performance for everyone").** Done:
  - the prebuilt driver's bring-up logs (step markers, every pipeline's ISA at its first dispatch, the allocation
    log) are refused at its `open` (`lsfg_test.cpp` `ps5vk_driver_open`); its failure logs still go through. c110u
    renamed only libps5vk's `open`: the shader compiler's (`libpsbc_driver` `psbc_compile`, six step markers a shader)
    kept writing `/data/ps5-lsfg-dbg.txt` until c110x (console check 2026-12-05). Module start deletes the four
    files older builds left;
  - no /data writes from the flip hook, the pad hook or the worker's block: the pacing trace (`EV`), the fly and
    spawn lines, the VR event lines (`window:`, `scope:`, `vehicle:`, `aim eye:`) and the counters file on a pause
    are written by the housekeeping thread (`dlog`, `loop_label_inline.inc`);
  - the headset's flip-timing samples, catch-up counts and the chain's GPU interval are measured only with
    `ps5-fg-vr-timing`; the `gaze:` line only with `ps5-fg-vr-gaze` (it came with foveation); the eye-ring word is
    stored only when it changes;
  - the first-person start reads its cached patch state instead of `ps5-fg-game-patches.txt` every 500 ms;
  - the calibration's per-flip snapshot only while a calibration runs; the capture's 14.7 MB buffer at the first
    `ps5-mv-capture` instead of at start-up;
  - the LSFG step markers (about 230 /data writes a start) are no-ops; the flight stick's open retries log only a
    change;
  - the module-loader thread sleeps 1 s instead of 16 ms (`threadblob.c`; `threadblob_blob.h` patched at that one
    immediate, `0x7fa`: our clang 23 compiles other bytes differently from the pinned 22.1.8);
  - the menu reads the PS Patch System's settings and the launch state before taking the pad lock;
  - the loader serves the PSVR2 gate while its input report waits (up to 60 s; the module gives up after 20 s).
  Left as is: the comfort measurement with comfort off (two trig calls a game frame), `fly_tick` armed for every
  player (about 1-10 µs a frame [INFERENCE]; the landing protection depends on it), the dead probe code
  (`k_run_probes`: compiled out already).
- **Heat haze after live switches: fixed in c97** (preset off, owner 2026-12-04). The game's heat-wave distortion,
  drawn over everything beyond ~30 m after some live PSSR switches until a restart: launched at 50 %: 50 -> 45 shimmer,
  -> 50 clear, 50 -> 40 -> 35 -> 50 shimmer; launched at 52 % (c95): -> 45, -> 40, -> 52 clear, then -> 45 shimmer
  and -> 52 still shimmer; every fresh launch clear; HUD in view and our early snapshot off: no change. So not the
  scale (c95's 52 % rung did not fix it). The game's test for an active haze layer (`0x62a98f0`: four layers in the
  frame data at `+0x10ca0`, stride 0x4c, any with a strength) decides the post effects' (`0x3837d00`, flag at
  `[rsp+0xc0]`) and the upscale dispatch's (`0x642a860`) haze; answering 0 takes the game's own no-haze path (1x1
  texture). Always 0 (an XML test; c96 built it in): fresh 52, -> 45, -> 52, -> 45, -> 40, -> 52 all clear. Turning
  the haze back on live (ps5debug) after those switches: shimmer at once, so the bad state builds up with the haze off
  too; off 2.5 s and on again: still shimmer. So, the owner's call: the haze stays on until the first live switch,
  then off until the next launch, and a VR menu row turns it OFF / ON live for anyone it goes wrong for (c97
  `haze-live`, in at every VR launch: a stub at `0x8f6bdc0` reads the byte `0xe7c5fac` that `vr_haze_poll` sets from
  the VR patches page's Heat haze row, `/data/vivr/ps5-fg-vr-haze`). Not found: why a reset sometimes leaves the haze wrong
  [INFERENCE: its 480x270 ping-pong targets (`0xbf0d930 + 0x350`) feed the next frame and are re-created on a reset].
  Not the cause: the haze targets' size, the render-size target's cached size (`0xbefffe8 + 0x68`).
- **Transparent squares in generated frames: fixed in c93** (PSSR 35 %, preset off). With the dynamic minimap open,
  and in cars, the game reuses the motion image's memory after PSSR: at the frame's end it held garbage over the whole
  render (`/data/vivr/ps5-mv-capture`: ~10k non-finite and ~35k |mv| > 4000 px texels; minimap closed: none), so only
  generated frames showed blocks; the real ones and the TV were clean. Not HUD in view, the RT patches, or foveation.
  The fix is upstream's early snapshot (#164): the motion + depth copy runs in the game's stream right before PSSR.
  Owner A/B in the headset, minimap open: squares gone with it, back with `/data/vivr/ps5-fg-noearlysnap`, gone again;
  driving clean.
- **Flat lights [INFERENCE].** Resolution-dependent effects at 756p: PSSR 40/45/52 % are built in (c86, 52 % in c95)
  and switch live (c87); the owner: 50 % "looks better" than 35 %. **HUD in view at every PSSR value: done in c98**:
  dcbprobe captures (2026-12-04) put the UI layer at one address a scale whatever the launch's scale or the switches
  before (35 % `0xfbe75a0000` fresh and live, 40 % `0xfbe61f0000`, 45 % `0xfbe4650000` in two sessions, 52 %
  `0xfbe2180000` in three; HUD clean at all four): `vr.inc VR_UI_PSSR`, reinstalled once a live switch has taken.
- **Garbage after a live PSSR switch: known issue, documented (owner's call, 2026-12-04).** Red/green blocks on
  reflective surfaces (car chrome, plate-light panels, trunk lip; on the TV too: the game's own frame), or a brief
  rainbow / blue smog flash at the switch. The owner's tests on c98, all answered in the headset:

  | Launch | State | Garbage |
  |---|---|---|
  | 52 % | live 52 → 40, three times (snapshot off for one) | stays, every time |
  | 52 % | live back to 52, twice | clean |
  | 52 % | at 40 with Heat haze ON | still there (not `haze-live`) |
  | 40 % | fresh | clean |
  | 40 % | live 40 → 35, twice | clean (the second after a brief rainbow / blue smog flash) |

  [INFERENCE] The game's reset frees and remakes its images without clearing them, as upstream found for the
  heat-haze input (#194, ljk1291: 22-100 % leftover qwords after a reset; a launch gets zeroed pages). An image that
  is only partly written or accumulated over frames keeps whatever the reused memory held. Not identified: the
  frame capture (`dcbprobe.inc`) copies descriptor tables of pixel shaders in the first 16 / last 48 links only,
  and ~900 of the frame's ~1195 passes are compute. The fix to build: wrap the image-create function `0x386a690`
  (VA; 267 callers; `0x3868f70` makes the haze targets through it) to list the images a reset makes, then clear
  each one, data and compression metadata, as a launch would. They sit in two kinds of memory: the 3116 MiB
  CPU read/write mapping `0x104d200000` (the haze input `0x10783a0000`) and the GPU-only page mappings at `0xfb…`
  (the third haze target, the UI layer), which need fresh zeroed memory mapped over them (upstream `acffb49`) or a
  GPU fill. The same fix would make the heat haze safe after a switch (instead of AUTO's haze off).
- Cheap extras: the 1260p VR rung, the shader-compiler arena `f4c1f5f`.

## Base PS5 VR default: 1116p (c94) - untested on a base PS5

Upstream measured (`b873742`, base PS5) that at exactly 1920x1080 the game places its HUD target on the motion
vectors' memory when the HUD is up (23-25 % garbage motion); 1984x1116 is clean. Keep 1116p as the base-PS5 VR
default. Issue #9: the classic generator now rejects overwritten motion (upstream `b873742`), showing the current
real frame with its own stereo depth instead of interpolating through the HUD. Verify in a vehicle on a base PS5
at 1080p and 720p; the same symptom at 720p has not yet been tied to the same buffer reuse.

## The start-up refresh measurement reads noisy

On the owner's 120 Hz screen the first readings came out 104-139 Hz (and 55 Hz) in several launches on 2026-12-04,
while every earlier launch read 119.88 Hz. The re-measure and the running tracker recover it; the cause is not known.
With the headset running the measurement may count its port's vblanks too.

## Scoped weapons in VR (works for now)

Tried on the console (2026-12-04): aim pull-back and scopes "fine for now". The First person FOV patch's call goes
through a wrapper (`make_xml.py` `fov_vr70`, 0x936bc00); while aiming in first person it raises the game's field of
view to the Aim field of view, except under 15° (taken for a scope), which the headset shows flat and magnified
(`vr.inc` `VR_SCOPE_FOV_DEG`, `ps5-fg-vr-scope-off`). If a scope over 15° turns up, move the threshold.

## Fly like Superman (rebuilt 2026-12-04; flies on the console, take-off and the fall state open)

The Spawn vehicles page shows **Fly like Superman** again (`IT_FLY`, off at every start). It now flies as Leonida
Menu v0.6 does: once a game frame the game's own `SET_ENTITY_VELOCITY` native (ELF VA `0x6B61490`) moves the player,
on a script thread. The loader's `script-tick` patch (`make_xml.py` `script_tick`, on at every launch unless
`ps5-fg-patch-script-tick-off`) chains `PLAYER_PED_ID` (ELF VA `0x6C7C1D0`) through a stub at `0x8f6be00` that calls
the qword at `.bss` `0xe7c5fa0`; the module writes `fly_tick` there (`menu.inc` `menu_install`; it cannot check the
stub: the game's code pages are execute-only, and c110's first try crashed the game reading them - the tick's first
call says it is in). The pad hook works the velocity out (`fly_step`): left stick where you look, R1 up, L1 down, L3 fast;
those are hidden from the game while flying.

On the console (c110b, 2026-12-04, the worker log's `fly:` lines and the owner in the headset):

- The tick runs: 140-150 velocity calls per 5 s at 30 fps (one window 317: the game's time stepped twice a frame, or
  the game ran faster there; harmless while hovering, the same velocity twice).
- L3 fast / normal works; in the air it climbs at 20 m/s (stick + R1).
- **On the ground the game wins:** holding R1 "keeps pulling me down over and over again" (the windows at 42.1 m were
  the owner standing on the ground there, 14-15 m/s asked and the height unchanged - not a hover). The game's walking
  sets the velocity every physics step; ours goes in once a frame. Once a hop gets free, the game starts its **fall
  state: the falling animation, the camera locked**. Leonida's "no fall state" was an inference from its binary.
- **Touching down killed the player however slowly** with only the fall-protection flag (`0x419`): c110c adds
  `SET_ENTITY_INVINCIBLE` (`0x6B63A70`; the entity, a BOOL at `+0x10`, read from its handler) on the same schedule
  (while flying, until the height holds 2 s after). [inference] The fall state judges a landing by the fall's height,
  as GTA V does.
- c110d adds **NO CLIP** (the row's third value): `FREEZE_ENTITY_POSITION` (`0x6B721A0`; the entity, a BOOL at
  `+0x10`) and the entity's transform method each frame on the script thread (the first fly's mover, vice-suite's).
  **Console 2026-12-04: works** - takes off from the ground, 150 placements per 5 s, holds 100.1 m exactly, fast 30
  m/s, lands on switching off (the game put the player back on the ground from 20 cm in it); owner: "i can move
  around freely now". **But the falling animation still plays** while frozen in the air, where Leonida's video shows
  the skydive pose. Leonida's "set-coords" native `0x6B641E0` is not one: its handler takes two qwords and a bool.
- **Skydive instead of the fall: a parachute does it** (console 2026-12-04: Jason carrying one, NO CLIP up to 210 m,
  then ON: "yeah im in skydive pose"). Leonida's Superman only drives the velocity; it has "Give parachute" /
  "Infinite parachutes" and the warning "Space! Turn on God mode or Infinite parachutes before you drop" (blob
  `0x503dfb`). Its give path is not found yet (no parachute name hash as an immediate in its code - joaat of 114 names
  from its strings; the label has no code reference; natives.json names 111 of 6649 natives, GTA VI's hashes are not
  GTA V's): a "Give parachute" of our own needs it. In ON the hover lift alone sank ~0.5 m/s in the air (210.7 ->
  208.0 m in 5 s) and ON could not take off from the ground ("still just bounces me back"): c110e lifts the player
  through the transform while a climb does not move it, and holds the height with no vertical input.
- **Turning while flying** (owner 2026-12-04: "i cant turn my body though, only translate"): neither the fall state
  (ON) nor a frozen body (NO CLIP) turns with the right stick. c110f turned the body by the right stick's x
  (`FLY_TURN_DEG` 120 °/s; hidden from the game while flying): NO CLIP turned, ON did not (`SET_ENTITY_HEADING`,
  `0x6B5FA60`, changed nothing in the fall state), and in first person the body "pivots around my head first" - the
  camera stays put until the body is at its side. c110g: ON turns the body through the transform as NO CLIP, and the
  turn also goes into the game camera's look input (`vr.inc` `vr_look_hook`, armed whenever head tracking is, every
  aim mode). Flat (no look hook) the camera still lags the body.
- **The bounce while flying** (owner 2026-12-04: "I still bounce up and down somewhat while hovering in no clip", and
  near the ground or water the skydive goes back to the falling animation, parachute or not): the root stays put (the
  height to 0.1 m) and comfort read 0 °/s unexplained turn - the first-person camera rides the head bone, which the
  animation swings. c110h holds the drawn camera while flying at the root plus the head's offset averaged over 1 s in
  the body's axes (`vr.inc` `vr_idle_offset`, moved as 6DoF moves it); the fly line logs "head swing held N cm":
  5-41 cm hovering and flying (console), but ~30 m in most windows, hovering too - another camera called first in
  some frames, and c110h moved every call of the frame by the first one's move: the view "flash[es] and pull[s] me
  towards it and then snap[s] back instantly" (owner). c110j: each call is held from its own frame; over 5 m from the
  average it is left alone (3 frames with no near camera restart the hold), over 0.6 m the average is dragged along;
  the line logs the jumps. Not done: keeping the skydive near the ground, and the flailing limbs in view.
- **The fall near the ground is a ragdoll** (console 2026-12-04, ps5debug reads of the player's ped through standing,
  a climb, the skydive and the fall): the ped (the 0x100-byte object at `0xdcdbcb0`, a slot of the pool at
  `0xdcece80`) swaps its physics body at `+0x38` - the animated one (vtable `0xa3b4ac0`) standing, climbing and
  skydiving, the ragdoll one (vtable `0xa3b4f20`, kept at `+0xd8 -> +0xb0`) low over the ground or water and a moment
  at a take-off: the game's high-fall ragdoll, not an animation, and the first-person camera rides its head. Both
  bodies are built by `0x11793e0` / `0x1183d10` (pool slot, base `0x11acd30`). c110k: while flying, a ragdoll that
  lasts 250 ms switches to third person (with comfort on), first person again 1 s after it ends; the fly line logs
  the ragdoll frames. Blocking it: the switch to the ragdoll body runs through vtables (relocated at load, zero in the
  file), so its check cannot be followed statically. The ped config flags live in a per-ped component (resolver
  `0x788D0(*(u32*)(ped+0x9C))`: value bits at `+0x9C`, forced bits at `+0x10`). c110l set Leonida's "No ragdoll"
  group less its god mode's - `0x45`, `0xD6`, `0xDE` - while the fly protected: they read 1 after, and it still
  ragdolled 150 frames in 150 hovering at 5-8 m ("flailing", owner) - not the gate; removed. Leonida sets 0x45 and
  0xDE in its god mode (with SET_ENTITY_INVINCIBLE and proofs), not its "No ragdoll". c110m's
  `CLEAR_PED_TASKS_IMMEDIATELY` (`0x6D2E960`) every 500 ms while ragdolled: still 150 in 150; removed (c110n). The
  live RELRO (vtables, relocated at load) is dumped to `~/opt/g6/notes/relro-v01.002.001.bin` so the virtual calls
  can be followed statically.
- **Ragdoll trace (c110o, a diagnostic; removed in c110s):** the first fly ON pointed every slot of the player's ped
  vtable (`0xA15C0B0`, 126 slots), the ragdoll body's (`0xA3B4F20`, 197) and the animated body's (`0xA3B4AC0`, 137)
  through stubs recording the call chains on the player's objects. One flight (2026-12-05, 4 ragdolls at 8.6, 25.7,
  18.1, 17.7 m; one held 55 s at 18-21 m while lifted) gave 1357 chains (`~/opt/g6/notes/ps5-trace-1.txt`, `-2.txt`).
  The chains that ran exactly once per ragdoll (2 calls after two, 4 after four, all first seen in the frame before
  the flag flipped) all go `0x466ea20` -> `0x40927c0` -> `0x167d670`: the fall event's response (slot 12 of its vtable
  `0xA3A50C8`, void, returns at once itself when `[rdi+0x90]` is null) calls the generic ragdoll activator (5 callers,
  one a cause each; void, its exit loads `rax` from the stack guard), which calls the engine's generic message
  dispatch with the ragdoll message `.bss 0xe790d90`. The only test on the path is the ragdoll body's state byte
  `+0x14e == 2` (ready); the fall's height / speed test is upstream in task code the trace did not reach
  (`local://ragdoll-gate-3.md`, the agent's write-up). c110s points that slot through `fly_fall_stub` (menu.inc): it
  returns while `g_fly_no_fall` (flying, or the landing protected) and goes on to the game's method otherwise; the
  5 s `fly:` line counts the falls kept. To check on the console: no flailing while flying high, a fall from a fly
  switched off high up lands without a ragdoll, a hit or a shot still ragdolls.
- **c110s on the console (2026-12-05, c110v build):** the block holds: two flights (2426 and 4693 game frames, low
  and up to 47 m) logged `ragdoll 0 frames` with comfort on, the stub kept 78-153 falls per 5 s - **every frame,
  hovering motionless at 6.5 m too** - and ps5debug reads at ~4 Hz saw only the animated body while flying. One
  ragdoll on foot (fly off, a jump at ~3-4 m) is the game's own. **What the owner still sees near the ground is the
  fall task's flailing animation** ("arms and legs flail falling pose") on the animated body: the same high-fall
  decision that raised the ragdoll now leaves the task's animation. Its source is upstream of the fall event, in the
  task that raises it each frame (the test is not the vertical speed [INFERENCE]: hovering raises it too);
  `local://fall-flail.md` (agent FallFlailRE) for the lever. The other GTA VI menu at `/tmp/modmenus/basic` has a
  notice in every source file forbidding analysis by AI tools: parts of its `Engine.cpp` were read before the notice
  was seen (2026-12-05); nothing of it is used, and it is not read again.
- Still to see: the speeds (`FLY_SPEED` 15 m/s, `FLY_CLIMB` 10, `FLY_FAST` ×3) in the headset. Leonida also sets a
  ragdoll config flag through `SET_PED_CONFIG_FLAG` whose id we do not have.

The native context, read from the handlers (2026-12-04): `+0x00` the arguments, `+0x08` the result, `+0x10` an int
that must not be negative (else the handler writes a hash into the arguments). Arguments go in 8-byte slots: an
entity is a 16-byte handle (`PLAYER_PED_ID`'s result, two slots), a Vector3 four packed floats (two slots, not one
slot per float as in GTA V), an int or BOOL one. Every handler takes the game's lock (`0xe6b6f10`) itself. Leonida's
full reverse is on the owner's Mac: `~/opt/g6/notes/leonida-v0.6-superman.md` (not in this repo: it quotes their
binary; its code sketch packs vectors wrongly).

The first fly wrote the matrix from the pad thread, unfrozen: the left stick locked after a second in the game's fall
state, and a native called from the pad thread crashed the game (c34). NO CLIP uses the same mover on the script
thread, with the player frozen.
