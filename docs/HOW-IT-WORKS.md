# How VIVR works: stereo, frame generation, reprojection and latency

A technical breakdown of how a frame gets from the game into the PS VR2, and what that means for smoothness and input
lag. The [README's FAQ](../README.md#faq) has the short answers.

Numbers marked *estimate* come from how the pipeline schedules frames (the code paths named), not from a measurement
of light leaving the headset. Nothing in VIVR measures motion-to-photon yet.

## The pipeline at a glance

```mermaid
flowchart LR
    G["Game renders one view<br/>30 fps: colour, depth,<br/>motion vectors"] --> F["Frame generation<br/>2 in-between frames<br/>per real frame"]
    F --> S["Stereo<br/>left + right eye images<br/>from depth"]
    S --> Q["VR queue<br/>90 Hz grid"]
    Q --> R["PS VR2 runtime<br/>reprojects to the<br/>latest head pose"]
    R --> D["Headset display"]
```

## Stereo from one rendered view

The game renders **once** per frame, from one camera. VIVR builds both eye images from that picture and the game's
own depth buffer: every pixel is shifted left or right by a disparity computed from its depth (near things shift
more). This is depth-based ("Z-buffer") stereo.

- **Cost:** no second render, so stereo is cheap. That GPU time goes to frame generation and the 90 Hz output.
- **Real depth:** the depth is the game's, not an estimate. 3D strength sets the eye separation (45–72 mm, or FLAT).
- **Gaps:** each eye should see a little behind the edges of near objects, but one camera never drew it. The Gaps
  setting fills those areas (BLUR, MIRROR from the nearby background, or a trial fill that softens the mirror: cone
  wide, cone XL, cone spiral, graded, mix), and Gap edges blends the gaps' ends into the picture beside them (HARD,
  SOFT, SOFTER). It shows most on close objects.
- **Things without depth:** effects that don't write depth (glass, smoke, particles, some reflections) sit at the depth
  of whatever is behind them *(how the method works; not checked case by case in this game)*.
- **One viewpoint:** reflections, specular highlights and shadows are identical in both eyes, so they look flatter than
  in a game that renders each eye.
- The HUD and prompts are handled separately ("UI in front", "HUD in view").

## Frame generation

The default generator, **MOTION**, comes from upstream [ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg). It is not
DLSS (NVIDIA-only; the PS5 has an AMD GPU) and not a console feature: the PS5 Pro's PSSR is an upscaler and makes no
frames. The payload loads a module into the running game that adds frame generation from outside.

- **Inputs:** each real frame's colour, the game's motion vectors (how far each pixel moved since the last frame) and
  depth — the same inputs DLSS and FSR 3 frame generation use.
- **Work:** GPU compute passes move pixels along their motion vectors to the in-between times, use depth to decide
  which surface is in front, and repair the edges of moving objects (plus the character guard and HUD handling).
- **VR timing:** the game is held at 30 fps and every real frame gets two generated frames, at ⅓ and ⅔ of the way from
  the previous real frame. The headset shows them at 90 Hz: generated ⅓, generated ⅔, then the real frame.
- **TV-only alternatives:** AMD FidelityFX FSR 3.1 frame generation, Lossless Scaling's LSFG (your own `Lossless.dll`)
  and HYBRID. VR uses MOTION.
- **The 120 Hz headset mode** (the game at 40 fps, `ps5-fg-vr-hz`) exists but goes over the GPU budget in busy places.

### Where the frames are made

The generator does not submit its own GPU work. Its commands for real frame *k* are copied **into the game's own
command buffer for frame k+1** and run on the GPU right after the game renders k+1 (`loop_label_inline.inc`, "the
chain inside the game's command stream"). That avoids a second GPU submission competing with the game, and the game
can never draw into a frame while it is being copied. The cost is latency: frame k's in-between frames can only be made
once frame k+1 has rendered.

## Reprojection

Every frame the PS VR2 shows passes through Sony's VR runtime last. Shortly before the display scans out, the runtime
reads your **newest** head orientation (predicted for when the image lights up) and **rotates the finished image** to
match it. VIVR gives the runtime each frame's render pose (the head pose it was drawn from) and asks for its longest
lead, **7 ms before scan-out** (`VR_REP_LEAD_US`, the runtime's maximum; 3 ms was too short).

- **Head rotation is not delayed by frame generation.** VIVR draws the generated frames from the real frame's head
  pose and leaves the turn to the runtime, so looking around responds at the headset's own rate. Interpolating head
  turns like other motion is available as an option (Head in generated frames, `ps5-fg-vr-head-raw`) but left off: it
  put halos round everything.
- **Fast turns** can briefly show the edge of the image: the rotated frame was drawn for where you were looking about
  60 ms earlier *(estimate, see below)*.
- **Position:** whether the runtime also corrects head *position* (leaning) late is not known. VIVR moves the game's
  camera for 6DoF, which reaches the headset at the game's pace.

### Why reprojection has a reputation for choppiness

"Reprojection" often means **frame-rate reprojection**: a game that misses the refresh rate has each frame shown two or
more times, re-rotated each time. Head turns stay smooth, but anything **moving in the scene** stands still for a few
refreshes and then jumps. Your eyes track it smoothly, so you see judder and double images. Rotating an image adds no
delay; the choppiness is the repeated content.

VIVR does not repeat frames: every 90 Hz refresh has new content from frame generation, and reprojection only corrects
your head. Without frame generation, each real frame would be shown three times: smooth head turns, a 30 Hz juddering
world. The test switch `ps5-fg-hidegens` shows exactly that (real frames only, live) for comparison.

## Latency

### Head rotation

About the runtime's lead time: the image is rotated from a head reading taken ~7 ms before it is shown. Frame
generation does not change this.

### Everything the game draws (movement, animation, stick and button actions)

From the moment the game finishes rendering real frame *k* *(estimate, from the schedule above)*:

| Step | Time |
|---|---|
| the game renders frame k+1, which carries frame k's generator work | ~33 ms (one frame at 30 fps) |
| the generator and the eye images run on the GPU | a few ms (the generator's scatter and pyramid passes: ~3.7 ms) |
| wait for the next 90 Hz refresh | 0–11 ms |
| generated ⅓ and ⅔ are shown first | 22 ms |
| **frame k fully on screen** | **~55–65 ms** |

The first in-between frame already shows a third of the motion toward frame k, about 22 ms before k itself, so smooth
movement starts arriving earlier than the full frame.

### Compared with the game on a TV *(estimate)*

Flat, a frame goes to the TV at its next refresh after rendering, then through the TV's own processing (roughly
10–20 ms in Game Mode, more outside it). In the headset there is no TV processing, but the frame-generation hold
above applies. So for controller actions VIVR adds very roughly **40–60 ms** over flat play on a fast TV, less on a slow
one, on top of the game's own input delay at 30 fps (upstream measured ~84–95 ms from a pad read to the GPU, base PS5,
flat, [ps5-mvfg #178](https://github.com/Swordpdf/ps5-mvfg/pull/178)).

### Measuring it

- **Inside the pipeline:** log, per real frame, the time from "the game rendered it" to "scanned out", with and without
  `ps5-fg-hidegens`. Not logged yet.
- **End to end:** film a controller press and the screen with a phone at 240 fps: flat (VIVR off), in the headset
  (through a lens), and in the headset with `ps5-fg-hidegens`. Count frames from the press to the first reaction over
  about ten presses each.
