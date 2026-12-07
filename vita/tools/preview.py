#!/usr/bin/env python3
"""Host-side preview: render YMVita's real UI code into PNGs.

src/render.c and src/ui.c are portable C (no psp2 headers), so the exact
drawing code that runs on the console can be exercised on the PC. This is how
the framebuffer output was verified without a Vita in hand -- and it is NOT a
substitute for a run on hardware.

Build the tiny C harness with any host compiler, run it, then convert the raw
RGBA dumps here into PNGs.

    cc -I src -O2 -o build/preview tools/preview.c src/render.c src/ui.c
    ./build/preview build/preview_*.raw
    python tools/preview.py          # raw -> png

Note: on MSVC use /std:c11; on MSYS/gcc it just works.
"""
import glob
import os
import struct
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
BUILD = os.path.join(ROOT, "build")
W, H = 960, 544


def convert(raw_path):
    with open(raw_path, "rb") as f:
        data = f.read()
    if len(data) != W * H * 4:
        sys.exit("%s: expected %d bytes, got %d" % (raw_path, W * H * 4, len(data)))
    img = Image.frombytes("RGBA", (W, H), data)
    img = img.convert("RGB")   # alpha is always 0xFF in our blitter
    out = raw_path.replace(".raw", ".png")
    img.save(out)
    return out, img


def check(img, name):
    """Assert the achromatic contract: no chroma, background is true black."""
    px = img.load()
    bg = px[2, 540]            # bottom-left corner = page background
    non_grey = 0
    for y in range(0, H, 7):
        for x in range(0, W, 7):
            r, g, b = px[x, y]
            if abs(r - g) > 2 or abs(g - b) > 2:
                non_grey += 1
    # how much of the screen is not pure black (i.e. UI actually drew)
    lit = sum(1 for y in range(0, H, 3) for x in range(0, W, 3)
              if px[x, y] != (0, 0, 0))
    print("  %-22s bg=%s chromatic_px=%d non-black(sampled)=%d"
          % (name, bg, non_grey, lit))
    return bg == (0, 0, 0) and non_grey == 0 and lit > 200


def main():
    raws = sorted(glob.glob(os.path.join(BUILD, "preview_*.raw")))
    if not raws:
        sys.exit("no build/preview_*.raw -- run build/preview first")
    ok = True
    for raw in raws:
        out, img = convert(raw)
        name = os.path.basename(out)
        ok &= check(img, name)
        print("    -> %s" % out)
    print("PASS" if ok else "FAIL")


if __name__ == "__main__":
    main()
