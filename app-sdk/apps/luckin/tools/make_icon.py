"""Generate an original monochrome takeaway-cup icon (no Luckin artwork or logo)."""
from pathlib import Path
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
image = Image.new('1', (224, 224), 1)
draw = ImageDraw.Draw(image)
# Lid: a flat cap with a rim.
draw.rounded_rectangle((44, 30, 180, 58), radius=10, outline=0, width=12)
draw.line((62, 70, 162, 70), fill=0, width=10)
# Cup: a tapered body.
draw.line([(56, 70), (74, 196), (150, 196), (168, 70)], fill=0, width=12, joint='curve')
# Sleeve band.
draw.polygon([(64, 112), (160, 112), (154, 152), (70, 152)], fill=0)
# Steam above the lid.
for x in (90, 134):
    draw.arc((x - 12, 2, x + 12, 26), 200, 340, fill=0, width=6)
image.save(root / 'icon.png', optimize=True)
print('Generated original icon.png')
