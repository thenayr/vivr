"""A synthetic VR stereo set with a known answer: near objects in front of a textured far wall, drawn from the centre
camera (what the eye pass gets: the 4K frame, the game-style motion and reversed-Z depth at render size) AND from each
eye's position (what the eyes would really see), for three frames of a sideways walk. A gap fill can then be scored
against the true eye image inside the holes, and the replay's eyes checked against the truth outside them.

  python3 -I native/tools/replay/synth.py make <name> [--eye-scale 1.4] [--render 1728x972] [--step 0.05]
                                                [--frames 3] [--sway <period frames>]
  python3 -I native/tools/replay/replay.py run <name> --block all --tag base
  python3 -I native/tools/replay/synth.py score <name> <tag> [<tag> ...]

The scene (metres; the camera at x = 0.05 k for frame k, looking down -z, y up): a wall at 40 m (smooth waves of 3 m
and 1.2 m and a colour ramp), a pole 12 cm wide at 1.2 m, a box at 2.5 m, and eight twigs 3 cm wide at
5 m. Every surface faces the camera (constant depth), so the centre frame, the depth and the eyes are exact: a pixel's
colour is the surface's at its ray, one sample at the pixel's centre. The push constants are the console's defaults
for eye scale 1.4 (vr.inc), with three changes so that a match with the truth means something: contrast-adaptive
sharpening off (the truth is not sharpened), the window's edge fade off, the head pose fixed (identity). Depth: the
VR generator's PASS 1 makes the dilated and the steadied depth from the snapshot (replay.py runs it for a set without
dil.bin), with no history (the first block of a session).
It is not the game: no TAA jitter, no lighting, no anti-aliased edges.
--frames makes a longer walk (the history fill, docs/vr-gapfill.md, needs frames to build its history); --sway P
makes the camera sway instead, x = step x P / (2 pi) x sin(2 pi k / P) (the same top speed), so both sides of each
object are uncovered in turn. The camera positions go to cams.txt.
"""
import argparse
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import replay  # noqa: E402

Image = replay.Image
W4, H4 = replay.W4, replay.H4
NEAR = 0.05  # metres: reversed-Z depth d = NEAR / z, as the game's (mvfg_classic.comp's convention)
TW = 1.1  # the window's half-width tangent (vr.inc VR_TAN_DEFAULT); th = 0.5625 tw
FOV = (1.842, 0.947, 1.842, 0.947, 1.329, 1.329)  # vr_record_begin: temple, nose per eye, up, down (g_vr_fov)
IPD = 0.063  # VR_IPD_DEFAULT, metres
WALL = 40.0
# fronto-parallel rectangles: (z, x0, x1, y0, y1, kind)
OBJECTS = [(5.0, 0.30 + 0.35 * i - 1.6, 0.33 + 0.35 * i - 1.6, -1.2 + 0.2 * (i % 3), 2.0, "twig") for i in range(8)] + \
          [(2.5, 0.45, 1.25, -0.55, 0.25, "box"), (1.2, -0.06, 0.06, -5.0, 5.0, "pole")]


def colour(kind, X, Y):
    """a surface's colour (float RGB 0..1) at world x, y"""
    if kind == "wall":
        # smooth (no edges): at 40 m a 1.2 m period is ~29 eye px, so the frame's resampling stays close to the truth
        g = 0.4 + 0.25 * np.sin(X * 2 * np.pi / 3.0) * np.sin(Y * 2 * np.pi / 3.0) + 0.15 * np.sin(X * 2 * np.pi / 1.2)
        return np.stack([g * (0.7 + 0.3 * np.clip(X / 20 + 0.5, 0, 1)), g * 0.9, g * (1.0 - 0.3 * np.clip(Y / 10 + 0.5, 0, 1))], -1)
    if kind == "box":
        t = 0.5 + 0.5 * np.sin(X * 2 * np.pi / 0.2) * np.sin(Y * 2 * np.pi / 0.2)
        return np.stack([0.85 * np.ones_like(X), 0.35 + 0.3 * t, 0.1 + 0.1 * t], -1)
    if kind == "pole":
        return np.stack([0.15 + 0.1 * np.sin(Y * 8) ** 2, 0.2 * np.ones_like(X), 0.75 * np.ones_like(X)], -1)
    return np.stack([0.1 * np.ones_like(X), 0.55 + 0.2 * np.sin(Y * 6), 0.15 * np.ones_like(X)], -1)  # twig


def trace(ox, tx, ty):
    """rays from (ox, 0, 0) with tangents tx (right), ty (up): their colour and depth z"""
    z = np.full(tx.shape, WALL, np.float32)
    rgb = colour("wall", ox + WALL * tx, WALL * ty)
    for oz, x0, x1, y0, y1, kind in sorted(OBJECTS, key=lambda o: -o[0]):  # far to near: the nearest wins
        X, Y = ox + oz * tx, oz * ty
        hit = (X >= x0) & (X < x1) & (Y >= y0) & (Y < y1)
        rgb[hit] = colour(kind, X[hit], Y[hit])
        z[hit] = oz
    return rgb, z


def window_tangents(fx, fy):
    """4K frame positions -> the window's tangents (x right, y up)"""
    th = TW * 0.5625
    return (fx / (0.5 * W4) - 1.0) * TW, -(fy / (0.5 * H4) - 1.0) * th


def eye_rays(e, ew, eh):
    """eye e's pixel centres -> head-frame tangents (vrstereo.comp main, no lens matching)"""
    left, right = (FOV[0], FOV[1]) if e == 0 else (FOV[3], FOV[2])
    top, bottom = FOV[4], FOV[5]
    ox, oy = np.meshgrid((np.arange(ew) + 0.5) / ew, (np.arange(eh) + 0.5) / eh)
    return (-left + ox * (left + right)).astype(np.float32), (top - oy * (top + bottom)).astype(np.float32)


def pack_half2(x, y):
    hx = x.astype(np.float16).view(np.uint16).astype(np.uint32)
    hy = y.astype(np.float16).view(np.uint16).astype(np.uint32)
    return hx | (hy << 16)


def eye_geom(scale):
    """vr.inc vr_compute_eye_geom"""
    ew = int(1920 * scale / 32 + 0.5) * 32
    eh = int(2160 * scale / 8 + 0.5) * 8
    gw = int(384 * scale / 32 + 0.5) * 32
    if (2 * ew + 3 * gw) % 64:
        gw += 32
    return ew, eh, gw


def cmd_make(a):
    d = replay.run_dir(a.name)
    rw, rh = map(int, a.render.split("x"))
    ew, eh, gw = eye_geom(a.eye_scale)
    sx, sy = W4 / rw, H4 / rh
    th = TW * 0.5625
    fx, fy = np.meshgrid(np.arange(W4) + 0.5, np.arange(H4) + 0.5)
    tx4, ty4 = window_tangents(fx.astype(np.float32), fy.astype(np.float32))
    rx, ry = np.meshgrid((np.arange(rw) + 0.5) * sx, (np.arange(rh) + 0.5) * sy)
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "step.txt"), "w").write(f"{a.step}\n")
    cams = [a.step * a.sway / (2 * np.pi) * np.sin(2 * np.pi * k / a.sway) if a.sway else a.step * k
            for k in range(a.frames)]
    open(os.path.join(d, "cams.txt"), "w").write("".join(f"{c:.9f}\n" for c in cams))
    txr, tyr = window_tangents(rx.astype(np.float32), ry.astype(np.float32))
    for k in range(a.frames):
        cx = cams[k]
        bd = os.path.join(d, "in", str(k))
        os.makedirs(bd, exist_ok=True)
        rgb, _ = trace(cx, tx4, ty4)
        q = (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint32)
        (q[..., 0] | (q[..., 1] << 8) | (q[..., 2] << 16) | np.uint32(255 << 24)).astype(np.uint32).tofile(
            os.path.join(bd, "frame.words"))
        Image.fromarray(q.astype(np.uint8)).save(os.path.join(d, f"frame-{k}.png"))
        # the snapshot (render size): depth near / z, motion to the previous frame (the camera was dx to the left:
        # a point at depth z sat dx / z further right in tangent), in render px
        _, zr = trace(cx, txr, tyr)
        mvx = ((cx - cams[k - 1]) / zr) / TW * (0.5 * W4) / sx if k > 0 else np.zeros_like(zr)
        snap = np.empty((rh, rw, 2), np.uint32)
        snap[..., 0] = pack_half2(mvx.astype(np.float32), np.zeros_like(zr))
        snap[..., 1] = (NEAR / zr).astype(np.float32).view(np.uint32)
        snap.tofile(os.path.join(bd, "snap.bin"))
        # the truth: each eye from its own position, at the window's tangents (the head looking straight at it)
        truth, inside = [], []
        for e in range(2):
            ex, ey = eye_rays(e, ew, eh)
            img, _ = trace(cx + (-0.5 if e == 0 else 0.5) * IPD, ex, ey)
            ok = (np.abs(ex) < TW) & (np.abs(ey) < th)
            img[~ok] = 0
            truth.append((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8))
            inside.append(ok)
        np.save(os.path.join(d, f"truth-{k}.npy"), np.concatenate(truth, 1))
        np.save(os.path.join(d, f"inside-{k}.npy"), np.concatenate(inside, 1))
        for side, img in zip("LR", truth):
            Image.fromarray(img).save(os.path.join(d, f"truth-{k}-{side}.png"))
        tag = 1 + k
        vr = {f: 0 for f in replay.VR_FIELDS}
        vr.update(seq=100 + k, rw=rw, rh=rh, sx=sx, sy=sy, near_z=NEAR, k=(ew // 2) / TW * IPD, cap=160.0 * ew / 1920,
                  flags=4 | 16, tw=TW, sharp=0.0, white=200.0, stab=1, tg=1.0,
                  eye_geom=(ew // 32) | ((eh // 8) << 10) | ((gw // 32) << 20))
        for i, v in enumerate(FOV):
            vr[f"fov{i}"] = v
        for i in range(9):
            vr[f"rot{i}"] = 1.0 if i % 4 == 0 else 0.0
        prep = {f: 0 for f in replay.PREP_FIELDS}
        prep.update(seq=100 + k, ntimes=1, t0=0.5, rw=rw, rh=rh, sx=sx, sy=sy, near_z=NEAR, stab=1 | (64 << 8),
                    tan1=th, tan0=th * rw / rh)
        b = {"seq": 100 + k, "rw": rw, "rh": rh, "tex": (W4, H4), "fovea": 0, "hud": 0, "phase0": tag << 16,
             "phase1": 1 | (tag << 16), "vr": vr, "prep": prep}
        replay.write_console_txt(bd, b, 0)
        print(f"frame {k}: camera x {cx:.2f} m", flush=True)
    print(f"made {d}: render {rw}x{rh}, eyes {ew}x{eh}; replay it: replay.py run {a.name} --block all --tag base")


def luma(img):
    return img.astype(np.float32) @ np.array([0.299, 0.587, 0.114], np.float32)


def disoccluded(d, k):
    """eye pixels whose true surface the centre camera does not see (the true holes): a surface point hidden behind a
    nearer one from the centre"""
    path = os.path.join(d, f"disocc-{k}.npy")
    if os.path.exists(path):
        return np.load(path)
    b = replay.read_push(os.path.join(d, "in", str(k)))
    ew, eh, _, _ = replay.geometry(b["vr"])
    cams = os.path.join(d, "cams.txt")
    cx = (float(open(cams).read().split()[k]) if os.path.exists(cams)
          else float(open(os.path.join(d, "step.txt")).read()) * k)
    out = []
    for e in range(2):
        ex, ey = eye_rays(e, ew, eh)
        ox = cx + (-0.5 if e == 0 else 0.5) * IPD
        _, z = trace(ox, ex, ey)
        X, Y = ox + z * ex, z * ey
        _, zc = trace(cx, (X - cx) / z, Y / z)  # what the centre camera sees along the ray to that point
        out.append(zc < z - 1e-3)
    m = np.concatenate(out, 1)
    np.save(path, m)
    return m


def score(d, tag, k):
    """one replayed block against the truth: (inside the holes, the true holes, elsewhere in the window), each the
    mean absolute luma error and the share over 24 levels"""
    b = replay.read_push(os.path.join(d, "in", str(k)))
    L, R, holes = replay.load_eyes(os.path.join(d, "out", f"{tag}-{k}"), b["vr"])
    got = luma(np.concatenate([L, R], 1))
    truth = luma(np.load(os.path.join(d, f"truth-{k}.npy")))
    inside = np.load(os.path.join(d, f"inside-{k}.npy"))
    err = np.abs(got - truth)
    hole = holes != 0 if holes is not None else np.zeros_like(inside)
    true_hole = disoccluded(d, k) & inside
    rest = inside & ~hole & ~true_hole
    res = {}
    for name, m in (("holes", hole & inside), ("true holes", true_hole), ("rest", rest)):
        res[name] = (float(err[m].mean()) if m.any() else 0.0, float((err[m] > 24).mean() * 100) if m.any() else 0.0,
                     int(m.sum()))
    return res, err, hole


def cmd_score(a):
    d = replay.run_dir(a.name)
    for tag in a.tags:
        for k in range(len(replay.block_dirs(d))):
            if not os.path.exists(os.path.join(d, "out", f"{tag}-{k}.eye")):
                continue
            res, err, hole = score(d, tag, k)
            print(f"{tag} block {k}: " + " | ".join(f"{n}: mean {m:.2f}, >24 {p:.2f} % ({c} px)"
                                                    for n, (m, p, c) in res.items()), flush=True)
            img = np.clip(err * 4, 0, 255).astype(np.uint8)
            Image.fromarray(img).resize((img.shape[1] // 2, img.shape[0] // 2), Image.BILINEAR).save(
                os.path.join(d, "out", f"err-{tag}-{k}.png"))


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = ap.add_subparsers(dest="cmd", required=True)
p = sp.add_parser("make")
p.add_argument("name")
p.add_argument("--eye-scale", type=float, default=1.4, help="vr.inc VR_EYE_SCALE_DEFAULT")
p.add_argument("--render", default="1728x972", help="the render size (PSSR 45 %% on a Pro: 1728x972)")
p.add_argument("--step", type=float, default=0.05, help="metres the camera moves right each frame")
p.add_argument("--frames", type=int, default=3, help="frames (blocks)")
p.add_argument("--sway", type=float, default=0, help="sway with this period (frames) instead of walking")
p.set_defaults(fn=cmd_make)
p = sp.add_parser("score")
p.add_argument("name")
p.add_argument("tags", nargs="+")
p.set_defaults(fn=cmd_score)
if __name__ == "__main__":
    a = ap.parse_args()
    a.fn(a)
