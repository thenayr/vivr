# VIVR — Feature Highlights

**VR for VI: the game in the PlayStation VR2 headset, in stereo 3D, at 90 Hz — plus frame generation and a box of
extras for the TV.** VIVR is an unofficial mod for the game (PPSA38500, version 01.002.001) on a jailbroken PS5 Pro
or PS5 running firmware 13.60. It builds on the ps5-mvfg frame-generation project and adds PS VR2 output, head
tracking, a full in-game menu, built-in graphics patches, vehicle spawning and more. You need a jailbroken console on
13.60, an ELF loader, your own copy of the game, and — for the VR part — a PS VR2. The VR side is experimental and has
been tested on one console.

---

## Headline features

- **VR for VI in the PS VR2** — the game in stereo 3D, running at 90 Hz *(experimental)*.
- **Frame generation everywhere** — the headset gets a smooth 90 Hz from the game's 30 fps; on the TV it makes
  40 → 120 fps or 30 → 60 fps.
- **Head tracking and 6DoF** — turn your head to aim the camera, and lean, crouch or step to move it.
- **Eye-tracked foveated sharpening** — the PS VR2's gaze tracker keeps the centre sharp and saves GPU time.
- **First person, your way** — head-aimed shooting, comfort third-person for scripted moments, and a pile of
  fine-tuning options.
- **Fly like Superman** — a free-flight mode that moves you where you look *(experimental)*.
- **Spawn vehicles on demand** — helicopters, planes, cars and motorcycles, made right next to you.
- **Flight stick (HOTAS) support** — fly aircraft with a real stick, something the game itself does not offer.
- **Steering wheel support** — drive with a Logitech G29 (PS4 / PS5): wheel, pedals, rumble, a centring spring, and
  its buttons for the engine, radio stations, headlights, horn and more.
- **A neon in-game menu** — every setting on a pad, shown on the TV or floating in the headset.
- **Built-in graphics patches** — PSSR render scaling, draw distance, volumetrics and PS5 Pro ray tracing *(PS5 Pro)*.
- **Automatic launcher with a safety guard** — it decides VR or flat per launch, and after a launch that went wrong
  the next one runs without frame generation.
- **Your own game patches** — drop XML patches in a folder and switch them on in the menu; no PS Patch System edits
  needed.

---

## VR in the headset *(experimental; tested on one PS5 Pro)*

- **Stereo 3D from one rendered view.** Each frame becomes a left and right eye image built from the game's depth, so
  the world has real depth. The eye separation (3D strength) is adjustable (menu: VR 3D & head > 3D strength; FLAT
  puts the same flat picture in both eyes).
- **90 Hz in the headset.** The game is held at 30 fps and frame generation makes two frames between each pair, for a
  smooth 90 Hz whatever the TV's refresh. A 120 Hz headset mode exists (the game at 40 fps), but it goes over the GPU
  budget in busy places, so it is a switch file only, not in the menu.
- **Head tracking.** Turning your head turns the game's camera (menu: VR 3D & head > Head turns camera). The PS VR2's
  own reprojection keeps head turns smooth between frames.
- **6DoF.** With head tracking on, leaning, crouching and stepping move the game's camera as far as you move, from
  your last recentre (on by default; switch file `ps5-fg-vr-6dof-off`, no menu row; scale adjustable).
- **Recenter.** Make the way you face "straight ahead" with L1 + R1 + Triangle or by holding Options for 0.6 s; a
  short "View recentred" note shows in the headset.
- **Eye-tracked foveated sharpening.** The eye images are sharpened in a circle that follows where you look and made
  more cheaply outside it (no sharpening, softer filtering), saving GPU time; the game itself still renders the full
  picture. With no eyes tracked the circle sits in the middle, so it needs no calibration. On by
  default at 10° (menu: VR eyes > Foveation). In owner A/B tests foveation was smoother than off in 4 of 4
  pairs. Options: Off, 5°, 10°, 15°, 20°.
- **HUD handling.** The minimap and compass are held flat at screen depth. The minimap, bars, money, notifications
  and phone are also drawn again nearer the middle, where the lenses show them (menu: VR picture > HUD in view —
  OFF / NEAR / MID / EDGE).
- **First person.** A first-person toggle (R3 + D-pad right) with its own wide VR field of view; VR can switch you to
  first person once at the start automatically (menu: VR 3D & head > More head & ride > First-person start).
- **Aiming with your head.** Choose how aiming follows your head: AIM (shots follow your head), GUN (your head turns
  the game's own look, so the gun turns too), SMOOTH (the default, aim follows the head but the picture turns late for
  less lag), or OFF (head turns only the picture). There is a separate setting for third person (menu: VR aim >
  Aim follows head / Aim in 3rd person).
- **The aiming eye.** While you hold L2 in first person, one eye sees the picture as drawn so a gun's sights and red
  dots line up with the target, as when you aim with your dominant eye (menu: VR aim > Aiming eye — RIGHT /
  LEFT / BOTH).
- **Aim pull-back.** The camera eases back along the view while aiming so the gun sits naturally in front of you
  instead of at your face (menu: VR aim > Aim pull-back).
- **The phone in first person.** Taking the phone out no longer narrows your view or blinks the screen black, the
  phone stays in your hand as you lean, and the view eases back a little so the phone is not at your nose (menu: VR
  aim > Phone distance, OFF to 20 cm). While you lean with the phone out, nearby NPCs' hair can drift off their heads
  *(known)*.
- **Aiming without the tunnel.** Aiming down the sights keeps your view as it is instead of the game's narrow zoom; an
  optional zoom magnifies the picture in the same window (menu: VR aim > Aim zoom, its amount: VR aim > Aim field
  of view).
- **Scope view.** A scope's view can be shown flat and magnified in front of you; off by default (true size) (menu: VR aim >
  Scope view). Tried on the console and "fine for now."
- **Run direction.** With head-aim GUN, run where your body faces or where you look (menu: VR 3D & head > More head &
  ride > Run direction).
- **Comfort options.** Comfort third person shows scripted moments (entering vehicles, hijacks, fights, climbs) in
  third person and returns to first person when you are back in control. Tilt stereo can keep the 3D level when you
  tilt your head (menu: Tilt stereo). A camera head dead zone and an idle hold keep the view steady when you stand
  still.
- **Vehicles.** First-person eye height is raised on motorbikes, scooters and bicycles, where the game's camera sits low
  (menu: VR settings > Bike eye height). The view's minimum field of view can be widened for third person and cut
  scenes so they fill the headset (menu: VR 3D & head > Wide 3rd person).
- **Stick turns.** Choose how right-stick camera turns reach the generated frames: interpolated (FRAMEGEN), or turned
  exactly in first person (ROTATE / ROTATE ALL) so a stick turn no longer smears (menu: VR 3D & head > Stick turns).
  Turning with the right stick still smears more than turning your head.
- **Flight stick and fly mode in the headset.** The HOTAS and Fly like Superman (both below) work in VR.
- **Picture and brightness options.** The headset's own sharpening, a dark-area lift for the deep blacks (dusk,
  night), an HDR-white nit level, the screen size against the game's field of view, the nearest depth, gap filling
  (mirror or blur), an edge fade, lens matching and the eye-image resolution are all adjustable (menu: VR picture and
  VR 3D & head pages). Heat haze can be left on, off or automatic (menu: VR settings > Heat haze).

---

## Frame generation (TV and VR)

- **On the TV.** Motion-vector frame generation turns 40 fps into 120, using the game's own motion vectors and depth
  (like FSR 3 / DLSS frame generation). Alternative generators: AMD FidelityFX FSR 3.1 (sharp, native HDR), Lossless
  Scaling's generator (30 → 60, cleanest HUD and menus — needs your own `Lossless.dll`), and a HYBRID of FSR3's
  picture with LSFG's HUD (menu: Generator; Mode picks 40→120, 60→120, 30→60, unlocked or off).
- **In VR.** Frame generation runs in place of the TV generators (the eye images need its depth) and holds the game
  at 30 fps, placing two generated frames on the headset's 90 Hz grid for every real one.
- **Sharpening and colour.** FidelityFX RCAS sharpening and a vibrance/contrast pass apply to real and generated
  frames and skip the HUD (menu: Sharpness, Color & contrast).
- **HUD and scene handling.** A character guard keeps the player clean of ghosting (menu: Tuning > Character guard),
  a HUD mode keeps the minimap and prompts sharp (menu: Tuning > HUD), and scene changes can show the real frame or
  generate across them (menu: Tuning > Scene changes). LSFG has its own flow-scale cost control and an HDR mode
  *(LSFG in HDR is experimental, tested on a base PS5 only)*.
- **Overlay.** An on-screen overlay shows real and total fps, temperatures and clocks, and can turn on the game's own
  fps counter (menu: Game patches > Overlay).
- **Save your own preset** from the current settings (menu: Tuning > Save as preset).

---

## Graphics settings

- **VR presets** *(PS5 Pro).* PERFORMANCE (PSSR at 35 % of 4K on the PS5 preset), BALANCED (the default, PSSR 45 %),
  both with RT detail LOW, QUALITY (PSSR 52 % with the PS5 Pro's own graphics and ray tracing) or EXTREME (the same at
  PSSR 60 %, 2304×1296: the sharpest, for light places) — plus CUSTOM (menu:
  VR graphics > Preset).
- **Render resolution** *(PS5 Pro upscaler choice).* PSSR (PS5 Pro) at a chosen render scale — 35 %, 40 %, 45 %, 52 %
  or 60 % of 4K — or TAA, the game's own upscaler, at a chosen size (1440p down to 720p). PSSR 45 % is the PS5 Pro's
  default; a base PS5 defaults to 1116p with TAA (menu: VR graphics > Upscaler + Render resolution). On the TV,
  Graphics > Render resolution sets 1440p / 1296p / 1080p / 720p.
- **What the headset is fed** *(PS5 Pro with PSSR).* The game renders at the chosen scale (BALANCED: 1728×972) and
  PSSR upscales it to a 3840×2160 frame; the eye images are built from that 4K frame at up to 2688×3024 pixels per eye
  (menu: Eye resolution; with PSSR's memory in use the console fits about 2592×2920), laid out to match the lenses.
  The headset's own panels are 2000×2040 per eye, so the 4K picture is supersampled into them. The 3D depth comes
  from the render size.
- **PS5 Pro settings** *(PS5 Pro, with PSSR).* The PS5 Pro's own graphics tier (global illumination, ray-traced local
  shadows and more), ray-traced sun shadows (OFF / LOW ≈ 3 ms a frame / PRO ≈ 10 ms), and ray-tracing geometry
  detail (RT detail LOW / BASE / PRO, the BVH quality 0 / 2 / 3), global illumination and shadows (GI, Shadows
  BASE / PRO: the PS5's Medium, the Pro's High; Shadows PRO also a 4096 sun shadow map and the softest shadow filter,
  as ps5-mvfg #228) — all on the base preset, one at a time *(the
  Pro-settings patch combinations are untested on the console)* (menu: VR graphics > Pro settings).
- **PS5 Pro look** *(PS5 Pro).* Ray-traced sun shadows on the TV's base preset *(experimental)* (menu: Game patches >
  Graphics > PS5 Pro look).
- **Volumetrics.** Volumetric fog, clouds and light shafts at normal or low quality; low saves GPU time (menu: VR
  graphics > Volumetrics — AUTO is NORMAL on a Pro, LOW on a base PS5).
- **Draw distance.** Full, 75 % or 50 % — lower draws simpler far models for less CPU and GPU time (50 % shows
  pop-in) (menu: Graphics / VR graphics > Draw distance).
- **GPU headroom.** A set of cuts (RT shadows off, low BVH, smaller shadow maps, half-size reflections) for more
  headroom and a cleaner distant picture. AUTO puts them in, on a PS5 Pro too, except under the Pro graphics tier (QUALITY) (menu: VR graphics >
  GPU headroom); on a PS5 Pro with PSSR the BVH is RT detail's either way. Reset to defaults returns the VR graphics
  page to BALANCED.
- **What a base PS5 gets** *(untested on a base PS5).* The VR graphics page drops the Pro-only rows and shows Render
  resolution (TAA), Draw distance, Volumetrics (LOW by default), GPU headroom (in by default) and Reset; its VR
  render default is 1116p. HUD in view stays off on a base PS5 until its UI layer is located.

---

## Built-in game patches

Applied in memory to your own copy of the game, checked against the original bytes; the repository ships no game
files. At a VR launch a recommended set goes in automatically, and you keep your own choices.

- **First person** toggle with a wide VR field of view (credit ZiZc3).
- **Clear picture** — no vignette, no dark edges, no depth of field, no motion blur (credit ZiZc3; dark edges
  OverkillLabs3). Motion blur can also be reduced on the TV (menu: Game patches > Motion blur).
- **Exposure** — bright and dark scenes adjust in about 0.2 s instead of 1.5 s, and crouching no longer darkens the
  picture (credit nayr).
- **Prone** — stand still and double-tap Circle to lie down, again to get up (credit nayr).
- **Heat haze** control — keep the game's heat-wave distortion on, off, or automatic (credit nayr).
- **Volumetrics low** and the **GPU headroom** cuts (from HSgod's PS5 FPS unlocker).
- **Render-resolution and draw-distance** patches (ZiZc3 and HSgod).
- **Skip intro logos** — skips the startup logo movie, on by default (ZiZc3's patch; menu: Game patches > Skip intro
  logos, on the TV).
- **Script tick** — the hook that lets Fly like Superman run (on by default).

---

## Your own XML patches

- Drop patches in the PS Patch System's XML format into `/data/vivr/ps5-fg-patches/` and switch them on from the menu
  (Game patches > Your XML patches). No PS Patch System setup is needed.
- The page also lists the PS Patch System's own entries: ones switched on there show **ON — PS PATCH** (read-only,
  refreshed each time the menu opens), and the rest can be switched on here.
- Patches from other authors you add yourself are yours to install and are not part of this mod.

---

## The in-game menu and its controls

- **Open and close** by holding the touchpad for 0.6 s (no L1, so it does not draw your gun), or L1 + R1 + touchpad.
  In the headset it shows as a neon panel floating in front of you, with a green **VR** mark in its header.
- **Pages.** Main (VR headset, presets, generator, sharpness, tuning, game patches, spawn), Tuning, Game patches,
  Graphics, your XML patches, and — in VR — VR picture, VR 3D & head, VR eyes, VR aim, VR settings, VR graphics, Pro
  settings. In VR the main page becomes the VR rows; the TV-only frame-rate and generator rows are hidden *(the
  presets and Pro-settings rows in the headset were not yet confirmed on the console at the time of writing)*.
- **Recenter** — L1 + R1 + Triangle, or hold Options for 0.6 s.
- **A disclaimer** opens the menu the first time until you accept it (Cross on "I understand — continue"); the
  launcher also shows a notice until it is accepted.

---

## Spawning vehicles

- From the Spawn vehicles page, make **helicopters, planes, cars and motorcycles** right next to you, using the
  game's own spawner (a row each; Left / Right picks a model, Cross makes it). The models offered include Maverick,
  Buzzard, Cargobob and more (helicopters); Duster, Mallard, Shamal, Lazer and more (planes); Infernus, Cheetah,
  Emerus, Banshee and more (cars); Sanchez, Enduro and SFB1000 (motorcycles).
- The vehicle you made before stays when you make another. Best used in free roam — a vehicle spawned during a
  mission may break it, and a spawned vehicle can hang in the air until something touches it.

---

## Flight stick (HOTAS)

- A PS4 / PS5 flight stick (tested: Thrustmaster T.Flight Hotas 4, by USB) flies helicopters and planes — something
  the game itself does not support. The DualSense keeps working alongside it.
- In an aircraft: the stick is pitch and roll, the twist is yaw, the throttle lever is a plane's throttle or a
  helicopter's climb/descend, the rocker is a plane's brake, the trigger shoots, and the hat looks around. Pressing
  the stick down (L3) recenters the VR view, anywhere.
- When a stick is connected the menu shows **HOTAS DETECTED** with its product name. Outside an aircraft the flight
  stick does nothing else.

---

## Steering wheel (Logitech G29)

- A **Logitech G29** (PlayStation version, its switch on PS4, with its power brick) drives cars, bikes and boats.
  A G923 should work the same *(untested)*. The DualSense keeps working alongside it. The wheel and the flight stick
  work one at a time: the one whose PS button you pressed last is read. Every control is on one diagram:
  `docs/g29-controls.svg`.
- **Steering and pedals.** The wheel steers and the accelerator and brake pedals drive; each pedal calibrates itself
  (press it fully once). The steering range (360° lock to lock by default) and a dead zone that gets small turns past
  the game's own are adjustable.
- **Force feedback.** The game sends none, so the launcher drives the wheel itself: the game's controller rumble (road,
  crashes) as a buzz in the wheel, and a centring spring, each adjustable (menu: Peripherals; the red dial turns the
  rumble up and down). A change shows on the wheel's RPM lights.
- **The wheel's buttons**, for car controls a G29 has no button for:
  - **R2 button — engine off / on** with the game's own engine switch. With **Force push to start** (on by default) an
    engine you turned off stays off until you press R2 again; the gas can't restart it.
  - **Paddles — radio station** next / previous, directly, without the radio wheel; the headset shows the station's
    name.
  - **R3 — headlights**, the **dial's press — horn** (or nitrous), **+ / − — eye height** for this ride in first
    person, **D-pad up — recentre** the VR view.
  - ✕ handbrake, ○ lights / duck, □ door kick, △ get out, and the D-pad's turn signals and menus work as in the game.
  - **L3 — windows** all down / up *(unstable, off by default)*: the game crashed twice after a windows-down, cause
    not found (menu: Peripherals > Windows (unstable)).
- The headset shows each button's result (engine, radio station, windows, eye height).

---

## Fly like Superman *(experimental)*

- A free-flight mode (Spawn vehicles page, off at every start): the left stick flies where you look (look up to
  climb), the right stick turns you, R1 rises, L1 sinks, and a click of L3 toggles a 3× fast mode; let go and you
  hover.
- **ON** moves you through the game's physics (it collides and holds your height), plays the falling animation in the
  air, or the skydive pose when you carry a parachute. **NO CLIP** freezes you and moves you through walls and the
  ground.
- You cannot be hurt while flying and until you have landed after switching it off, though being hit, shot or run
  over still ragdolls you. Keeping the skydive pose near the ground and the flailing-limbs animation are still open.

---

## Automatic launcher and safety

- **The auto launcher** is sent once per console boot (or autoloaded). It stays resident and arms every game launch,
  deciding **VR or flat** from whether VR is switched on and a PS VR2 is on USB when the game starts.
- **Flat without the headset.** Without a PS VR2 connected the game launches flat (frame generation and the normal
  menu, the VR headset libraries left alone), so the system's "you need PlayStation VR2" screen stays away. VR
  patches and the VR render resolution only go in at a VR launch, and your own patch choices are left alone.
- **The bad-launch guard.** If a session loaded frame generation but ended before it ran properly, the launcher says
  so on screen and the next launch runs without it; the one after tries again.
- **It leaves the console clean.** Everything the mod keeps on the console lives in one folder (`/data/vivr/`); the
  first run moves an older install's files into it and touches nothing else. To uninstall, delete the folder. The PS
  VR2 output gate stays open until the next reboot (an earlier write-back on game exit caused crashes and has been
  fixed), and the PS VR2 room setup is backed up at each start.
- **Logs** record everything: the VR output and timing, the frame generator, frame-pacing anomalies, the loader's
  launch decision and patch list, the auto launcher, and the flight stick — each in its own file under `/data/vivr/`.

---

## Requirements and setup in brief

- A **PS5 on firmware 13.60** (the headset library's offsets are 13.60's — other firmware will not work). Tested on a
  **PS5 Pro**; a base PS5 is supported but untested.
- A **jailbreak with kstuff** and an ELF loader.
- The game at **version 01.002.001** with its own eboot.
- A **PS VR2**, connected and set up, for the VR part.
- Optional: your own `Lossless.dll` (Lossless Scaling 3.2.2.0), only for the LSFG generator on the TV. VR and the
  default generator need none — it is never included here.
- Setup: two files. Mark the game as a PS VR2 app once (`vr-enable.elf`), send the auto launcher
  (`ps5-vi-vr-auto.elf`), and start the game with the headset on: VR and head tracking are on by default.
  **For VR, turn the console's HDR off** — the headset can't show HDR, and HDR on costs the
  picture sharpness and GPU time. Leave the game's 40 FPS / 60 FPS and 120 Hz-forced patches off in VR.

---

## Status

- The VR part is **experimental and has been tested on one PS5 Pro.** Expect rough edges.
- **Experimental / open:** Fly like Superman (the fall state and skydive near the ground), the "keep Pro mode" and
  "PS5 Pro look" patches, the new Pro-settings patch combinations (untested on the console), comfort third person
  for aircraft (untested), and the steering wheel's windows on L3 (off by default: the game crashed twice after it).
- **Not yet confirmed on the console:** the base-PS5 experience as a whole, the presets and Pro-settings rows as seen
  in the headset, and the high-fall protection past a minute of flying.
- **Known rough edges:** busy places (the club, dense downtown) can go over the GPU budget at higher render scales
  and judder — lower the render resolution or draw distance; right-stick turns smear more than head turns; falling
  rain looks flat and large in the headset (a fix is planned); and some HUD elsewhere takes the scene's depth.

---

## Disclaimer

- **Unofficial.** VIVR is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by
  Rockstar Games, Take-Two Interactive, Sony Interactive Entertainment, or any of their subsidiaries or associated
  entities. All game titles, PlayStation, PS5 and PS VR2 are trademarks of their owners, and
  all rights to the game and its content belong to them. This mod ships no game files or assets: its patches are
  short byte changes, checked against the original bytes, made in memory to your own copy of the game.
- **At your own risk.** Running it needs a jailbroken console and patches the game while it runs. That can crash the
  game, corrupt saves, cause software or hardware faults, or affect your warranty or account. The software is
  provided "as is", without warranty of any kind (GPL-3.0). The authors and contributors are not responsible or
  liable for any damage, data loss or other consequence to anyone's console, saves or account from using it. You run
  it at your own risk, and you are responsible for following the laws and terms of service that apply to you.

---

## For tinkerers

Every setting is a file in `/data/vivr/` holding one value; the menu writes the same files. A few of the switches by
name: `ps5-fg-vr-off` (VR off), `ps5-fg-vr-head-off` (head tracking off), `ps5-fg-vr-head-aim` / `-head-aim-3p` (how aiming
follows the head), `ps5-fg-vr-6dof-off`, `ps5-fg-vr-ipd` (3D strength), `ps5-fg-vr-foveate` (foveation),
`ps5-fg-vr-gaze` (eye-tracking ring), `ps5-fg-vr-hud-off` / `-hud-pull` (HUD in view), `ps5-fg-vr-res` (VR render
resolution / PSSR scale), `ps5-fg-vr-pro-tier` / `-rt-sun` / `-bvh` (Pro settings, PS5 Pro), `ps5-fg-vr-bike-raise`,
`ps5-fg-vr-aim-eye` / `-aim-back` / `-aim-fov` / `ps5-fg-vr-scope`, `ps5-fg-vr-min-fov` (Wide 3rd person), `ps5-fg-vr-turn`
(Stick turns), `ps5-fg-vr-haze` (Heat haze), `ps5-fg-vr-hz` (headset refresh), `ps5-fg-patch-res-*` / `-lod-*`
(resolution and draw distance), `ps5-fg-hotas` / `-hotas-off` (flight stick), and `ps5-fg-wheel-*` (the steering
wheel: rumble, spring, dead zone, range, push to start, windows). Every setting is in [SETTINGS.md](SETTINGS.md).
