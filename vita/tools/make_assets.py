#!/usr/bin/env python3
"""Make the sce_sys assets (achromatic, matching ux-design.md).

Vita LiveArea sizes:
  icon0.png            128x128  (bubble icon)
  livearea bg.png      840x500
  livearea startup.png 280x158

No Illustrator/Figma in the loop: plain PIL shapes, black + white only.
"""
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "sce_sys")
FONT = "C:/Windows/Fonts/segoeuib.ttf"

BG = (0, 0, 0)
WHITE = (255, 255, 255)
DIM = (136, 136, 136)
BORDER = (51, 51, 51)


def font(size):
    try:
        return ImageFont.truetype(FONT, size)
    except OSError:
        return ImageFont.load_default()


def icon():
    img = Image.new("RGB", (128, 128), BG)
    d = ImageDraw.Draw(img)
    # rounded frame
    d.rounded_rectangle([8, 8, 119, 119], radius=18, outline=WHITE, width=4)
    # a wave (three bars) = "Моя волна"
    bars = [(38, 44, 58), (56, 28, 78), (74, 38, 96), (92, 50, 66)]
    for i, (x, y0, y1) in enumerate(bars):
        d.rectangle([x, y0, x + 8, y1], fill=WHITE)
    d.text((34, 100), "YM", font=font(18), fill=DIM)
    img.save(os.path.join(OUT, "icon0.png"))


def bg():
    img = Image.new("RGB", (840, 500), BG)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, 839, 499], outline=BORDER, width=2)
    d.text((60, 170), "YMVita", font=font(78), fill=WHITE)
    d.text((62, 262), "Яндекс Музыка для PS Vita", font=font(26), fill=DIM)
    # minimal equalizer strip
    heights = [18, 44, 70, 34, 58, 26, 48]
    x = 62
    for h in heights:
        d.rectangle([x, 340 - h, x + 14, 340], fill=WHITE)
        x += 24
    d.text((62, 380), "Скачал дома — слушаешь оффлайн", font=font(20), fill=DIM)
    img.save(os.path.join(OUT, "livearea", "contents", "bg.png"))


def startup():
    img = Image.new("RGB", (280, 158), BG)
    d = ImageDraw.Draw(img)
    heights = [14, 32, 52, 26, 42]
    x = 116
    for h in heights:
        d.rectangle([x, 74 - h, x + 10, 74], fill=WHITE)
        x += 16
    d.text((104, 92), "YMVita", font=font(28), fill=WHITE)
    img.save(os.path.join(OUT, "livearea", "contents", "startup.png"))


def main():
    os.makedirs(os.path.join(OUT, "livearea", "contents"), exist_ok=True)
    icon()
    bg()
    startup()
    for p in ("icon0.png", "livearea/contents/bg.png", "livearea/contents/startup.png"):
        full = os.path.join(OUT, p)
        print("%s  %s  %d bytes" % (p, Image.open(full).size, os.path.getsize(full)))


if __name__ == "__main__":
    main()
