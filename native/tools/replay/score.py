"""Score VR stereo hole fills (vrstereo.comp variants) on every VR set at once, inside the holes only.

  python3 -I native/tools/replay/score.py <out-dir> <name>=<vrstereo.comp | tree>[:<flags-or hex>[:<flags-not hex>
                                          [:<phase1-or hex>[:<band>]]]] ...
                                          [-- <set> ...]

A variant is a vrstereo.comp ("tree" = this tree's) and push-constant flags OR'd in and cleared, as replay.py run
--comp --flags --not (flags bit 3, 8: holes mirror the background instead of blurring it), and bits OR'd into the eye
phases' word (phase1: the trial fill in bits 8-10, the gap edges' width in 11-14 (bit 15 is HDR's, kept as captured); these two replace the capture's),
and the gap band's width (eye px, 0-7: eye_geom bits 29-31). The sets are VR captures
(replay.py capture) and synthetic sets (synth.py make) in native/m3b3/runs/vr-<set>/; with none named, all of them.
Every block of every set is replayed with every variant, as replay.py run does (the console's push constants, no UI,
the console's gap fill and edges cleared before a variant's bits go on, the head pose fixed, foveation off). The hole mask of a block is the FIRST variant's: the eye pixels that took the
hole branch (the replay's probe), so every variant is measured on the same pixels.

Per set and variant (means over the blocks; luma levels 0..255):
  holes    the share of the eye pixels in the mask (%)
  diff     the mean difference from the first variant inside the mask, and the share over 24 levels (%)
  flicker  the change between consecutive real frames' eye images inside the mask, after the background's motion is
           taken out: hole pixel x of frame k against frame k-1's eye image at x + D, D the game's motion at the far
           surface the hole is filled from (8 eye px into it from the edge point the probe gives), in eye px.
           Only pixels that are holes in both frames whose far surface the previous frame saw too (its depth there
           within 10 %: a surface uncovered this frame has no earlier fill to be steady with); "pairs" counts them per
           block. Mean, and the share over 24 levels (%). It leaves out the
           background's change of disparity between the frames (far surfaces: under an eye pixel) and assumes no lens
           matching (flags bits 16-23 = 0, the default).
  floor    the same change in the 4K frames themselves at those far surface points (frame k against frame k-1 at
           the point + its motion, 8 eye px into the far surface from the edge): what the game's own picture changes
           there (lighting, TAA, textures finer than the motion's precision); a fill can hardly be steadier than that
  seam_bg, seam_obj  the luma jump across the mask's ends along the rows: between a gap's last pixel and the real
           pixel next to it, at the background's end (the left end in the left eye, the right end in the right eye)
           and at the near object's; edge_bg / edge_obj: the same jump one pixel further out, inside the real picture
           (the same in every variant): what a step there looks like where nothing was filled
  line_bg, line_obj  a line along the mask's ends: at each end of a gap (rows), the strongest ridge among the last
           gap pixel and the 4 real pixels past it - a pixel (or two) brighter or darker than both pixels beside it,
           by the smaller of the two steps (luma levels; 0 where it is a ramp). A band (below) fills those pixels: the
           mask stays the first variant's. line_ref: the same 8 px further out, in the real picture (every variant's)
  flicker_end  flicker (above) of the 3 real pixels past each end of the mask, moved with the gap's far surface
  flicker_last, truth_last  the same for the last frame pair / block only: a history fill (below) has no history in
           block 0, so its steady state is the last block's
  truth    synthetic sets only: the mean error against the true eye image inside the mask, and the share over 24 (%).
           A synthetic set also gets a row "(truth)": the true eye images scored as a variant. Its flicker is the
           steadiest a fill can be there (not 0: edges' anti-aliasing, far surfaces at other depths than the one
           measured). On a synthetic set flicker counts only the mask's pixels that truly are holes (synth.py
           disoccluded): the ~8 % of the mask where the true image shows the nearer surface change with it, and the
           truth's flicker came out 27 there against 5 without them (synth-a, 2026-12-08)
A variant with phase1-or bit 2 (4: the history fill, vr.inc vrhist.inc) is replayed with the history pass
(native/m3b3/vrhist.comp) first: block 0 from nothing, each next block from the last one's.
Writes <out-dir>/scores.csv and a sheet per set (the last block): per variant, the densest 384 x 384 eye px of holes,
left eye then right eye, the mask (red) beside the first variant's row; a row per variant, in order.
"""
import argparse
import csv
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import replay  # noqa: E402
import synth  # noqa: E402

np, Image = replay.np, replay.Image
W4, H4 = replay.W4, replay.H4
LUMA = np.array([0.299, 0.587, 0.114], np.float32)
CROP = 384


class Opts:  # replay.settings' arguments for a variant
    def __init__(self, f_or, f_not, p_or="0", band="0"):
        self.console, self.fovea, self.set = False, None, None
        self.flags, self.not_flags, self.phase1_or, self.band = f_or, f_not, p_or, int(band)


def parse_variant(s):
    name, _, rest = s.partition("=")
    parts = rest.split(":")
    comp = None if parts[0] == "tree" else os.path.abspath(parts[0])
    return name, comp, Opts(*(parts[1:5] + ["0"] * (5 - len(parts))))


def luma(rgb):
    return rgb.astype(np.float32) @ LUMA


def bilinear(img, x, y):
    """img (h x w) at float positions, clamped"""
    h, w = img.shape
    x = np.clip(x, 0, w - 1.001)
    y = np.clip(y, 0, h - 1.001)
    x0, y0 = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    fx, fy = x - x0, y - y0
    return ((img[y0, x0] * (1 - fx) + img[y0, x0 + 1] * fx) * (1 - fy) +
            (img[y0 + 1, x0] * (1 - fx) + img[y0 + 1, x0 + 1] * fx) * fy)


def snapshot(bd, b):
    """the block's snapshot (mvfg_classic.comp PASS 0): motion to the previous frame (render px) and depth, rh x rw"""
    s = np.fromfile(os.path.join(bd, "snap.bin"), np.uint32).reshape(b["rh"], b["rw"], 2)
    mx = (s[..., 0] & 0xffff).astype(np.uint16).view(np.float16).astype(np.float32)
    my = (s[..., 0] >> 16).astype(np.uint16).view(np.float16).astype(np.float32)
    ok = np.isfinite(mx) & np.isfinite(my)
    return np.where(ok, mx, 0), np.where(ok, my, 0), s[..., 1].view(np.float32)


def frame_luma(bd, hdr):
    w = np.fromfile(os.path.join(bd, "frame.words"), np.uint32).reshape(H4, W4)
    return luma(replay.frame_rgb(w, hdr))


def flicker(cur, prev, holes_c, holes_p, bd, b, bd_prev):
    """(mean, share > 24 %, floor mean, pixels) of the change at the hole pixels of frame k against frame k-1"""
    vr = b["vr"]
    ew, eh, _, _ = replay.geometry(vr)
    ys, xs = np.nonzero(holes_c)
    if xs.size == 0:
        return None
    w = holes_c[ys, xs]
    qx, qy = (w & 0xffff).astype(np.float32), ((w >> 16) & 0x7fff).astype(np.float32)
    mx, my, z = snapshot(bd, b)
    _, _, zp = snapshot(bd_prev, b)
    rw, rh, sx, sy = b["rw"], b["rh"], vr["sx"], vr["sy"]
    at = lambda img, x, y: img[np.clip((y / sy).astype(np.int64), 0, rh - 1),  # noqa: E731
                               np.clip((x / sx).astype(np.int64), 0, rw - 1)]
    th = vr["tw"] * 0.5625
    eye = (xs >= ew).astype(np.int64)
    span_x = np.where(eye == 0, vr["fov0"] + vr["fov1"], vr["fov2"] + vr["fov3"])
    e2x = (2 * vr["tw"] / W4) * ew / span_x  # eye px per 4K px, across
    e2y = (2 * th / H4) * eh / (vr["fov4"] + vr["fov5"])
    # q is the far surface's frame point at the edge (the probe), whose pixel carries the edge's anti-aliasing and
    # whose texel can be the nearer surface's: the far surface is measured 8 eye px into it (the middle of the blur's
    # patch), on the side whose depth is farther (reversed-Z: the smaller; the baseline is level with the head pose
    # fixed)
    off = 8.0 / e2x
    side = np.where(at(z, qx + off, qy) <= at(z, qx - off, qy), 1.0, -1.0)
    fx = qx + side * off
    dx4, dy4 = at(mx, fx, qy) * sx, at(my, fx, qy) * sy  # 4K px, to the previous frame
    # the far surface seen in the previous frame too (its depth there within 10 %): a point uncovered this frame
    # has no earlier fill to be steady with
    zf = at(z, fx, qy)
    seen = (zf > 0) & (np.abs(at(zp, fx + dx4, qy + dy4) - zf) <= 0.1 * zf)
    px, py = xs - eye * ew + dx4 * e2x, ys + dy4 * e2y
    inside = (px >= 0) & (px <= ew - 1) & (py >= 0) & (py <= eh - 1)
    pxi = np.clip(np.rint(px).astype(np.int64), 0, ew - 1) + eye * ew
    pyi = np.clip(np.rint(py).astype(np.int64), 0, eh - 1)
    both = inside & seen & (holes_p[pyi, pxi] != 0)
    if not both.any():
        return None
    a = cur[ys[both], xs[both]]
    pe = eye[both]
    pv = np.where(pe == 0, bilinear(prev[:, :ew], px[both], py[both]), bilinear(prev[:, ew:], px[both], py[both]))
    d = np.abs(a - pv)
    fc, fp = frame_luma(bd, b["hdr"]), frame_luma(bd_prev, b["hdr"])
    fl = np.abs(bilinear(fc, fx[both], qy[both]) - bilinear(fp, fx[both] + dx4[both], qy[both] + dy4[both]))
    return float(d.mean()), float((d > 24).mean() * 100), float(fl.mean()), int(both.sum())


def seams(lum, mask):
    """(bg jump, obj jump, bg ref, obj ref): the mean luma jump between a gap's end pixel and the real pixel beside it
    along the row, at the background's end and the object's, and the jump one pixel further out"""
    ew = mask.shape[1] // 2
    out = {"bg": ([], []), "obj": ([], [])}
    for e in range(2):
        m, lu = mask[:, e * ew:(e + 1) * ew], lum[:, e * ew:(e + 1) * ew]
        # left ends: m[x] and not m[x - 1]; right ends: m[x] and not m[x + 1] (x - 2 / x + 2 inside the eye)
        ly, lx = np.nonzero(m[:, 2:] & ~m[:, 1:-1])
        lx = lx + 2
        ry, rx = np.nonzero(m[:, :-2] & ~m[:, 1:-1])
        left = (np.abs(lu[ly, lx] - lu[ly, lx - 1]), np.abs(lu[ly, lx - 1] - lu[ly, lx - 2]))
        right = (np.abs(lu[ry, rx] - lu[ry, rx + 1]), np.abs(lu[ry, rx + 1] - lu[ry, rx + 2]))
        # the background beside a near object: left of it in the left eye, right of it in the right
        bg, obj = (left, right) if e == 0 else (right, left)
        for k, v in (("bg", bg), ("obj", obj)):
            out[k][0].append(v[0])
            out[k][1].append(v[1])
    mean = lambda a: float(np.concatenate(a).mean()) if sum(x.size for x in a) else float("nan")  # noqa: E731
    return mean(out["bg"][0]), mean(out["obj"][0]), mean(out["bg"][1]), mean(out["obj"][1])


def run_ends(mask, out=6):
    """per eye, the ends of the mask's runs along the rows with `out` real pixels past them: (eye, row, end x, step
    outward: -1 left end / +1 right end, background end?)"""
    ew = mask.shape[1] // 2
    res = []
    for e in range(2):
        m = mask[:, e * ew:(e + 1) * ew]
        d = np.diff(np.pad(m.astype(np.int8), ((0, 0), (1, 1))), axis=1)
        for v, step in ((1, -1), (-1, 1)):
            y, x = np.nonzero(d == v)
            x = x if step < 0 else x - 1  # the run's end pixel
            ok = (x - out - 8 >= 0) & (x + out + 8 < ew)
            y, x = y[ok], x[ok]
            ok = m[y, x - step]  # 2 gap px at least
            for j in range(1, out + 1):
                ok &= ~m[y, np.clip(x + step * j, 0, ew - 1)]
            y, x = y[ok], x[ok]
            # the background beside a near object: left of it in the left eye, right of it in the right
            res.append((e, y, x + e * ew, step, bool((step < 0) == (e == 0))))
    return res


def ridge(v):
    """v: profiles (n x k) from the gap outward; the strongest 1 or 2 px ridge centred on positions 1 .. k - 3"""
    best = np.zeros(v.shape[0], np.float32)
    for p in range(1, v.shape[1] - 2):
        a, b = v[:, p] - v[:, p - 1], v[:, p] - v[:, p + 1]
        best = np.maximum(best, np.where(a * b > 0, np.minimum(np.abs(a), np.abs(b)), 0))
        c = 0.5 * (v[:, p] + v[:, p + 1])
        a, b = c - v[:, p - 1], c - v[:, p + 2]
        best = np.maximum(best, np.where(a * b > 0, np.minimum(np.abs(a), np.abs(b)), 0))
    return best


def lines(lum, ends):
    """(line_bg, line_obj, line_ref) over run_ends(): the last gap pixel and 5 past it, and 8 px further out"""
    out = {"bg": [], "obj": [], "ref": []}
    for e, y, x, step, bg in ends:
        v = np.stack([lum[y, x + step * (j - 2)] for j in range(8)], 1)  # 2 gap px (the second is the end), 6 out
        r = ridge(v[:, 1:])
        out["bg" if bg else "obj"].append(r)
        out["ref"].append(ridge(np.stack([lum[y, x + step * (j + 8)] for j in range(7)], 1)))
    mean = lambda a: float(np.concatenate(a).mean()) if sum(x.size for x in a) else float("nan")  # noqa: E731
    return mean(out["bg"]), mean(out["obj"]), mean(out["ref"])


def end_ring(holes, ends, n=3):
    """hole words (as the probe's) on the n real pixels past each end, the end pixel's word: what flicker() reads"""
    r = np.zeros_like(holes)
    for e, y, x, step, bg in ends:
        for j in range(1, n + 1):
            r[y, x + step * j] = holes[y, x]
    return r


def densest(mask):
    """the top left of the CROP x CROP window holding most of the mask (on a 64 px grid)"""
    h, w = mask.shape
    g = mask[:h // 64 * 64, :w // 64 * 64].reshape(h // 64, 64, w // 64, 64).sum((1, 3))
    n = CROP // 64
    best, at = -1, (0, 0)
    for y in range(g.shape[0] - n + 1):
        for x in range(g.shape[1] - n + 1):
            s = g[y:y + n, x:x + n].sum()
            if s > best:
                best, at = s, (y * 64, x * 64)
    return at


def score_set(d, variants, out_dir, rows):
    name = os.path.basename(d)[3:]
    blocks = replay.block_dirs(d)
    tmp = os.path.join(d, "out", "score")
    os.makedirs(tmp, exist_ok=True)
    eyes = {}  # (variant, k) -> luma of both eyes side by side, rgb
    base_holes = {}
    for vi, (vname, comp, opts) in enumerate(variants):
        spv = replay.build(comp, quiet=True)
        hist = (int(opts.phase1_or, 16) & 4) != 0
        for k, bd in enumerate(blocks):
            b = replay.settings(replay.read_push(bd), opts)
            # the fill and the edges (bits 8-14) are the variant's, not the capture's (later captures have them set)
            b["phase1"] = (b["phase1"] & ~0x7f00) | int(opts.phase1_or, 16)
            b["vr"]["eye_geom"] = (b["vr"]["eye_geom"] & 0x1fffffff) | (opts.band << 29)
            out = os.path.join(tmp, f"{vname}-{k}")
            last = os.path.join(tmp, f"{vname}-{k - 1}") if k else "-"
            replay.replay_block(bd, b, out, spv, prep=not os.path.exists(os.path.join(bd, "dil.bin")), probe=vi == 0,
                                hist_prev=last if hist else None)
            L, R, holes = replay.load_eyes(out, b["vr"])
            for ext in (".eye", ".holes", ".push.txt"):  # ~90 MB each at the default eye size: only the arrays are kept
                if os.path.exists(out + ext):
                    os.remove(out + ext)
            for ext in (".hist", ".hstate"):  # the last block's history, once this one's is made
                if k and os.path.exists(last + ext):
                    os.remove(last + ext)
            rgb = np.concatenate([L, R], 1)
            eyes[vname, k] = (luma(rgb), rgb)
            if vi == 0:
                if holes is None:
                    sys.exit(f"{vname}: no hole mask (the probe's anchors are not in its vrstereo.comp): put a variant "
                             "with them first")
                base_holes[k] = holes
        print(f"{name}: {vname} replayed ({len(blocks)} blocks)", flush=True)
    first = variants[0][0]
    names = [v[0] for v in variants]
    truths = [os.path.join(d, f"truth-{k}.npy") for k in range(len(blocks))]
    if all(os.path.exists(t) for t in truths):  # a synthetic set: the true eye images scored as one more variant
        for k, t in enumerate(truths):
            rgb = np.load(t)
            eyes["(truth)", k] = (luma(rgb), rgb)
        names.append("(truth)")
        fholes = {k: np.where(synth.disoccluded(d, k), h, 0).astype(np.uint32) for k, h in base_holes.items()}
    else:
        fholes = base_holes
    ends = {k: run_ends(h != 0) for k, h in base_holes.items()}
    rings = {k: end_ring(h, ends[k]) for k, h in base_holes.items()}
    for vname in names:
        r = {"set": name, "variant": vname, "blocks": len(blocks)}
        hp, df, d24, fm, f24, fl, fn, tr, t24 = [], [], [], [], [], [], [], [], []
        sb, so, rb, ro = [], [], [], []
        lb, lo, lr, fe = [], [], [], []
        for k, bd in enumerate(blocks):
            m = base_holes[k] != 0
            hp.append(m.mean() * 100)
            for lst, v in zip((sb, so, rb, ro), seams(eyes[vname, k][0], m)):
                lst.append(v)
            for lst, v in zip((lb, lo, lr), lines(eyes[vname, k][0], ends[k])):
                lst.append(v)
            if m.any():
                dd = np.abs(eyes[vname, k][0] - eyes[first, k][0])[m]
                df.append(dd.mean())
                d24.append((dd > 24).mean() * 100)
            if k > 0:
                f = flicker(eyes[vname, k][0], eyes[vname, k - 1][0], fholes[k], fholes[k - 1], bd,
                            replay.read_push(bd), blocks[k - 1])
                if f:
                    fm.append(f[0])
                    f24.append(f[1])
                    fl.append(f[2])
                    fn.append(f[3])
                f = flicker(eyes[vname, k][0], eyes[vname, k - 1][0], rings[k], rings[k - 1], bd,
                            replay.read_push(bd), blocks[k - 1])
                if f:
                    fe.append(f[0])
            tp = os.path.join(d, f"truth-{k}.npy")
            if os.path.exists(tp) and m.any():
                inside = np.load(os.path.join(d, f"inside-{k}.npy"))
                e = np.abs(eyes[vname, k][0] - luma(np.load(tp)))[m & inside]
                tr.append(e.mean())
                t24.append((e > 24).mean() * 100)
        mean = lambda v: f"{np.mean(v):.2f}" if v else ""  # noqa: E731
        r.update(holes=mean(hp), diff=mean(df), diff24=mean(d24), flicker=mean(fm), flicker24=mean(f24), floor=mean(fl),
                 pairs=f"{np.mean(fn):.0f}" if fn else "",
                 seam_bg=mean(sb), seam_obj=mean(so), edge_bg=mean(rb), edge_obj=mean(ro),
                 line_bg=mean(lb), line_obj=mean(lo), line_ref=mean(lr), flicker_end=mean(fe),
                 truth=mean(tr), truth24=mean(t24), flicker_last=mean(fm[-1:]), truth_last=mean(tr[-1:]))
        rows.append(r)
        print("  " + " ".join(f"{k} {v}" for k, v in r.items() if k != "set" and v != ""), flush=True)
    # the sheet: the last block, the densest holes
    k = len(blocks) - 1
    m = base_holes[k] != 0
    ew = m.shape[1] // 2
    tiles = []
    for side in range(2):
        y0, x0 = densest(m[:, side * ew:(side + 1) * ew])
        x0 += side * ew
        tiles.append((y0, x0))
    rows_img = []
    for vi, (vname, _, _) in enumerate(variants):
        rgb = eyes[vname, k][1]
        parts = [rgb[y0:y0 + CROP, x0:x0 + CROP] for y0, x0 in tiles]
        if vi == 0:
            parts += [(m[y0:y0 + CROP, x0:x0 + CROP, None] * np.array([255, 0, 0])).astype(np.uint8)
                      for y0, x0 in tiles]  # the holes in red
        row = np.concatenate([np.pad(p, ((0, CROP - p.shape[0]), (0, CROP - p.shape[1]), (0, 0))) for p in parts], 1)
        rows_img.append(row)
    wmax = max(r.shape[1] for r in rows_img)
    sheet = np.concatenate([np.pad(r, ((0, 8), (0, wmax - r.shape[1]), (0, 0)), constant_values=255) for r in rows_img], 0)
    Image.fromarray(sheet).save(os.path.join(out_dir, f"sheet-{name}.png"))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("variants", nargs="+")
    argv = sys.argv[1:]
    sets = []
    if "--" in argv:
        i = argv.index("--")
        argv, sets = argv[:i], argv[i + 1:]
    a = ap.parse_args(argv)
    variants = [parse_variant(v) for v in a.variants]
    os.makedirs(a.out, exist_ok=True)
    every = sorted(glob.glob(os.path.join(replay.RUNS, "vr-*")))
    dirs = [d for d in every if replay.block_dirs(d) and (not sets or os.path.basename(d)[3:] in sets)]
    if not dirs:
        sys.exit("no prepared VR sets" + (f" named {sets}" if sets else ""))
    rows = []
    for d in dirs:
        score_set(d, variants, a.out, rows)
    with open(os.path.join(a.out, "scores.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print("wrote", os.path.join(a.out, "scores.csv"))


if __name__ == "__main__":
    main()
