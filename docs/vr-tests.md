# VR tests on the console: how they are run, what was measured

A log of A/B tests run with the owner in the headset. Each entry has the setup, the numbers, and what they do and do
not show, so a later test can repeat it instead of starting over. Newest last. Times are the console's clock (about
an hour ahead of the owner's Mac).

## How to run a test

- **One change at a time, same spot.** Ask the owner to stand still at a named spot (or do one named motion) and
  keep foveation, render resolution and headroom as noted. Write down what the launch applied: the loader's
  `game patches: VR launch: ...` and `... applied: ...` lines, and the `/data/vivr/ps5-fg-*` flags (list the directory:
  many flags are 0-byte files, and the PS5Upload read API returns an error for those).
- **A/B of a live setting: the agent toggles, a short banner cues the motion (preferred).** Write the flag
  (foveation: `/data/vivr/ps5-fg-vr-foveate`), then show `/data/vivr/ps5-fg-vr-say` for about 2 s ("PAN NOW (foveation 5
  deg)"), wait 20 s, show "STOP" for 2 s, and repeat with the other value. Each banner writes a `say: ...` line into
  `/data/vivr/ps5-vr.txt`: those lines bound the windows. Drop each window's first `timing:` line, because the banner
  costs headset rendering while it shows; keep banners short and never up during a window. At the end, ask which
  window was smoother (YES = first, NO = second). This needs nothing from the owner but the motion, and replaced
  hand-marked runs after one went wrong.
- **Marking moments by hand: L1 + R1 + ✕, no banner.** Each press appends `<console epoch> YES` to
  `/data/vivr/ps5-fg-vr-answers.txt` and writes `answer: YES` into `/data/vivr/ps5-vr.txt` between the once-a-second lines, so
  a press lands within a second of the log. It works with no question showing. The press itself shows "YES - sent"
  for 2.5 s. Agree the count first (for example: one press to start, one per hitch for the first three, one to end).
- **Which launch:** since c105 `/data/vivr/ps5-vr.txt` holds one launch and `/data/vivr/ps5-vr-prev.txt` the one before.
  Before that it was never cleared (221 MB on 2026-12-04); each VR start writes one `init 0x... fov 0x...` line, so
  split an old log by those lines. The last 40 MB of that history is on the owner's Mac
  (`~/opt/g6/ps5-vr-history-last40MB-20261204.txt`).
- **Patch state:** read the patch sites in the game's memory (ps5debug, read only) against `patches/make_xml.py`'s
  `(address, original, patched)` tuples. The game's settings object (`0x10040a8010`) does not change with them.

## What the VR log measures, and what it misses

All of these are per line, about once a second.

| Line | Field | Meaning |
|---|---|---|
| `timing:` | `flipped N (skipped, no new flip)` | Headset refreshes that got a frame; 90 a second at 90 Hz |
| `timing:` | `flipped - predicted mean +- sd [lo, hi]` | When VideoOut processed each flip (`SceVideoOutFlipStatus.processTime`) against the display time Hmd2 predicted for it. `hi - lo` 6-8 ms = some flips taken late |
| `timing:` | `taken late > 2 ms N, > 5 ms M` (c103 on) | Flips taken that much after the line before's earliest take. About 8 and 3 a second at either foveation setting while panning (2026-12-04): not what makes head-pan hitches |
| `timing:` | `holds`, `skips`, `GPU wait` | Refreshes that re-showed a pair; blocks dropped late; GPU wait per block (the game's next frame, then ours) |
| `game:` | `over 0.5 ms in N of 30`, `max` | Our block started late because the GPU was still on the game's frame. Rises while the head pans (0 standing, 40-200 a 20 s pan at PSSR 52 %), at every foveation and headroom setting, and is noisy: the same setting gave 44-204 in one launch. Compare settings by the owner's pick over several pairs, not by one window's count |
| `block:` | `ms mean` | Our block's GPU time |
| `stages` | `warp X (6.00 a block)` | The eye pass in ms; `6.00 a block` is the number of warp passes (3 frames × 2 eyes), not ms |
| `hmd2 catch-ups` | `N` | BeginFrame handed out the previous refresh's display slot (a missed refresh) |
| `running:` | `vblank ... late`, `queue drops`, `holds` | Totals since the start; diff two lines for a window |

**What none of them show:**
- The game's own GPU time. "0 frames over" says only that the slack was not negative.
- Load that only motion brings. Panning the head makes the game draw more per frame. A still profile showed 0
  frames over at both foveation settings, while panning with foveation off showed 39 in 21 s. Profile in the
  motion that shows the problem.

## 2026-12-04: GPU headroom OFF, standing still

**Question:** what does turning off the five GPU-headroom patches cost? They are Low Volumetrics, No RT Shadows,
Low BVH, shadows 1280 and reflections half; the menu's Graphics → GPU headroom OFF writes `ps5-fg-patch-<id>-off`
for each.

**Setup:** PSSR 52 % launch (`/data/ps5-fg-vr-res` = 52). `ps5-fg-patch-ps5-preset-off` was present, so PSSR ran with
the game's Pro preset. Foveation off (eye tracking needed calibrating). Head tracking and 6dof on. Both profiles were
45 s at the same standing spot. Before: c101 with headroom AUTO, the five patches in the launch's VR set. After: c102,
which only changes menu rows, relaunched with the five `-off` flags. The loader listed the five as "switched off for
VR"; all 9 patch sites read back as the original bytes.

| Metric (45 s each) | Headroom AUTO | Headroom OFF |
|---|---|---|
| Game frames over (GPU still on the game) | 0 of 364 | 0 of 364 |
| Hand-in after our last block | 26.0 ms | 26.3 ms |
| Our block | ~7.0-7.3 ms | ~7.0 ms |
| Warp / resolves | 4.21 / 1.07 ms | 4.18 / 1.07 ms |
| GPU wait a block | 7.3 ms | 7.0 ms |
| Hmd2 catch-ups | 0 | 0 |
| Flip take spread `hi - lo` (mean) | 6.47 ms | 6.56 ms |
| Game settings block (`0x10040a8010`, full) | - | identical |

**Shows:** at a quiet spot, headroom OFF costs nothing these counters see.
**Does not show:** the slack left, or busy views (the patches were tuned for the beach club and downtown). Not yet
run: the same in a busy view.

## 2026-12-04: hitches while panning the head, foveation off

**Report (owner):** stutter with foveation off; hitches, "every 500-1000 ms as I panned my head left to right over
and over". The build was c102, PSSR 52 %, headroom OFF (the launch above).

**Marks:** five presses (start, three hitches, end) at console epoch 1796439554, 561, 564, 567, 573: 19 timing lines.

| Counter in the 19 s | Value |
|---|---|
| Flipped a second | 90-92 (one second with 1 skipped / no new flip) |
| Holds, queue drops, catch-ups, vblank late | 0 |
| Game frames over | 1 of 31 twice (1.47, 0.86 ms), 0 elsewhere |
| Seconds with a flip taken > 5 ms late | 19 of 19 (`hi - lo` mean 7.32, max 8.16 ms) |

The delivery counters stayed clean. The frame-to-pose match is not in question either: each block finds its frame's
head pose by a tag in that frame's near plane (`vr_cam_lookup`). Late flip takes were in every second.

**Late takes against our GPU time, per launch** (the last 40 MB of `/data/vivr/ps5-vr.txt`; "late" = the second's latest
take > 5 ms after its earliest):

| Launch | Foveation | Warp | Our block | Seconds with a late take |
|---|---|---|---|---|
| c98 test, PSSR live switches | on (gaze running) | 3.00 ms | 5.23 ms | 29 % |
| c98 test, fresh PSSR 40 % | on | 3.55 ms | 5.62 ms | 3 % |
| PSSR 52 % | off | 4.48 ms | 7.24 ms | 98 % |
| PSSR 52 %, headroom AUTO (the "before" above) | off | 4.57 ms | 7.41 ms | 93 % |

**The same launch** (c102, PSSR 52 %, headroom OFF): the owner turned foveation on at 5° after the test. Eye
tracking was uncalibrated; the gaze stream restarted every ~3.5 s.

| | Panning test, foveation off (19 s) | Foveation 5° (205 s) |
|---|---|---|
| Warp | 4.44 ms | 3.03 ms |
| Our block | 7.17 ms | 5.92 ms |
| Seconds with a late take | 100 % | 69 % |
| `hi - lo` mean | 7.25 ms | 5.66 ms |

**First reading, superseded by the next test:** late flip takes as the cause (Hmd2's correction behind GPU work, as
in VR-DESIGN §6.3). The guided A/B below shows the same late-take rate at both settings, so they are not it.

## 2026-12-04: foveation 5° vs off while panning (guided)

**Setup:** c103, PSSR 52 %, headroom OFF, the same standing spot. The agent wrote `/data/ps5-fg-vr-foveate` (5,
then removed = off) and cued each 20 s pan with a 1.5 s banner (method above). Each window drops its first second.

| Panning, 20 s each | Foveation 5° | Foveation OFF |
|---|---|---|
| Warp / our block | 2.72 / 5.43 ms | 4.45 / 7.21 ms |
| Game frames over (our block waited for the game's frame) | 1 (0.67 ms) | 39, in 10 of 22 seconds, up to 5.0 ms |
| Late flip takes a second (> 2 / > 5 ms) | 7.8 / 3.4 | 8.3 / 3.0 |
| Skipped refreshes | 2 | 4 |
| Holds, catch-ups | 0 | 0 |
| Owner: smoother | **this one** | |

Standing still between the windows (foveation off): 0 frames over.

**Reading [inference]:** at PSSR 52 % with headroom OFF, the game's frame plus our block fill the 33.3 ms. Panning
makes the game's frame longer, so it runs into our block, and that block's frames come late: about 2 hitches a
second, which matches "every 500-1000 ms". Foveation 5° gives back ~1.8 ms and the overruns stop. The first marked
test showed only 2 overruns in its 19 s, so motion and view decide how often this happens.

## 2026-12-04: the same guided pan with GPU headroom AUTO

**Setup:** the next launch (c103, PSSR 52 %), with headroom back on AUTO: the loader applied all five headroom
patches (20 patches). Same spot, same guided method, 5° first, then off.

| Panning, 20 s each | 5°, headroom OFF | Off, headroom OFF | 5°, headroom AUTO | Off, headroom AUTO |
|---|---|---|---|---|
| Our block | 5.43 ms | 7.21 ms | 5.36 ms | 7.33 ms |
| Game frames over | 1 | 39 | 77 | 158 |
| Seconds with any | 1 of 21 | 10 of 22 | 12 of 20 | 18 of 21 |
| Worst overrun | 0.67 ms | 5.0 ms | 6.2 ms | 6.0 ms |
| Late flip takes a second (> 2 ms) | 7.8 | 8.3 | 4.7 | 8.7 |
| Owner: smoother | yes | | yes | |

Standing still between the windows: 0 frames over in both launches.

**Reading:** foveation 5° beat off in both launches, by the overrun count and by the owner's eye. The headroom
patches did not reduce overruns while panning; this launch had more at both settings. Two launches are not enough
to blame the patches: view, time of day and the motion itself differ between launches. Within each launch, the 5°
vs off comparison holds. [Inference, untested] Panning with RT shadows off may cost more, because the raster
shadow cascades that replace them re-render as the view turns.

**Next:** repeat headroom OFF vs AUTO, two launches each, to separate the patches from the scene. Until then the
evidence favours foveation (or any equal GPU saving in our block) over the headroom patches for panning.

## 2026-12-04: what each foveation size costs, and the default

Live steps through the flag (8 s each, the last 4 s averaged; the owner standing in game; PSSR 52 %, headroom AUTO):

| Foveation | Warp | Our block | Warp saved vs off |
|---|---|---|---|
| Off | 4.26 ms | 6.92 ms | - |
| 5° | 2.66 ms | 5.23 ms | 1.60 ms |
| 10° | 2.92 ms | 5.76 ms | 1.34 ms |
| 15° | 3.19 ms | 6.12 ms | 1.07 ms |
| 20° | 3.48 ms | 6.46 ms | 0.78 ms |

A second 5° step read 2.80 / 5.72 ms: the block varies with the scene by about 0.5 ms, the warp by about 0.15.

**Decision (c104):** foveation is on by default at 10° (`VR_FOVEATE_DEFAULT`; the flag absent = 10, `0` = off).
Without tracked eyes the circle holds the middle of the view (`vr_gaze_poll`), so it saves GPU time with no
calibration. 10° rather than 5° because an uncalibrated tracker can put a 5° circle beside the gaze. The owner keeps
5° through the flag.

## 2026-12-04: c105, headroom AUTO again (second launch), 10° vs 5° vs off

**Setup:** c105, PSSR 52 %, headroom AUTO, the same spot, guided 20 s pans. **A test mistake to avoid:** since c104
the flag absent means 10°, so "off" must be written as `0`. The first run's "off" window removed the flag and was
really 10° (warp 2.95 ms), so it became an A/A check.

| Window (in order) | Warp | Game frames over | Seconds with any | Worst |
|---|---|---|---|---|
| 10° | 2.88 ms | 204 | 17 of 20 | 7.4 ms |
| 10° (meant to be off) | 2.95 ms | 73 | 8 of 21 | 7.8 ms |
| 5° | 2.71 ms | 125 | 10 of 20 | 8.2 ms |
| off (`0`) | 4.45 ms | 61 | 12 of 20 | 7.1 ms |
| 10° | 2.97 ms | 44 | 8 of 20 | 6.6 ms |

Owner: 10° as smooth as 5°; hitches seen in the first three (all foveated) windows; of the last pair, 10° was
smoother than off.

**What this adds:**
- **The overrun count is noisy:** the same 10° gave 204, 73 and 44 in one launch, so one window against one window
  needs a 3× gap to mean anything. The owner's pick is the steadier signal: foveated was smoother than off in all 3
  pairs.
- **Headroom AUTO launches overran more, even foveated** (44-204 a window against 1 in the first OFF launch). The
  next launch tested that; see below.

## 2026-12-04: c105, headroom OFF again (second OFF launch), off vs 10° twice

| Window (in order) | Warp | Our block | Game frames over | Seconds with any | Worst | Skipped |
|---|---|---|---|---|---|---|
| off (`0`) | 4.22 ms | 6.78 ms | 51 | 7 of 20 | 8.9 ms | 4 |
| 10° | 2.90 ms | 5.50 ms | 140 | 14 of 21 | 7.3 ms | 5 |
| off (`0`) | 4.33 ms | 6.98 ms | 151 | 11 of 20 | 9.0 ms | 5 |
| 10° | 2.92 ms | 5.54 ms | 130 | 13 of 21 | 7.5 ms | 4 |

Owner: the 10° pans were smoother than off; hitches still seen at 10°.

**Conclusions after four launches:**

| Launch | Headroom | Foveated windows: frames over | Off windows | Owner's pick |
|---|---|---|---|---|
| 1 | OFF | 1 (5°) | 39 | foveated |
| 2 | AUTO | 77 (5°) | 158 | foveated |
| 3 | AUTO | 204, 73, 44 (10°); 125 (5°) | 61 | foveated |
| 4 | OFF | 140, 130 (10°) | 51, 151 | foveated |

- **Foveation:** the owner picked foveated over off in 4 of 4 pairs and found 10° as smooth as 5°: the c104 default
  stands. The overrun count does not separate them (launch 4's 10° windows overran more than its first off window);
  the worst overrun is ~1.5 ms smaller foveated in launches 3 and 4, about what the shorter block saves. [inference]
  Late pairs come later when our block is longer, which may be what the eye picks up.
- **Headroom patches: no measurable effect on panning.** Launch 1 was the outlier; launches 2-4 overran at the same
  rate with the patches on or off. The headroom default stays as it is.
- **Hitches left at 10°:** the game's own frame grows while the head pans, at every setting, by 50-200 overruns a
  20 s window at PSSR 52 %. Next lever to test: a lower PSSR scale (45 / 40 %) with the same guided pans.

## 2026-12-04: c106b, PSSR 45 % (fresh launch), 10°, headroom OFF

| Window (in order) | Warp | Our block | Game frames over | Seconds with any | Worst | Skipped |
|---|---|---|---|---|---|---|
| PSSR 45 % | 2.81 ms | 5.35 ms | 6 | 3 of 20 | 5.0 ms | 4 |
| PSSR 45 % (meant 52 %) | 2.78 ms | 5.10 ms | 1 | 1 of 20 | 0.7 ms | 3 |
| PSSR 45 % | 2.81 ms | 5.42 ms | 0 | 0 of 20 | 0 | 4 |

Owner: no hitches in these pans, smoother than the last session at 52 %.

- **Against launch 4 (PSSR 52 %, 10°, headroom OFF): 0-6 overruns a window against 130-140.** The count is noisy
  (44-204 at 52 % in one launch), but 0-6 is far outside that spread. This is one launch, and the spot may have
  differed. [inference]
- **Planned as 45 / 52 / 45 / 52 within one launch; it did not happen.** The game had been restarted at 45 %, and a
  live switch never goes above the launch scale: the VR log says `pssr live: 52 % is above this launch's 45 %
  (its targets are that size): at the next launch`. So the second window ran at 45 % too, and the fourth was
  never run.
- **Owner's call the same day: PSSR 45 % and GPU headroom OFF are a PS5 Pro's VR defaults from c107**, without a
  guided run at TAA 1296p (the old default). His launches ran with `ps5-fg-patch-ps5-preset-off` (the game's Pro
  preset), and from c108 a Pro's default keeps that preset too: the lighter PS5 preset goes in only with
  `ps5-fg-patch-ps5-preset`.

**How the session went wrong (for the next agent):**

- **Writing `ps5-fg-vr-res` while the game runs switches PSSR live**, with the known garbage risk going down. Check
  that the game is running first (`proc_list()`, or the last line of `ps5-fg-auto.txt`).
- **Before measuring a window, check the log for `pssr live: N % running`.** A refused switch gets its own line.
- **Take the count of `answers()` before writing a prompt.** A quick press otherwise lands before the wait loop
  starts, and the loop waits forever for a second one.
- **The owner's chat messages cancel the running eval cell.** Ask him not to type until the last headset question,
  and keep a banner up while a script waits, so he isn't left without a prompt.

Raw data on the owner's Mac: `~/opt/g6/headroom-before.json`, `headroom-after.json` (settings blocks, flags,
profile lines), `hitch-test-vr.txt`, `hitch-test-worker.txt` (the logs at the marked test's end),
`hitch-test3.json`, `hitch-test3-vr.txt` (the guided A/B, headroom OFF), `hitch-test4.json`, `hitch-test4-vr.txt`
(headroom AUTO), `hitch-test5.json`, `hitch-test6.json` and their `-vr.txt` logs (c105, headroom AUTO),
`hitch-test7.json`, `hitch-test7-vr.txt` (c105, headroom OFF), `hitch-test8.json`, `hitch-test8-vr.txt` (c106b,
PSSR 45 %).

## 2026-12-05: the beach club, render scale, preset and headroom (c110q-c110r)

**Report (owner):** "very choppy at the club scene", PSSR 35 %, where it had been "rock solid".

**Setup:** the owner stood at the same spot in the beach club, about 60 s a launch, looking into the busy part; the
windows are the VR log's seconds (`stages` + `game:` + `timing:` + `hmd2` lines). Foveation 10°, the TV at 60 Hz.

| Launch (60-70 s each) | Frames still on the game's GPU at our block | Mean late | Hmd2 catch-ups/s | Game fps |
|---|---|---|---|---|
| 35 %, Pro preset, headroom out (`-off` flags left from 12-04) | 97 % | ~15.5 ms | 2-6 | 28-29 |
| 35 %, PS5 preset + headroom (the owner: "its solid now") | 0 % | 0.0 ms | 0 | 30.0 |
| 52 %, PS5 preset, headroom out | 48 % (0-3 % for 30 s, 100 % for 30 s) | 2.5 ms | 0.58 (one 3 s burst) | 29.7 |
| 52 %, PS5 preset + headroom | 65 % | 5.2 ms | 1.73 (bursts of 11-24) | 29.4 |

Then within the last launch, live switches at the same spot (`/data/vivr/ps5-fg-vr-res`, 45 s each, the first 8 s
after the switch dropped): 45 %: 81 %, 4.7 ms, 0.02 catch-ups/s; 35 %: 46 %, 1.3 ms, 0.04.

**Shows:** the Pro preset is what put the game over budget at 35 % (it differs from the base preset almost only in
ray tracing: VR-DESIGN.md, the PS5 Pro look). 52 % has visible hitch bursts with or without headroom; 45 % and 35 %
did not. The owner's call: **PSSR 45 % with the PS5 preset is a Pro's VR default (c110t)**, headroom OFF.

**Why headroom shows nothing [INFERENCE from the patch sites and the 12-10 settings dumps]:** each headroom patch
forces one setting read in the game's settings routine (`0x4373f11`-`0x437444f`) to its lowest tier. With the PS5
preset in, the costly ones are already off (RtDirectionalShadows / RtLocalShadows 0, GI 1, BVH 2): `rtshadows-off`
zeroes RtDynamicShadows and RtLODLightShadows, which matter little without the RT sun, and BVH 2 -> 0 cuts geometry
the RT passes barely use. What is left (volumetrics, the sun map 2048 -> 1280, reflections) is worth about a
millisecond, smaller than the club's swing from minute to minute: the 45 % window above ran later than the 52 % one
before it. With the Pro preset, "No RT shadows" does not touch the RT sun or local shadows, so the Pro's main cost
stays; and `shadows-1280` forces the sun map tier to 1 where the Pro preset has 0 (12-04's settings block: `+0xc64`
= 0), which may add raster shadow work. A test that could see a 1 ms difference needs alternating launches (3+
pairs) at one spot and one time of day.

**Not measured:** the 45 % launch without headroom at the club (the default now); the phone call's UI stutter there.

## 2026-12-05: c110v on the console (the first launch with the presets and the audit)

**Loader log:** a VR launch with PSSR 45 % and the Pro rows at their default printed `game patches: VR launch: Pro
settings - graphics tier base (the PS5 preset), ray-traced sun shadows off, BVH quality base (2)`; the PS5 preset (22
sites) and PSSR 45 % applied, none of the four new Pro patches. GPU headroom was in (its `-on` flags were set again).

**Audit:**
- **Gaze line:** none in the VR log.
- **Running line:** every 10 s.
- **Queued writes:** the `window:` lines (43) reached the VR log, written by the housekeeping thread.
- **Pacing trace:** the events file had only the first ~3 s of loading misses; nothing past them.
- **Switches poll:** the worker logged `a switches poll takes 3085 us on average (40 polls)`, every 500 ms after a
  finished frame, with no pacing anomaly in the trace.
- **Driver logs (c110x):** `/data/ps5-isa.txt`, `ps5-isa-all.txt` and `ps5-devmem.txt` were not written. But
  `/data/ps5-lsfg-dbg.txt` was: its new lines were the shader compiler's step markers (`import-spirv-begin` …
  `aco-end`, six a shader), from `libpsbc_driver` `psbc_compile`, whose `open` c110u had not renamed.
- **Events file growth (c110y):** the file was 9.9 MB, appended across launches; it now keeps one launch (and
  `ps5-fg-events-prev.txt` the one before).

**Fly (the c110r game, before the update; fixed in c110w):** fly off at 3902 m. The fall protection ended "a minute
after, at height 302.9 m", still falling. That build had no ragdoll block, but c110s's ragdoll block ends with the
same protection. From c110w the minute cap waits until the height has stopped dropping for a second (five minutes at
most).

## 2026-12-07: the club GPU budget (c115 vs v0.2.1), and GPU copy-in vs the CPU copy (c116)

**Setup.** PS5 Pro 13.60, VR, BALANCED (PSSR 45 %, the PS5 preset, the headroom set), foveation 10°, HDR off, the
same spot in the club. `ps5-fg-vr-timing` on for each window only. Scripts and raw windows on the owner's Mac:
`~/opt/g6/bench-c115-vs-v021/` (`compare.py`, `ab_gpucopy.py`) and `~/opt/g6/bench-gpucopy/` (`analyse.py`,
`marks.json`, `cpu-*.txt` / `gpu-*.txt`). Windows are bounded by the log files' byte sizes taken at each switch.
PS5Upload's `fs/read-preview` can return more bytes than asked: cut each read to the length asked, or one window
swallows the next (the first analysis did).

**c115 vs v0.2.1 (a regression check of the upstream group 1 changes): no difference.** Our block 5.71 vs 5.65 ms;
the game's frame (hand-in) median 27.38 vs 27.46 ms; our block due while the game's frame was still on the GPU 11.7 %
vs 15.3 %; headset flips > 5 ms late 1.31 vs 1.08 %; Hmd2 catch-ups 1 / 1. The club is GPU-bound at BALANCED: the
game's ~27.4 ms plus our ~5.7 ms leave about 1 ms of the 33.3 ms frame, and a heavy moment holds a game frame for an
extra refresh (6 such game gaps, 46-52 ms, in 10.5 minutes on c115).

**GPU copy-in (`copyin.inc`, upstream `a788fb3`) vs the worker's CPU copy, live switch, 59 s each, guided banners.**

| Measure | Club, CPU | Club, GPU | Driving, CPU (114 s) | Driving, GPU (188 s) |
|---|---|---|---|---|
| Copy-in cost | ~4.6 ms CPU (`ps5-timing.txt` median; p90 5.9, max 7.4) | 0.14 ms GPU | ~4.6 ms CPU | 0.13 ms GPU |
| Our block, GPU ms | 5.71 | 5.90 | 5.31 | 5.00 |
| Game frame (hand-in), median ms | 25.98 | 27.22 | 27.60 | 28.15 |
| Our block due with the game still on the GPU | 36.2 % | 13.5 % | 0.8 % | 2.5 % |
| Headset flips > 5 ms late | 1.43 % | 0.89 % | 2.42 % | 1.30 % |
| Hmd2 catch-ups / game frames that ran long | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |

Late headset flips fell by about a third to a half on the GPU path in both places; the still-on-GPU share went its
way in the club and the other way (both small) while driving, and the GPU segment also held the walk out of the club.
In the club the owner could not tell the two apart by feel. [INFERENCE] the worker's 4.6 ms copy competed with the VR
thread for its core; without it the frames reach Hmd2 on time more often. **Made the default in c117** (owner); the
CPU copy is `/data/vivr/ps5-fg-gpucopy-off`, live. **If a regression shows up after c117** (late flips, a stale or
torn frame in the headset, a frame from the wrong moment, worse GPU timing), flip that switch first and compare: the
worker log says `live: frame copy-in on the CPU/GPU`, `ps5-lsfg-run.txt` counts `copyin: ... gpu blocks N cpu
fallbacks N failures N`, and the VR `stages` line shows the copy's GPU ms as `copyin`.

**c117, QUALITY (PSSR 52 %, the Pro graphics tier, RT sun shadows and BVH PRO), on the beach, GPU first this time
(60 s each, guided banners).** GPU copy: 0.13 ms copy-in, our block 5.75 ms, hand-in median 27.50 ms, headset
flips > 5 ms late 54 of 5,359 (1.01 %). CPU copy: our block 5.67 ms, hand-in 27.59 ms, flips > 5 ms late 179 of 5,358
(3.34 %). Both: our block never due with the game still on the GPU (0 of ~1,600-1,800), no Hmd2 catch-ups, no game
frame ran long. The reversed order rules out the window order: in all three places the GPU path had a third to a
half of the CPU path's late flips. The beach is light: QUALITY fitted there with room to spare, which says nothing
yet about the club, where BALANCED already left ~1 ms of the frame. The hand-in stayed at ~27.5 ms with the larger
resolution and the Pro tier, so it follows the game's frame pacing more than its GPU time [INFERENCE]; the
still-on-GPU share and game gaps are the measures of GPU load.

## 2026-12-08: stereo-tidy's eye shader vs the one before it (perf-ab build)

**Setup.** Test build `perf-ab` (`d841cee`, not for release) carries both eye shaders: the SPIR-V committed at
`0cfc80e` (OLD) and stereo-tidy's (NEW, `05766c5`: the fovea read from phase 0's snapshot, the 16-tap hole blur
weighted instead of a branch per tap, the mirror fetched once). The live switch `/data/vivr/ps5-fg-vr-ab-oldst` picks
the pipeline per block; CPU side, bindings and dispatches are the same. `/tmp/perfab-run.sh` (not in the repo) toggled
A B A B A B, 20 s windows, 4 s settle, nothing shown in the headset. PS5 Pro, PSSR 45 %, foveation default, timing
log on. The headset lay on a table (nobody wearing it): flips stayed at 90.9 a second, so that works for GPU timing.

| Shader | Warp (phases 1 + 3) | Marks (phase 0) | First to last stamp |
|---|---|---|---|
| OLD, 3 windows | 2.661 ms (spread 0.002) | 0.945 | 5.856 (spread 0.010) |
| NEW, 3 windows | 2.691 ms (spread 0.003) | 0.949 | 5.887 (spread 0.003) |

**What it shows.** NEW is 0.03 ms a block slower, in every window, beyond the spread between repeats: 05766c5 is not
a speed-up. The likely cost is the weighted blur doing all 16 taps where the branch skipped some; the fovea snapshot
fixes a read race between phases and is kept for that. Not split further: a fills-only A/B would separate the two if
optimisations are looked at again.

## 2026-12-08: the history gap fill in the headset (gapfill-hist2 build)

**Setup.** Test build `gapfill-hist2` (history-port + `6442688`), PS5 Pro, PSSR 45 %, fill CONW (cone-wide), Gap edges
HARD unless noted. A pole and a stop sign about 1 m away; the tester walked (fast) sideways past them. Each question
was shown in the headset and answered YES / NO (L1 + R1 + ✕ / ◯).

| Step | Setting | Question | Answer |
|---|---|---|---|
| 1 | history OFF | (baseline walk) | - |
| 2 | history ON | better than step 1? | YES |
| 3 | history OFF, not said (blind) | better than step 2? | NO |
| 4 | history ON + Gap edges SOFT (4 px) | better than step 2 (HARD)? | NO |

While walking with history on, the VR log's `history:` line said 50-80 % of hole pixels covered, 0 resets (2 in over a
minute).

**Timing.** Standing still, nothing shown in the headset, 20 s windows ON / OFF / ON:

| History | Whole block | Marks stage | Warp | Flips | Game overruns |
|---|---|---|---|---|---|
| ON | 6.19 ms | 0.92 ms | 2.98 ms | 91/s | 0-1 |
| OFF | 5.72 ms | 0.50 ms | 2.94 ms | 91/s | 0-1 |
| ON | 6.19 ms | 0.92 ms | 2.98 ms | 91/s | 0-1 |

**What it shows.** The history costs about 0.45 ms a block; its pass runs in the marks stage. Standing still, this build
covered 33-45 % of hole pixels: the jitter's speckle ("raindrops"), fixed later on edge-band (the console log of
2026-12-09 showed 1-5 %). The Gap band, Gap AA and Gap rows (edgeband2 and later builds) were not timed on the console.
