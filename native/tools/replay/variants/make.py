"""Gap fill variants of vrstereo.comp for score.py: the tree's vrstereo.comp with its hole fills (the trial fills, MIRROR
and BLUR) replaced by a snippet from this folder, and helpers.glsl put in front of main().

  python3 -I native/tools/replay/variants/make.py <out-dir> [<name> ...]    every *.glsl but helpers.glsl by default

Writes <out-dir>/<name>.comp. A snippet is the fill's "if (hole != 0.0) { ... c = ...; }"; the tree's else branch
(the normal pixel) follows it. In scope there: q0, ex, mm (the far surface's edge point, eye px along the baseline),
dv (4K px per eye px along it), hole (+-1: the direction into the far surface), hole_cut (the edge's disparity),
hole_d (how far behind the edge the far surface's own pixel is, eye px), shown (the far surface's disparity), fe
(this eye's share of the disparity, signed), q (the edge point, 4K px), e2s. docs/vr-gapfill.md has the results.
The history fill (in the tree's vrstereo.comp after the fills, pc.phase bit 2) stays over any snippet: score.py's
phase1-or 4 turns it on.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.join(HERE, "..", "..", "..", "m3b3", "vrstereo.comp")
START = "    if (hole != 0.0 && fill != 0u)\n"
END = "    else\n    {\n        const float fw = fovea(ray);\n"
MAIN = "\nvoid main()\n"


def make(name):
    s = open(TREE).read()
    i, j = s.index(START), s.index(END)
    assert s.count(START) == 1 and s.count(END) == 1 and s.count(MAIN) == 1
    snip = open(os.path.join(HERE, f"{name}.glsl")).read().rstrip("\n") + "\n"
    helpers = open(os.path.join(HERE, "helpers.glsl")).read()
    s = s[:i] + snip + s[j:]
    return s.replace(MAIN, "\n" + helpers + MAIN)


def main():
    out = sys.argv[1]
    names = sys.argv[2:] or sorted(f[:-5] for f in os.listdir(HERE) if f.endswith(".glsl") and f != "helpers.glsl")
    os.makedirs(out, exist_ok=True)
    for n in names:
        p = os.path.join(out, f"{n}.comp")
        open(p, "w").write(make(n))
        print(p)


if __name__ == "__main__":
    main()
