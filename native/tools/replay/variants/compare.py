"""A labelled comparison image per set from score.py's sheets: the variants named, two to a row (left eye, right eye),
the hole mask first.

  python3 -I native/tools/replay/variants/compare.py <score-out-dir> <all variants, in score.py's order> -- <shown> ...

Writes <score-out-dir>/compare-<set>.png (4 x 384 px wide, about 1600).
"""
import glob
import os
import sys

from PIL import Image, ImageDraw, ImageFont

CROP, GAP = 384, 8


def main():
    argv = sys.argv[1:]
    i = argv.index("--")
    out, order, shown = argv[0], argv[1:i], argv[i + 1:]
    for path in sorted(glob.glob(os.path.join(out, "sheet-*.png"))):
        sheet = Image.open(path).convert("RGB")
        tile = lambda row, col: sheet.crop((col * CROP, row * (CROP + GAP), (col + 1) * CROP,  # noqa: E731
                                            row * (CROP + GAP) + CROP))
        cells = [("holes (red), left | right", tile(0, 2), tile(0, 3))]
        cells += [(n, tile(order.index(n), 0), tile(order.index(n), 1)) for n in shown]
        rows = (len(cells) + 1) // 2
        img = Image.new("RGB", (4 * CROP + GAP, rows * (CROP + 22)), (255, 255, 255))
        d = ImageDraw.Draw(img)
        font = ImageFont.load_default(size=16)
        for k, (name, a, b) in enumerate(cells):
            x, y = (k % 2) * (2 * CROP + GAP), (k // 2) * (CROP + 22)
            d.text((x + 4, y + 1), name, fill=(0, 0, 0), font=font)
            img.paste(a, (x, y + 20))
            img.paste(b, (x + CROP, y + 20))
        dst = os.path.join(out, "compare-" + os.path.basename(path)[6:])
        img.save(dst)
        print(dst)


if __name__ == "__main__":
    main()
