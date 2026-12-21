# GTA VI in the PSVR2, in 3D (design, 2026-11-30)

Note (2026-12-04): the `/data/ps5-...` paths throughout this document predate the move; everything this project keeps
on the console now lives under `/data/vivr/` with the same names (see `native/vivr_dir.h`).

Status (2026-12-01): **the game shows in the PSVR2, in 3D, at true size, smoothly** (90 Hz, the game held to 30 fps,
2 generated frames and the real one per game frame). Gate B (the VR display layout) is opened by the loader patching
`SceSysAvControl`'s layout gate on request (§6 step 1). Step 2's eye pairs are head-locked with a room-fixed window at
the game's own field of view; console-verified. Next: step 3, the game camera following the head.
- The headset path is `native/m3b3/vr.inc` (§6 step 1), after the 2026-11-29 attempt (`gta6-dump/vr/HANDOFF.md` in
  the patch-system repo) and step 0's probes (§2).
- That attempt's blocker, GPU memory, is gone (§2).
- **Port onto upstream v0.5 (2026-11-30):** the VR work now sits on upstream's main (with #92's generator and #26's
  native 13.60) instead of the older local tree. What changed with it:
  - Our code and data sit around VI-Patch's (`m2r/reg_shared.h` LAYOUT_*): upstream's layout overlaps VI-Patch's
    code and run-time data, the likely cause (not yet confirmed) of upstream's start-up crash with the PS Patch
    System loaded.
  - Upstream's generator renders at a fixed 2560×1440 (`FG_RW`/`FG_RH`); the old tree read the render size live. A
    patch that changes the render size (VI-Patch's 1080p) is not supported by it.
  - The generator's head-turn bit is `hud_mask` bit 5 (bit 2 is upstream's extra HUD boxes); A's own motion check,
    which the old tree turned by the head too, is gone from upstream's resolve, so the push constants carry
    `q_ab` only. #92's hole fill reads A through the head turn as well.
  - Steadying keeps the 5-tap cross's depth range inside upstream's 3×3 prep.
  - In copy mode (generation off until the HDR detector votes) the loop records no eye pairs.
  - The loader is upstream's one-launch payload: it installs the camera hook before the module load, then stays
    while the game runs to serve the PSVR2 gate. `SceSysAvControl` keeps the gate's bytes until a reboot: writing them
    back at the game's close landed while the service switched the headset and TV output back, and the console went
    down 10-25 s after exits (2026-12-10, 2026-12-11; the PS VR2 room setup was lost each time). Flags and logs
    are `/data/ps5-fg-vr*` and `/data/ps5-vr.txt`.
  - **First console run (2026-12-01):** with the PS Patch System, tgovr and VI-Patch's "First person FOV (VR 70)" the
    game started and showed in 3D (upstream's own build crashed at start-up in that setup). The eye images got their
    full 1.40 (2688×3024; the old tree's last session fell back to 1.35 for lack of memory), and #92's generated
    frames look sharper in the headset. But busy views ran out of GPU: GTA's frame, our block and Hmd2 overran the
    33.3 ms frame, the GPU wait per block sat at ~30 ms and the headset got 25–45 new frames a second, with 22.7 Hmd2
    catch-ups a second (58% of seconds; the old tree's last 25 min: 1.9, 9%). Our block measured ~9.2 ms against the
    old tree's 7.15. It is a tipping point: `/data/ps5-fg-test-noresolve` (the 4K resolves only copy) took 1.4 ms off
    the block, and within 12 s the same view ran at 90/90 with no catch-ups.
  - **Stage profiler:** while `/data/ps5-fg-vr-timing` exists each VR block carries the GPU clock between its stages
    (vr.inc `vr_prof_*`: the driver's timestamp packet inserted into the built words behind the stage's last
    dispatch, only when the words parse and the dispatch count matches) and the VR log gets a `stages:` line a
    second. First run, ms a block: snap 0.11, prep 0.55–0.63, scatter 0.65–0.86, pyramids (2 × 9 levels) 0.5–0.6,
    pass 7 + 2 resolves 2.3–3.0, **3 eye pairs 4.0–4.6**; the same in busy and quiet views (the load that varies is
    GTA's). Next: about 2 ms back without a visible change first (phase 2's clear of the marks writes 65 MB a pair),
    then the eye scale or the sharpening (read live) if still needed.
  - **Console 2026-12-06 (5f5e8d4):**
    - Tagged marks: the clears went to 0.00 ms; marks 0.6 + warp 3.0–3.4 a block.
    - Smooth or not is bistable. Locked (the game exactly 30 fps): 2 generated + the real frame a block, 90/90
      flips, 0 catch-ups. Unlocked (29–31 fps, the GPU a frame behind: GPU wait ~29 ms a block): 25–45 flips.
      The busy view flips between the two with where the player looks; the shed second round (`shed` in the
      counters) saves 1.55 ms while unlocked but did not bring the lock back on its own.
    - The "GPU wait" is not a separate latency: the block runs after the game's next frame in both trees; the
      wait grows to a frame when the GPU is full.
    - Sharpening off and bilinear each save ~0.5 ms and look clearly softer; eye scale 1.35 looks clearly softer.
    - The resolves swing 0.3–3.0 ms a block with the view, so 30 s A/B segments of #92's outline test and HUD
      rules (`/data/ps5-fg-nohudmask`) could not separate their cost from the view's: no trim kept.
    - The `stages:` lines reach the log in batches: cut segments by time in the line, not by the log's size.
  - **Stick pitch with the head turned rolled the view:** the head's rotation was applied inside the game camera's
    frame (`C H`, C = the game's yaw then pitch), so with the head 90° aside the stick pitched about the viewing
    axis. Now `C Pᵀ H P` = yaw, head, then the stick's pitch about the head's own right axis (`vr_cam_hook`), and the
    generator's head turn is conjugated by the same pitch (`vr_block_head`: the image turns by P⁻¹ A⁻¹B P; checked
    numerically against the hook's own math, exact). Assumes GTA's camera has no roll. Console 2026-12-06: the
    head ~90° aside, stick pitch felt right with no roll (owner: YES).
  - **The VR generator (2026-12-06):** the old tree (b712854) held the same busy view at 91 flips a second (≥85 in
    76% of seconds), GPU wait 8.2 ms, catch-ups 0, where the port gave 36–45 and ~29 ms. VR now records the old
    tree's generator (`mvfg_classic.comp`, its 8 passes as they ran, on the port's resources and descriptor sets:
    `mvfg.inc` `fg_run` / `fg_push_c`; pass 7 once; the live render size from the motion's descriptor). Flat FG
    keeps #92's (`mvfg_spv.h` regenerated byte-identical). `/data/ps5-fg-vr-gen92` (live) switches VR back to #92's
    for an A/B. The old resolve maps A's motion by `q_prev` (A's turn from the frame before), restored in
    `vr_block_head` and conjugated by the stick pitch like `q_ab`. Console 2026-12-06, 267 s of play: 91 flips a
    second (median; ≥85 in 90% of seconds), GPU wait 7.4 ms a block, catch-ups 0 (median), resolves 1.18 ms a
    block against #92's 2.3–3.0; the owner: "as good as the old build" (YES).
  - **HUD boxes in the eye pairs were never flat with #92's generator:** `vrstereo.comp` took the HUD answer's seq
    as `tag[3] >> 2` (the old generator's layout), #92's writes `seq << 5`, so the minimap / compass never read as
    fresh. The eye pass now takes the layout from `flags` bit 5 (set when the block ran #92's).

## 1. Goal

GTA VI's picture in the PSVR2 with real depth, built on what frame generation (FG) already has:
- the launch hook;
- the in-game module;
- the game's depth and motion vectors every frame;
- the warp that builds the generated frames.

Three steps (§6):
1. a flat image in both eyes;
2. stereo from depth;
3. head tracking, optional.

Without step 3 the result is a large 3D window fixed in the room. You can look around it, and the PSVR2's own
reprojection keeps it steady when you turn your head. With step 3 your head turns the game's camera.

## 2. What is known (console-verified)

| Fact | Evidence |
|---|---|
| libSceHmd2 / libSceVrTracker2 load inside the game: `sceSysmoduleLoadModule(0x12a / 0x12b)`. Bases move: Hmd2 at `0x801bc8000` without FG, `0x801a70000` with FG; bind after the anchor check | 2026-11-29 attempt; 2026-11-30 probe |
| Hmd2 refuses a process that isn't a VR app (`0x8a72001f`) until attribute3 bit `0x400` is set. Fixed by a 3-byte edit to `/system_data/priv/mms/appinfo.db` (persistent); **still in place** (`sceHmd2Initialize` = 0) | 2026-11-29; 2026-11-30 probe |
| Hmd2 opens `/dev/hmd2_cmd` and `/dev/hmd2_imu` once, in its module start (`+0x2b140`). Loaded before the headset enumerates, both fds stay −1 and every `sceHmd2Open` returns `0x8a720007` (the `0x8008bc68` ioctl on fd −1). Calling `+0x2b140` again with the headset connected opens them (fds 31/32); then Initialize = 0 and Open = handle `0xe020000` | 2026-11-30 probe, pid 868 |
| With FG running the game has a **253 MiB** free direct-memory block (`sceKernelAvailableDirectMemorySize`), versus 1 MB without FG. HLA's own `direct_alloc` fits the VR buffers without touching FG's pool | 2026-11-30 probe |
| Reprojection sizes: work 1 MiB, display 96 MiB (`ReprojectionQuery{Buffer,DisplayBuffer}SizeAlign`) | 2026-11-30 probe |
| **Only one sysmodule call works per process through ps5debug `PROC_CALL`.** The first `sceSysmoduleLoadModule` returns 0 (Hmd2 with FG, or VrTracker2 without FG); every later sysmodule call, even `IsLoaded`, returns `0x805a10ff`. It is a probe artifact, not memory: VrTracker2 loads alone without FG (base `0x801bc8000`), and free flexible memory is 2 MiB both with and without FG, unchanged by the load. The 2026-11-29 in-game thread loaded both | 2026-11-30 probes, pids 868 and 887 |
| VrTracker2 `QueryMemory({0x20,0})` → 32 MiB, align 64 KiB | 2026-11-30 probe, pid 887 |
| `sceHmd2Initialize` = 0, `GetFieldOfView` = 0 (tangents 1.84 / 0.95 / 1.33 / 1.33), `sceHmd2Open` works with the logged-in user `0x10d57d6e` only | 2026-11-29 |
| The VR runtime needs ~153 MB of GPU memory: tracker work 32 MB + reprojection work 1 MB + reprojection display 96 MB + eye buffers 24 MB. In-game, the largest free direct-memory block was 1 MB | 2026-11-29 |
| **FG's own GPU pool has room:** 1254 MiB at `0x20a000000`, type 12, mapped `0x33` (CPU+GPU RW), the same recipe the VR runtime uses. The driver has used **714 MiB**, leaving **~540 MiB** | ps5debug read of the driver's pool state at `module + 0x1d410d8` (`base, bytes, used`), 2026-11-30, FG running |
| The full present recipe (layer type `0x10` on VideoOut bus 32, per-frame BeginFrame → SetParam → SubmitFlip) with every 13.60 export offset | ported from HLA-PSVR2 (GPL-3.0) into `gta6-dump/vr/vrpresent.c` |

## 3. Where the VR code runs

Inside the FG module, as a new `vr.inc` next to `mvfg.inc`:
- The module already runs on its own threads in the game's process.
- It has a Vulkan device whose memory comes from the pool above.
- It sees every real frame at the flip, with the game's depth and motion vectors snapshotted (MVFG-DESIGN.md §3).

```mermaid
flowchart LR
  G[game frame k + depth + motion] -->|snapshot at flip| R[FG ring]
  R --> S["per eye: scatter with motion·t + disparity(depth)"]
  S --> V[resolve per eye → side-by-side eye texture]
  V --> P[VR present thread: BeginFrame → SetParam → SubmitFlip on bus 32]
  P --> H[Hmd2 reprojection → headset]
```

- **Memory:** the VR runtime's 129 MiB come from `sceKernelAllocateDirectMemory`/`MapDirectMemory`, as in HLA: with FG
  running the game leaves 253 MiB free (§2), so FG's pool is not touched. Eye textures (step 2) can come from the
  pool through the driver's bump allocator.
- **Initialisation order:** the module's AGC/Vulkan init comes first. Then Hmd2 init/open, tracker and
  reprojection init (HLA's "hosted mode": after the host's AGC init), EnableVrMode, VideoOut bus 32, and waiting
  for VR-port vblanks before the first flip. Hmd2's queue wedges otherwise.
- **Headset arriving late:** if `sceHmd2Open` returns `0x8a720007` and Hmd2's cmd fd (`+0xb803c`) is −1, call
  Hmd2's device start (`+0x2b140`) again, then retry Open. This is what step 0 did; it means the headset can be
  switched on after the game starts.
- **The VR-app bit:**
  - Hmd2 needs attribute3 `0x400` in the game's app info. It comes from `/system_data/priv/mms/appinfo.db` at launch,
    so the database edit is the fix. A database refresh undoes it: it was gone on 2026-12-06 (after a kstuff
    reinstall) and was redone the same way (3 bytes, through the file-probe payload).
  - Setting it in the running game's kernel record does not work. The sysctl that `gta6-dump/inspector/appinfo.c`
    uses returned 0 but left the record unchanged (console 2026-12-06). The loader now only reads the record at
    launch and logs whether Hmd2 will accept the game. tgovr has nothing to do with it.
- **The functions:**
  - Hmd2 / VrTracker2 by module base + 13.60 offset, after a rodata anchor check, as in HLA.
  - The base: `sceSysmoduleGetModuleHandleInternal(id)` → `sceKernelGetModuleInfo(handle)`, lowest segment. HLA's
    `sceKernelGetModuleList` sees only the title's own modules here (eboot.bin, libc.prx, one NP prx), and
    `sceKernelVirtualQuery`'s find-next skips the system libraries (from `0x800000000` it jumps to `0x1000000000`).
  - `sceSysmoduleLoadModule`, the user-service call and the rest as module imports.
- **The TV:**
  - The game keeps flipping bus 0, so the TV shows its own 40 fps picture at no cost.
  - In VR mode FG's 4K output for the TV is switched off; the GPU time goes to the eyes instead.

## 4. Stereo from depth

The game renders one camera. Each eye is that picture with every pixel moved sideways by its disparity:

- depth `z` in metres = `0.05 / d` (reversed-Z, MVFG-DESIGN.md §2);
- focal length in render pixels `f = (rw / 2) / tan(hfov / 2)` (hfov from the game's FOV; §7);
- disparity `δ(x) = f · b / z(x)` for an eye baseline `b` (63 mm × a world-scale setting, start at 1.0);
- left eye at `x + δ/2`, right eye at `x − δ/2` (parallel cameras: infinity at zero disparity, as VR expects).

**It is the warp FG already does.** MVFG's scatter (passes 2–3) moves each pixel of frame k to time t by
`(1−t)·m(x)`, nearest depth winning (`atomicMax` on reversed-Z). For an eye, the target becomes
`x + (1−t)·m(x) ± δ(x)/2`: one scatter per eye, with motion and parallax in one step.

What FG built for its frames then applies to the eyes too:
- the depth test decides what's in front;
- the hole pyramid fills the background that parallax uncovers;
- the resolve takes colour from whichever real frame shows it.

Every generated frame becomes a stereo pair at no extra design cost.

**HUD:**
- The display buffer has the HUD burnt in, and the HUD has no depth of its own; it would take the scene's
  disparity and tear.
- PR #27's dynamic HUD boxes already find the minimap, compass and prompts. Inside a box, disparity is zero
  (screen depth).
- Text over the world, as built (c111y / c111z, menu VR picture > UI in front): where the game's UI layer covers
  the picture, or lies within 16 4K px of it, the mark pass gives the texel the largest disparity along the
  baseline that could reach it within the cap - the nearest surface that could slide over the text. The prompt
  moves as one piece in front of the edges and of the holes filled beside them. Covering only the strokes was not
  enough: the gaps between letters stayed at the background's depth, and their holes' mirror / blur fill hid the
  text (owner 2026-12-06). The crosshair at the very middle keeps its target's depth. A fixed small disparity was
  not tried: a prompt over a near object would sit behind it.

**Eye resolution:** 2 × 1280×1440 to start (the render width split, so no upscale in x). Raise it once the cost
is known.

## 5. FG's extra frames in VR (the performance question)

Yes, and they are what makes it comfortable.

- The PSVR2 runs at 90 Hz (`EnableVrMode(0x2000c)`; `/data/ps5-fg-vr-hz` = 120 for `0x2000f`), and while it shows
  the game the flip hook's limiter holds GTA to a third of that: 30 fps (`/data/ps5-fg-vr-fps` overrides).
- **Hmd2's reprojection on its own** re-shows the last frame turned to the newest head pose. That covers head
  rotation, but anything moving in the world (cars, the game camera following the stick) jumps at 30.
- **FG frames on top** make the world's motion 90 too: each game frame becomes 2 generated pairs and the real pair,
  one per refresh.
- Reprojection then only corrects the head turn since each frame was made.

**GPU headroom is what keeps it smooth (console 2026-12-01).** Hmd2's reprojection runs on the GPU too. With GTA
uncapped and GPU-bound (33–38 fps) the VR port counted only 67–81 vblanks a second: refreshes the headset missed,
each a hitch, worst with head movement. At a 40 fps cap it counted 90; held to 30 at 90 Hz it counts 90 with no
holds, drops or stale frames. VI-Patch's "PS5 preset on PS5 Pro with PSSR" (with "PSSR off", the base PS5's path
through the same fallback upscaler) and 1080p/720p are in the console's patch XML for more headroom; its TAA preset
rewires the upscaler mvfg reads and is left out. Not yet measured: the eye pairs' own GPU time per block.

## 6. Steps, each with its check

**0. Probes, no new code: done 2026-11-30** (ps5debug `CMD_PROC_CALL` / read / write on pid 868 with FG, then pid
887 without; results in §2):
1. `sceHmd2Initialize` → 0: the VR-app bit is still set;
2. Hmd2 loads, Initialize, Open(user) → handle `0xe020000`, but only after re-running the device start. VrTracker2
   loads on its own; through `PROC_CALL` only the first sysmodule load per process works;
3. tracker 32 MiB + reprojection 1 + 96 MiB + eyes ≈ 153 MiB, against 253 MiB of free direct memory.

Hmd2 stayed loaded in pid 868 (closed and terminated); VrTracker2 stayed loaded in pid 887.

**1. A flat picture in both eyes. Done; displayed since Gate B was opened (2026-12-01).** The history below records
what was tried before the opening.
- `vr.inc`, idle until the file `/data/ps5-fg-vr` exists (its content: the window's half-width tangent, live; empty
  = 1.1, 95° wide; `/data/ps5-fg-vr-swaprb` swaps red/blue). Log `/data/ps5-vr.txt`.
- **Zero copy:** the VR buffers are FG's own 4 TV buffers. Each one is registered on bus 32 as a type-`0x10` layer
  whose two eye descriptors are the same tiled T# (ps5vk's words for a 64KB_R_X RGBA8 colour image:
  `0x91b00000 | 0xfac` in word 3). The present thread notes which buffer the TV just got (`vr_shown`), and the VR
  thread flips that one every VR frame. Render pose identity, tangents `{t, t, t·9/16, t·9/16}` for both eyes.
- Log: init → open → tracker (32 MiB) → reprojection (1 + 96 MiB) → bus 32 → VR-port vblanks after 20 ms; 24,000
  frames at ~119.5 Hz with no BeginFrame failures, queue-full waits or failed submits.
- **What the headset showed was Cinematic Mode, not this output.** Proof: shrinking the window to 0.3 (33°) live
  changed nothing, and the PS menu opened inside the same screen. The earlier "1.4 looked no bigger" was the same thing.
- **Gate B, the VR display layout.** `EnableVrMode` (`+0x21f00` → `+0x16120`) calls `sceVideoOutGetPipelineStatus`,
  then `sceVideoOutConfigureLayout(2 | is120, 0, 0, 0)`. That goes through libSceVideoOut `+0x17380` →
  libSceAvSetting `+0x7200` (`(id 0, is90)`, an IPC to the AV-settings service), which answers `0x802a000b`.
  VideoOut maps that to `0x80290019`. Hmd2 returns before entering VR mode, so `DisableVrMode` later answers
  `0x8a72001b`.
  - VideoOut's own gate passes: its param.json flag (`+0x358d4` = 0x400, the VR-app bit) is set. When that flag is
    0, the error is `0x8029001e` "Param.json blocked output configuration".
  - Layout ids at the AV service: 1 = normal (`DisableVrMode` sends it), 0 = VR. `ConfigureLayout` 0x80–0x83 map to
    ids 2/0x81/0x80/3.
  - **`ConfigureLayout(3)` by `PROC_CALL` succeeded once** (rc 0; the headset went black: VR layout on, Hmd2 not in
    VR mode). Every later try fails, from our VR thread and by hand, after `ConfigureLayout(1)`, with the headset on
    or off. Not yet known what differed.
  - The service is `SceSysAvControl.elf` (pid 53); `0x802a000b` is decoded in its handler (`+0x5b2e0` switch,
    internal status `0x800b` → public `0x802a000b`). The Cinematic compositor is `SceSysAvControl` + `AgcCompositor.elf`
    (57) + `SceVideoCore2K` (77); there is NO separate cinematic app to stop, and those are core system processes.
  - **Root cause: the Shell launched GTA as a flat title and put the headset in Cinematic Mode, which owns the VR
    panel.** Sony's docs confirm Cinematic Mode is exclusive to non-VR content; VR Mode starts only for VR titles
    (and needs a play area). So a Shell-launched flat game cannot grab the panel at runtime — by design.
  - **Tried and FAILED (2026-11-30): the `appinfo.db` VR attributes do not flip the Shell.** The PSVR2-app bit
    `ATTRIBUTE3 0x400` ("PSVR2 supported") is already set — that is the persistent Gate A edit (`ps-patch-system`
    `gta6-dump/vr/HANDOFF.md`). Adding `0x800` ("PSVR2 required", both bits = a VR-required title per andshrew's
    attribute map) → `0x0a400c50`, relaunched: GTA still booted flat/Cinematic, `EnableVrMode` still `0x80290019`.
    Reverted to `0x0a400450`. tbl_appinfo has no other VR key. So the Shell's cinematic-vs-VR decision reads a
    different source (package param.json / content type / SceShellUI logic), not the mms appinfo.db attributes.
    (Caution: raw byte-patching appinfo.db races mms's launch-time writes and broke an index once; repair by local
    `REINDEX`+UPDATE then full-file overwrite at ≤1023-byte WRITEs, bump the change counter at offset 0x18/0x5c.)
  - **C1 (2026-11-30): RE'd the owners and probed the gate dynamically. Conclusion: a system wall, no reachable lever.**
    - No system process holds Hmd2's VR-mode flag (`instance = HB+0xc0440`, flag `+0x308b` = 0 in SceSysCore/
      AgcCompositor/SceShellCore/SceShellUI/SceVrTrackerDaemon). So Cinematic Mode drives the panel **below** the
      libSceHmd2 API; "who owns VR" is not a Hmd2 instance we can contend for. The refuser is `SceSysAvControl.elf`
      (53); processes that load Hmd2+VideoOut+reprojection: 55, 57, 58, 59, 73.
    - Probed `EnableVrMode`/`ConfigureLayout` live in GTA via ps5debug `CMD_PROC_CALL` (0xBDAA0006). It succeeds
      only RARELY and unreproducibly (twice across two sessions); normally `0x80290019`. The rare success never
      latched VR mode (`+0x308b` stayed 0, `DisableVrMode` → `0x8a72001b` "not in VR"), and a bare `ConfigureLayout(3)`
      success earlier gave a BLACK panel (compositor not pointed at our buffers). Re-opening our bus-32 port or
      `ConfigureLayout(1)` does NOT re-arm the success. So there is no clean one-shot or state var to flip: a flat,
      Shell-launched retail title cannot claim the VR panel, and even the rare grant does not composite our frames.
  - Remaining (not done, low payoff): patch SceSysAvControl's layout gate (core system process, high risk; and the
    black-panel result implies it still would not display our buffers), or get the Shell to launch GTA as a genuine
    VR title (not driven by editable metadata — see above). (Superseded: "Gate B opened" below.)
  - **Ghost-VR (theghostonline, GPL-3.0, same author as HLA-PSVR2) cross-check (2026-12-01).** It runs PS4 PSVR,
    PC VR and flat games in PSVR2 on a jailbroken PS5, so it solved the panel problem — but only for VR-classified
    hosts. Its PS4 path (`ps4/agent/vr2.c`, `ps5compat.c`) injects into the game like us and:
    - `ps5compat_allow_vr_layout()` sets libSceVideoOut `+0x358d4 = 1` (the "attribute3 0x400 lets the app change the
      output layout" cache). Confirms our `+0x358d4` reading. GTA already has `0x400` there (from the Gate A
      appinfo.db edit), so this is already satisfied for GTA.
    - Overrides on VideoOut: `sceKernelIsPs4Process`→PS5, `get_authinfo`→set capability bit 62 (PS5 pixel formats /
      native output bus 0x200). These are PS4→PS5 shims; GTA is already a PS5 process, so they are no-ops for it.
    - Override on Hmd2: `sceSystemServiceGetStatus` clears status byte 5, because "with the headset in VR mode the
      system reports the title as background, and **Hmd2 then shows black**." This is exactly our black-panel result.
    - `vr_mode_on()` **retries `EnableVrMode` up to 30× (2 s apart) after `wait_headset_ready()`**, then opens bus 32.
    - Tested the applicable parts live on GTA (set `+0x358d4=1`, bus-32 closed, 16× retry, Ghost-VR order):
      `EnableVrMode` still `0x80290019` every time. So Ghost-VR's recipe does NOT lift GTA's refusal — because its
      hosts (VR PS4 games, or its own homebrew app PPSA99480 installed via ShadowMount+) are **VR-classified at
      launch**, which lets the system allow their `EnableVrMode`. A VR PS4 game even toggles VR↔cinematic per scene.
    - **Takeaway:** the gate is the title's VR classification at launch (signed package / homebrew metadata), not any
      in-process patch. GTA, a retail flat PS5 title, cannot be reclassified by editable metadata. Confirms "parked".
- **Gate B opened (2026-12-01): the loader patches `SceSysAvControl.elf` in memory** (`native/one/ps5fg.c`,
  `av_gate_service`). The layout state test at `0x4173fa` becomes a jump to the "set 2port request" branch that
  returns 0, plus Ghost-VR's two 13.60 sites for this service (`0x41739b` the PS VR1 flag gate, `0x431ed8`
  checkVideoModeForChangeOutput). The module asks through `/data/ps5-fg-vr-av` ("1") and reads
  `/data/ps5-fg-vr-av-ok`; nothing on disk changes. `EnableVrMode` then answers 0, `ConfigureOutput` 0, and the
  headset shows our output (the window's size follows the flag live).

**2. Stereo, head-locked, true size. Done 2026-12-01, console-verified** (depth right, eyes not swapped, no side
images at any head angle, scale feels true in first person).
- `vrstereo.comp` (backward disparity warp per eye, from mvfg's per-time depth) writes each frame's eye pair into
  one of 7 slots in turn (frame number mod 7) of one 288 MiB host-visible buffer, VR buffers 4..10, in mvfg's inline
  block; HUD boxes at zero disparity; baseline `/data/ps5-fg-vr-ipd` (mm, default 63, 0 = flat). Three passes per
  pair: mark where each depth texel lands (window space), warp, clear the marks.
- **Texture:** 4992×2160 linear RGBA8: a 384-column black band, the left eye's 1920 columns, a band, the right
  eye's, a band. Hmd2 ignores the sampler's address mode (HLA's `0x92` and a clamp-to-border word behaved alike) and
  reads past an eye's rectangle into the texture; without the bands, the other eye's picture showed at the side.
- **Head-locked:** each block reads the head pose (`sceVrTracker2GetResult`, `+0x2890`, about 25 ms ahead) and the
  shader turns each eye pixel's ray by `R_window^T · R_head` onto a room-fixed 16:9 window (black elsewhere). The
  pair is submitted with that head pose as its render pose, so Hmd2 corrects only the motion since. A render pose
  held fixed while the head turned made Hmd2 read far outside the eye images (side copies, the layer mirrored
  behind). GetResult's param must be 0x20 bytes (`{size, handle, 0, 0, time µs, 0}`): 0x18 answers `0x8a740006`.
- **The window** stays put until the head looks within 20° of its edge (at least 25° across, 15° up/down), then
  slides along.
- **True size:** flag content `auto` = half-width tangent `tan(vfov/2)·16/9`, live, from the upscaler input `+0x48`
  (FSR2's `cameraFovAngleVertical`, radians). First person reports 96.7° tall = 127° wide; the earlier fixed 95°
  window showed everything at 55% of its angular size at its true stereo distance, which read as a miniature world.
  A number in the flag still fixes the size. Aiming zoom shrinks an `auto` window (true size undoes the zoom).
- **Sharpening:** contrast-adaptive (CAS-style, the frame read at the eye pixel and 4 neighbours an eye pixel apart),
  `/data/ps5-fg-vr-sharp` 0 .. 1, default 1.0 (console 2026-12-05: 0.4 looked softer *and* shimmered more), live.
- **Frame times (`vr_plan_block`):** a cursor walks the 90 Hz grid in content time (the worker's flip times); each
  grid point inside a game frame is a frame generated at that t, at most 3 (mvfg's round makes 2, a second round the
  third, `mvfg_record_extra`). A game frame a whole number of refreshes long (within 3%: the 30 fps hold) locks the
  grid onto the real frames: 1/3, 2/3 generated, then the real one. The upscaler input's `+0x38` is the game's own
  frame time in ms (FSR2's `frameTimeDelta`); it strays 0.6 ms on average from the flip intervals.
- **Pacing:** the present thread queues each block's pairs; the VR thread begins one frame per refresh, 1 ms after
  the VR port's last vblank (its time, carried on by whole periods), and shows the oldest. Each queued entry carries
  its render pose. At most a frame of cushion stays: more for 30 blocks in a row drops the oldest. A slot is drawn
  over 7 frames later, in the block three after at the earliest, so a queued pair is never overwritten before it
  shows. Mistakes on the way (console 2026-12-01): period − 300 µs pacing began 1.35% too many frames (HLA saw the
  same); following the vblank *count* (HLA's cure) fed back and filled the queue; 6 slots by (output set, kind) and a
  per-slot pose let a later block draw over queued pairs ("rubberbanding") and gave them the wrong head pose.
- **Eye image size:** `/data/ps5-fg-vr-eye-scale` 1.0 .. 1.5 (default 1.25), read at module init: eye images
  round(1920·s) × round(2160·s) (multiples of 32 / 8), guard bands round(384·s); the source frame, TV buffers and
  VideoOut attribute stay 3840×2160, and Hmd2 accepts layer textures wider than the attribute (6336 at 1.25). The pass
  gets the geometry as one packed push word (the push block is at ps5vk's 128-byte limit); the largest disparity
  (`-vr-cap`) is in scale-1 eye pixels, scaled with the eye. A failed allocation steps the scale down by 0.05 (to
  1.0). Results: 1.15 and 1.25 each "clearly sharper"; over 85 min at 1.15 our block +0.2 ms and no more Hmd2
  catch-ups; 1.25 = 2400×2704, 457 MiB. 1.4 (573 MiB) failed to allocate and the step-down landed on 1.35
  (2592×2920, 523 MiB, texture 6720 wide): "sharper" than 1.25, 0 catch-ups and our block 5.9 ms over 219 s. The
  direct-memory block the walk sees showed 252 MiB free before and after the buffer at every scale: the eye buffer
  comes from elsewhere, with a ceiling between 523 and 573 MiB. ~1.4 would match the 4K source's own density at
  first-person FOV (960 px per tangent unit); beyond that adds nothing.
- **10-bit eye layers** (default; `/data/ps5-fg-vr-8bit` opts out, read when the output starts): T# FORMAT 50
  (2_10_10_10_UNORM) and the pass packs R | G<<10 | B<<20 | 3<<30; guard bands are `0xc0000000`, black in both
  formats. Hmd2 takes the T# only with `RegisterBuffers2` (the per-frame SetParam layer has none): a live rewrite of
  the registered T# was ignored and the 10-bit words showed as 8-bit ("rainbow"). Registered from the start: same
  colours, smoother gradients.
- **No PQ through Hmd2, and Sony's own PS VR2 HDR is not PQ either.** Hmd2's compositor (shader at Hmd2 `+0x9cf00`)
  ends in the sRGB OETF into a hard-coded 4000×2040 2:10:10:10 UNORM panel buffer (`0x8100090022000000` at
  `+0x18e47`), no PQ constants anywhere in the module; EnableVrMode takes only `0x2000c`/`0x2000f`; the layer has no
  colour-space field. An earlier note here read that as "HDR is not possible": wrong. Horizon Call of the Mountain's
  eboot (PPSA05666, 2026-12-07) carries Sony's Unreal plugin, whose headset output device is `ACES 1000 nit 2.2 Gamma
  (PS5 HMD2, HDR)` with `r.HDRHMD2.BT1886MinBlack` and `r.HDRHMD2.SaturationOffset`: a first-party game tone-maps
  for a 1000-nit range and sends it as 10-bit gamma. It drives the headset with the same `sceHmd2Reprojection*` calls
  as we do (plus `libSceHmd2ReprojectionPositional`). Nothing public shows PQ on the headset link (Sony: an "HDR
  video format", no HDR on the PC adapter). So for us HDR is the eye pass's tone map, not a mode to unlock.
  The white: GTA sets its picture's brightness by its own Paper White (UI white ~95 to ~1030 nits across the
  slider), not by the console's calibration, so a fixed `-vr-white` (200) suited one setting at best. Tester A/B
  (2026-12-07, Paper White 30, Max Brightness 2000): 1000 was too dark and no better in the highlights (the panel's
  top code is the same peak either way), 400-500 beat 200. AUTO (`vr.inc vr_white_auto`) reads Paper White from the
  game's settings block and uses 1.65 × its UI white. Why, GTA's calibration problems (HDTVTest) and the
  measurements: [docs/hdr.md](docs/hdr.md).
- **The HDR frame read by the hardware (2026-12-08).** The eye pass unpacked the game's 2:10:10:10 words by hand (4
  fetches a bilinear sample, no Catmull-Rom). Now each pair reads its frame through a dummy view whose raw descriptor
  is ps5vk's own for that image with format word 50 (`lsfg_hdr.inc lh_words`, as LSFG's and FSR3's HDR paths),
  installed for the pair's dispatches only (`vr.inc vr_record_pair`, pc.phase bit 8); `ps5-fg-vr-hdr-hw-off` is the
  old path. Tester A/B, four 25 s runs standing still: warp 3.20 / 3.27 ms a block against 4.07 / 4.03, our block
  6.91 / 6.98 against 7.80 / 7.79, colours the same ([docs/hdr.md](docs/hdr.md)).
- **Dark scenes:** with GTA's SDR output (the worker logs `display buffers are 10-bit` only for HDR) the headset
  shows GTA's own picture, and dusk and interiors were "really hard to see". Raising GTA's own brightness setting was
  enough ("1.0 looks ok now"). `/data/ps5-fg-vr-gamma` (1 .. 2.5, default 1, live) lifts the headset alone: it
  raises the darks at the end of the pass (`pow(c, 1/g)`, black and white kept; pc.flags bits 8-15 = g − 1 in
  hundredths). GTA's HDR output is the other source: the pass tone-maps PQ to the panel's SDR with `-vr-white`, and
  PQ keeps finer steps in the darks than 8-bit SDR.
- **Lens-matched eye images (Hmd2's lookup tables; an earlier note here said Hmd2 had no foveation: wrong).** From
  Ghost-VR (`ps5xr/runtime/src/warp.h`, `psvr2.c` `warp_layer`): the registered layer's `+0x44` (fsrEn, libSceHmd2's
  "Fsr1dLut") and per eye from `+0x48` (`0x60` apart) two 1D 32_FLOAT T#s, across then down, as Horizon Call of the
  Mountain fills them. For each panel pixel Hmd2 looks the eye's rectilinear position (0..1) up and samples the stored
  image there, so the pass stores the eyes spread over angle instead of tangent (`/data/ps5-fg-vr-warp`, default 1.3,
  0..1.5; whether Hmd2 gets the tables is read at output start, the strength live: the VR thread refills them by
  Newton steps). Same memory, same Hmd2 cost. Our GPU block went 5.9 → 7.1 ms with the Catmull-Rom read below.
  - Pixels per degree at 1.35x eyes, straight ahead → 60° to the temple: rectilinear 16.2 → 64.9; strength 1 a flat
    24.7; 1.3 29.0 → 20.5; 1.5 32.2 → 18.4; 2.0 32.2 → 12.8 at 40°. The panel shows ~22 straight ahead (Ghost-VR's
    measurement); GTA's 4K picture holds ~21 at the patched 84° on-foot FOV, its 1296p rendering ~12.6.
  - Console 2026-12-05: 1.0 "can't tell", **1.3 "sharper"** than rectilinear. Past 1.3 nothing is left to gain in
    the middle; the remaining limit is GTA's own detail. VI-Patch "First person FOV (VR 70)" (on foot 54° x1.296 =
    70° instead of 84°: the window 102° wide instead of 116°, GTA's 1296p ~16.2 px/degree straight ahead instead of
    ~12.6) was "clearly sharper", the smaller window "fine".
  - The frame is read through Catmull-Rom (9 bilinear taps) where an eye pixel spans up to 1.5 frame px, the mean of 4
    bilinear taps over the footprint where it spans more (the squeezed edges; one tap would shimmer). Bilinear,
    resampled again by Hmd2, softened the frame twice; `/data/ps5-fg-vr-bilinear` (live) brings it back.
  - Up to 5 layers per SetParam; gaze is readable (`sceHmd2GazeGetResult` `+0x35510`) but unused by Hmd2.

**3. Head tracking (optional).** Runs: `/data/ps5-fg-vr-head` (live) turns GTA's camera with the head.
- Find the game camera's rotation with a hardware watchpoint (ps5debug), then hook it to add the HMD's yaw/pitch
  (from VrTracker2) to the player's camera.
- Render pose = the head pose used for that frame, so reprojection only corrects the remaining latency.
- Check: turning your head turns the view 1:1, with no drift after a minute.
- **Judder in busy views (2026-12-02 .. 12-04).** The whole view doubled/strobed in head turns, only in busy scenes
  (the strip, the club); smooth when still or in calm scenes. It also doubled with head tracking off, and on a
  **frozen pair** (`/data/ps5-fg-vr-freeze`, live: the worker records no pairs, so Hmd2 re-shows the last one with
  its own pose every refresh): the fault was Hmd2's correction, not our frames.
  - Ruled out by measurement: the VR thread (prediction to flip ≤ 0.06 ms, woke ≤ 0.17 ms late), the pose tags
    (grabs: image shift matches the tag), an eye slot drawn over while Hmd2 may read it (0 of 5596), the CPU of
    Hmd2's thread (`SceHmd2Reprojection`, created in GTA's process with Initialize's `+0x10` priority and `+0x14`
    cores, 0x1f00) and of the tracker's two threads: all 13 cores changed nothing. Layer `+0x98` is validated (50:
    SetParam `0x8a720009`, no flips).
  - Decisive (frozen pair, quick turns): GTA running → strong doubling; GTA paused → none; GTA's camera at the
    sky → strong; **720p → none**. GTA's GPU load made Hmd2's correction (GPU work) finish late, and that refresh
    showed a correction for the wrong moment. Late flip takes (up to 12 ms) and catch-ups (BeginFrame handing out
    the previous frame's display slot) mark it.
  - **Fix:** `sceHmd2ReprojectionInitialize`'s `+0x30` = 7000 µs (`VR_REP_LEAD_US`; valid 2000..7000, 0 = HLA's
    3000; Hmd2 hands it to VideoOut with the headset's port, and BeginFrame's horizon grew by the same 4 ms: how
    early before each scan-out the correction starts) and GTA's frames due 7000 µs after a VR vblank
    (`VR_GAME_PHASE_US`; 6000..8000 best, 10000 twice the catch-up seconds). Frozen pair at 1296p: strong →
    slight. Normal play: catch-up seconds 2% at 1296p and 3% at 1440p with VI-Patch's PS5 preset off (39% with it
    on).
  - Left: slight doubling in quick turns; at 1440p GTA drops below 30 fps in heavy areas (about 1.2 refreshes a
    second without a new pair). Our block costs ~4.95 ms of GPU in busy views at 1296p (generator ~2.6 ms; the
    stereo passes share one disparity map per pair).
- **Picture quality and headroom (2026-12-05).**
  - *Edge shimmer on wires and twigs* stopped on a frozen pair and in flat (`-vr-ipd` 0): it was the stereo depth.
    The game's jittered raster misses lines thinner than a render texel some frames; with none of the steadying
    pass's 5 taps on the line there was no step to decide and the texel took the sky's depth while its (TAA) colour
    still showed the line. Steadying share 0.25 → 0.1 → 0.05 each calmed it (moving objects fine; default 0.05), and
    mvfg.comp PASS 1's history gained `.y`: the nearer depth a texel last showed, held through up to
    `/data/ps5-fg-vr-hold` frames (default 3) with nothing that near in its taps.
  - *Borders beside near objects* are disocclusions (each eye's side of a near object shows background the game
    never drew; width ∝ baseline: 45 mm narrowed them but the world looked wrong). The fill now mirrors the farther
    surface about the edge (`hole_d` = how far its hidden pixel lies behind the edge, +2 px past the anti-aliased
    edge): "less distracting" than the 4×4 blurred patch, which `/data/ps5-fg-vr-fill-blur` brings back.
  - *Softer with head tracking on:* GTA's TAA upscaler only converges while its camera holds still, and the head's
    tremor moves it a render pixel or two a frame. A dead zone in `vr_cam_hook` (the camera holds an orientation
    while the head stays within `/data/ps5-fg-vr-head-dead` degrees of it, dragged at the edge beyond, and the frame
    records the held pose) was "better" for sharpness, but in a first A/B the block GPU wait went 6.1 → 13.1 ms at
    1°. That A/B moved between scenes (heavy stretches also came with the zone off), so the cost is unproven; the
    default is off until a fixed-spot A/B.
  - *Heavy views:* facing a downtown glass tower, the block GPU wait (GTA's next frame + ours) went 7–12 → 32 ms and
    half the refreshes had no new frame; facing away, none. VI-Patch entries from HSgod's unlocker, each its own
    toggle: Low Volumetrics, No RT Shadows, Low BVH (5 min: catch-ups 2.8 → 0.7/s). HSgod's `pro_rt_half` (GI tier
    1 → 0 at its four readers; with PSSR off the settings struct at `*(*(0xe76f510)+8)` holds `+0xc6c` = 1) put
    shimmering squares over the whole picture (in flat too; gone with it off): removed. Patch state is checked in the
    game's memory with the read-only inspector (the 1296p site was found unpatched once: 2560×1440 renders).
  - *1440p (2026-12-05, FOV 70, lens matching 1.3):* "sharper" than 1296p, judder in heavy areas only. Against the
    same session at 1296p: Hmd2 catch-ups 0 → 1.31/s (any in 0.4% → 5.6% of seconds), GPU wait mean 6.1 → 6.8 ms
    but p99 7.9 → 16.4. Above 1440p our generator and stereo buffers (`FG_RW` × `FG_RH`, 2560×1440) would read
    only a corner of GTA's depth and motion (mvfg.inc clamps the size); GTA's own size is one constant (0.6667 at
    `0xa07b9ec`, read by the code at `0x066eadc0`).
  - *Window edges trailing the head:* an edge is where GTA's camera looked, its pose asked `VR_RENDER_AHEAD_US`
    (25 ms) ahead but shown later (GTA's frame, our block, the queue). Asking 50 ms ahead made the frames worse and
    felt laggier (prediction error turns GTA's camera); a fade to black over the last 3° (`/data/ps5-fg-vr-edge-fade`,
    live; 6° liked less) was liked.
  - *Flat arms and handlebars on a scooter:* not the vehicle FOV (the window follows GTA's FOV) but the disparity
    cap: at 64, everything nearer than ~0.7 m showed at one depth. 128 (now the default) gave them depth; at 160
    "128 seemed ok too".
  - *Stick turns smear (owner: "very obvious with right stick movement"; left stick too):* generated frames still
    interpolate a stick turn through the motion vectors, the halos head turns had before `vr_block_head`. Planned
    (StickTurnScout, not built): the camera hook already reads GTA's camera before turning it (rows right, forward,
    up at `rbp-0xe80`, world Z up): record that base orientation with each tagged frame, also with head tracking off
    (arm the hook whenever VR runs, skip the turn); give `g_fg_head` the whole turn (`C = base ⊗ rel`,
    `q_ab = conj(C_A) ⊗ C_B`; mvfg.comp unchanged); put each pair's share back exactly through `pc.rot`
    (`u_t = conj(rel_B) ⊗ s_ab^(t−1) ⊗ rel_B`, `s_ab = conj(base_A) ⊗ base_B`; no push room needed). Risks: the HUD
    then turns with the world between real frames, as with head turns; cuts need a jump threshold.
- **The club (2026-12-08): over budget with the headroom patches on.** Low Volumetrics, No RT Shadows, Low BVH and
  No Motion Blur were all in place (checked in the game's memory); 1296p, depth of field and lens flare were not. In
  the bad stretch (223 s) the game ran unlocked: 41 flips/s, GPU wait 28 ms, 42 Hmd2 catch-ups/s, while our block
  was 6.6 ms (7.3 ms in good seconds) - the game's own frame grew. Two zero-change cuts measured nothing (4 × 45 s
  alternating, ~760 stage samples each): lens tables in place of the per-pixel lens formulas, warp 2.94 vs 2.95 ms;
  the sharpening's neighbours from Catmull-Rom's taps (4 fetches fewer), 2.93 vs 2.94 ms. Both removed: the warp
  (3 pairs, ~49 Mpx written a block) is bound by neither arithmetic nor reads. Bilinear without sharpening while over
  budget (held 8 s) changed nothing either (40 flips/s with it): removed. Writing the 1296p patch's bytes live (60 s)
  softened the picture but left the timing as it was (40 flips/s, GPU wait 28.9 ms): the render targets keep their
  launch size. The 720p patch from launch: 91 flips/s, >= 85 in 97% of seconds, GPU wait 5.1 ms, no catch-ups, in the
  same place - the club is the game's GPU load at 1440p. At 720p the stereo pass read the depth as 2560x1440 (most of
  the picture flat, the stereo in a box at the top left): `pc.rw`/`rh` now take the block's live render size.
  The ladder in the club, each from launch, `40 FPS` off unless noted (flips/s median, share of seconds >= 85, GPU
  wait median, catch-ups/s): 720p 91, 97%, 5.1 ms, 0; 1080p 91, 96%, 6.3 ms, 0; 1296p 91, 98%, 7.0 ms (max 9.0), 0;
  1440p 54, 15%, 25 ms, 28; 1440p with `40 FPS` on 40, ~0%, 29 ms, 44. Not a slope but a cliff between 1296p and
  1440p: over budget, Hmd2's catch-ups add their own GPU work and hold it there. `40 FPS` (frame target 40, cap
  removed) made the bad state worse and, at our 30 fps, most likely ran the game at three-quarters speed (the owner:
  "felt sped up" once it was off). VR's setting: 1296p, `40 FPS` off.
- **Is the GPU the limit at 1296p? (2026-12-08, the club).** GTA's frame-time fields (decoded from Eizovoid's FPS
  counter patch: "GPU" f32 at `[*0x0E7F1F50 + 0x38]`, CPU f32 at `[*0x0EAB70A8 + 0x18]`, read with ps5debug) gave
  "GPU" 26.2-26.5 ms with and without the shadow/reflection cuts below - it is not the GPU's work. `vr_game_time` maps
  flip_hook's hand-in onto the GPU clock (the GPU clock runs -2312 ppm off 100 MHz against the CPU's, fitted; a fixed
  offset put the hand-in 45-55 ms late): the hand-in comes 26.4 ms after our block before ends (the "GPU" field's
  value: the slot less our ~7 ms), and our block starts 0.02-0.06 ms after it. The game sends its frame's GPU work in
  parts as it records it, and the GPU has finished it by the flip: at 1296p in the club the GPU waits for the game's
  CPU, not the reverse - there is GPU room, its size not measurable at the flip (a stamp in the game's own buffer at
  the upscaler, upstream #43's insertion, would split it). The `game:` line now logs how late our block starts after
  the hand-in, the sign of the GPU being the limit.
- **GPU cuts for VR (`patches/vr-headroom.xml` then, HSgod's sites; since 2026-12-11 built in, the VR patches, with
  1344p / 1368p as VR render resolutions):** shadow maps 1280, soft-shadow filter low and
  half-size reflections applied on the console 2026-12-08; their saving not measurable from the flip (above).
  - *1296p with the cuts (club):* 90-91 flips/s, 0 catch-ups; our block 0.33-0.70 ms (mean) after the hand-in,
    over 0.5 ms in 8-14 of 30 frames (0.02-0.06 ms outside the club). Little room left.
  - *1368p with the cuts (2026-12-08, `Render 1368p (VR)`, 2432x1368 targets confirmed in the loader's report; the
    PS Patch System's 1296p entry off, else it overwrites ours after our loader):* 500 s, mean 89.7 flips/s, but two
    busy stretches of ~50 s with catch-ups nearly every second (186 in 63 s) and our block up to 9.8 ms (mean) after
    the hand-in; calm scenes clean. Over budget: back to 1296p. 1344p (`Render 1344p (VR)`, +7.5% pixels against
    1368p's +11.4%) is untested.
- **The PS5 Pro look and draw distance (2026-12-10, the club, a Pro, 1296p and the cuts above):** the Pro preset's
  settings differ from the base preset's almost only in ray tracing (DirectionalShadowQuality 2 -> 0, RtDirectionalShadows
  and RtLocalShadows 0 -> 2, BvhQuality 2 -> 3, GI 1 -> 2, ...: settings block dumps with and without pro mode). Pro mode
  whole: the game's frame 15-17 ms late. RtDirectionalShadows alone at tier 2 (its six readers load 2): 12.6 ms late on
  average, 87 flips/s, up to 24 skipped; at tier 1 with draw distance 75% and eye scale 1.25: 3.3 ms, 90.7 flips/s (no
  Pro look: 0-6 ms). Both are built-in patches now (`rt-sun`, a Pro only and not with pro mode; `lod-75` / `lod-50`),
  the Game patches page's PS5 Pro look and Draw distance rows, off by default. VI-Patch's "No RT Shadows" does not
  touch RtDirectionalShadows or RtLocalShadows (it zeroes RtDynamicShadows and RtLODLightShadows), so with pro mode
  the Pro's ray-traced sun and local shadows stay on under it.
- **Foveation 20° vs 5° (2026-12-03, the club, c60, 1296p, eye scale 1.40, the VR patches; back-to-back ~1 min
  stretches in the same spot, recorded with `~/gta6-catalog/bench.py`):** 20°: 75.3 flips/s (min 26, 31 of 59 s under
  88), 11.9 catch-ups/s, GPU wait 18.1 ms; 5°: 90.2 flips/s (3 of 56 s under 88), 0.8 catch-ups/s, GPU wait 9.8 ms. Our
  block 6.79 vs 6.39 ms, warp 3.28 vs 2.87: ~0.4 ms of our own work moved the club off the cliff (above). The owner
  keeps 5°; it needs the eye tracking calibrated, else the sharp circle misses the gaze.
- **Foveation on by default, 10° (2026-12-04, c104).** Live steps on a Pro at PSSR 52 %, warp / our block: off 4.26 /
  6.92 ms, 5° 2.66 / 5.23, 10° 2.92 / 5.76, 15° 3.19 / 6.12, 20° 3.48 / 6.46. Off, head pans ran the game's frame into
  our block (39 times in 21 s vs once at 5°) and the owner saw hitches (`docs/vr-tests.md`). The default is 10° rather
  than 5° because an uncalibrated tracker can put the circle off the gaze; with no eyes seen it sits in the middle.
- **Eye pass work groups 32x2 instead of 8x8 (2026-12-08, live A/B, 3 rounds of 25 s):** warp 1.17 vs 1.12 ms a
  pair, block 7.16 vs 7.04 ms - no gain, removed. Coalescing the linear eye buffer's writes is not what bounds the warp.
- **Start-up (2026-12-08, `startup:` lines):** from module start, LSFG backend (its 76 pipelines) +6.9 s, LSFG's
  warm-up (the chain test) +6.4 s, 120 Hz bring-up and refresh measurement +2.0 s, our generators' pipelines +1.3 s,
  VR set-up +0.9 s, headset output +3.5 s: 21 s. The warm-up now runs only when LSFG is the generator at start.
- **Outside research (2026-12-08): what others do, ranked for us.** Sources: GTAVXR (LVL-VR, PC OpenXR, no licence:
  ideas only, no code), Ghost-VR (theghostonline.dev, GPL-3.0), HLA-PSVR2, upstream PRs #138/#141/#107/#123, LPZ
  (GPL-3.0). No PS5 project has a working async compute queue or solves stick-turn smear. HSgod's unlocker v1.30
  (2026-12-01, GPL-3.0) extrapolates (the latest frame warped +0.5 x its motion, one pass, a velocity guard) and submits
  its own command buffers through GTA's libSceAgcDriver GOT slot; testers report ghosting on every generated frame.
  - *Under load, step our own work down* (Ghost-VR `compose.c` 84-92): tried (bilinear, no sharpening), no effect
    with the game itself over budget; a lower eye scale is the remaining step (Ghost-VR measured +0.1-0.2 dB going
    from 1.3x to 1.6x the panel's density, for 1.5x the cost).
  - *Live render scale:* `0x066eadc0` (the 1296p site) is `TAA2U::Update()`; its bytes written live changed only the
    upscale, not the cost (above). A real switch would have to resize GTA's render targets.
  - *Overlay layer for HUD and menus* (Ghost-VR `vr2.c` 954-1004, 1318-1385): a second registered layer, entry
    `+0x00 = 0x10`, per frame `+0x04 = 1`, `+0x9c = 1` (head-locked, not reprojected); with #138's UI layer
    (`scene = (display - ui) / (1 - ui.a)`) the HUD could skip frame generation and stereo entirely.
  - *Menus and zoom as flat panels* (GTAVXR `frame_finish.inl`, `pause_anchor.h`, `scope_mode.h`): the pause
    frame on a room-fixed ~70° panel anchored at the yaw on entry (and no eye pairs while it shows); zoomed views on
    a fixed 60-80° mono panel instead of the shrinking true-size window.
  - *Snap turn* (GTAVXR `locomotion.h`: 30°, fire above 95/127, re-arm below 45/127, on foot only): through
    `menu_input`, tagged as a cut so it shows clean.
  - *5° reprojection margin* (Ghost-VR `compose.c` 53): past the eye image's edge Hmd2 draws black when it corrects
    a late pair; ours end exactly at the headset's tangents.
  - *Smaller:* the headset's IPD and worn sensor (`GetDeviceInformation` +0x2ab90, `info[21]`, `info[20]`), headset
    rumble (`sceHmd2SetVibration` +0x2ae00), gaze (`InternalGazeStart` +0x31b60, `GazeGetResult` +0x35510) for
    foveated filtering; half-rate 120 Hz (`SetRenderConfig` +0x22130, set at output start only).
  - *Not for us:* two real views (GTAVXR's engine path; at 30 fps the game cannot afford a second view), Hmd2's
    positional reprojection (layer depth fields unknown, red/black eyes in Ghost-VR's tries).

## 7. Risks and open questions

- **The game's real FOV:** resolved (step 2): the upscaler input's `+0x48` is the vertical field of view in radians
  (FSR2's layout: `+0x38` frame time in ms, `+0x40` near, `+0x44` far, `+0x48` FOV); 1.688 in first person, 0.57 /
  1.17 seen elsewhere.
- **Hmd2 + the game's own VideoOut:** VR mode alongside the game's bus-0 flips is how HLA hosts it, but untested
  with this game; it could change bus 0's timing (FG's pacing reads it).
- **Hmd2's queue** wedged in HLA when flipped before VR-port vblanks; the order in §3 follows HLA's fix.
- **Comfort:**
  - The game's camera moves on its own (car chase cams, cutscenes); in a fixed window that's fine.
  - With head tracking it can cause motion sickness; keep step 3 optional.
- **Disocclusion:** parallax uncovers less than camera motion at 40 fps (a few pixels at 63 mm except very near
  objects), but the player's own head and hands in first person sit very close; cap δ.
- **GPU budget at 40 fps** is the unknown the step 2 measurement answers. The fallback is no FG frames in VR:
  reprojection only, 40 stereo pairs/s, about a third of the cost.
- **Licence:** HLA-PSVR2's present path is GPL-3.0, the same as this project.
