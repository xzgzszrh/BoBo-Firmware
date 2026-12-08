"""Draws icon.png for 音乐: a vinyl record half out of its sleeve, black lines on white (build.py makes it 1-bit).

usage: python make_icon.py  ->  ../icon.png
"""
import os

from PIL import Image, ImageDraw

S = 256
img = Image.new("RGBA", (S, S), (255, 255, 255, 0))
d = ImageDraw.Draw(img)
W = 16
# Record (behind), peeking out to the right.
cx, cy, r = 150, 128, 92
d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(0, 0, 0, 255))
for rr in (74, 58):
    d.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), outline=(255, 255, 255, 255), width=5)
d.ellipse((cx - 30, cy - 30, cx + 30, cy + 30), fill=(255, 255, 255, 255))
d.ellipse((cx - 8, cy - 8, cx + 8, cy + 8), fill=(0, 0, 0, 255))
# Sleeve (front).
x0, y0, x1, y1 = 24, 40, 136, 216
d.rectangle((x0, y0, x1, y1), fill=(255, 255, 255, 255), outline=(0, 0, 0, 255), width=W)
# A note on the sleeve.
d.line((92, 82, 92, 160), fill=(0, 0, 0, 255), width=12)
d.line((92, 82, 116, 92), fill=(0, 0, 0, 255), width=12)
d.ellipse((60, 146, 96, 176), fill=(0, 0, 0, 255))
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "icon.png")
img.save(out)
print("wrote", os.path.abspath(out))
