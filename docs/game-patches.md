# Game patches: how they were found

A record of what each game patch changes in the game, what proved it, and what was tried and ruled out, so that the
next patch near the same code can start from here. The bytes themselves live in `patches/make_xml.py`; its comments
stay short and point to this file.

Game: GTA VI PPSA38500, app 01.002.001. Addresses are runtime addresses, with the eboot loaded at 0x400000, as in
`make_xml.py`; the ELF's virtual address is 0x400000 lower. Pointers into the heap (0x10xxxxxxxx) change at every
launch. Claims marked [INFERENCE] are not proven.

## Adding an entry

When a patch goes into `make_xml.py`, add a section here with:

- **Symptom:** the owner's own words (and a slow-motion description if there is one).
- **Evidence:** what was read live or found in the code, how often it held (for example 4 of 4 events, 0 of 87
  baseline samples), and what it rules out.
- **Patch:** sites, bytes, any cave in the text padding, and the risk (what else the change touches).
- **Ruled out:** each dead end, with the evidence that closed it.
- **Status:** tested on the console or not, and the loader line that shows it applied.

Add addresses that other work can reuse to [What the game holds where](#what-the-game-holds-where).

## Patch index

Game patch id (`/data/vivr/ps5-fg-patch-<id>`) to its section.

- `fps-unlock`, `fps-full`, `fps-40` — [Frame rate and flip rate](#frame-rate-and-flip-rate-fps-unlock-fps-full-fps-40)
- `pssr-off` — [PSSR off](#pssr-off-pssr-off)
- `pro-mode` — [PSSR off, Pro mode kept](#pssr-off-pro-mode-kept-pro-mode)
- `pssr-35`, `pssr-40`, `pssr-45`, `pssr-52`, `pssr-60`, `ps5-preset` — [PSSR render scales and the PS5 preset](#pssr-render-scales-and-the-ps5-preset-pssr-35--40--45--52-ps5-preset)
- `pssr-jitter`, `pssr-lodbias` — [PSSR jitter length and texture bias](#pssr-jitter-length-and-texture-bias-pssr-jitter-pssr-lodbias)
- `gpumem` — [GPU memory -1 GiB](#gpu-memory--1-gib-gpumem)
- `fpscounter` — [Built-in FPS counter](#built-in-fps-counter-fpscounter)
- `noblur`, `noblur-full` — [Motion blur: off and removed](#motion-blur-off-and-removed-noblur-noblur-full)
- `skipintro` — [Skip intro logos](#skip-intro-logos-skipintro)
- `closefix` — [Close game fix](#close-game-fix-closefix)
- `lod-75`, `lod-50` — [Draw distance](#draw-distance-lod-75-lod-50)
- `rt-sun`, `rt-sun-pro`, `rt-sun-off`, `bvh-pro`, `bvh-base`, `gi-pro`, `gi-base`, `alpha-pro`, `alpha-base`, `sunmap-4096`, `soft-pro` — [The PS5 Pro look](#the-ps5-pro-look-ray-traced-sun-shadows-sun-map-bvh-gi-shadow-alpha)
- `fp-toggle` — [First person on foot](#first-person-on-foot-fp-toggle)
- `fp-fov-vr` — [First person FOV, VR 70](#first-person-fov-vr-70-fp-fov-vr)
- `res-1368`, `res-1344`, `res-1296`, `res-1116`, `res-1080`, `res-720` — [Render resolution](#render-resolution-res-1368--1344--1296--1116--1080--720)
- `vignette-off` — [No vignette](#no-vignette-vignette-off)
- `darkedges-off` — [No dark edges](#no-dark-edges-darkedges-off)
- `dof-off` — [No depth of field](#no-depth-of-field-dof-off)
- `exposure-fast` — [Fast exposure adaptation](#fast-exposure-adaptation-exposure-fast)
- `stealth-expo-off` — [No stealth exposure](#no-stealth-exposure-stealth-expo-off)
- `prone` — [Prone](#prone-prone)
- `vol-low`, `rtshadows-off`, `soft-fast`, `bvh-low`, `shadows-1280`, `reflections-half` — [GPU headroom](#gpu-headroom-vol-low-rtshadows-off-bvh-low-shadows-1280-reflections-half)
- `blink-off` — [blink-off: no camera-cut blink](#blink-off-no-camera-cut-blink-c111u)
- `haze-live` — [Heat haze switch](#heat-haze-switch-haze-live)
- `script-tick` — [Script tick — Fly like Superman](#script-tick--fly-like-superman-script-tick)

## blink-off: no camera-cut blink (c111u)

**Symptom.** Owner, 2026-12-06: taking the phone out in first person "blacks out for a second". In slow motion: "a
black swipe down from top left to bottom right in a couple frames, then fades in with a brief blur effect and
exposure settles". In plain GTA the same blink covers the switch from third to first person when the phone comes out.

**Evidence** (light ps5debug reads around phone raises, 2026-12-06):

- **The raise is a camera cut.** The rendered camera frame's flags byte, 0xdc26a14, read 0x44 for one frame about
  0.35 s into a raise and 0 otherwise. With about 5 samples a second it showed in 2 of 5 raises. 85 places in the
  game test it with `& 0xc`; GTA V's camera frame had cut-position and cut-orientation bits in that position
  [INFERENCE].
- **An animated post effect plays on every raise.** The AnimPostFX manager's active list has three heads in its
  page (0xdc26bd8, 0xdc26ce0, 0xdc26df8). When idle, each points into that page (0xdc26be0 and 0xdc26ad0) or at one
  idle node. From 0.4 to 0.6 s into a raise they pointed at an instance node from the manager's pool (one launch:
  0x101a017310). The node's first qword points at entry 600 of the effect array, and the manager's hash map gives
  that entry the hash **0xb3bb5c45** (3 layers). This held in 4 of 4 raises and in 0 of 87 baseline samples.
- **Seven places play it.** Five calls to the play function: 0x2077df3, 0x32cdf96 (its default hash, replaced by a
  nonzero `[rax + 0x8c]`), 0x436f271, 0x5fa42b2 and 0x8280124. Two tail jumps: 0x7eced91 and 0x7ecee63. 0x436f271
  and 0x5fa42b2 look up an entity by handle, test bit 0x40 of `[entity + 0x572]` (the player [INFERENCE]), then play
  it with flags 0x11 and 400 ms. Which of the seven the phone takes is not known.

**Patch** (`make_xml.py` `blink_off`, id `blink-off`, VR set, menu VR patches > Clear picture):

- 0x16fc140, the play function's first 6 bytes (`push rbp; mov rbp, rsp; push r15`), becomes `jmp 0x9369f00; nop`.
- At 0x9369f00, 20 bytes in the text padding: `cmp edi, 0xb3bb5c45; je ret`, then the three moved instructions and
  `jmp 0x16fc146`, then `ret`.
- **Play returns nothing.** Its own early out returns with rax holding the stack canary, so no caller uses rax.
- **The cave's place.** 0x9369f00 was in the largest free stretch of the console's live padding (0x9369b7d..0x936a000).
  The loader counts the lines of patches it writes at launch as taken, so its moving frame-generation pieces keep
  off it (`native/one/cave_layout.h`).
- **Risk.** No path plays this effect any more: every first-person camera cut that uses it loses the wipe and the
  blur. The exposure still settles after the cut. The post-FX code tests the same cut flags (0x68bbcb9) and zeroes
  the float at 0xc30f0c0 on a cut; that is where eye adaptation restarts [INFERENCE].

**Ruled out:**

- **The phone's view-mode switch events** (c111l `phone-blink-off`, removed in c111q). The immediates "phonecamera"
  (joaat 0xf1f1044c) at 0x4fbe6e1 and "phoneselfie" (0xbb035e8a) at 0x4fbe6f4 were zeroed: the loader applied them,
  and the blink stayed. That block is the view-mode controller's `cameramodechange`, sent only when the on-foot view
  word changes between first and third person, which never happens in first-person VR. Live, its event word
  (0xe0d90f0) kept the first-person event through three raises, and the view word stayed 2.
- **The camManager's switch fade.** Its behaviour word 0xe0d9134 (0, "fade" 0x6e9c2bb6, stop 0xcd2c2f6a) stayed 0.
  No word in 0xe0d0000..0xe0e8000 moved during a raise and came back (3 raises, about 10 samples a second).
- **GTA V's first-person push-in, "CamPushInNeutral"** (joaat 0x15b714f1; c111s `pushin-off`, removed in c111t). The
  first-person camera stops it (0x6b5debc) and plays it (0x6b5ded7) when bit 0x20 of `[camera + 0x348]` is set.
  Skipping the play changed nothing: the hash is not among GTA VI's 642 registered effects.
- **Our VR window.** The VR log showed no paused or menu window during any raise.
- **Blink-like names.** joaat of blink, eyeblink, phoneblink, fp_blink, camtransition and about 60 others is not in
  the effect hash map. The effect's real name is not known.

**Status:** untested on the console when committed. At launch the loader logs
`game patches: No camera-cut blink (2 sites): applied`.

## Frame rate and flip rate (fps-unlock, fps-full, fps-40)

**Purpose.** Lift the game's 30 fps internal cap so the motion-vector frame generation has a higher source rate, and
(for the flip variants) set the vblank cadence the game flips on. Criminal's original "60 FPS" needs a 120 Hz screen
with 120 Hz forced on in the PS Patch System.

**Evidence.** From the `fps` / `flip` definitions and their comments in `make_xml.py`, and the frame-generation commit
(11ed94d, 2026-11-29). `fps` NOPs the two `vmovss xmm0` that load the frame-time limit — the init path (0x45ec831)
and the settings path (0x4373ef3) — and rewrites the limit constant at 0xafab4a0 from 1/30 s to 1/3000 s. `flip(rate)`
rewrites `sceVideoOutSetFlipRate(handle, interval-1)` into `(handle, rate)` at all three call sites (0x48a3300,
0x891c8a8, 0x8922321): rate 0 caps at the screen refresh, rate 2 = every third vblank (even 40 fps on 120 Hz). No
per-variant frame-rate measurement is recorded.

**Patch.**

- `fps-unlock` ("60 FPS", Criminal): `fps` only. Needs a 120 Hz screen and 120 Hz forced.
- `fps-full` ("Full refresh"): `fps + flip(0)`. 60 Hz screen = 60 cap; 120 Hz forced = uncapped below 120, for VRR.
- `fps-40` ("Locked 40 FPS"): `fps + flip(2)` with 120 Hz forced.
- No cave. Not in the VR set; the Game patches page, and only one of the three at a time. Risk: the wrong screen or
  Hz setting gives a wrong cadence; the three conflict with each other.

**Status:** `fps-40` was reported "applied at launch" on a PS5 Pro 13.00 (e458564); the 40 fps cadence itself was not
confirmed, and the variant notes still mark "Full refresh" and "Locked 40" **Untested**.

## PSSR off (pssr-off)

**Purpose.** Make the game use its non-PSSR (fallback) upscaler — the one frame generation reads motion vectors from —
on backports that leave the PSSR availability check alone (11.60 backports). The 13.00 backport already does this.

**Evidence.** `fwprobe` on an 11.60 PS5 Pro dumped the fingerprinted code; `fp_solve` found exactly one patch that
reproduces the 13.00 backport's `FP_HASH`: `31c0c3` (xor eax,eax; ret) over the PSSR availability check's PLT stub at
0x9367550, every other checked byte identical (08cd050, 2026-11-29; `native/tools/fp_solve.c`). That backport left the
check alone, so the game used PSSR's upscaler instead of the fallback.

**Patch.** `pssr_off`, one line: 0x9367550 `ff250a` -> `31c0c3`. No cave. Not in the VR set (Game patches page); can be
combined with one FPS patch. Risk: this stub is the game's one "is this a Pro" answer (cached at 0xe4e7650, ~100
readers), so forcing it to 0 turns **every** Pro feature off — see `pro-mode` for the Pro-preserving alternative. A
backport eboot already holding `31c0c3` counts as a match in `make_xml.py`'s original-byte check (002d633).

**Status:** shipped since the first frame-generation release; no separate console line recorded.

## PSSR off, Pro mode kept (pro-mode)

**Purpose.** PS5 Pro: get the non-PSSR upscaler frame generation reads while keeping everything else the Pro gets (its
quality tiers, memory). Use instead of `pssr-off` on a Pro. Experimental.

**Evidence.** The PSSR stub is the game's one Pro check (56 callers, cached at 0xe4e7650, ~100 readers), so `pssr-off`
made the whole game a base PS5. The PSSR resolver (0x66e5ee0) alone sets "PSSR available" — bit 0x10 of the capability
mask 0xb7d212c, or byte `[rbx],0x10`; without it the upscaler choice (0x68b0f40) takes the fallback and the rest stays
Pro (d4f05fd, 2026-12-02; `make_xml.py`).

**Patch.** `pro_mode`, one line: 0x66e5f1a `800b10` -> `0f1f00` (NOP the "PSSR available" set). No cave. Not in the VR
set (Game patches page). On a Pro it replaces `pssr-off` (keep-PSSR wins); `checks.inc` leaves the stub and the cached
answer alone only when the NOP is really in. Risk: experimental; the rest of the Pro path still runs.

**Status:** no console test recorded.

## PSSR render scales and the PS5 preset (pssr-35 / 40 / 45 / 52, ps5-preset)

**Purpose.** PS5 Pro with PSSR kept: render at a fraction of 4K and let PSSR upscale to 4K, for GPU headroom in VR. The
`ps5-preset` companion drops the Pro's ray-traced tiers to the base PS5's preset while PSSR stays, so the saved time is
real.

**Evidence.** `PSSR::GetRenderDimensions` (vtable `+0x58` of the PSSR upscaler 0x66e6b90) takes its scale from a preset
table and multiplies the output size by it at 0x66e6c07, on every render-size query. The scale site (0x66e6bc5) jumps
to a 49-byte stub in the text padding (0x936bd00) that loads the scale from the .bss float APPLIED (0xebc5fb4; 0 = the
stub's own constant, the launch's scale) and, only while the game runs its device reset (byte IN_RESET 0xe7bdd41 = 1,
set by 0x852fa50), first copies the non-zero WANT float (0xebc5fb0) into APPLIED — the reset is where the game remakes
its render targets, so queries before it keep the targets' size. `native/m3b3/vr.inc` `vr_pssr_live_poll` writes WANT
and asks for the reset (5fa9fcd, fcf53d3, 2026-12-04). Console 2026-12-04 (VR, the club): at 35 % GPU wait 8.1 -> 6.1
ms a block against 1296p with PSSR off (`make_xml.py`). The 52 % rung (1984x1116, 31/60 of 4K) replaced 50 % because
launches at exactly 1920x1080 left the heat haze drawn over the picture after live switches, and 52 % did not
(31fb8eb, 2026-12-04, console c95). `ps5-preset` moves 22 of the readers of the cached "is this a Pro" byte (0xe4e7650)
to a byte reading 0, so the game picks the base PS5's preset while PSSR stays (87c... see `make_xml.py`).

**Patch.**

- `pssr_scale(s)`: two lines — 0x66e6bc5 jumps to the stub, and the stub (0x936bd00, 49 bytes in the padding, clear of
  VI-Patch's pieces, `native/one/cave_layout.h`). `pssr-35` = 0.35 (1344x756), `pssr-40` = 0.40 (1536x864), `pssr-45`
  = 0.45 (1728x972), `pssr-52` = 0.51666671 (1984x1116), `pssr-60` = 0.6 (2304x1296; 2026-12-07, the menu's
  EXTREME, not yet run on the console; the game's own Pro size, 2560x1440 at its 1.5x upscale, was judged overkill).
  Only one scale at a time; a PS5 Pro only.
- `ps5_preset`: 22 lines, one per reader of 0xe4e7650. Applied with the PSSR scales (the VR resolutions PSSR 35 / 40 /
  45 / 52 %). The VR default is PSSR 45 % with the PS5 preset (owner 2026-12-05, `native/one/patches.inc`).
- Not in the VR set as menu rows of their own; the payload applies them through the VR graphics page's Render
  resolution / Preset (`gp_vr_res`, `gp_vr_pssr_scale`). Risk: PSSR 35 % did not fit VR in memory again after its
  first test (118 MiB left, fcf53d3).

**Third-party.** Upstream #164 (bsk193, 35 % as a fixed float); bytes credited to NBT, Criminal, HSgod, ZiZc3,
EizoVoid, leomars32012-cyber; `ps5-preset` to Criminal and Raul (VI-Patch). This repo checks the original bytes against
the eboot and derived the WANT/APPLIED/IN_RESET live-switch stub (nayr).

**Status:** live switching tested on the console (50 -> 35 -> 50 % each on the first reset, no crash; 5fa9fcd); 35 %
GPU-wait block measured (above). 40 / 45 / 52 % not separately benchmarked.

## PSSR jitter length and texture bias (pssr-jitter, pssr-lodbias)

**Purpose.** PS5 Pro with PSSR kept at a reduced scale (the VR resolutions PSSR 35 / 40 / 45 / 52 / 60 %, or `ps5-preset`'s
keep-PSSR): PSSR upscales far more than the game's own 1.5x, which its sub-pixel jitter and texture LOD bias were tuned
for. `pssr-jitter` lengthens the jitter so thin bright detail (sky and sun behind foliage) stops breaking into
flickering dots; `pssr-lodbias` drops PSSR's extra -1 LOD bias so the alpha-tested foliage sparkles less at the low
scales.

**Evidence.** The PSSR upscaler makes its own Halton (2,3) sub-pixel jitter (vtable slot 10, VA 0x62e69d0) and wraps
the frame counter after 32 frames in two places — `and ecx,0x1f` where the sequence is computed (VA 0x62e6a16) and
`and eax,0x1f` where the counter is stored (VA 0x62e72fb). 32 phases suit 1.5x; a kept scale wants far more (35 % =
2.86x, about 65 by the usual 8 × ratio²), so with 32 the real frames flicker on thin bright edges. 128 phases (mask
byte `1f` → `7f`) read back on the console as 128 distinct offsets, period 128, and no GPU cost. The texture LOD bias
is `log2(render / output)` with an extra `- 1` under PSSR (an 8-byte `vaddss` with the constant at VA 0x9c7b0ac):
-2.51 at 35 %, sharper than anything the game ships, against -1.58 at the game's own size. Removing the `- 1` in the
set-up (VA 0x62e6359) and in the per-frame recompute (VA 0x62e7b1e) gives -1.51 at 35 %, about what the game uses at
its own PSSR size. Upstream 0d8af16 (bsk193), who tied both to PSSR 35 %.

**Patch.**

- `pssr_jitter`: two 1-byte lines — 0x66e6a18 and 0x66e72fd, `1f` → `7f`. Applied by the payload wherever PSSR is
  live on a Pro, any kept scale (no GPU cost). `/data/vivr/ps5-fg-patch-pssr-jitter-off` keeps it out.
- `pssr_lodbias`: two 8-byte lines — 0x66e6359 and 0x66e7b1e, the `vaddss` NOPed (`0f1f840000000000`). Applied only at
  the low kept scales whose big upscale oversharpens (PSSR 35 / 40 %; 45 % marginal, left off; 52 % off, as upstream
  drops it at 50). `/data/vivr/ps5-fg-patch-pssr-lodbias-on` forces it at 45 / 52 %, `-pssr-lodbias-off` keeps it out.
- Both sites straddle the scale site 0x66e6bc5 and its stub (`pssr_scale`) but do not overlap them, so the loader's
  per-launch patch list applies all three without a collision warning. Policy in `native/one/patches.inc` (the
  `pssr-jitter` / `pssr-lodbias` block near `pssr_pct`); not menu rows of their own.

**Third-party.** Upstream 0d8af16 (bsk193), ported to VIVR's kept-PSSR scales. This repo checks the original bytes
against the eboot and drives the patches by the launch's PSSR scale (nayr).

**Status:** ported from upstream; not separately benchmarked on the console (upstream reports fewer flickering dots at
PSSR 35 %, less foliage sparkle with the bias dropped).

## GPU memory -1 GiB (gpumem)

**Symptom.** Base PS5: the game stops at startup with frame generation injected.

**Evidence.** The game reserves its GPU memory as one 6236 MiB (0x185c00000) direct-memory block. On a base PS5 that
leaves about 76 MiB, and the launch hook's 4 display buffers (128 MiB) do not fit (`docs/base-ps5-11.40/README.md`).
The size is an imm64 at exactly 10 places, all comparing it with one "used" counter; going over budget only raises a
soft per-frame flag (d0d55f0, 2026-11-30).

**Patch.** `arena_minus_1g`: the ten `arena_sites`, each `0000c08501000000` -> `0000c04501000000` (1 GiB smaller). No
cave. Not in the VR set; a base PS5 gets it automatically. Risk: a smaller budget for the game itself; not needed on a
PS5 Pro.

**Status:** tested on a base PS5, 11.40: plays normally, frame generation runs at stock resolution
(`docs/base-ps5-11.40`).

## Built-in FPS counter (fpscounter)

**Purpose.** Show the game's own FPS / CPU / GPU counter (`persistent_assets/fps_counter`) with its FPS and CPU fields
fixed.

**Evidence.** Three checks of one launch-parameter flag are skipped so the counter draws, and its FPS/CPU reader is
fixed: the release build never turns the frame-start timestamps of its 5-slot ring into durations, so a 36-byte helper
at 0x9369480 takes `ring[i] - ring[i-1]` (d0d55f0, 2026-11-30, `make_xml.py`).

**Patch.** `fps_counter`, five lines: the flag checks at 0x1b51dec (`74`->`eb`), 0x56f0d8e and 0x564aa50 (NOP the
jumps); the 36-byte helper in the code's free tail at 0x9369480; and the reader call at 0x1b51e92 redirected to it. No
other cave. Not in the VR set (Game patches page). Risk: it uses 0x9369480 in the code tail, so check other patches you
combine do not use that range (variant note).

**Status:** no console confirmation of the counter itself recorded.

## Motion blur: off and removed (noblur, noblur-full)

**Purpose.** Cleaner generated frames: motion blur smears exactly what frame generation interpolates. `noblur` turns the
setting off; `noblur-full` removes the blur entirely (the setting, and `noblur`, only lower it).

**Evidence.** `noblur`: both reads of the motion-blur setting (`mov al,[rax+0x528]`) become `xor al,al`, at 0x4467792
and 0x68bbf36 — sites documented by leomars32012-cyber's FPS unlocker and applied the same way by LPZ Framegen (Lilpez,
GPL-3.0); no code from either project included (002d633, 2026-11-30). `noblur-full`: the two blur-strength computations
become zero (ZiZc3), at 0x3cec0ef and 0x3cec232 (`make_xml.py`). Both sets' original bytes checked against the
01.002.001 eboot. No live blur measurement recorded.

**Patch.** `motion_blur_off` (`noblur`, two lines, `8a8028050000` -> `30c090909090`): Game patches page, combinable.
`motion_blur_full_off` (`noblur-full`, two lines, `e8…` -> `c5f857c090`): VR set, menu VR patches > Clear picture
(`VRP_GROUPS` `IT_VRPCLEAR`). No cave. Risk: all motion blur gone with `noblur-full`.

**Status:** not recorded.

## Skip intro logos (skipintro)

**Purpose.** Skip the publisher's logo movie at startup.

**Evidence.** The jump into the movie path is redirected through a check written into the int3 padding after it — ZiZc3's
patch, bytes as published in the PS Patch System XML (e458564, 2026-11-30).

**Patch.** `skip_intro`, two lines at 0x4877f43 and 0x4877f50 (the second writes the check into the trailing `cc`
padding). On by default since v0.2.2, flat and VR (`ps5-fg-patch-skipintro-off` turns it off; menu: Game patches,
on the TV). Not in the VR set. Risk: none recorded.

**Status:** console (PS5 Pro 13.00, no PS Patch System): logos skipped, applied at launch (e458564).

## Close game fix (closefix)

**Symptom.** The game hangs / throws CE-108255-1 when closed from the PS menu after a save was loaded.

**Evidence.** One flag byte — Eizovoid's patch, byte as published in the PS Patch System XML (e458564, 2026-11-30).

**Patch.** `close_fix`, one line: 0x69743b2 `20` -> `01`. No cave. Not a VR-set / menu row since v0.7; on by default
unless `/data/vivr/ps5-fg-patch-closefix-off` (`native/one/patches.inc`). Risk: none recorded.

**Status:** console (PS5 Pro 13.00): close fix applied at launch (e458564).

## Draw distance (lod-75, lod-50)

**Purpose.** Lower the LOD scale for CPU and GPU headroom; distant objects switch to simpler models sooner.

**Evidence.** The settings apply (0x4373f47) copies the LOD scale (`[rbx+0xce8]`) to the global the streaming and LOD
code read; a fixed scale goes there instead. HSgod's `lod_scale` (ps5-fpsunlocker-gta6, GPL-3.0): site and bytes as
published (42c4003, 2026-12-02). Console 2026-12-10 (club): tier 1 RT sun + 75 % draw distance cost ~3.3 ms a frame
(42c4003), i.e. the 75 % scale was part of the Pro-look measurement.

**Patch.** `lod(scale)`, one line at 0x4373f47 (`mov eax,imm32; vmovd xmm0,eax; the same store`). `lod-75` = 0.75,
`lod-50` = 0.50. No cave. Not in the VR set (Game patches page); one draw-distance patch at a time. Risk: pop-in,
markedly so at 50 % (variant note).

**Status:** 75 % exercised in the 2026-12-10 Pro-look club test; 50 % not separately measured.

## The PS5 Pro look: ray-traced sun shadows, sun map, BVH, GI, shadow alpha

**Purpose.** Put the PS5 Pro's ray-traced sun shadows (and its BVH / sun-shadow-map tiers) onto the base preset, or
pick a tier for a VR launch. A PS5 Pro only.

**Evidence.** RtDirectionalShadows is settings `+0x134` (base preset 0, the PS5 Pro preset 2). Its six readers load a
fixed tier instead: the `cmp` with 0 becomes `test rsp,rsp` ("not zero") or `cmp rsp,rsp` ("zero") for tier 0
(`rt_sun_tier`, 42c4003). One tier read (0x3ce6abd, also a `ps5-preset` site) picks all nine Pro fields together, so
no source sets the Pro's fields apart — each is set at its own readers, as `rt_sun` is (RE 2026-12-05, 987c6d2). The
sun shadow map quality is settings `+0xc64` (1536 / 1280 / 2048 / 4096 at quality 0..3), with two readers: see "The
sun shadow map" below. BVH quality is settings `+0xcbc` (read at 0x437444f, funnel into 0xb119914). Console 2026-12-10
(PS5 Pro, VR, the club): tier 2 cost ~10-12.6 ms a frame, tier 1 with 75 % draw distance ~3.3 ms, none 0-6 ms
(42c4003, `make_xml.py`).

**Patch.**

- `rt-sun` = `rt_sun_tier(1)`: tier 1 on the base preset (the PS5 Pro look). Six lines (0x332dc61, 0x332e066,
  0x332f0a4, 0x332f0bb, 0x332fae2, 0x4639630). Game patches page ("PS5 Pro look"), not with `pro-mode`.
- `rt-sun-pro` = `rt_sun_tier(2)` + `sun_map(0)` (the Pro's 1536 map): the VR graphics page's RT sun shadows PRO on
  the PS5 preset.
- `rt-sun-off` = `rt_sun_tier(0)` + `sun_map(2)` (the base 2048 map): the VR graphics page's RT sun shadows OFF under
  the Pro graphics tier.
- `bvh-pro` = `bvh(3)`, `bvh-base` = `bvh(2)`: the VR graphics page's RT detail PRO / BASE (one line at 0x437444f);
  its LOW is `bvh-low` (0, the default of BALANCED and PERFORMANCE since c114i).
- `gi-pro` / `gi-base`, `alpha-pro` / `alpha-base` (2026-12-08): the VR graphics page's GI and Shadow alpha PRO on the
  PS5 preset / BASE under the Pro tier. GlobalIlluminationQuality (`+0xc6c`) and ShadowAlphaShadowQuality (`+0xd60`)
  are Medium (1) on the PS5 preset and High (2) on the Pro's (a live read of the settings block, ps5-mvfg #228). The GI
  setter (0x4648f00) clamps to 0..3 and picks a 0x100-byte row of a table at 0xa1ca910; Medium and High differ in five
  floats, which High doubles. Both go through settings hooks (below).
- `sunmap-4096` = `sun_map(3)`, `soft-pro` = `settings_hook(0xd70, 3)` (2026-12-08): with `alpha-pro`, the VR
  graphics page's Shadows PRO on the PS5 preset (the row was Shadow alpha until then), issue #228's shadow part: a 4096
  sun map and the softest filter (ShadowSoftShadows `+0xd70` 0..3 = filter 2 / 7 / 11 / 12, issue #42, 12 seen live
  there). The map stays out with RT sun shadows PRO (its 1536 goes in at the same hook); under the Pro tier PRO is the
  tier's own, nothing patched. `shadows-1280` is left out under Shadows PRO (`gp_vr_pro_owns`).
- `soft-fast` (2026-12-08): `rtshadows-off`'s third line until then (0x4374350, the settings apply's read of `+0xd70`
  -> 0, filter 2; HSgod's `low_shadows` level 2 part, taken with level 3 as published, never measured on its own). The
  loader puts it in exactly when `rtshadows-off` goes in (also when a VR launch leaves `rtshadows-off` to a PS Patch
  System entry switched on over it), and leaves it out under Shadows PRO, whose write that read would undo. Ps5-mvfg
  PR #248's row text for Soft Shadows says higher filtering is grainier and that frame generation makes it worse (not
  checked here).
- `sun_map(q)` writes the quality into the settings block (below) — the same code as `shadows-1280`, with another
  value; `bvh(q)` shares 0x437444f with `bvh-low`.
  The VR-launch logic leaves a GPU-headroom patch out where a Pro row owns the same site (`gp_vr_pro_owns`, 987c6d2):
  BVH always (`bvh-low` goes in exactly when RT detail is LOW, whatever its switches), the sun shadow map with RT sun
  PRO, Shadows PRO or under the Pro tier.
- `sun_map`, GI, shadow alpha and the soft filter have their settings hooks' code at 0x93694c0..0x9369537 (below); the
  rest has no cave. The VR
  rows are applied by the payload at a VR launch with PSSR live, deciding `ps5-preset` too (`gp_vr_pro_*`,
  `native/one/patches.inc`). Risk: ~10 ms/frame at tier 2 in busy views; Pro only; experimental.

**Status:** tier 1 / tier 2 / none measured on a PS5 Pro at the club (2026-12-10). The VR-page combinations are noted
untested in `README` / `AGENTS` / `TODO` (987c6d2).

### The sun shadow map and the settings hook (fixed 2026-12-08)

**Symptom.** "Shadow maps 1280" made no measurable difference to GPU time (GPU headroom, below), and RT sun shadows
PRO / OFF never changed the map they name. Until 2026-12-08 all three patched one line, 0x4374417 (HSgod's
`low_shadows=1`), and that line doesn't pick the map.

**Evidence** (ps5-mvfg issue #228, the eboot read again 2026-12-08). Settings `+0xc64` has two readers:

- the settings apply, 0x4374417 (`mov eax,[rbx+0xc64]`): a table of 1536 / 1280 / 2048 / 4096 floats at 0x9eafca0,
  stored as `1 / size`: the shadow filter's texel size, nothing else;
- the shadow renderer, 0x332db2e (`mov ecx,[rdi+0x4c]`, the graphics sub-block at settings `+0xc18`): a jump table
  to `mov ebx, 0x600 / 0x500 / 0x800 / 0x1000`, the map's own size.

So the old line left the map at the preset's size and scaled the filter for another (`shadows-1280` on the base
preset: a 2048 map filtered as 1280; `rt-sun-off` under the Pro tier: the Pro's 1536 map filtered as 2048).

**Patch** (`make_xml.py settings_hook`). Each value goes into the settings block where the settings apply takes it,
so every reader sees it. Three instructions in a row there, with `rbx` the settings block, are one setting's hook each:
0x4373db4 (`mov eax,[rbx+0xe10]`) for GI, 0x4373dba (`lea r12,[rbx+0xc18]`, the site ZiZc3/VI-Patch#42 found holds
where single loads don't) for the sun shadow map, 0x4373dc1 (`cmp [rip+0xa847cbd],eax`, data at 0xebbba84) for shadow
alpha; and for the soft filter 0x4373dfb (`vmovss [rbp-0x6d4],xmm0`, 8 bytes), the next instruction no branch skips
(0x4373dc7's `jne` skips 0x4373dc9), after the calls at 0x4373df1 / 0x4373df6. Each becomes a `jmp` to its own code in
the padding (0x93694c0 / 0x93694e0 / 0x9369500 / 0x9369520, 21-23 bytes):
`mov dword [rbx+off],value; <the replaced instruction>; jmp <the next one>` (the `cmp` with its displacement
recomputed). Any combination goes in; two values of one setting can't (the second is skipped and logged). `rbx` is the
settings block from the hooks to 0x4374417 (only calls in between); no register or flag changes. The same form at
0x4373dba with four values (GI, shadow alpha, the sun map at 3, the soft filter) ran across several launches on a PS5
Pro (issue #228), a live read showing exactly those values set. A re-apply from the game's menu runs the hooks again.

**Tested** (PS5 Pro, VR, 2026-12-08, the settings block read live after each launch): Pro tier + RT sun OFF gave
`+0xc64` 2 (2048), GI and shadow alpha 2 (the tier's own); BALANCED + GI PRO + Shadow alpha PRO gave `+0xc64` 1
(1280), GI 2, shadow alpha 2, all three from the hooks. Both launches ran clean: 91 flips a second, none skipped,
no catch-ups. No A/B of the cost: each launch changed more than these rows.

**Ruled out.** One shared hook reading the values from slots in the padding (2026-12-08): the game's code pages are
execute-only, and the game closed 4 s after start, as soon as the settings were applied (loader: "the launch hook
did not complete"; `TODO.md` has c110 crashing the same way). The code holds its values as immediates now.

**Risk.** A bigger map than the preset's costs GPU time where it was free before (`rt-sun-off` under the Pro tier:
1536 → 2048); a smaller one saves it (`shadows-1280` on the base preset: 2048 → 1280). GI and shadow alpha PRO cost GPU
time on the PS5 preset (off by default; ps5-mvfg issue #228 has flat measurements). Another settings hook on one of the three sites from the PS Patch System writes after the loader and wins there.

## First person on foot (fp-toggle)

**Purpose.** Switch between first and third person on foot with R3 + D-pad Right.

**Evidence.** The view-mode controller's camera function (0x4fbe045) jumps to a check of the pad's R3 + Right press in
the text padding — ZiZc3's "First person" (VI-Patch), bytes as published (ad07470, 2026-12-02). The padding was known
zero-filled up to `.rodata` (0x936c000).

**Patch.** `first_person`, two lines: the 156-byte check at 0x93692e0 in the padding, and the jump at 0x4fbe045.
Cave: 0x93692e0. VR set; menu VR patches > First person (`VRP_GROUPS` `IT_VRPFP`, with `fp-fov-vr`). With VR the payload
applies it by itself, and `vr.inc` `vr_fp_tick` presses it once to start in first person. Risk: the 156-byte line must
write in 64-byte pieces with rollback, or a half-written jump can crash (d9c0c1a).

**Status:** in use with VR; no standalone console line recorded beyond its install.

## First person FOV, VR 70 (fp-fov-vr)

**Purpose.** Give first person a headset-right field of view: 70 degrees tall on foot (54 as shipped), at least 74.3 in
a vehicle, with aiming and scopes left at the game's values so the headset shows the game at true size.

**Evidence.** VI-Patch's "First person FOV (VR 70)" 2.0 (nayr, GPL-3.0), bytes as published, with its code in the
padding (ad07470, 2026-12-02). The camera function's entry is 0x4fbd320; its call at 0x4b26d54 is redirected to a
wrapper (0x936bc00) that runs the game's own FOV function (0xe77140), then reads the aim float 0xebc5fbc (`vr.inc`
`VR_VA_FOV_AIM`, written only while aiming in first person, else 0): 0 keeps first person at >= 70 with Aim zoom as it
was; else, aiming, under 15 degrees tall (a scope) the game's value stays, otherwise it is raised to the aim float.
Read live (console 2026-12-11): the game's own first-person aiming zooms to about 21 degrees ("the FOV is way too
narrow"), 51 in the other aiming state; an earlier 30-degree scope pass-through let the 21 through as a tunnel
(a1eae03). The wrapper leaving a sub-30-degree view as the game has it was added for scopes (b322d3b, 2026-12-03).

**Patch.** `fov_vr70`, five lines: the 192-byte FOV code at 0x936a300, an 18-byte entry at 0x936a3c0, the 74-byte
wrapper at 0x936bc00, the call redirect at 0x4b26d54, and the camera-function entry at 0x4fbd320. Caves: 0x936a300,
0x936a3c0, 0x936bc00 (free padding the PS Patch System's and VI-Patch's entries do not use; the loader goes around it,
`native/one/cave.inc`). VR set; menu VR patches > First person (`VRP_GROUPS` `IT_VRPFP`, with `fp-toggle`). Risk: without
it a scope was raised to 70 degrees and could not magnify (variant note).

**Status:** aiming behaviour read live on the console 2026-12-11; aim pull-back and scopes "fine for now"
(2026-12-04, `TODO.md`).

## Render resolution (res-1368 / 1344 / 1296 / 1116 / 1080 / 720)

**Purpose.** Pick the game's internal render size (TAA path) for GPU headroom; 1440p is the game's own.

**Evidence.** `TAA2U::Update` (0x66eadc0) sets the render scale (two floats at `+0x90` / `+0x94`, of 2160p) from a
constant, 0.6667 (1440p) as shipped; a fixed scale goes there instead, written with `ret` into the int3 padding after
the function. ZiZc3 and HSgod's 1080p / 720p patches (VI-Patch); 1296p at scale 0.6 (d9c0c1a, 2026-12-02). 1368p /
1344p are the bytes of the old `vr-headroom.xml` entries (6d60d33). 1116p is upstream b873742's: at exactly 1920x1080
the game puts its HUD target on the motion vectors' memory while the HUD is up (23-25 % garbage in generated frames),
and 1984x1116 is clean — a base-PS5 tester's photo showed blocks on a car's dash at 1080p (6502e75, 2026-12-04).

**Patch.** `render(scale)`, one line at 0x66eadc0 (writes both floats and a `ret` into the padding). `res-1368` =
1368/2160, `res-1344` = 1344/2160, `res-1296` = 0.6, `res-1116` = 1116/2160, `res-1080` = 0.5, `res-720` = 1/3. No
separate cave (the `ret` lands in the function's own trailing `cc`). Not in the VR set; the Game patches > Graphics
page, one at a time. A base PS5 defaults to 1116p; a VR launch uses `gp_vr_res` instead of the player's own (6d60d33).
Risk: a PS Patch System resolution entry on the same site writes after us and wins (reported by the loader).

**Status:** 1116p untested on a base PS5 when added (6502e75); the others shipped without a per-resolution benchmark.
The HUD-on-motion artefact at exactly 1080p is the reason 1080p is not the base-PS5 VR default.

## No vignette (vignette-off)

**Purpose.** Remove the dark corners when driving fast or aiming.

**Evidence.** Two branches into the vignette draw are made always-taken — ZiZc3, bytes as published (4172297,
2026-12-03). No live measurement; the `SPOTMETER_aiming` / `_fast` family it belongs to is noted in the stealth-exposure
work.

**Patch.** `vignette_off`, two lines at 0xe724cd and 0xe722af. No cave. VR set; menu VR patches > Clear picture
(`VRP_GROUPS` `IT_VRPCLEAR`). Risk: none recorded.

**Status:** on by itself at a VR launch; no standalone console line recorded.

## No dark edges (darkedges-off)

**Purpose.** Remove the dark shading at the top, bottom and sides of the screen (separate from the vignette — use both).

**Evidence.** Its five constants are loaded from neutral values instead — OverkillLabs3's "No Dark Edges", bytes as
published (4172297, 2026-12-03). No live measurement.

**Patch.** `dark_edges_off`, five lines at 0x68b7466 / 0x68b7481 / 0x68b748f / 0x68b754b / 0x68b7559. No cave. VR set;
menu VR patches > Clear picture (`VRP_GROUPS` `IT_VRPCLEAR`). Risk: none recorded.

**Status:** on by itself at a VR launch; no standalone console line recorded.

## No depth of field (dof-off)

**Purpose.** Turn off the depth-of-field blur so the background stays sharp.

**Evidence.** The depth-of-field quality byte 2 -> 0 — ZiZc3, byte as published (4172297, 2026-12-03). No live
measurement.

**Patch.** `dof_off`, one line: 0x44252bb `02` -> `00`. No cave. VR set; menu VR patches > Clear picture (`VRP_GROUPS`
`IT_VRPCLEAR`). Risk: none recorded.

**Status:** on by itself at a VR launch; no standalone console line recorded.

## Fast exposure adaptation (exposure-fast)

**Purpose.** Eyes adjust to bright and dark scenes in about 0.2 s instead of about 1.5 s.

**Evidence.** The timecycle's adaptation step multiplier is loaded as 5.0 instead of 0.65 (nayr, 4172297, 2026-12-03).
No separate timing measurement recorded beyond the ~0.2 s / ~1.5 s estimate.

**Patch.** `exposure_fast`, one line at 0x68b546e. No cave. VR set; menu VR patches > Exposure (`VRP_GROUPS`
`IT_VRPEXPO`, with `stealth-expo-off`). Risk: none recorded.

**Status:** on by itself at a VR launch; no standalone console line recorded.

## No stealth exposure (stealth-expo-off)

**Purpose.** Crouching no longer changes the exposure (the stealth look: darker by day, brighter at night).

**Evidence.** The post-FX modifier pass applies the timecycle modifier `SPOTMETER_stealth` (joaat 0x4d8b4f4a, the same
family as No vignette's `SPOTMETER_aiming` / `_fast`) while bit 7 of the flags byte at 0xb7d177c is set (crouched:
0x12 -> 0x92); that test's `jns` becomes a `jmp` past it (its only use of the hash). The modifier sets fixed exposure
values whatever the time of day — timecycle entries 754-793 (50, 2, -14, -12, ...). Read live with the patch: bit 7 of
0xb7d177c flipped on four crouches (0x12 <-> 0x92) and entries 754-793 stayed put (console 2026-12-04; 0bdca10,
1df246d). No published patch was found for it (GitHub, VI-Patch, HSgod ViceTuner, trainers).

**Patch.** `stealth_expo_off`, one line at 0xe72361 (`jns` -> `jmp`). No cave. VR set; menu VR patches > Exposure
(`VRP_GROUPS` `IT_VRPEXPO`, with `exposure-fast`). Risk: none recorded.

**Ruled out.** The first reading had the fixed and time-of-day value sets swapped; corrected in 1df246d —
`SPOTMETER_stealth`'s values are the round fixed set, the time of day's the others.

**Status:** verified live on the console (2026-12-04): crouch flag and timecycle entries as above.

## Prone (prone)

**Purpose.** Lie down from standing (or crouched) with a double-tap of Circle while still; double-tap again to get up.

**Evidence.** The game's built-in prone stance, driven by a check in the text padding called from the stance code
(nayr, 4172297). No live measurement recorded.

**Patch.** `prone`, two lines: the 167-byte check at 0x936be60 in the padding, and the call at 0xf64415. Cave:
0x936be60. VR set; menu VR patches > Prone (`VRP_GROUPS` `IT_VRPPRONE`). Risk: not recorded.

**Status:** on by itself at a VR launch; no standalone console line recorded.

## GPU headroom (vol-low, rtshadows-off, bvh-low, shadows-1280, reflections-half)

**Purpose.** GPU headroom in VR by lowering quality tiers: volumetrics, ray-traced dynamic/LOD-light shadows, the BVH,
sun shadow maps and reflection maps. From HSgod's ps5-fpsunlocker-gta6 (GPL-3.0); nayr applied the sites, bytes as
published.

**Evidence.** All five go through the settings-apply funnel (0x4373540..0x4374460):

- `vol-low`: volumetric fog, clouds and light shafts at their lowest raymarch and lighting quality — two reads zeroed
  at 0x43741b9 / 0x43741c5 (HSgod's `low_volumetric`).
- `rtshadows-off`: ray-traced dynamic and LOD-light shadows off — two lines at 0x45bc678, 0x332e07d; with it the
  fast soft-shadow filter, `soft-fast`, 0x4374350 (HSgod's `low_shadows` level 3 without its smaller sun map; one
  patch of three lines until 2026-12-08, split so the Shadows row's PRO can keep the softest filter).
- `bvh-low`: the ray-tracing geometry tree at its lowest quality — one line at 0x437444f (HSgod's `low_bvh`). Shares
  the site with `bvh(q)` above; a Pro's VR launch with PSSR leaves it out (the preset's BVH row decides, c112g).
- `shadows-1280`: directional shadow maps 1280 (tier 1) instead of 2048 / 4096 — `sun_map(1)` since 2026-12-08 (above;
  before, HSgod's `low_shadows=1` line at 0x4374417 changed only the filter's texel size, not the map).
- `reflections-half`: reflection map 128 instead of 256 — one line at 0x4373f11 (HSgod's `low_reflections`).

Measured as a group, not individually. Console 2026-12-04 (`docs/vr-tests.md`, c101 vs c102, PSSR 52 %, a quiet spot,
45 s each): GPU wait a block 7.3 ms (AUTO, five patches in) vs 7.0 ms (OFF). At the beach club with the PS5 preset in
(2026-12-05, PSSR 52 %): 48 % of frames late without vs 65 % with — within the run-to-run swing. Over four launches
they made no measurable difference to head-turn hitches (`native/one/patches.inc`, `docs/vr-tests.md`).

**Patch.** As above; no cave, except `shadows-1280`, whose settings hook has its code in the padding at 0x93694e0
(`sun_map`, above). VR set. Menu rows: `vol-low` is VR patches > Volumetrics (`VRP_GROUPS` `IT_VRPVOL`, AUTO /
NORMAL / LOW); the other four are VR patches > GPU headroom (`VRP_GROUPS` `IT_VRPHEAD`, AUTO / OFF / ON). A PS5 Pro
leaves the GPU-headroom four (and `vol-low`) out of a VR launch by default (`gp_vr_pro_out`), unless
`/data/vivr/ps5-fg-patch-<id>-on` (the row's ON), because the PS5 preset already lacks most of what they cut, and "No
RT shadows" does not touch the Pro preset's RT sun or local shadows (`VR-DESIGN.md`). Risk: lower image quality for
little measured gain on a Pro.

**Status:** group effect measured on a PS5 Pro (2026-12-04 / -05); no per-patch measurement.

## Heat haze switch (haze-live)

**Symptom.** Owner, 2026-12-04: live PSSR switches left the game's heat-wave distortion drawn over everything beyond
~30 m after about half of the switches, until a restart.

**Evidence.** The game's test for an active heat-haze layer (0x66a98f0: four layers in the frame's timecycle data at
`+0x10ca0`, any with a strength), called by the post effects (0x3c37eff; init 0x2d92f00, draw 0x3c37d00) and the
upscaler (0x682ab86; dispatch 0x682a860). The c96 fix answered 0 always (`31c0c3` at 0x66a98f0), which took the game's
own no-haze path (a 1x1 texture): fresh 52, -> 45, -> 52, -> 45, -> 40, -> 52 all clear (55135c1, 2026-12-04). The
owner then chose to keep the game's haze and turn it off only once a live switch could have left it wrong (live
toggling after a bad switch did not clear it): the c97 live switch (34c18e6). Console c97b: stub bytes as generated,
flag 0 at a fresh 52 % clear, -> 45 flag 1 + log clear, menu ON -> 0, OFF -> 1, AUTO -> 1. Why a reset sometimes
leaves the haze wrong is not found (`TODO.md`; [INFERENCE] the reset frees and remakes the images without clearing
them).

**Patch.** `heat_haze_live`, two lines: 0x66a98f0 jumps to a 22-byte stub at 0x936bdc0; the stub answers "no haze
layer" while the .bss byte HAZE_OFF (0xebc5fac) is 1, else runs the test's moved `vmovss` and returns. Cave: 0x936bdc0.
`vr.inc` `vr_haze_poll` sets the byte each poll from `/data/vivr/ps5-fg-vr-haze`: absent = AUTO (1 after this launch's
first live switch), 1 = OFF, 2 = ON. On by itself at a VR launch. Menu: VR patches > Heat haze (`IT_VRPHAZE`, AUTO /
OFF / ON, live — not a `VRP_GROUPS` group row). On its own (byte 0) it changes nothing. Risk: a live switch can still
leave the haze wrong until AUTO turns it off.

**Ruled out.** c96's always-off haze; the 52 % rung alone did not fix the haze (31fb8eb's claim was corrected in
55135c1); turning the haze off 2.5 s and on again did not clear it once wrong.

**Status:** tested on the console (c97b, 2026-12-04): the stub and the row's AUTO / OFF / ON behave as above.

## Script tick — Fly like Superman (script-tick)

**Purpose.** Let the mod run its per-frame code on the game's script threads (through the `PLAYER_PED_ID` native),
which the in-game menu's Fly like Superman needs.

**Evidence.** The game's `PLAYER_PED_ID` native handler (0x707c1d0) is called many times a frame by the running scripts
on the script threads. Its first three instructions (`push rbp; mov rbp, rsp; push r15`, nothing rip-relative) are
moved into a stub at 0x936be00; the stub runs the native, then, while the .bss qword TICK_SLOT (0xebc5fa0) is non-zero,
calls that with the native's context (rdi: `+0x00` the arguments, `+0x08` the result — the player's 16-byte ped handle
by then). The mod writes the slot; the game's natives must run on a script thread — one called from the pad thread
crashed the game (c34). `menu.inc` `fly_tick` then calls `SET_ENTITY_VELOCITY` and `SET_PED_CONFIG_FLAG 0x419` through
a native context once a game frame (6b36d67, 2026-12-04; `TODO.md`). The velocity and flag addresses are credited to
voidgrain's vice-suite for 01.002.001 (no code taken).

**Patch.** `script_tick`, two lines: 0x707c1d0 jumps to the 39-byte stub at 0x936be00. Cave: 0x936be00. On by itself at
every launch unless `/data/vivr/ps5-fg-patch-script-tick-off` (`native/one/patches.inc`); no menu row of its own. On
its own (slot 0) it changes nothing. Risk: a native run off a script thread crashes the game — `menu_install` arms the
slot only when the stub is in.

**Status:** in use for Fly like Superman (6b36d67); no separate console line for the stub recorded.


## What the game holds where

Learned while finding the patches above; runtime addresses, 01.002.001.

| Address | What | Notes |
|---|---|---|
| 0xdc269c0 | first-person field of view, degrees tall (float) | 81 at the owner's setting; the phone eases it to 70 over ~0.5 s; aiming takes it to the aim float; vehicles at least 74.3; sprinting up to 88 |
| 0xdc26a14 | the rendered camera frame's flags | bits 0x4 / 0x8 tested as `& 0xc` at 85 sites (camera cut); 0x44 for a frame on a phone raise |
| 0xebc7ff8 | pointer to the view controller | `[ptr + 0x98]`: 2 first person, 0 third person, and 0 while aiming down the sights |
| 0xebc5fbc / 0xebc5fc0 / 0xebc5fc4 | the First person FOV patch's words: aim float, aim zoom, unzoomed field of view | `vr.inc` `VR_VA_FOV_AIM` and its neighbours |
| 0xb30a4a8 | GTA's phone state byte | 3 while the phone is up, 2 while an app is open (0 for ~0.15 s between); an app's loading screen reads 0 for up to 1.17 s, then 1 a moment, then 2; 1 for a few seconds after a put-away; also 3 in some menus and wheels with the view at 81, so pair it with the view at 70 |
| 0xdc26a88 | AnimPostFX: pointer to the effect array | 0x282 entries of 0x30 bytes. `+0` points to a 336-byte object per effect, in one contiguous pool; `+8` u32 is the layer count. The (hash, index) pairs of the hash map follow the entries |
| 0xdc26a90 | AnimPostFX: entry count | 0x282 (642) |
| 0xdc26bd8, 0xdc26ce0, 0xdc26df8 | AnimPostFX: active list heads | point at a pool instance node while an effect plays; the node's first qword is its effect's entry |
| 0xdc26ac8 | AnimPostFX: a u32 counter | thought to count play and stop commands; it did not move during phone raises or aiming, so it is no use as a trigger |
| 0x16fc140 / 0x16ff130 | AnimPostFX play / stop | play: edi = effect hash, esi = flags (0x11, 2), edx = duration in ms, ecx = 0, xmm0 = a float. 104 call sites, most with the hash from data |
| 0x583150 | called after `cmp [reg], <effect hash>` | a check that an effect is playing [INFERENCE] |
| 0xe0d9134 | camManager switch behaviour | 0 / "fade" 0x6e9c2bb6 / 0xcd2c2f6a; tested at 0x146db41 and 0xb9a301 |
| 0xe4e7650 | the cached "is this a PS5 Pro" byte (VA 0xe0e7650) | the PSSR availability stub's one answer, cached once; 56 callers set it, ~100 places read it (quality tier, memory, PSSR). `ps5-preset` moves 22 of the readers to a byte reading 0; `pro-mode` leaves it alone (make_xml.py; d4f05fd) |
| 0x9367550 | PSSR availability check's PLT stub | `pssr-off` writes `31c0c3` (xor eax,eax; ret) over it, what the 13.00 backport writes; found by fp_solve from the backport's FP_HASH (08cd050) |
| 0x66e5ee0 / 0x66e5f1a | PSSR resolver / its "PSSR available" set (VA 0x62e5ee0 / 0x62e5f1a) | sets bit 0x10 of the capability mask 0xb7d212c (VA 0xb3d212c), or byte `[rbx],0x10`; `pro-mode` NOPs the set at 0x66e5f1a so only the upscaler choice falls back, the rest stays Pro (d4f05fd) |
| 0x66e6b90 | the PSSR upscaler's vtable (VA 0x62e6b90) | `+0x58` = `PSSR::GetRenderDimensions`; multiplies the output size by the preset scale at 0x66e6c07 (every render-size query). `pssr-NN` jumps from 0x66e6bc5 to the scale stub |
| 0x68b0f40 | the upscaler choice (VA 0x64b0f40) | takes the fallback (non-PSSR) upscaler, the one frame generation reads motion vectors from, when PSSR is unavailable |
| settings +0x134 / +0x544 | RtDirectionalShadows tier (and a copy) | base preset 0, PS5 Pro preset 2; six readers (`rt_sun_tier`); `rt-sun` family loads a fixed tier |
| settings +0xc64 | sun shadow map quality | 1536 / 1280 / 2048 / 4096 at quality 0..3; the settings apply (0x4374417) makes it the filter's texel size, the shadow renderer (0x332db2e, sub-block `+0xc18` + 0x4c) the map size; its settings hook writes it at 0x4373dba |
| settings +0xc6c / +0xd60 | GI / shadow alpha quality | Medium (1) on the PS5 preset, High (2) the Pro's; their settings hooks write them (0x4373db4 / 0x4373dc1) |
| 0x4373db4 / 0x4373dba / 0x4373dc1 | the settings apply's `mov eax,[rbx+0xe10]` / `lea r12,[rbx+0xc18]` / `cmp [rip+..],eax` | the settings hooks' sites (GI / sun map / shadow alpha): the block can be written here and every reader sees it (VI-Patch#42, ps5-mvfg #228) |
| settings +0xcbc | BVH (ray-tracing geometry) quality | read at 0x437444f, funnels into 0xb119914 (VA 0xad19914); Pro 3, base preset 2, lowest 0 |
| settings +0xce8 | LOD (draw-distance) scale | copied by the settings apply (0x4373f47) to the global the streaming / LOD code read; draw-distance and `rt-sun` patches store a fixed value instead |
| settings +0x528 | motion-blur setting | read as `mov al,[rax+0x528]` at 0x4467792 and 0x68bbf36; `noblur` zeroes al |
| settings +0xc88 | reflection map size tier | `cmp dword [rbx+0xc88],0` at 0x4373f11; `reflections-half` forces 128 instead of 256 |
| settings +0xda8 / +0xda4 | volumetric raymarch / lighting quality | read at 0x43741b9 / 0x43741c5; `vol-low` zeroes them |
| 0x4373540..0x4374460 | the settings apply (the settings -> globals copy) | one funnel: 0x4373f11 reflections, 0x4373f47 LOD, 0x43741b9/c5 volumetrics, 0x4374350 RT shadows, 0x4374417 sun map, 0x437444f BVH |
| 0x66eadc0 | `TAA2U::Update` | sets the render scale (floats at `+0x90` / `+0x94`, of 2160p) from a constant, 0.6667 (1440p) shipped; render patches write a fixed scale |
| 0x66a98f0 | heat-haze layer test (VA 0x62a98f0) | four layers in the frame's timecycle data at `+0x10ca0`, returns nonzero if any has a strength; called by the post effects (0x3c37eff / init 0x2d92f00 / draw 0x3c37d00) and the upscaler (0x682ab86 / dispatch 0x682a860); `haze-live` routes it through a stub |
| 0xb7d177c | a player state flags byte | bit 7 set while crouched (0x12 <-> 0x92, four crouches); the stealth-exposure test's `jns` is at 0xe72361 |
| timecycle entries 754-793 | `SPOTMETER_stealth` (joaat 0x4d8b4f4a) | the fixed exposure set 50, 2, -14, -12, ...; same family as `SPOTMETER_aiming` / `_fast` (the vignette); applied in the post-FX modifier pass while crouched |
| 0x707c1d0 | `PLAYER_PED_ID` native handler (VA 0x6c7c1d0) | called many times a frame on the script threads; `script-tick` chains it through a stub to run the mod's per-frame code on a script thread |
| 0x6eeeb50 / 0x411560 | `GET_VEHICLE_PED_IS_IN` native handler / its handle lookup (VA 0x6aeeb50 / 0x11560) | the player ped's (pointer at VA 0xdcdbcb0) handle at `+0x9c` → a u16 slot in the table at [0xe0ece58] at (index × the u32 at 0xe0ece4c + 0x47) → the ped's record = slot × [pool `+0x478`] + [pool `+0x470`], pool [0xe0ece68]. The record's u32 flags at `+0x10` (read live through two entries, an exit, a shop door and an empty Triangle): 0x100000 getting in, from the entry's start (the walk, the door; 3.4 s before the seat) to 0.5 s after the seat; 0x20 seated; 0x200000 with 0x100000 getting out; the door and the empty press left 0. `+0x8a8`: the vehicle, kept on foot (the last one). `vr.inc` `vr_ped_flags` |
| 0x185c00000 | the game's GPU memory block size (6236 MiB) | one direct-memory block; the size is an imm64 at exactly 10 places (`arena_sites`), each compared with one "used" counter; `gpumem` makes it 1 GiB smaller |
| 0x4fbe045 / 0x4fbd320 | view-mode controller camera function / the FOV camera function entry | `fp-toggle` jumps from 0x4fbe045 to its padding check; `fp-fov-vr` wraps the camera function (entry 0x4fbd320, the call at 0x4b26d54, the game's own FOV function 0xe77140) |
| 0x9369480 | the FPS counter's duration helper | 36 bytes in the code's free tail; turns the game's 5-slot frame-start timestamp ring into `ring[i] - ring[i-1]` (the release build never does) |
| .bss 0xebc5fa0 / 0xebc5fac / 0xebc5fb0 / 0xebc5fb4 / 0xe7bdd41 | the live modules' slots | TICK_SLOT (VA 0xe7c5fa0), HAZE_OFF, PSSR WANT, PSSR APPLIED, PSSR IN_RESET (VA 0xe3bdd41); written by `native/m3b3/vr.inc` and `menu.inc`, read by the cave stubs |
| 0x936bc00..0x936c000 | the cave stubs in the text padding | FOV wrapper 0x936bc00, PSSR scale stub 0x936bd00, heat-haze stub 0x936bdc0, script-tick stub 0x936be00, prone 0x936be60; the FOV code is at 0x936a300, first person at 0x93692e0, `.rodata` starts 0x936c000 |

**Telling events apart in a live trace.** Use the field-of-view global and the phone byte:

- **A phone raise** eases 81 → 70 over ~0.5 s, and the byte goes 3 at its end.
- **An L2 release** jumps straight to 70 and widens back over ~0.8 s.
- **Sitting in a vehicle** holds 74.3.
- **Walking** dips about a degree.

## How the findings were made

- **Read lightly.** Large reads stall the game: 68 MB sweeps froze it and switched the VR window to paused.
  - **Poll a few bytes** about 30 times a second (the field of view, the phone byte).
  - **Read bigger blocks only around the event:** for 3 s after an onset, plus a baseline every 2–3 s.
  - **Save after each event**, so a run can be analysed while it continues.
- **A transient diff.** For each event, take the words that changed between the sample before it and the samples
  during it, and that were back afterwards. Drop words that also change between baseline samples, and keep what
  holds in every event. One-frame flags need a faster rate or several events.
- **Follow pointers back to tables.** A word that moves is often a list head. Read the node, and match its pointers
  against known arrays: the node above pointed into the effect array, and the effect's hash came from the manager's
  own hash map.
- **In the code.** Find the call sites of a function (`e8` rel32 to it), the RIP-relative references to a global,
  and the immediates of a hash, then disassemble around each one. Names are joaat hashes: test names against
  immediates and registered tables, and expect GTA V's names to be missing.
- **Text padding for caves.** Map the live padding (0x9369300..0x936c000) before choosing a cave: on this console
  the loader's own pieces already fill 0x9369300..0x9369b7d.
