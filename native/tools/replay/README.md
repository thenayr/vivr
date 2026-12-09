# VR stereo replay

Runs VIVR's eye pass (`native/m3b3/vrstereo.comp`) on a PC, on real frames captured on the console, so a change to
how the gaps beside near objects are filled (or anything else in the pass) can be looked at and scored without a
headset session per try. Built on upstream's replay tool (Swordpdf/ps5-mvfg PR #215, `replay_mvfg.cpp`); the
capture and the stereo replay are this repo's.

- `replay.py`: capture, build, run, check.
- `replay_vrstereo.cpp`: the host. It runs the module's own SPIR-V (`build.sh` checks it word for word against
  `vrstereo_spv.h` and `mvfg_classic_spv.h`) on lavapipe.
- `synth.py`: a synthetic set with the true eye images, to score fills against the truth.
- `score.py`: several `vrstereo.comp` variants side by side, scored inside the holes.

## Setup (PC)

- Docker. The first `replay.py build` makes the image `vivr-replay` (`Dockerfile`: `mvfg-build:latest` plus
  lavapipe).
- Python 3 with numpy and Pillow (`/usr/bin/python3` on Ubuntu has both through apt).
- `native/tools/local.json`: `"host"` (the console's IP) and `"ftp_port"` (the console's FTP server, default 2120).
  Only `capture` uses the console.

Sets live in `native/m3b3/runs/vr-<name>/` (gitignored). The build lives in `native/tools/replay/build/`.

## Capture (on the console, with the tester)

Needs a build with `vrcap.inc` (this branch), the game running in VR with the headset on, and VR eye pairs running.

1. Stand where the gaps show. Good scenes:
   - a pole, a lamp post or a sign post about 1 m away, with a far background behind it;
   - inside a car: the frame, the wheel and the seats against the street;
   - foliage, branches or a fence against the sky or a far wall;
   - walking slowly past parked cars or posts. Motion gives the flicker score two frames to compare.
2. Hold still or keep walking; the capture takes 3 consecutive real frames (about 0.1 s).
3. On the PC: `python3 -I native/tools/replay/replay.py capture <name>`. It creates `/data/vivr/ps5-fg-vr-capture`,
   waits for `vrcap: saved` in `/data/vivr/ps5-vr.txt` (up to 90 s), deletes the switch, downloads
   `/data/vivr/ps5-vrcap-*` and prepares the set.

What it costs:

- **Off** (no switch, the default): one cached switch check per worker poll (0.5 s) and one atomic load per real eye
  pair.
- **On**: about 286 MB of GPU-visible memory while armed (3 x 66.8 MB + 86 MB at PSSR 45 % on a Pro, eye scale
  1.40). It is freed after the save, once the last recorded frame has run on the GPU. The arm allocates it in the
  worker's poll (the `vrcap: armed` line gives the time), then one extra copy dispatch per frame for 3 frames. The
  ~286 MB write to `/data/vivr` runs on the writer thread, not in the game's frame (`vrcap: saved ... in N ms`).
- It needs the writer thread (`mvview: writer thread ... create 0` in `ps5-worker.txt`); without it the arm refuses.
- A switch left from an earlier session (a crash, a stopped `capture`) is deleted when frame generation loads.
- Give up: if no 3 consecutive frames ran in 30 s, the VR log says `vrcap: no 3 real frames in a row` and nothing is
  saved.
- The arm logs each buffer's mapping and protection (`vrcap: buffer 0 at ...`); it refuses memory the CPU cannot read
  or the GPU cannot write. The CPU never writes the buffers (vrcap.inc, the header: that store crashed the game).
- Bisecting a crash: `capture <name> --parts <words>` writes the words into the switch and only reports the log lines.
  `nodispatch` arms and records with no copy; `frame`, `depth`, `snap`, `eye` (comma-separated) copy only those.

For `check` (below) to match the console closely, capture with the UI out of the way:
`/data/vivr/ps5-fg-vr-hud-off` and `/data/vivr/ps5-fg-vr-ui-depth-off`, no banner, menu closed. The UI layer is not
captured.

The capture files stay in `/data/vivr/` (`ps5-vrcap-0..2.bin`, `ps5-vrcap-eye.bin`, `ps5-vrcap-index.txt`). The next
capture overwrites them; delete them when done.

## Run

```bash
R=native/tools/replay
python3 -I $R/replay.py list
python3 -I $R/replay.py run <name>                       # the last block: out/base-2-L.png, -R.png, -holes.png
python3 -I $R/replay.py run <name> --block all --tag mirror --flags 8
python3 -I $R/replay.py run <name> --comp /path/to/vrstereo.comp --tag mine
python3 -I $R/replay.py run <name> --crop 900,1200,600,400
python3 -I $R/replay.py check <name>                     # the console's own eye texture against the replay
```

How a run is set up:

- **Push constants**: the capture's, with what is not captured taken out:
  - the UI layer, HUD boxes, the banner and the panel (`flags` bits 1 and 6, `phase0` bit 6, `phase1` bits 4 and 7,
    `stab` bit 1);
  - the console's gap fill: back to the default blur (`flags` bit 3 mirror, `phase1` bits 8-14 fill and edges), so
    `--flags`, `--set phase1=...` and score.py's variant bits pick the fill whatever the capture had;
  - Gap AA and Gap rows off (`eye_geom` bits 27-28; `--set gapaa=1` / `2` / `3` puts Gap AA, Gap rows or both on, and
    the replay runs `vrgapaa.comp` after each pair as the module does);
  - the head pose is fixed: rotation identity, no head roll and no aiming eye (`stab` bits 2-7 and 16-31);
  - foveation is off (fovea word 0).
- **Options**:
  - `--console` keeps all of them as captured;
  - `--fovea console|hex`, `--flags` / `--not` (hex OR / clear);
  - `--set field=value` for any push constant (`replay.VR_FIELDS`), `phase0`, `phase1`, `fovea`, `hud`, or
    `prep.<field>`.
- **Phases**: one pair runs as on the console: 2 (clear), 0 (marks, disparity map), 1 (eye pair), 3 (periphery).
  Bindings are as `vr_record_pair` sets them; overlay, panel, hands and UI images are empty.
- **Depth**: by default the replay uses the VR generator's dilated depth and steadied depth as captured, bit for
  bit. `--prep` makes them instead with the generator's PASS 1 (`mvfg_classic.comp`, the module's SPIR-V) from the
  captured snapshot, and prints how many words match the capture:
  - the dilated depth matches 100 % (it uses no history);
  - the steadied depth differs where the console's history held a depth step (the replay has no history). Synthetic
    sets always use `--prep`.
- **Hole mask** (`-holes.png`, red): the eye pixels that took the hole branch. The replay runs a second copy of the
  pass with one side write (`build.sh` "probe"; its eye texture is checked word for word against the module's).
- **Speed**: about 6 to 7 s per block. Runs are deterministic: byte-identical across runs and lavapipe thread counts.
- `--stereo` is accepted and changes nothing: every run is stereo.

`check` replays the last block with the console's push constants and compares it with the eye texture the console
drew. On a synthetic-made capture it gave 99.97 % of words equal. Expect differences where the console drew UI.

## Score gap fills

```bash
python3 -I $R/score.py /tmp/vrscore base=tree mirror=tree:8 mine=/path/to/vrstereo.comp [-- <set> ...]
```

- **Variants**: each is `name=<vrstereo.comp | tree>[:<flags OR hex>[:<flags clear hex>[:<phase1 OR hex>[:<band>]]]]`;
  phase1 bits 8-10 pick a trial fill, 11-14 the gap edges' width (bit 15 is HDR's) (these replace the capture's: captures since
  2026-12-08 have a fill and edges set), `band` the gap band's width (0-7 eye px, `eye_geom` bits 29-31;
  `docs/vr-gapfill.md`).
- **Sets**: every prepared set (or those named after `--`), every block, every variant.
- **Mask**: the first variant's hole mask, so put one whose source has the probe's anchors first.
- **Output**: `scores.csv`, plus `sheet-<set>.png` with the densest 384 px of holes, per variant, left eye then right
  eye.

Columns (luma levels 0..255, means over blocks):

| Column | What |
|---|---|
| `holes` | the share of eye pixels in the mask (%) |
| `diff`, `diff24` | the mean difference from the first variant inside the mask; the share over 24 levels |
| `flicker`, `flicker24` | the change of each hole pixel against the previous frame's eye image at the same background point. Motion-compensated with the game's motion 8 eye px into the far surface. Only pixels that are holes in both frames and whose far surface the previous frame also saw |
| `floor` | the same change in the 4K frames themselves at those points: the game's own change (lighting, TAA) |
| `pairs` | how many pixels `flicker` counted per frame pair |
| `seam_bg`, `seam_obj` | the luma jump between a gap's end pixel and the real pixel beside it along the row, at the background's end and the near object's |
| `edge_bg`, `edge_obj` | the same jump one pixel further out, in the real picture |
| `truth`, `truth24` | synthetic sets: the error against the true eye images inside the mask |
| `line_bg`, `line_obj`, `line_ref` | a line along the gap's ends: the strongest 1-2 px ridge (a pixel brighter or darker than both beside it, by the smaller step) among the gap's last pixel and the 4 real ones past it, at the background's end and the object's; `line_ref` the same 8 px further out, in the real picture |
| `flicker_end` | `flicker` of the 3 real pixels past each end of the mask (where a band fills, and the line is) |
| `flicker_last`, `truth_last` | the same for the last frame pair / block only (a history fill has no history in block 0) |

On a synthetic set:

- a `(truth)` row scores the true images as a variant;
- flicker counts only the mask pixels that truly are holes.

On `synth-a` (2026-12-08), flicker was blur 20.6, mirror 28.1 and truth 5.3 (floor 0.2). Truth was 36.7 for blur
and 34.0 for mirror.

Fill variants (`variants/`: `make.py` swaps a snippet in for the fill, `compare.py` labels the sheets) and their scores
on the captures: `docs/vr-gapfill.md`. The captures were taken with MIRROR on; since `4ac4dec` the replay clears it,
so `tree` is the blur (`tree:0:8` also works). Scores made before `4ac4dec` replayed the capture's mirror for `tree`.

The gap band (`ps5-fg-vr-fill-band`, `docs/vr-gapfill.md` "Gap band") is in the push constants' `eye_geom` bits
29-31 (bits 20-26 the guard band, 27-28 Gap AA / Gap rows): a capture keeps the band it was taken with
(`replay.py run --set eye_geom=...` changes it). Every capture so far has bits 27-31 clear (taken with the band off),
so captures made before the band moved from bits 30-31 replay the same.

The history fill (`ps5-fg-vr-fill-history`, the module's `vrhist.comp`; docs/vr-gapfill.md "History fill"): a variant
with phase1-or bit 2 (`tree:0:0:104` = CONE-XL + history) is replayed with `vrhist.comp` run before each block's eye
pass, as `vrhist_record` runs it, block 0 from nothing and each next block from the last one's history (`push.txt`
`hist`, `<out>.hist` + `.hstate`); the host prints the share of the sampled hole pixels it covered, as the VR log's
`history:` line. `replay.py run` clears phase1 bits 2 and 3 unless `--console`. The probe's hole marks are binding 13
(11 and 12 are the history's).

## Synthetic set

```bash
python3 -I $R/synth.py make synth-a       # a wall at 40 m, a pole at 1.2 m, a box, twigs; 3 frames, camera 5 cm/frame
python3 -I $R/synth.py make synth-b --frames 12 --step 0.01            # a slow walk, 12 frames
python3 -I $R/synth.py make synth-c --frames 16 --step 0.02 --sway 10  # swaying left and right, 16 frames
python3 -I $R/replay.py run synth-a --block all --tag base
python3 -I $R/synth.py score synth-a base # holes / true holes / rest against the truth
```

Outside the holes the replayed eyes match the truth within 0.4 levels on average (0.2 % of pixels over 24, at
edges).

## Left out

- **The game's UI layer, the banner, the menu panel and the hands** are not captured. Runs draw no UI. `check`
  differs where the console drew any.
- **Generated (in-between) frames' eye pairs** are not captured: only real frames' pairs (`vr_record_pair` with
  `gen < 0`). The gap fill is the same code for both.
- **The steadied depth's history**: `--prep` starts without it (see Run). The captured depth is exact.
- **Upstream's flat replays** (`replay_mvfg.cpp`'s MOTION / FSR3 paths) were not brought over. VIVR's generator
  shaders differ from upstream's, and this tool is for the eye pass.
- **Lens matching**: `flicker` assumes flags bits 16-23 = 0, the default.
