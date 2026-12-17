<p align="center"><a href="https://buymeacoffee.com/thenayr"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy me a coffee" height="48"></a>&nbsp;&nbsp;<a href="https://discord.gg/VaUjGK9N9A"><img src="https://img.shields.io/badge/Discord-Join_the_server-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Discord: join the server" height="48"></a></p>
<p align="center"><img src="docs/vivr-logo.png" alt="VIVR" width="520"></p>
<p align="center">
  <a href="https://github.com/thenayr/vivr/releases/latest"><img src="https://img.shields.io/github/v/release/thenayr/vivr?include_prereleases&sort=semver&label=release&color=d63fb5" alt="Latest release"></a>
  <a href="#known-issues"><img src="https://img.shields.io/badge/status-experimental-e8590c" alt="Status: experimental"></a>
  <a href="#requirements"><img src="https://img.shields.io/badge/PS5_Pro-supported-2ea043" alt="PS5 Pro: supported"></a>
  <a href="#requirements"><img src="https://img.shields.io/badge/base_PS5-experimental-e8590c" alt="base PS5: experimental"></a>
</p>

# VIVR — VR for VI

**VR for VI puts the game in your PlayStation VR2 headset:** stereo 3D at 90 Hz, head tracking, eye-tracked
foveated sharpening and a full in-game menu, on a jailbroken PS5 Pro or PS5 running firmware 13.60. It also adds
frame generation on the TV, flight stick and steering wheel support, vehicle spawning and a set of built-in graphics
patches.

> **Experimental.** VIVR has been tested on one PS5 Pro. A base PS5 is supported but untested. Expect rough edges.

## Contents

- [What it is](#what-it-is)
- [Disclaimer](#disclaimer)
- [Requirements](#requirements)
- [Install](#install)
- [Controls](#controls)
- [Customization](#customization)
- [Tips for the best picture](#tips-for-the-best-picture)
- [FAQ](#faq)
- [Troubleshooting](#troubleshooting)
- [Known issues](#known-issues)
- [Logs](#logs)
- [Uninstall](#uninstall)
- [Building from source](#building-from-source)
- [Support](#support)
- [Credits and license](#credits-and-license)

## What it is

VIVR is a payload you send to a jailbroken PS5. It stays resident and, each time the game starts, decides whether to
launch it in VR (VR switched on and a PS VR2 connected) or flat on the TV.

**In the headset:**

- **90 Hz from 30 fps.** The game is held at 30 frames a second, and a motion-vector frame generator makes the two
  frames between each pair of real ones.
- **Stereo 3D.** Each frame becomes a left and a right eye image, built from the game's own depth. 3D strength,
  nearest depth and screen size are adjustable.
- **Head tracking and 6DoF.** Your head turns the game's camera; optionally leaning, crouching and stepping move it.
  The headset's own reprojection keeps head turns smooth between frames.
- **Eye-tracked foveated sharpening.** The eye images are sharpened in a circle that follows where you look; outside
  it they are made more cheaply (no sharpening, softer filtering), saving GPU time. The game itself still renders the
  full picture. With no eyes tracked the circle stays in the middle, so no calibration is needed.
- **First person built for VR.** A first-person toggle with a wide VR field of view, aiming that follows your head, a
  dominant aiming eye so sights line up, a magnified scope view, and comfort options for scripted moments.
- **The HUD where you can see it.** The minimap, bars, money, notifications and phone are drawn again nearer the
  middle of the view, and prompts and subtitles sit in front of the scene.
- **Graphics presets** (PS5 Pro): PSSR render scaling and the Pro's ray-traced settings, tuned for the headset's GPU
  budget.
- **The system's own PS VR2 library** (`libSceHmd2`) drives the headset, the way a VR title does.

**On the TV** (a flat launch): frame generation from 40 to 120 fps or 30 to 60 fps, with sharpening, colour and HUD
options, as in the upstream [ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg) project VIVR builds on.

**Both:** a neon in-game menu for every setting, vehicle spawning, Fly like Superman, a flight stick for aircraft,
a Logitech G29 steering wheel for everything else, and your own XML patches without the PS Patch System.

## Disclaimer

- **Unofficial.** VIVR is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Rockstar
  Games, Take-Two Interactive, Sony Interactive Entertainment, or any of their subsidiaries or associated entities.
  All game titles, PlayStation, PS5 and PS VR2 are trademarks of their owners, and all rights to the game and its
  content belong to them.
- **No game files.** This repository ships no game files or assets. Its patches are short byte changes, each checked
  against the original bytes, made in memory to your own copy of the game.
- **At your own risk.** VIVR needs a jailbroken console and patches the game while it runs. That can crash the game,
  corrupt saves, cause software or hardware faults, or affect your warranty or account. The software is provided "as
  is", without warranty of any kind (GPL-3.0, sections 15 and 16 of [LICENSE](LICENSE)). The authors and contributors
  are not responsible or liable for any damage, data loss or other consequence to anyone's console, saves or account
  from using it. You are responsible for following the laws and terms of service that apply to you.
- **Other patches.** Patches from other authors that you add yourself are yours to install and are not part of VIVR.
- **In the game.** The menu opens on a short version of this disclaimer until you accept it (Cross on "I understand -
  continue"). Delete `/data/vivr/ps5-fg-disclaimer-ok` to see it again.

## Requirements

- **A PS5 Pro or PS5 on firmware 13.60.** VR calls into the system's PS VR2 libraries at 13.60's addresses. On other
  firmware VIVR checks them, keeps VR off and says so in a notification.
- **A jailbreak with kstuff**, and an ELF loader (elfldr on port 9021, or a payload manager).
- **The game, version 01.002.001** (PPSA38500), with its own eboot.
- **A PS VR2**, connected by USB and set up, for VR.
- Optional: a PS4 / PS5 **flight stick** or a **Logitech G29** steering wheel.

## Install

You need two files from the release: `vr-enable.elf` and `ps5-vi-vr-auto.elf`. Everything VIVR keeps on the console
lives in `/data/vivr/`.

1. **Mark the game as a PS VR2 app (once).** With the game closed, send `vr-enable.elf` to your ELF loader. It sets
   the "PS VR2 supported" bit in the system's app database, backing the database up first to `/data/vivr/ps5-vi-vr/`.
   A notification says whether it worked. A system database refresh can undo the bit (it was lost once after a
   kstuff reinstall): a launch with the headset then stays on the TV with a notification, *no VR this time*; send
   `vr-enable.elf` again.
2. **Send `ps5-vi-vr-auto.elf`** once per console boot, or put it in your payload manager's autoload. It stays
   resident and arms every game launch. Nothing else needs copying: the menu writes the settings, and every setting
   has a default.
3. **Start the game with the headset on.** VR and head tracking are on by default. The headset switches to the game
   when you reach the game world; a few seconds later the menu opens by itself in the headset on the disclaimer
   (first launch only): accept it with Cross. Hold the touchpad for 0.6 s to open the menu again.

The game still launches flat whenever the PS VR2 is off or unplugged at launch, so you can play on the TV without
changing anything. To stay on the TV with the headset on, set **VR headset** OFF, the first row of the menu's main page
on the TV. An older install's `/data/ps5-fg-*` files are moved into `/data/vivr/` on the launcher's first run; nothing
else in `/data` is touched.

**With [ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg) also running** (e.g. both in the payload manager's autoload),
the two share the launches: with no PS VR2 connected (or VR headset OFF) the game starts with ps5-mvfg and its own
settings, and a notification says so; with the headset connected, VIVR pauses ps5-mvfg's waiting loader and starts the
game in VR, and lets ps5-mvfg go on once you unplug the headset with the game closed. VIVR shows up in the payload
manager as `ps5-vi-vr-auto.elf` and `ps5-vi-vr.elf`, ps5-mvfg as `auto-ps5-mvfg.elf` and `ps5-mvfg.elf`. To have VIVR
end ps5-mvfg instead and start every launch itself, create `/data/vivr/ps5-fg-mvfg-autokill`. Ending VIVR in the payload
manager while it has ps5-mvfg paused leaves ps5-mvfg paused: end ps5-mvfg as well and send it again.

## Controls

### DualSense

| Buttons | Does | Where |
|---|---|---|
| Hold the touchpad 0.6 s, or L1 + R1 + touchpad | Open / close the menu (a short tap still reaches the game: the map) | anywhere |
| L1 + R1 + △, or hold Options 0.6 s | Recentre the view: the way you face becomes straight ahead (a tap of Options still pauses) | VR |
| R3 + D-pad right | First / third person | in play |
| Double-tap ◯, standing still | Lie down prone / get up | on foot |

**In the menu:** D-pad up / down moves (hold to repeat), left / right changes a value, ✕ changes a value or opens a
page, ◯ goes back a page or closes the menu.

**Fly like Superman** (menu: Spawn vehicles > Fly like Superman): the left stick flies where you look (look up to
climb), the right stick turns you, R1 rises, L1 sinks, a click of L3 switches 3× speed on and off. Let go and you
hover.

### Flight stick

A PS4 / PS5 flight stick (tested: Thrustmaster T.Flight Hotas 4) flies helicopters and planes, which the game itself
does not support. Outside an aircraft it only recentres.

| Flight stick | Does |
|---|---|
| Stick | Pitch and roll (the left stick; the game's invert setting applies) |
| Twist | Yaw |
| Throttle lever | A plane's throttle (fully back is idle); a helicopter's climb / descend (the middle hovers) |
| Rocker | A plane's brake |
| Trigger | Shoot |
| Hat | Look around |
| Stick press (L3) | Recentre the VR view, anywhere |
| Other buttons | Passed on to the game |

### PS VR2 Sense controllers *(experimental, VR)*

In VR the Sense controllers play alongside the DualSense: their sticks, triggers and buttons reach the game as the
DualSense's would. Start the game with the DualSense (the game needs one to start), switch the Sense controllers on
whenever you like, and switch the DualSense off once you're playing if you want.

The Sense controllers have no D-pad, touchpad or PS button the game sees:

| Sense | Does |
|---|---|
| Hold both stick presses (L3 + R3) | The right stick is the D-pad while held. Let go quickly without tilting: a touchpad tap (the map). Hold 0.6 s: open / close the menu |
| Right stick left / right, on foot | Snap turn: 30° a push (let the stick back towards the middle before the next) |
| Either stick, menu open | Moves through the menu like the D-pad |
| Hold Options 0.6 s | Recentre the view (a tap still pauses) |

In vehicles, the menu and Fly like Superman, the right stick is the game's as usual. `ps5-fg-vr-snap` sets the
degrees a step (`0` turns smoothly instead). The controllers show in the headset as a ball with a pointer each, an
early marker for the hands to come (`ps5-fg-sense-hands-off` hides them); aiming with the controllers is not in yet.
`ps5-fg-sense-off` ignores the Sense controllers.

### Steering wheel (Logitech G29)

The PlayStation version of the G29, its switch on **PS4**, with its power brick (a G923 should work the same,
untested). It drives cars, bikes and boats; on foot it goes limp and only recentre and rumble strength work.

![Logitech G29 controls](docs/g29-controls.svg)

| Wheel | Does | Where |
|---|---|---|
| Wheel, accelerator, brake | Steer, accelerate, brake / reverse | in a vehicle |
| Clutch pedal, shifter, L2 button | Nothing | |
| ✕ / ○ / □ / △ | Handbrake / headlights (hold: duck) / door kick / get out | in a vehicle |
| D-pad left / right / down | Turn signals and the game's menus, as on the DualSense | in a vehicle |
| **D-pad up** | **Recentre the VR view** | anywhere |
| **R2 button** | **Engine off / on.** With Force push to start (default ON) an engine you turned off stays off until R2 again | in a vehicle |
| **Paddles** | **Radio station** next / previous, directly; the headset shows its name | in a vehicle, radio on |
| **R3** | **Headlights** | in a vehicle |
| **Red dial press** | **Horn** (nitrous in a car that has it) | in a vehicle |
| **Red dial turn** | **Rumble strength** up / down | anywhere |
| **+ / −** | **Eye height** for this ride, 2 cm a press (first person; not saved) | in a vehicle |
| **L3** | **Windows** all down / up. Off by default and unstable: the game crashed twice after a windows-down | in a vehicle |
| Options, PS | Pause, the console's | |

Each pedal calibrates itself: press it fully once after connecting. The game sends no force feedback, so VIVR drives
the wheel's rumble (from the game's controller haptics) and its centring spring itself. A change shows on the RPM
lights for 2 s. Rumble follows the game's DualSense vibration: if the DualSense stops vibrating (vibration intensity
off, low battery), the wheel stops too. Pushing the DualSense's left stick past about 30 % overrides the wheel's
steering.

Radio station names are built in. To change or add one, write `/data/vivr/ps5-radio-names.txt` (lines `#N name` for
place N on the radio wheel; the file replaces the built-in list); a station without a name shows as "station N".

### Connecting peripherals

Plug the flight stick or wheel in by USB, press its PS button once and pick your user; the DualSense keeps working
alongside. **One at a time:** the console gives each user one slot for a flight stick or wheel, so with both plugged
in, the one whose PS button you pressed last is the one read. The menu shows **HOTAS DETECTED** / **WHEEL DETECTED**
at the top right, with the device's name.

## Customization

Everything is set from the in-game menu, which writes small files in `/data/vivr/`. In the headset the menu floats in
front of you as a panel with a green **VR** mark. Most rows apply at once; graphics rows apply at the next launch
(their help line says so).

### Menu pages in the headset

| Page | Rows |
|---|---|
| **VR picture** | Dark-area lift, HDR white (with HDR on), Edge fade, Eye resolution, HUD in view (OFF / NEAR / MID / EDGE), UI in front |
| **VR 3D & head** | 3D strength, Nearest depth, Gaps, Screen size, Wide 3rd person, Stick turns, Head turns camera, More head & ride: Head in generated frames, First-person start, Run direction, Tilt stereo |
| **VR eyes** | Foveation (OFF, 5° – 20°), Foveation type (EYE TRACKED / STATIONARY), Gaze ring, Gaze height |
| **VR aim** | Aim follows head (OFF / AIM / GUN / SMOOTH), Aim in 3rd person, Aim zoom, Aim field of view, Aiming eye, Aim pull-back, Phone distance, Scope view |
| **VR settings** | What this launch was, First person, Prone, Bike eye height, Car eye height, Clear picture (no vignette, dark edges, depth of field, motion blur), Exposure (fast eye adaptation), Heat haze |
| **VR graphics** | Preset, Upscaler, Render resolution, Pro settings (Pro graphics tier, RT sun shadows, RT detail), Draw distance, Volumetrics, GPU headroom, Reset to defaults |
| **Peripherals** | Wheel rumble, Wheel spring, Wheel dead zone, Force push to start, Windows (unstable) |
| **Spawn vehicles** | Fly like Superman (OFF / ON / NO CLIP), Helicopters, Planes, Cars, Motorcycles |

Without the headset the main page has the TV's rows (VR headset, Preset, Mode, Generator, Sharpness, Tuning, Game
patches, Spawn vehicles). Game patches holds the overlay, motion blur, skip intro logos, Graphics (the TV's render
resolution and draw distance), your own XML patches, VR settings (with VR graphics inside, to set them before a VR
launch) and Peripherals.

### Graphics presets (PS5 Pro)

| Preset | Render resolution | Graphics |
|---|---|---|
| PERFORMANCE | PSSR 35 % (1344×756) | the base PS5's preset, RT detail LOW |
| **BALANCED** (default) | PSSR 45 % (1728×972) | the base PS5's preset, RT detail LOW |
| QUALITY | PSSR 52 % (1984×1116) | the Pro's own preset and ray tracing |
| EXTREME | PSSR 60 % (2304×1296) | the Pro's own preset and ray tracing: the sharpest, for light places; busy ones stutter |

PSSR upscales the render to 4K before the eye images are made. Changing any Pro setting makes the preset CUSTOM. A
base PS5 has no presets: it renders at 1116p with TAA, with volumetrics low and a set of GPU headroom cuts on.

### Peripheral settings

| Row | Values |
|---|---|
| Wheel rumble | OFF to 100 %, default 30 %: the game's controller haptics as a buzz in the wheel |
| Wheel spring | OFF to 100 %, default 20 %: the centring spring |
| Wheel dead zone | OFF to 30 %, default OFF: gets small turns past the game's own stick dead zone |
| Force push to start | default ON: an engine turned off with R2 stays off until R2 |
| Windows (unstable) | default OFF: L3 rolls the windows |

Switches with no menu row: `ps5-fg-wheel-range` (degrees lock to lock, default `360`), `ps5-fg-wheel-off`,
`ps5-fg-hotas-off` and `ps5-fg-sense-off` (ignore the device).

### More settings

A few options have no menu row: comfort third person for scripted moments and 6DoF movement (both on by default;
`ps5-fg-vr-comfort-3p-off` and `ps5-fg-vr-6dof-off` turn them off), and the headset's 120 Hz mode (`ps5-fg-vr-hz`). Every settings file, the VR patches applied at a
VR launch and the full graphics table per console and preset are in [docs/SETTINGS.md](docs/SETTINGS.md).

### Your own XML patches

Put patches in the PS Patch System's XML format in `/data/vivr/ps5-fg-patches/` and switch them on under Game patches >
Your XML patches. The page also lists the PS Patch System's own entries: those switched on there show
**ON - PS PATCH** (read-only); the rest can be switched on here.

## Tips for the best picture

- **Turn HDR off for VR** (PS5 Settings > Screen and Video > Video Output > HDR). The headset can't show HDR; with
  HDR on the picture is softer and costs more GPU time. For dark scenes raise the game's brightness or VR picture >
  Dark-area lift.
- **Switch the headset on before starting the game.** Started with it off, the game launches flat; switching it on
  mid-game starts VR without the VR graphics settings.
- **Leave frame-rate patches off in VR** (40 FPS, 60 FPS, and the PS Patch System's 120 Hz forced). VR holds the game
  at an even 30 fps.
- **Turn the PS Patch System's resolution entries off.** They overwrite VIVR's render resolution.
- **Busy places judder?** Pick PERFORMANCE, or lower Draw distance to 75 %.

### Recommended settings in the game's own menu

These are the game's settings (its pause menu), not VIVR's menu:

- **Cinematic vehicle crashes:** off (crash frequency 0 or 1). The camera cuts away from your view in a crash.
- **UI elements:** as many off as you can. The HUD shows flat in the headset.
- **HDR:** off (and the console's, above).
- **Idle camera:** off. Left alone, the game moves the camera by itself.
- **Gameplay > Auto drive:** unrestricted.
- **Simplified mini games:** on.

## FAQ

The full technical breakdown, with the timings: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md).

### Is it real stereo 3D?

Real depth, one viewpoint. The game renders once; VIVR builds both eye images from that picture and the game's own
depth buffer. Distances are right, but each eye can't see behind near objects (the Gaps setting fills those areas),
and effects without depth, like glass, smoke and particles, sit at the depth of what's behind them.

### What makes the frame generation? DLSS? FSR?

Neither. VIVR's default generator (MOTION, from [ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg)) uses the game's
own motion vectors and depth to make two frames between every pair of real ones: 30 fps in, 90 Hz out. DLSS can't run
on the PS5's AMD GPU. FSR 3.1 is available as a TV-only alternative. The PS5 Pro has no frame generation of its own:
PSSR only upscales.

### Is this just reprojection? Isn't reprojection choppy?

No to both. The choppiness people know comes from *repeated frames*: a game that misses the refresh rate has each
frame shown several times, rotated to your head, so the world judders while head turns stay smooth. VIVR shows a new
frame on every 90 Hz refresh. The headset's reprojection still runs, as in every PS VR2 game, but only to correct your
head's rotation at the last moment (~7 ms before display), which is why looking around feels immediate.

### Why does turning with the right stick smear more than turning my head?

Head turns go to the headset's reprojection, which rotates finished images exactly. A stick turn moves the game's
camera, so it goes through frame generation like any other motion. In first person, VR 3D & head > Stick turns >
ROTATE turns the generated frames exactly, which reduces the smear.

### Does frame generation add input lag?

Yes, for what the game draws, not for head rotation. Each real frame is held back while its in-between frames are made
and shown first: roughly 55–65 ms from render to full display *(estimate, from the frame schedule)*. Compared with the
game flat on a fast TV, controller actions feel roughly 40–60 ms later; looking around is faster than any flat screen.

### Why 30 fps and not 45 or 60?

GPU time. The game, the stereo eye images and frame generation all share one GPU at 90 Hz. A 120 Hz mode with the
game at 40 fps exists (`ps5-fg-vr-hz`), but it goes over budget in busy places.

## Troubleshooting

- **The headset shows the game as a flat screen and the menu never opens.** That is the PS VR2's cinematic mode: VIVR
  did not start. Look for a VIVR notification at launch; it says why. Check the game version (on the home screen,
  the game > Options > Information): it must be exactly **01.002.001**. Check the firmware (13.60), and that
  `ps5-vi-vr-auto.elf` said *VIVR is running* before you started the game. Then send `ps5-fg-loader.txt`,
  **`ps5-fg-loader-prev.txt`** and `ps5-fg-auto.txt` (see [Logs](#logs)): once the game closes, the launcher arms
  again and moves the session's report to `ps5-fg-loader-prev.txt`.
- **"VIVR could not load: other patches fill the space its code needs"** (a notification listing patches). VIVR's
  code goes into a small free area at the end of the game's code (11.5 KB), and patches that add code use the same
  area: in the PS Patch System's XML, entries such as FOV / Ultrawide, Weather fix, Freecam, First person, No Bloom and
  Dismemberment. They are written at every launch while switched on, even when the mod they came from (such as
  VI-Patch) is not running. Switch some of the listed ones off in the PS Patch System, or move its XML
  (`/data/user/patches/xml_prospero/PPSA38500.xml`) out of that folder, and launch again. VIVR applies its own first
  person, no vignette and the rest of its VR set itself, and its *Your XML patches* page can apply XML patches
  without the PS Patch System, placing its code around them. `ps5-fg-loader.txt`'s `code area:` lines say what uses
  each part of the area.
- **Rainbow colours in the headset** (blue, cyan and magenta speckle; the HUD looks right). The game outputs HDR and
  VIVR read it as SDR. Turn HDR off (Settings > Screen and Video > Video Output > HDR). To keep HDR on, create
  `/data/vivr/ps5-fg-hdr` instead (applies at once). The headset shows a hint when it can't tell.
- **No VR this time** (a notification): the game lost its PS VR2 mark. Send `vr-enable.elf` again with the game
  closed.
- **Frame generation loads 25 s after the world** (a notification says so): a debugger payload (ps5debug) is
  running. That wait avoids a crash at launch with tools that write into the game; create
  `/data/vivr/ps5-fg-nodbgwait` to skip it.
- **The FM radio mod** (mastersword64's): VIVR shows its panel on the TV and passes it the controller there, as
  upstream frame generation does; in VR the panel shows on the TV only. VIVR keeps an empty `/data/ps5-lsfg/` folder
  so the radio sees it — leave it there, or the radio writes over VIVR's data in the game's memory.

## Known issues

- **Occasional crashes.** The game has crashed now and then with no cause found. Two crashes followed a windows-down
  on the wheel, which is why Windows is off by default.
- **GPU budget.** Busy places (clubs, dense downtown) can go over budget at higher render scales; the headset then
  gets fewer new frames and judders.
- **Live render-resolution switches** can leave garbage in the picture (specks, a blue haze, coloured blocks on car
  chrome) until the next switch. Switch back to the value you launched at, or restart: fresh launches are clean.
- **Stick turns** smear more than head turns, even with VR 3D & head > Stick turns at ROTATE (the default).
- **Rain** looks flat and large: the game draws falling rain without depth.
- **HUD depth.** Prompts, markers and subtitles sit just in front of the nearest surface beside them, so their depth
  changes with the scene. The HUD drawn in view is flat.
- **Menus and pauses** show flat and smaller, fixed where you were looking.
- **The phone.** Leaning with the phone out, nearby characters' hair can drift off their heads.
- **Base PS5:** untested. HUD in view relies there on VIVR finding the game's UI layer by itself (the VR log's
  `hud:` lines say whether it did; [docs/SETTINGS.md](docs/SETTINGS.md), `ps5-fg-vr-uifind-off`, `ps5-fg-dcbdump`).

## Logs

All in `/data/vivr/`. Include them when you report a problem ([GitHub issues](https://github.com/thenayr/vivr/issues)
or the [Discord](https://discord.gg/VaUjGK9N9A)).

| File | Contents |
|---|---|
| `ps5-fg-loader.txt` | the launch: VR or flat and why, game checks, the patches applied. After the game closes, the launcher arms again and this report moves to **`ps5-fg-loader-prev.txt`**: send both |
| `ps5-vr.txt` | the VR output: headset start, tracking, timings (`ps5-vr-prev.txt`: the launch before) |
| `ps5-worker.txt` | the frame generator, vehicle spawns, Fly like Superman |
| `ps5-fg-events.txt` | frame pacing anomalies (`ps5-fg-events-prev.txt`: the launch before) |
| `ps5-fg-auto.txt` | the auto launcher |
| `ps5-hotas.txt`, `ps5-wheel.txt`, `ps5-wheel-usb.txt` | the flight stick, the wheel, the wheel's spring and rumble |
| `ps5-vi-vr/vr-enable.txt` | `vr-enable.elf` |

## Uninstall

- **VR off:** VR headset OFF on the menu's main page (on the TV), or create `/data/vivr/ps5-fg-vr-off`. Frame generation on the TV keeps
  working.
- **Clear the PS VR2 bit:** create `/data/vivr/ps5-vi-vr/vr-disable`, then send `vr-enable.elf` again. The database
  backup it made is in `/data/vivr/ps5-vi-vr/`.
- **Remove everything:** delete `/data/vivr/`.

## Building from source

1. Build as [BUILD.md](BUILD.md) describes; VR is built in with `G6_MVFG=1`.
2. Build the payload with `TESTER=1` (no `Lossless.dll` inside), then wrap it in the auto launcher:

   ```
   PAYLOAD=native/one/ps5-fg-tester.elf OUT=ps5-vi-vr-auto.elf bash native/auto/build.sh
   ```

3. `vr-enable.elf`: `PS5_PAYLOAD_SDK=… bash native/vr-enable/build.sh` (fetches SQLite 3.54.1 and checks its hash).

[VR-DESIGN.md](VR-DESIGN.md) has the VR design and the measurements behind it. Working with an AI coding agent? Point
it at [AGENTS.md](AGENTS.md).

## Support

**VIVR is free and will always be free.** It is made in spare time; if you enjoy it, you can buy me a coffee:

<a href="https://buymeacoffee.com/thenayr"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy me a coffee" height="48"></a>

## Credits and license

**License:** GPL-3.0-or-later ([LICENSE](LICENSE)).

VIVR builds on, and took references from, these projects and people:

- **[Swordpdf/ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg)** — the base: frame generation, the loader, the menu,
  FSR3 and LSFG support, by Swordpdf and the ps5-mvfg contributors. From its pull requests: native 13.60 support
  ([#26](https://github.com/Swordpdf/ps5-mvfg/pull/26)), the command-buffer probe that found the game's UI layer
  ([#138](https://github.com/Swordpdf/ps5-mvfg/pull/138), idarius), live render-size switching
  ([#157](https://github.com/Swordpdf/ps5-mvfg/pull/157), ljk1291) and PSSR at 35 %
  ([#164](https://github.com/Swordpdf/ps5-mvfg/pull/164), bsk193).
- **HLA-PSVR2 and Ghost-VR** by theghostonline (GPL-3.0) — how to drive the PS VR2 from a game.
- **[ZiZc3/VI-Patch](https://github.com/ZiZc3/VI-Patch)** — first person and its field of view, no vignette, no depth
  of field, no motion blur, skip intro, and the render resolution patches with HSgod.
- **[HSgod/ps5-fpsunlocker-gta6](https://github.com/HSgod/ps5-fpsunlocker-gta6)** (GPL-3.0) — the GPU headroom,
  volumetrics, BVH and sun shadow map sites.
- **Game patch authors:** Criminal and Raul (the PS5 preset with PSSR), OverkillLabs3 (no dark edges), NBT, EizoVoid
  and leomars32012-cyber (PSSR 35 %). Per-patch credit is in [patches/PPSA38500.xml](patches/PPSA38500.xml).
- **[Kuroosh/vice-mod-menu-ps5](https://github.com/Kuroosh/vice-mod-menu-ps5)** — the vehicle spawner and player
  addresses.
- **[voidgrain/vice-suite](https://github.com/voidgrain/vice-suite)** — the engine calls behind Fly like Superman.
- **Leonida Menu** — a reference for the game's vehicle controls.
- **[shadPS4](https://github.com/shadps4-emu/shadPS4)** — the PS4 / PS5 pad data structures for the wheel and flight
  stick.
- **[diegobarbosaa/OmniPad-PS5](https://github.com/diegobarbosaa/OmniPad-PS5)** — talking to USB devices on 13.60, used
  for the wheel's force feedback.
- **[AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)** (MIT) — FSR 3.1, optical flow
  and RCAS sharpening.
- **[ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk)** and
  **[elfldr](https://github.com/ps5-payload-dev/elfldr)** — the payload toolchain and loader.
- **[Pharaoh2k/ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG)** — live memory reads during research.
- **SQLite** (public domain) — in `vr-enable.elf`.

Lossless Scaling's `Lossless.dll` is not included; the TV's optional LSFG generator needs your own copy (Lossless
Scaling 3.2.2.0) in `/data/vivr/ps5-lsfg/`.
