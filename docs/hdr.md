# HDR in the headset

What VIVR does with the game's picture when the console's HDR output is on, and why. Measured on a PS5 Pro, 13.60,
GTA VI 01.002.001, 2026-12-07/08.

## PS VR2 and HDR

- **What reaches the panel.** Hmd2's compositor (shader at Hmd2 `+0x9cf00`) ends in the sRGB curve into a 10-bit
  (2:10:10:10) panel buffer. There is no PQ anywhere in the module and the layer has no colour-space field, so a
  game can't hand the headset an HDR10 picture to display as it is.
- **Sony's own PS VR2 HDR works the same way.** Horizon Call of the Mountain's eboot (PPSA05666) carries Sony's
  Unreal plugin, whose headset output device is `ACES 1000 nit 2.2 Gamma (PS5 HMD2, HDR)` (with
  `r.HDRHMD2.BT1886MinBlack` and `r.HDRHMD2.SaturationOffset`), and it drives the headset with the same
  `sceHmd2Reprojection*` calls as VIVR. A first-party game tone-maps its HDR to a 1000-nit range and sends it as
  10-bit gamma. HDR on PS VR2 is the game's tone map, not a signal format.
- **How bright the panel is.** Sony publishes no figure. Brad Lynch measured about 265 nits at the headset's 100 %
  brightness setting, 110 at 25 % and 60 at 0 % (2023, method not published;
  [Mixed](https://mixed-news.com/en/why-psvr-2-is-more-likely-to-make-you-sick-than-other-vr-headsets/)). Whatever
  the game's HDR reaches, the panel's top is a few hundred nits, so the picture has to be squeezed into it.
- **What VIVR does.** With HDR output the game's frames hold BT.2020 colours in PQ code values. Read as SDR they look
  washed out (and the packed words show as rainbow colours). The eye pass (`vrstereo.comp hdr_to_sdr`) decodes PQ to
  nits, converts BT.2020 to BT.709, divides by the **HDR white** (`ps5-fg-vr-white`), rolls the highlights off above
  0.75 of it (asymptotic to 1, hue kept) and applies the sRGB curve, into 10-bit eye layers. With HDR off the headset
  shows the game's own SDR picture.

## The HDR white, and why it comes from the game

PQ values are absolute nits; the panel's range is relative. One number, the HDR white, decides which of the game's
nits become the panel's brightest white: below 0.75 of it the picture is scaled linearly, everything above is
squeezed into the last quarter.

- **Too low a white** puts the game's menus, text and every bright surface into the squeezed part: flat, pale
  highlights.
- **Too high a white** dims everything. At 1000, the game's menus (272 nits at the setting tested) land at about a
  quarter of the panel's white, and the picture was too dark without looking any better in the highlights.
- **GTA's brightness is set by its own Paper White slider,** not by the console's HDR calibration (the game ignores
  that, see below). Across the slider the game's white for menus and text runs from ~95 to ~1030 nits. The old fixed
  white of 200 nits suited one setting at best: at the default Paper White 50 the menus sit at ~350 nits, deep in
  the squeezed part.
- **So AUTO reads the game's current HDR settings and follows them.** The game keeps them in memory (HDR on or off,
  and Paper White 0 .. 100, at `*(*(GAME_BASE + 0xe76f510) + 8)` `+0xc34` and `+0xc38`), and VIVR reads them twice a
  second, so moving the slider changes the headset within a second. The HDR white is then 1.65 × the game's menu
  white at that Paper White.
- **Where 1.65 comes from.** A tester compared HDR whites of 200, 400, 500 and 1000 nits in the headset at Paper
  White 30, where the game's menu white measures 272 nits. 400-500 looked best, about 1.65 × 272. That puts the
  game's menus and text at about 60 % of the panel's brightest white, leaving the rest for the sun, lights and
  reflections.
- **The result:** however the game's HDR is set up for a TV, the headset shows the same balance between menus,
  mid-tones and highlights. If the settings can't be read, the white is 500. A number in `ps5-fg-vr-white` (or the
  menu's VR picture > HDR white) overrides AUTO.

| Paper White | Game's menu white (nits) | AUTO HDR white (nits) |
|---|---|---|
| 0 | ~95 | 157 |
| 30 | 272 | 449 |
| 35 | (interpolated) | 481 |
| 50 (default) | ~350 | 578 |
| 100 | ~1030 | 1700 |

## GTA VI's HDR calibration

Vincent Teoh (HDTVTest) measured GTA VI's HDR on reference monitors:
[article](https://www.hdtvtest.co.uk/news/is-gta-6-hdr-looking-flat-here-s-the-quick-fix),
[video](https://www.youtube.com/watch?v=d3UaVoP6dPg). In short, the calibration screen does not describe what the
game then does:

- **The console's HDR calibration is ignored.** Only the game's three sliders count: Max Brightness, Black Levels,
  Paper White.
- **Max Brightness holds only at Paper White 50 and above.** Below 50 the in-game peak drops while the calibration
  pattern still measures as set. His example: Max 1000 gave a 600-nit sun. To get ~1000 nits in play he sets Max 2000.
- **Black Levels lifts the black floor only below Paper White 50.**
- **The default Paper White 50 puts menus and fades to white at ~350 nits:** over-bright mid-tones, a flat picture.
  The BT.2408 reference white is 203.
- **His starting point for 1000+ nit displays:** Max Brightness 2000, Black Levels 20, Paper White 35.
- **The night calibration image's spotlight measures the same as the in-game sun,** a quick way to read the real
  peak.

Our measurements agree. These are PQ decoded from PS5 HDR screenshots and raw buffer captures; screenshots read 2-6 %
over the buffer. The real peak, from the night calibration image's spotlight:

| Paper White | Max Brightness | Real peak (nits) |
|---|---|---|
| 50 | 2000 | 1865 |
| 50 | 1000 | 994 |
| 40 | 2000 | 1277 |
| 30 | 2000 | 920 |
| 30 | 1000 | 557 |
| 20 | 2000 | 501 |
| 10 | 2000 | 393 |

The black floor stayed under 0.007 nits at every setting (Black Levels 0 / 15 / 30 at Paper White 30: 0.0004 /
0.0014 / 0.0052): invisible on an OLED.

**For the headset** the white follows Paper White, so the balance between menus, mid-tones and highlights is the one
set for the TV. The real peak matters little: everything above 0.75 of the white is squeezed into the last quarter,
so Max 1000 or 2000, or the drop below Paper White 50, changes only the top few percent. A switch to undo the drop in
the headset was measured for and left out for that reason. A real fix (the peak independent of Paper White) would be
a game patch, and would help TVs too; it isn't done.

## Reading the HDR frame (GPU time)

- **Until 2026-12-08 the eye pass unpacked the HDR words by hand.** The 2:10:10:10 words were read through an RGBA8
  view and unpacked, 4 fetches a bilinear sample and no Catmull-Rom, since filtering packed bytes is garbage.
- **Now the hardware decodes them.** Each eye pair reads its frame through a dummy view whose raw descriptor is
  ps5vk's own for that image with format word 50, 2_10_10_10_UNORM (`lsfg_hdr.inc lh_words`, as the LSFG and FSR3
  HDR paths). It is set for that pair's dispatches only (`vr.inc vr_record_pair`, pc.phase bit 15), so HDR gets the
  same Catmull-Rom read as SDR. `ps5-fg-vr-hdr-hw-off` (live) is the old path.
- **A/B (2026-12-08):** the tester stood still facing one view, four 25 s runs alternating the two paths with the
  timing log on (`ps5-fg-vr-timing`), nothing else changing on screen. Colours unchanged.

| Path | Warp (ms a block) | Our GPU work a block, mean (ms) | Mean of the max (ms) |
|---|---|---|---|
| hardware | 3.20 / 3.27 | 6.91 / 6.98 | 7.20 / 7.45 |
| by hand | 4.07 / 4.03 | 7.80 / 7.79 | 8.83 / 8.41 |
| SDR output (for comparison) | 3.12 / 3.14 | 6.43 / 6.45 | 6.76 / 6.76 |

The warp is ~0.8 ms (20 %) cheaper, and our whole block ~0.85 ms (11 %). 91 flips a second, no skips in either. The
SDR rows are a separate launch at the same spot, the console's HDR output off: the eye pass now costs ~0.1 ms more in
HDR than in SDR (the tone map). HDR still costs ~0.5 ms a block in all, most of it in the frame generator's resolve
stage (1.36 ms against 1.05), outside the eye pass.
