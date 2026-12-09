# VR gap fills (2026-12-08)

The gaps ("halos") beside near objects: one eye sees background the game frame never rendered, and the eye pass
(`native/m3b3/vrstereo.comp`, the `hole != 0.0` branch) has to make something up. Main already had two fills, BLUR and
MIRROR (`ps5-fg-vr-fill-mirror`, `pc.flags` bit 3); this work adds to them. This note scores the fills tried on
the PC replay (`native/tools/replay/README.md`), says what was ruled out and why, and documents what went into the
module.

**In the module now, every one off by default** (no switch files = BLUR fill, Gap edges HARD, Gap band OFF, History
OFF, Gap AA OFF, Gap rows OFF: the look of `main`). All are live switch files in `/data/vivr/`, and all are rows on one
menu page, VR 3D & head > Gaps (page title VR GAPS). Recommended: turn everything on (History, Gap AA, Gap rows, a Gap
band) and pick a fill and a band width you like.

| Row | Values | Switch file (`/data/vivr/`) | Push constant | Section |
|---|---|---|---|---|
| Fill | BLUR MIRR CONW CONX CONR GRAD MIX | none = BLUR; `ps5-fg-vr-fill-mirror`; `-conewide`, `-conexl`, `-conerot`, `-grade`, `-mix50` | `pc.flags` bit 3 (mirror), `pc.phase` bits 8-10 (trial fill) | Scores, The trial fills in the module |
| Gap edges | HARD SOFT SOFTER | `ps5-fg-vr-fill-edges`: absent or `0` = HARD, empty = 4, `1`-`15` that width (SOFTER writes 8) | `pc.phase` bits 11-14 | Gap edges |
| Gap band | OFF 1 2 3 4 6 PX | `ps5-fg-vr-fill-band`: absent = off, empty = 2, `1`-`7` that width (over 7 = 7, 0 or less = off) | `pc.eye_geom` bits 29-31 | Gap band |
| History | OFF ON | `ps5-fg-vr-fill-history` | `pc.phase` bits 2-3 | History fill |
| Gap AA | OFF ON | `ps5-fg-vr-fill-aa` | `pc.eye_geom` bit 27 | Gap AA and Gap rows |
| Gap rows | OFF ON | `ps5-fg-vr-fill-rows` | `pc.eye_geom` bit 28 | Gap AA and Gap rows |

`pc.eye_geom`: bits 0-9 eye_w/32, 10-19 eye_h/8, 20-26 guard/32 (at most 4064 px), bit 27 Gap AA, bit 28 Gap rows,
bits 29-31 the gap band's width in eye px (0-7). `pc.phase` and `pc.flags` have no bit left. Every capture taken so
far has bits 27-31 clear, so it replays the same under this layout as under the earlier ones.

## How to run it again

```bash
R=native/tools/replay
/usr/bin/python3 -I $R/variants/make.py /tmp/gapfill/comp            # every variants/*.glsl -> /tmp/gapfill/comp/<name>.comp
/usr/bin/python3 -I $R/score.py /tmp/gapfill/all mirror=tree:8 blur=tree cone-xl=/tmp/gapfill/comp/cone-xl.comp ...
/usr/bin/python3 -I $R/variants/compare.py /tmp/gapfill/all mirror blur cone-xl ... -- blur mirror cone-xl
```

- A score.py variant is `<name>=<comp | tree>[:<flags-or>[:<flags-not>[:<phase1-or>[:<band>]]]]` (hex, band in eye
  px). The hole mask of a block is the first variant's.
- `variants/make.py` puts a snippet (`variants/<name>.glsl`) in place of the tree's two fill branches, and
  `variants/helpers.glsl` in front of `main()`. A variant then ignores flags bit 3.
- **Replay fix 4ac4dec** ("replay: the captured gap fill (flags bit 3, phase1 bits 8-15) cleared before a variant's
  bits go on"): the captures were taken with MIRROR on (flags bit 3). Before 4ac4dec the replay kept that bit, so
  `blur=tree` replayed the mirror. Since then `replay.settings` clears the captured fill and edges, `blur=tree` is
  blur and `tree:0:8` still works. Scores made before it are marked below; their blur rows were run with the bit
  cleared (`tree:0:8`).
- Without `--console`, `replay.py run` also clears the history (phase1 bits 2, 3) and Gap AA / Gap rows (eye_geom bits
  27-28; `--set gapaa=1|2|3` puts them on). It keeps the captured band (eye_geom bits 29-31).
- `compare.py` makes a labelled image per set from score.py's sheets: the hole mask and the named variants, both eyes,
  the densest 384 px of holes of the last block.

## Variants

"Points" are fill samples per hole pixel; each is one depth read and one `frame_at` (one bilinear read in SDR, four
texel fetches in HDR, which the tester's captures use). The two tree fills test depth with `disparity()` (one load, or
4 loads + 5 frame fetches where the texels disagree with edge guide on); the variants use the nearest depth texel (one
load). The grade / mix variants may also evaluate one `frame_at(q)` fallback. For scale: the normal (non-hole) pixel
runs `frame_fine` plus 4 CAS reads.

| Variant | Points | What it does |
|---|---|---|
| blur | 16 | the tree's BLUR: a patch 2..14 eye px into the far surface, +-12 4K rows |
| mirror | 1 | the tree's MIRROR: the far surface reflected about the edge by `hole_d` |
| blur8 | 8 | BLUR's patch halved: 3 and 10 eye px into the far surface x 4 rows (-12..12) |
| clone | 1 | the far surface's first clean pixel (2 eye px from the edge) stretched across the gap (a backward warp with no fill) |
| clone-blur | 10 | clone over 2 and 5 eye px x 5 rows (0, +-4, +-9) |
| half | 3 | the far surface stretched 2x (the mirror at half the distance), 3 rows |
| mirblur | 5 | the mirror's sample + 4 along the edge (+-4, +-9 rows) |
| mirbox | 6 | the mirror's sample spread +-3 eye px along x 3 rows (-6, 0, 6) |
| grade-mb | 9 | by place across the gap (`hole_d` / gap width, gap = fe x (near - far)): mirror beside the far surface, blur8's patch at the near object's edge, mixed linearly |
| grade-bm | 9 | the reverse: blur beside the far surface, mirror at the near edge |
| mix50 | 9 | half mirror, half blur8 patch, everywhere |
| cone5 | 5 | mirror, plus 4 points (a +) around it at 0.35 x `hole_d` (max 10 eye px) |
| cone | 9 | mirror with a 3 x 3 grid at 0.35 x `hole_d` (max 10): sharp where the gap meets the far surface, softer toward the near object |
| cone-wide | 9 | cone at 0.6 x `hole_d` (max 14) |
| cone-xl | 9 | cone at 0.8 x `hole_d` (max 20) |
| conegap | 9 | the grid spaced 0.25 x the gap's whole width + 0.5 x `hole_d`, at most 24 eye px (second round) |
| conerot | 9 | cone-xl's radius, its 9 points on a fixed golden-angle spiral (radius sqrt((k + 0.5) / 9), equal weights), no jitter (second round) |

Not tried: a pull-push or multi-scale inpaint (needs more passes than the eye pass has), Bowles-style iterative
warping beyond what the fixed-point steps already do (its result in a gap is `clone`).

## Scores

Made before the replay fix 4ac4dec (see How to run it again).

Flicker (luma levels, mean change of a hole pixel against the previous real frame at the same background point;
lower is steadier; README "Score gap fills") per set, the 7 real captures' mean, their share over 24 levels, and on
synth-a the flicker and the error against the true eye image. Each real set is 3 frames (2 pairs).

| variant | points | spot1 | spot2 | spot3 | spot4 | spot5 | spot6 | spot7 | spots mean | spots >24 % | synth-a flicker | synth-a truth (>24 %) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| blur | 16 | 1.89 | 2.40 | 1.66 | 2.67 | 1.20 | 2.34 | 1.66 | **1.97** | 0.87 | 20.64 | 36.66 (62.06) |
| mirror | 1 | 3.70 | 5.17 | 5.71 | 7.00 | 2.63 | 4.12 | 2.87 | **4.46** | 3.29 | 28.08 | 33.98 (57.90) |
| blur8 | 8 | 2.12 | 3.04 | 2.06 | 3.00 | 1.43 | 2.76 | 1.72 | **2.30** | 1.10 | 21.52 | 37.34 (62.92) |
| clone | 1 | 2.96 | 4.56 | 4.73 | 4.87 | 3.16 | 3.27 | 3.34 | **3.84** | 2.43 | 37.57 | 33.72 (52.55) |
| clone-blur | 10 | 1.83 | 2.80 | 2.13 | 3.09 | 1.79 | 2.38 | 1.96 | **2.28** | 1.06 | 33.95 | 35.54 (57.94) |
| half | 3 | 2.70 | 4.10 | 3.74 | 5.25 | 2.08 | 3.50 | 2.21 | **3.37** | 2.16 | 30.15 | 35.55 (57.17) |
| mirblur | 5 | 2.71 | 4.05 | 3.58 | 5.54 | 2.12 | 3.54 | 2.17 | **3.39** | 2.24 | 28.07 | 33.71 (57.71) |
| mirbox | 6 | 2.53 | 3.53 | 3.01 | 5.11 | 1.83 | 3.12 | 2.07 | **3.03** | 1.82 | 24.32 | 32.70 (57.38) |
| grade-mb | 9 | 2.53 | 3.61 | 3.32 | 4.12 | 1.76 | 3.14 | 2.06 | **2.93** | 1.66 | 24.98 | 34.60 (58.29) |
| grade-bm | 9 | 2.62 | 3.78 | 3.52 | 5.01 | 1.85 | 3.27 | 2.15 | **3.17** | 1.96 | 24.87 | 34.51 (61.44) |
| mix50 | 9 | 2.41 | 3.37 | 3.20 | 4.30 | 1.66 | 2.91 | 1.99 | **2.83** | 1.60 | 22.63 | 33.80 (59.07) |
| cone5 | 5 | 2.74 | 3.97 | 3.47 | 5.47 | 1.91 | 3.48 | 2.20 | **3.32** | 2.09 | 26.37 | 32.77 (56.82) |
| cone | 9 | 2.52 | 3.73 | 3.00 | 5.06 | 1.73 | 3.28 | 2.03 | **3.05** | 1.86 | 25.52 | 32.22 (56.06) |
| cone-wide | 9 | 2.37 | 3.59 | 2.89 | 4.90 | 1.67 | 3.15 | 1.97 | **2.93** | 1.71 | 21.72 | 30.34 (53.07) |
| cone-xl | 9 | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.08 | 1.96 | **2.79** | 1.52 | 20.71 | 29.17 (51.84) |
| conegap | 9 | 2.34 | 3.43 | 3.01 | 4.28 | 1.70 | 3.04 | 2.12 | **2.85** | 1.52 | 19.73 | 28.74 (51.62) |
| conerot | 9 | 2.22 | 3.51 | 2.59 | 4.24 | 1.53 | 3.09 | 1.92 | **2.73** | 1.51 | 21.87 | 30.35 (52.79) |
| (truth) | - | - | - | - | - | - | - | - | - | - | 5.26 | 0 |
| floor | - | 1.45 | 1.72 | 1.65 | 1.76 | 0.93 | 1.03 | 1.44 | 1.43 | - | 0.18 | - |
| holes % | - | 0.95 | 6.46 | 5.07 | 6.27 | 4.51 | 4.66 | 3.17 | - | - | 0.73 | - |

conegap and conerot are a second run on the same sets (`mirror=tree:8` first for the mask); cone-xl's rows
reproduced to the last digit.

What the numbers say:

- BLUR is the steadiest fill on every real set (1.97, 0.5 above the game's own floor) and MIRROR the least steady
  (4.46, 3.3 % of pixels over 24 levels against 0.9 %). The flicker score favours low-pass fills by construction: a
  fill drawn from visible background slides against that background as fast as the edge does (mirror: twice), and
  averaging hides the slide.
- Every fill that keeps texture lands between them. The best of them on the real sets are conerot (2.73), cone-xl
  (2.79), mix50 (2.83), grade-mb and cone-wide (2.93): about 35-38 % less flicker than MIRROR, still ~40-45 % more than
  BLUR.
- On synth-a, cone-xl matches BLUR's flicker (20.7 / 20.6) and has a much lower error against the truth (29.2; BLUR
  36.7, MIRROR 34.0). Synth-a is a periodic dot texture, which flatters fills that average far-surface texture.
- Narrow blurs along the edge (mirblur, half, cone5) barely help: the motion that makes the flicker is along the
  baseline, across the gap.
- clone (the plain stretch) flickers more than MIRROR on synth-a and is between them on the real sets; with a blur
  (clone-blur) it scores near BLUR but looks worst (below).

### What they look like

The comparison images (densest holes, left eye then right eye, holes in red first) are not committed; `compare.py`
makes them again. Still images only: flicker has to be judged in the headset.

- **blur**: an opaque, flat band beside the object, made of horizontal stripes of one tone each, often darker or
  lighter than both sides. On the fence (spot5) and the palm (spot4) it reads as an extra plank or a shadow strip
  beside the trunk; on the post (spot1) as a soft out-of-focus strip.
- **mirror**: the background carries on into the gap, which in many still crops looks the most natural. Where the
  background has a distinct object near the edge, it is copied: a second wooden pole beside the stop-sign post
  (spot1), a third fence post (spot3), the bushes and the shoreline folded like a Rorschach blot (spot4). It also
  shows rectangular steps along the gap, where the copied column jumps from one group of rows to the next.
- **blur8**: like blur, slightly more streaky (fewer rows).
- **clone / clone-blur**: horizontal streaks across the whole gap ("barcode"), one per row; with the blur they turn
  into smeared bands. The most obviously artificial look in every crop.
- **half**: still a copy, a squashed one.
- **mirblur / mirbox**: the mirror with its fine detail softened; the copies stay recognisable.
- **grade-mb**: sharp mirror where the gap meets the background (no seam there, unlike blur), fading into a smear
  toward the near object.
- **grade-bm**: a sharp copy right at the object's outline, the worst place for it. Ruled out.
- **mix50**: a semi-transparent copy over a smear.
- **cone / cone-wide / cone-xl**: the background carries on sharply at the gap's far side and gets softer toward the
  near object, like a focus falloff; copies become soft ghosts. In wide gaps with high-contrast background (spot4's
  water and shoreline) the 3 x 3 grid draws faint diagonal X-shaped streaks at cone-xl's radius (each grid point is a
  sheared copy whose offset grows with `hole_d`); less at cone-wide's, none to speak of at cone's.
- **conerot**: no X streaks; in their place a diffuse haze with faint curved arcs. No new artifact seen.
- **conegap**: keeps the X streaks (it is the grid) and, softening the whole width of a wide gap, shows a vertical seam
  where the fill meets the sharp background (spot4). Not wired.
- In dark scenes (spot6, foliage at night) all variants look alike at this size.

## The trial fills in the module (2026-12-08)

Picked for the headset: cone-xl and cone-wide (background carried on, soft ghosts instead of sharp copies), grade-mb
(a different look at similar flicker), mix50, and conerot (the lowest flicker of the texture-keeping fills). Each is a
value of the Fill row. `vrstereo.comp` chooses them by `pc.phase` bits 8-10 in the eye phases 1 and 3; 0 = `pc.flags`
bit 3's blur or mirror. `vr.inc` reads a switch file for each, live; the first present in this order wins:

| order | switch (`/data/vivr/`) | fill | `FILL_*` | menu |
|---|---|---|---|---|
| 1 | `ps5-fg-vr-fill-conexl` | cone-xl | 1 | CONX |
| 2 | `ps5-fg-vr-fill-conewide` | cone-wide | 2 | CONW |
| 3 | `ps5-fg-vr-fill-grade` | grade (grade-mb) | 3 | GRAD |
| 4 | `ps5-fg-vr-fill-mix50` | mix50 | 4 | MIX |
| 5 | `ps5-fg-vr-fill-conerot` | cone-rot (conerot) | 5 | CONR |
| - | `ps5-fg-vr-fill-mirror` (none of the above) | mirror | 0, flags bit 3 | MIRR |
| - | none | blur | 0 | BLUR |

- The Fill row writes its value's file and removes the other five. Reading back follows vr.inc's order, so files made
  by hand still work and the row shows the fill drawn.
- `/data/vivr/ps5-vr.txt` logs `fill: <name>, edges hard` (or `edges soft (N eye px)`) at the start and on each change.
  A capture (`vrcap`) records the bits; `replay.py run --console` replays the fill that was on, without `--console`
  the replay's settings pick it (`--set phase1=...`, score.py's variants).
- The five share one loop of 9 points, kept a loop (`[[dont_unroll]]`): a copy per fill would grow the shader the
  compiler has to take (vrstereo.comp `main`'s comment: the game's heap ran out once). Each point is fetched only
  where its depth passes (a branch per point), as BLUR's 16 taps and the mirror. The weighted, branchless form of
  BLUR's taps and the mirror (05766c5) measured 0.03 ms a block slower on the console (docs/vr-tests.md 2026-12-08),
  so all three branch again; the replay gave the same eye images word for word either way.
- The tree's fills replay bit for bit as the scored variants (spot4, last block, all five: 0 words differ).
- Cost per hole pixel, against MIRROR's 1 point: up to 9 nearest-texel depth loads + 10 `frame_at` (the fallback is
  read always). Only hole pixels pay (3-6 % of the eye pixels on the captures, plus the rest of their 64-thread
  waves). Not measured on the console: read the VR log's `block:` times with a switch on and off.
- In the periphery's 2x2 blocks the fill runs once per block. The replays ran with foveation off: the scores are the
  fovea's.

## Gap edges (2026-12-08)

The tester: every fill often shows as a box or a cutout, its boundary standing out more than its middle (spot1's poles
in the right eye). The edge blend is a modifier on top of any fill: near each end of the gap the fill fades into the
real pixel there - at the background's end the far surface's pixel 2 eye px past the edge (as the mirror's first
sample), at the near object's end the object's edge pixel 2 px into it. Where a hole pixel is across the gap is known
from what the cones use: `hole_d` eye px from the background's end, the gap `fe x (near - far)` wide. Two fetches per
hole pixel.

Made before the replay fix 4ac4dec. Variant names: `m-` mirror, `b-` blur, `cxl-` cone-xl; `A4` the background's end
only, 4 eye px; `AB2/4/6` both ends, fixed widths; `ABf` both, 0.25 of the gap's width at most 8; `AB4h` / `AB8h`
both, 4 / 8 eye px at most half the gap (what went in: SOFT / SOFTER); `A4B2h` 4 px at the background's end and 2 at
the object's.

Seam (score.py, luma levels): the jump between a gap's end pixel and the real pixel beside it along the row, at the
background's end (`seam bg`) and the near object's (`seam obj`); the last row is the same jump one pixel further out,
inside the real picture: what a step there looks like where nothing was filled. Lower is smoother; the real picture's
own step is the floor, and at the object's end a real outline is expected.

| variant | flicker | >24 % | seam bg | seam obj | synth flicker | synth truth | synth seam bg | synth seam obj |
|---|---|---|---|---|---|---|---|---|
| mirror | 4.46 | 3.29 | 20.9 | 30.9 | 28.08 | 33.98 | 9.7 | 32.8 |
| m-A4 | 4.36 | 3.19 | 19.7 | 31.6 | 27.39 | 33.32 | 7.6 | 32.8 |
| m-AB2 | 4.48 | 3.24 | 22.2 | 23.3 | 40.25 | 32.75 | 8.3 | 20.3 |
| m-AB4 | 4.26 | 2.98 | 22.6 | 23.3 | 42.55 | 31.31 | 7.6 | 20.5 |
| m-AB6 | 4.11 | 2.81 | 22.7 | 23.4 | 42.90 | 29.86 | 7.3 | 20.7 |
| m-ABf | 4.33 | 3.04 | 21.1 | 24.1 | 39.68 | 32.19 | 8.1 | 20.4 |
| m-AB4h | 4.37 | 3.09 | 21.2 | 23.5 | 42.21 | 31.70 | 7.7 | 20.4 |
| m-AB8h | 4.17 | 2.85 | 21.2 | 23.5 | 42.19 | 30.97 | 7.6 | 20.5 |
| m-A4B2h | 4.48 | 3.25 | 20.9 | 24.2 | 38.95 | 32.56 | 7.7 | 20.4 |
| blur | 1.97 | 0.87 | 24.7 | 33.3 | 20.64 | 36.66 | 21.3 | 24.8 |
| b-A4 | 2.15 | 0.96 | 19.9 | 32.0 | 20.61 | 34.61 | 9.4 | 24.8 |
| b-AB2 | 2.42 | 1.20 | 22.1 | 23.3 | 27.64 | 34.52 | 12.2 | 18.3 |
| b-AB4 | 2.48 | 1.20 | 22.3 | 23.2 | 29.17 | 32.47 | 9.4 | 19.6 |
| b-AB6 | 2.57 | 1.26 | 22.4 | 23.4 | 29.31 | 30.75 | 8.2 | 20.1 |
| b-ABf | 2.61 | 1.36 | 22.9 | 25.8 | 28.75 | 33.43 | 12.0 | 19.3 |
| b-AB4h | 2.56 | 1.28 | 22.2 | 24.5 | 29.23 | 32.90 | 9.8 | 19.5 |
| b-AB8h | 2.75 | 1.44 | 22.2 | 24.6 | 29.72 | 32.03 | 9.4 | 20.0 |
| b-A4B2h | 2.51 | 1.28 | 22.1 | 25.6 | 27.08 | 33.76 | 9.8 | 18.3 |
| cxl | 2.79 | 1.52 | 20.7 | 31.8 | 20.71 | 29.17 | 9.7 | 28.9 |
| cxl-A4 | 2.85 | 1.53 | 19.6 | 32.3 | 20.05 | 28.53 | 7.6 | 29.0 |
| cxl-AB2 | 3.08 | 1.72 | 21.9 | 23.3 | 31.22 | 28.35 | 8.2 | 19.8 |
| cxl-AB4 | 3.06 | 1.64 | 22.3 | 23.3 | 33.37 | 27.29 | 7.6 | 20.4 |
| cxl-AB6 | 3.07 | 1.62 | 22.4 | 23.4 | 33.60 | 26.21 | 7.3 | 20.6 |
| cxl-ABf | 3.14 | 1.76 | 20.7 | 24.4 | 31.43 | 28.52 | 8.1 | 20.1 |
| cxl-AB4h | 3.13 | 1.73 | 20.9 | 23.7 | 33.37 | 27.64 | 7.7 | 20.3 |
| cxl-AB8h | 3.18 | 1.75 | 20.9 | 23.7 | 33.65 | 27.52 | 7.6 | 20.4 |
| cxl-A4B2h | 3.13 | 1.77 | 20.6 | 24.5 | 30.19 | 28.14 | 7.7 | 19.9 |
| (truth) | - | - | - | - | 5.26 | 0 | 6.1 | 9.0 |
| (real picture 1 px out) | - | - | 18.4 | 21.6 | - | - | 5.0 | 20.7 |

What the numbers say:

- **The object's end** is where the boxes are: its seam drops from 31-33 to 23-24 with any both-ends blend, close to
  the real picture's 21.6. The background's end changes little for the mirror and the cones (their first sample is
  already the pixel there), but BLUR's drops from 24.7 to 19.9 with the background's end alone.
- **Thin gaps** (most boundary pixels are in 1-4 px wide outline gaps): fixed widths at both ends mixed the two ends'
  colours across the whole gap and made the background's seam worse (20.9 to 22.6). Capping each blend at half the
  gap (`h`) fixes that: a thin gap becomes a ramp from the background to the object.
- **Truth on synth-a** improves with every both-ends blend (cone-xl 29.2 to 27.5, mirror 34.0 to 31.0, blur 36.7 to
  32.0).
- **Flicker** is the cost. On the captures: mirror 4.46 to 4.37 / 4.17 (steadier), cone-xl 2.79 to 3.13 / 3.18, blur
  1.97 to 2.56 / 2.75 (SOFT / SOFTER). On synth-a it rises a lot (cone-xl 20.7 to 33.4, mirror 28 to 42): the object's
  colour moves with the object, and the synthetic score counts only true holes. The background's end alone (`A4`)
  costs no flicker but leaves the object's end as it was.

In the crops the hard vertical line where a fill meets the picture softens over a few pixels; the fill's middle does
not change. SOFTER's 8 px reads as a soft-edged band rather than a box beside spot1's poles. On spot5's fence and
spot7 the larger "cutout" is something else: the gap's boundary is a staircase from the game's depth grid (see Gap AA
and Gap rows). The edge blend does not touch that, nor does edge-guided depth (`pc.phase` bit 5: tried on spot5, the
steps stay).

In the module: both ends, each at most half the gap; SOFT = 4 eye px, SOFTER = 8 (vrstereo.comp `EDGE_OBJ` 1.0,
`EDGE_FRAC` 0.5; vr.inc `VR_FILL_EDGES_SOFT` / `_SOFTER`), width in `pc.phase` bits 11-14 (0 = HARD, at most 15; bit
15 is HDR's). The row shows OTHER for another width in the file, until the row changes. With edges HARD the shader
draws as before (spot4, mirror and cone-xl: 0 words differ from 1d6c5d4's shader).

## History fill (2026-12-08)

A temporal fill, after SuperDepth3D's "Memory Infill" (a half-size RGBA16F history of covered background, moved with
the motion, 8 s age limit, YCoCg neighbourhood clamp, falloff blend): a gap shows the background the game frame itself
showed at that place in earlier frames, moved along with the game's motion vectors. It was prototyped on the replay
(commit `6791705`, branch `history-fill`), then ported into the module behind `ps5-fg-vr-fill-history` before captures
with motion existed (the tester approved a headset test); the port replaced the prototype's files.

### Design

- **The history lives in the game frame's space** (render texels), so the eye pass needs no head pose for it. One pass
  per real frame, before its eye pairs, on the depth the eye pass warps with (the dilated or steadied depth). Per
  texel:
  - **far surface here**: the frame itself (age 0), with a count of the frames in a row it has been background;
  - **beside a nearer texel** (within 2 texels): not this frame's colour (edge pixels carry the nearer surface's
    colour); what was stored there before stays, one frame older (see the speckle fix under Gap band);
  - **covered by a nearer surface whose gap can reach it** (a farther texel along the row within half the disparity
    step): the last history at this point of the background, moved with **the farther texel's motion** (the
    background's, not the near object's), one frame older, taking a visible texel only once it was background 3
    frames in a row (`STABLE`); nothing past the age limit (30 frames = 1 s).
- **The fill**: at a gap pixel, the history at the far surface's own hidden point (the mirror's sample reflected), 4
  texels bilinear, each kept only if it is from an earlier frame (age >= 1), not past the age limit and at the far
  surface's disparity. Confidence = the kept bilinear weight x (1 - age / 30), blended over the Fill row's fill; the
  Gap edges blend runs after it. Generated frames move the hidden point to B's time by `(1 - tg) x dep.xy`, as
  `depth_at` does.
- Ruled out: a YCoCg clamp of the history to the box of cone-xl's 9 taps (`hist-clamp`, synth-a flicker 17.8 against
  5.4: the box moves with the gap and clips a correct history); a half-size history with a 1-texel edge test (added
  flicker on the real sets: spot2 3.72, spot4 4.27 against 3.52, 4.16).

Run it again:

```bash
R=native/tools/replay
python3 -I $R/synth.py make synth-b --frames 12 --step 0.01            # walking slowly past the pole, 12 frames
python3 -I $R/synth.py make synth-c --frames 16 --step 0.02 --sway 10  # swaying left and right, 16 frames
python3 -I $R/score.py /tmp/historyfill/port conexl=tree:0:0:100 conexl-hist=tree:0:0:104 mirror=tree:8 mirror-hist=tree:8:0:4
```

score.py turns the history on for a variant with phase1-or bit 2 and runs the module's `vrhist.comp` chained over a
set (block 0 from nothing, each next block from the last); `flicker_last` / `truth_last` are the last pair / block
only.

### Scores

Made before the replay fix 4ac4dec, and before the speckle fix (its scores are under Gap band). The prototype on the
real captures (flicker):

| variant | spot1 | spot2 | spot3 | spot4 | spot5 | spot6 | spot7 | spots mean |
|---|---|---|---|---|---|---|---|---|
| mirror | 3.70 | 5.17 | 5.71 | 7.00 | 2.63 | 4.12 | 2.87 | 4.46 |
| blur | 1.89 | 2.40 | 1.66 | 2.67 | 1.20 | 2.34 | 1.66 | 1.97 |
| cone-xl | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.08 | 1.96 | 2.79 |
| hist-cone | 2.32 | 3.52 | 2.90 | 4.17 | 1.62 | 3.09 | 1.97 | 2.80 |
| hist-mirror | 3.71 | 5.15 | 5.71 | 7.01 | 2.63 | 4.12 | 2.88 | 4.46 |

**The 7 still captures cannot show it**: the history fill is its spatial fill there, to 0.01. A history only has
background to give where the near object moved against the background, and in these captures the tester stood still or
turned. Turning the camera moves near and far alike and uncovers nothing; only moving (walking, driving) does.

The port on the synthetic sets (flicker / truth error, means over the blocks):

| set | CONE-XL | + history | CONE-XL, edges 4 | + history | MIRROR | + history | truth's own flicker |
|---|---|---|---|---|---|---|---|
| spot1 | 2.31 | 2.32 | 2.71 | 2.72 | 3.70 | 3.71 | |
| spot4 | 4.16 | 4.17 | 4.59 | 4.59 | 7.00 | 7.01 | |
| synth-a | 20.71 / 29.17 | 5.41 / 18.83 | 33.37 / 27.64 | 30.96 / 20.67 | 28.08 / 33.98 | 7.01 / 21.57 | 5.26 |
| synth-b | 20.91 / 32.72 | 13.82 / 19.89 | 21.56 / 30.75 | 16.22 / 21.26 | 40.01 / 38.26 | 26.31 / 23.33 | 1.21 |
| synth-c | 18.70 / 33.15 | 9.72 / 17.38 | 19.51 / 31.15 | 13.12 / 19.23 | 30.94 / 38.45 | 14.68 / 20.52 | 1.28 |

synth-a walks at 5 cm a frame (3 frames), synth-b at 1 cm (12), synth-c sways +-3.2 cm with a 10-frame period (16).
The flicker of a synthetic set counts only true holes; its truth error is over the whole mask, block 0 included.

- **Only the leading side of a moving object has history.** Walking right, the pole slides left over the wall: the
  wall behind its left edge was in view a frame ago (covered: 85-99 % of the left eye's gap on synth-b), the wall
  behind its right edge has been hidden all along (15-27 %: the right eye gets the spatial fill). So in a steady walk
  one eye's gap is right and the other's is a guess, a difference between the eyes the spatial fills do not have.
- **Where it covers, it is close to the truth**: error 0.3-8.1 levels there, against cone-xl's 21-45.
- **It builds up over frames**: at 1 cm a frame, coverage went 20, 53, 93 % over blocks 1-3; at walking speed
  (synth-a, 5 cm) one frame is enough.
- After the sway turns, coverage of the side that stops leading drops (synth-c blocks 5-8, left eye 20-30 %): texels
  deeper behind the edge than the gap's reach are written over as the pole moves on.
- With Gap edges on, the history helps less on the synthetic sets (synth-a flicker 31 against 5 without edges): the
  edge blend fades its ends toward the frame's pixels.
- With the switch off the eye images were the gap-fill build's (`f820014`) word for word.

### In the module

- **`native/m3b3/vrhist.comp`** (`vrhist_spv.h`, 5630 SPIR-V words), the history pass: one RG32UI image of two halves
  (block `seq` writes half `seq & 1`, reads the other): colour 10:10:10, depth float bits with the age in the low 8
  bits (255 = nothing) and the stable count in bits 8-11.
- **`vrstereo.comp`**: bindings 11 (the history) and 12 (state words), `pc.phase` bit 2 = on, bit 3 = the half.
- **`native/m3b3/vrhist.inc`**: off = one cached switch look per VR poll and one bool per block; no dispatch, no
  history memory (an 8x8 stand-in image and a 64-byte state buffer from VR start). The first switch-on makes the
  history for the live render size (2 x 13.4 MB at PSSR 45 %, 1728 x 972; at most 2 x 29.5 MB), its pipeline and
  sets; switching off keeps the memory until the game closes. One dispatch per headset block, before the pairs (none
  while frozen).
- **Starting again**, on the GPU: B's snapshot tag not exactly `seq` (camera cuts, menus, not snapshotted), the other
  half's state word not `seq - 1` (a skipped block), another render size; from vrhist.inc on the first block after
  switching on and while paused. Plus the 1 s age limit and the depth test.
- **The VR log**: `history: on (...)` / `history: off (...)`; `history: buffers for render WxH (N KiB), pass and sets
  in N ms -> ready`; while on, every second `history: on, N resets, covered X % of hole pixels (N sampled) in the last
  second`; `history: render ... is larger than its buffers' ...` and `history: on but skipped in N blocks ...` if the
  render grows past the allocation. A failure at VR start (`history: no state buffer (..) or stand-in image (..) - the
  history fill stays off`) leaves the eye pairs running.
- **vrcap**: the switch is in the captured `phase1` (bits 2, 3); `replay.py` clears them unless `--console`.
- **Cost**: the console measured +0.45 ms a block with the history on (marks stage 0.50 -> 0.92 ms, 2026-12-08),
  against the 0.1-0.15 ms estimated from lavapipe. The pass's cost is its ~20 depth reads a texel over the whole render
  (1.68 M texels at PSSR 45 %). Not done: a half-size history (a quarter of the texels; a half-size texel's 1-texel
  edge is now's 2-texel one) needs the eye pass's 4 taps at half the resolution and a re-score of synth-b / synth-c.
- **In the headset** (the tester, 2026-12-08, `docs/vr-tests.md`): history against none, walking past a pole: history
  better, and still so blind. History with Gap edges SOFT was not better than with HARD.
- **A layer over the Fill row**, not a fill of its own: it covers only the gap pixels where it has seen the background;
  elsewhere the Fill row's fill shows.

### Open

- **No real evidence on the replay.** The synthetic sets are flat surfaces with exact motion and depth, no TAA. The
  walking captures (walk1-5, show3) have parallax, but 3 frames are too few: block 0 starts from nothing and the
  stability needs 3 frames before anything counts.
- **Motion vectors**: the background's motion is taken from the farthest texel within reach; wrong where the game's
  motion is (foliage, water, particles, transparent surfaces), and where two background layers move differently.
- **Resampling blur**: every frame is a bilinear resample of the last; 30 frames of it soften the history (a reason
  not to raise the age limit).

## Gap band (2026-12-08)

The tester in the headset (console 2026-12-08): a single very contrasty line along one edge of a gap beside a near
object (a pole, the stop sign), whatever the fill and Gap edges, drawing the eye more than any fill; Gap edges SOFT
helped a little standing still, not in motion. And with the history fill, "raindrops in a puddle" in the gaps, also
standing completely still (the VR log: the history covered 33-45 % of gap pixels for 40 s with nothing moving).

### What the line is

Measured on the captures (spot1-7, walk1-5 taken walking past the pole with history on, show1-4 taken by the tester of
what looked bad; analysis scripts not committed):

- **The colour edge is wider than a texel and not where the depth's step is.** Over 32481 horizontal depth steps
  (depth ratio > 2, 3 texels steady each side) on spot1, spot3, spot5, spot7, walk1 and walk5, the frame's luma across
  the raw snapshot's step, 0 = the near surface's colour, 1 = the far one's: -1 4K px 0.14, at the step 0.46, +1 0.81,
  +2 0.94, +3 0.97 (medians); in 10 % of steps the far side is still at 0.49 / 0.65 / 0.83 2 / 3 / 4 4K px out. The
  colour's 50 % point sits at the step on average (+0.1 4K px) but from -1.6 to +1.8 (10th / 90th percentile): the
  game's jitter moves the depth, not the TAA-resolved colour. 24 % of steps overshoot past the far colour (sharpening
  halos).
- **The eye pass warps with the steadied depth**, whose step lands from a texel inside the colour edge to 3 past it:
  near side ending at the raw step -1 texel (19 %), 0 (32 %), +1 (35 %), +2 (9 %), +3 (5 %); a texel is 2.2 4K px,
  1.5 eye px. (The dilated depth alone: +1 in 87 %.)
- So a 1-2 eye px strip of the edge's mixed colour goes with the wrong surface. In the eye images (spot1, block 2,
  MIRROR as captured), the first real pixel past each end of a gap is a ridge (brighter or darker than both pixels
  beside it) of 18 (background's end) and 17 (object's end) luma levels against 6-9 three to seven pixels further out;
  12 and 11 against 2-4 with the sharpening off, so it is in the picture, and CAS makes it stronger. At the
  background's end that pixel is pulled toward the object's colour (median 0.2 of the way, over 0.25 in 47 % of the
  ends): **the object's outline left behind on the background, separated from the object by the gap**. At the
  object's end it is half background (0.52): the background strip the depth carries with the object.
- In the crops it is the background's end that shows: a thin dark line in the sky beside the gap, a ghost of the
  trunk's or the post's edge. Which eye shows it depends on where the steadied step sits on that edge, so it is often
  one edge of one gap. SOFT / SOFTER edges blend toward the object's pixel 2 px in, which is the mixed colour: the
  object's end gets its own line (`line_obj` 18.6 hard, 25.6 SOFT).

The score columns (`score.py`, README "Score gap fills"): `line_bg` / `line_obj`, the strongest 1-2 px ridge among
the gap's last pixel and the 4 real pixels past it at each end; `line_ref` the same in the real picture 8 px further
out (what the picture's own texture gives); `flicker_end` the flicker of the 3 real pixels past each end.

### The band

`vrstereo.comp` main, step 4, after the gap is found: within `band` eye px of a depth step whose gap opens in this eye,
both sides become gap - the far surface's pixels (the gap's far end moves `band` px out, where every fill then starts)
and the near surface's (the object loses that strip on its gap side, which the dilated depth had added to it). Not
where either surface is thinner than two bands plus a pixel (wires, twigs, fence slats keep their pixels and their
lines). It composes with every fill, Gap edges (the object's end blends toward its pixel past the band) and the
history. Per pixel: 2 nearest-texel depth loads; a band pixel 5 more (3 halvings to place the step, 2 width checks).

A band on one side only fixes that side's line (`background side only` / `object side only` below). Both are needed.

Means over the 16 real captures (spot1-7, walk1-5, show1-4; CONE-WIDE, edges hard; luma levels):

| variant | line_bg | line_obj | line_ref | flicker | flicker24 | flicker_end | seam_bg | seam_obj |
|---|---|---|---|---|---|---|---|---|
| no band | 19.64 | 18.22 | 11.97 | 6.76 | 6.77 | 10.02 | 21.19 | 31.69 |
| band 1 | 14.46 | 17.34 | 11.89 | 6.45 | 6.41 | 9.90 | 15.37 | 21.65 |
| **band 2** | **10.57** | **13.78** | 11.89 | **6.30** | 6.11 | **8.61** | 15.50 | 19.20 |
| band 3 | 9.63 | 12.43 | 11.90 | 6.26 | 6.04 | 8.12 | 15.99 | 19.74 |
| band 4 | 9.88 | 12.48 | 12.01 | 6.36 | 6.03 | 7.73 | 16.58 | 20.56 |
| band 6 | 10.47 | 13.42 | 12.20 | 6.26 | 6.03 | 7.64 | 17.10 | 21.56 |
| band 2, background side only | 10.54 | 18.18 | 11.96 | 6.37 | 6.20 | 9.07 | 15.75 | 33.33 |
| band 2, object side only | 19.62 | 13.67 | 11.90 | 6.70 | 6.69 | 9.60 | 21.14 | 18.14 |

Band 4 and 6 (2026-12-09, after the band moved to `eye_geom` bits 29-31; no band, band 2 and band 3 reproduced the
rows above to the last digit): no lower lines than band 3 (4 about the same, 6 a little higher) and higher seams;
only `flicker_end` keeps falling (the real pixels past the ends are further from the step). They take more of the
object and leave more to fill (the mean change from no band inside the mask: 5.9 at band 2, 6.8 at 3, 7.2 at 4, 8.1
at 6). Not tried in the headset.

Every fill and Gap edges, band 2 against none (means over spot1, spot4, walk5, show1, show4):

| fill | line_bg | line_obj | flicker | flicker_end |
|---|---|---|---|---|
| MIRROR | 22.41 -> 11.48 | 18.61 -> 13.36 | 6.33 -> 5.79 | 7.48 -> 6.48 |
| BLUR | 20.81 -> 9.36 | 18.56 -> 12.52 | 3.46 -> 3.02 | 7.53 -> 5.71 |
| CONE-XL | 21.79 -> 10.68 | 18.85 -> 13.39 | 4.19 -> 3.78 | 7.50 -> 5.97 |
| CONE-ROT | 21.85 -> 10.70 | 18.78 -> 13.14 | 4.19 -> 3.72 | 7.50 -> 6.00 |
| GRADE | 21.83 -> 10.49 | 19.11 -> 12.68 | 4.40 -> 3.82 | 7.50 -> 6.04 |
| MIX | 21.50 -> 10.23 | 18.36 -> 12.69 | 4.30 -> 3.86 | 7.47 -> 5.89 |
| CONE-WIDE, edges SOFT | 22.22 -> 10.66 | 25.57 -> 14.32 | 5.09 -> 4.33 | 7.48 -> 5.39 |
| CONE-WIDE, edges SOFTER | 22.32 -> 10.64 | 25.76 -> 13.74 | 5.34 -> 4.47 | 7.49 -> 5.21 |

- Band 2 brings the background's line down to the real picture's own ridges (10.6 against `line_ref` 11.9) and the
  object's most of the way (13.8). Band 3 is a little lower again; 2 takes less of the object and leaves less to
  fill, and is what an empty switch file gives.
- The flicker in the gaps drops a little with every fill (the fill no longer starts on the edge's colour), and the
  real pixels past the ends flicker less (`flicker_end` 10.0 -> 8.6; spot1 6.6 -> 2.6).
- On synth-a (exact edges, no jitter: nothing to fix) the band only costs: truth error 30.3 -> 32.3 (CONE-WIDE).
- With the band off, the eye images were 6442688's word for word (spot1, spot5, show4: CONE-XL; MIRROR + edges 6), and
  de9175c's after the merge and the edges' move to `pc.phase` bits 11-14.

### History: the speckle and its fix

The history pass stored a far texel's frame colour unless a nearer texel was 1 texel away, and a covered texel took
the last frame's history there. Standing still, the jitter moves the steadied step back and forth over 1-3 texels: a
texel in that band is background one frame (stored, with the edge's colour: 1 texel is not enough, see above) and
covered the next (kept for up to 30 frames), so a random set of the hidden points behind each edge held edge colour,
read back into scattered gap pixels each frame. Replaying spot1 as a loop of its 3 frames (the jitter, nothing
moving), CONE-WIDE + history, the coverage grows 2.4, 5.7, 10.4, 14.4, 16.7 % over 12 frames (the console's 33-45 %
after longer), and the same frame filled 3 frames apart differs by 0.69 luma levels on average, 0.6 % of gap pixels
by more than 24: the speckle (no history: 0).

The fix, on with the history (no switch of its own):

- **A 2-texel edge**: a far texel with a nearer one within 2 texels does not store this frame's colour.
- **Stable**: a covered texel takes a visible one only once it was background 3 frames in a row (`STABLE`).
- **Kept beside the step**: an edge texel keeps what was stored there before, one frame older, instead of nothing;
  else a step moving toward a texel wiped it just before covering it (synth-b, band 2: the history's gain fell from 8
  to 4 levels without this).

| spot1 still, after 12 frames | covered | speckle (mean) | over 24 levels | changed > 2 |
|---|---|---|---|---|
| 6442688 (before) | 16.7 % | 0.69 | 0.61 % | 6.6 % |
| now, band off | 2.2 % | 0.23 | 0.25 % | 1.9 % |
| now, band 2 | 2.9 % | 0.17 | 0.12 % | 1.6 % |

The cost, in motion (synthetic sets: truth error over all blocks / the last block; CONE-XL):

| set | no history | 6442688's history | now | band 2, no history | band 2 + history |
|---|---|---|---|---|---|
| synth-b (walk, 12 frames) | 32.72 / 33.90 | 19.89 / 18.95 | 25.55 / 22.16 | 35.98 / 38.97 | 27.76 / 24.37 |
| synth-c (sway, 16 frames) | 33.15 / 23.62 | 17.38 / 11.50 | 23.40 / 16.14 | 36.97 / 25.95 | 25.82 / 16.20 |

The synthetic sets have exact edges and no jitter, so they show only the cost: in the last block 3 (synth-b) to 5
(synth-c) levels of the 12-15 the history gains. Worth it for a fill that no longer speckles when nothing moves. The
log's `history: on, ... covered X %` should stay near 0-3 % standing still.

### Cost

- The band's loads are nearest-texel (`dmap_near`), not `disparity()` (with edge guide on that is 4 + 5 reads and a
  copy of its code each call). The eye pass and the Gap AA pass compile in our own arena (vr.inc `vr_stereo_init`),
  not the game's heap.
- Lavapipe, show4, 3 runs each way: the eye pair 2094 ms off, 2108 ms with band 2: +0.7 %, inside the runs' own spread
  (+-20 ms). Off, nothing (one shift of a push constant). Not measured on the console.

### In the module

- `/data/vivr/ps5-fg-vr-fill-band` (live): absent = off; empty = 2; `1`-`7` that width (over 7 = 7, 0 or less = off).
  Menu: VR 3D & head > Gaps > Gap band, OFF / 1 PX / 2 PX / 3 PX / 4 PX / 6 PX (another width in the file shows
  OTHER). Widths 4 and 6 were not tried on the console.
- VR log (`/data/vivr/ps5-vr.txt`): `fill band: N eye px beside depth steps filled with the gap` / `fill band: off` on
  each change.
- A capture (`vrcap`) has the band in its `eye_geom` (bits 29-31): `replay.py run` replays it as taken; score.py's
  fifth variant field sets it.

## Gap AA and Gap rows (2026-12-08)

The tester: the gap fills and the Gap band show stair steps along the gap's boundary, small ones (1-3 eye px) and big
ones (~50 eye rows tall) along slanted edges, where every fill changes at each step.

**Why the steps.** A nearly upright edge moves one depth texel sideways every ~22 texel rows (spot5's fence: runs of
22-23 rows, the same in the dilated depth `dil.bin` and the steadied depth `stabz.bin`, so it is the game's depth
grid, not the steadying). Each eye row finds its gap from that grid on its own (`disparity()` / `dmap_near` are the
nearest texel's), so the gap's ends jump 2-3 eye px every 20-50 eye rows. The small steps are the same grid on edges
at a steeper slant.

**What went in** (a separate pass, `vrgapaa.comp` / `vrgapaa.inc`, after each pair's phases 1 and 3):

- The eye pass marks every gap pixel (`gap_mark`: one bit a pixel in the land buffer's tail, 1.9 MB at 2592x2920,
  only while either switch is on: `pc.eye_geom` bit 27 Gap AA, bit 28 Gap rows).
- The pass, a thread per mask word: each run of gap pixels along a row gets its two ends moved to the tent-weighted
  mean of the matching ends (a start or an end within 4 px) in the rows around: +-3 rows (Gap AA alone) or +-24, every
  2nd (Gap rows), at most 4 px. Gap AA draws a pixel a moved end crosses by coverage (the fill's colour and the real
  picture's), else each pixel goes to the side its centre is on. A pixel that changes side takes the nearest pixel of
  that side along its row. A second dispatch clears the marks.
- No races: a run's thread reads and writes only its own row within 4 px of its ends, and leaves an end alone where
  another run's end is within 8 px. The replay's probe run (the same pair twice) gave the same words.
- Not done: the fill's middle still changes where its end jumped (the mirror's columns follow the found edge); only the
  boundary is smoothed.

Replay (mirror + band 2; spot5, show2, spot1): with both off the eye images were 8daa024's word for word (blur,
mirror, cone-xl + band 2). Pixels changed: Gap AA 0.17-0.31 %, Gap rows 0.16-0.25 %, both 0.31-0.50 %. In the crops
(not committed) the fence's 28-row steps on spot5 become a slanted line with Gap rows, and the palm trunk's 1-3 px
steps on show2 go with Gap AA.

The tester used both in the headset (2026-12-09, the Gaps page's rows); their GPU time on the console is not measured.

Cost: `vrgapaa.comp` 5560 SPIR-V words, compiled at the first switch-on in our arena. Lavapipe: the pair 2090 ms ->
2220-2280 ms with the pass (+6-9 %, most of it the run threads' mask reads). Not measured on the console; if it scales
like the eye pass (~2.9 ms a block) that is ~0.2 ms a block: read the VR log's `block:` times with the switches on and
off. Off: one bool a pair, no dispatch.

Switches `ps5-fg-vr-fill-aa`, `ps5-fg-vr-fill-rows` (live; menu VR 3D & head > Gaps > Gap AA / Gap rows); the VR log
says `fill aa: Gap AA on, Gap rows off - each end placed from +-3 eye rows, drawn by coverage` on each change.
`replay.py run ... --set gapaa=1|2|3`.

## Known limitations

- **Panning near objects still looks bad** (the tester). The history only helps where the near object moved against
  the background, and only on its leading side.
- **The gap boundary's steps come from the game's depth grid** (Gap AA and Gap rows above). Gap rows smooths the
  boundary only; the fill's middle still changes at each step.
- SPIR-V: `vrstereo.comp` is 30637 words with all of the above (24909 before the trial fills).
