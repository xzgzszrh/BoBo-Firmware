"""Generate an original monochrome burger icon (no McDonald's artwork or logo)."""
from pathlib import Path
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
image = Image.new('1', (224, 224), 1)
draw = ImageDraw.Draw(image)
# Top bun: a dome with a few seeds.
draw.chord((30, 34, 194, 150), 180, 360, fill=1, outline=0, width=12)
for x, y in ((80, 66), (112, 56), (144, 66)):
    draw.ellipse((x - 6, y - 4, x + 6, y + 4), fill=0)
# Lettuce: a wavy line.
wave = [(30 + i * 8, 104 + (8 if i % 2 else 0)) for i in range(21)]
draw.line(wave, fill=0, width=10, joint='curve')
# Patty.
draw.rounded_rectangle((30, 126, 194, 152), radius=13, outline=0, width=12)
# Bottom bun.
draw.rounded_rectangle((36, 162, 188, 196), radius=16, outline=0, width=12)
image.save(root / 'icon.png', optimize=True)
print('Generated original icon.png')
