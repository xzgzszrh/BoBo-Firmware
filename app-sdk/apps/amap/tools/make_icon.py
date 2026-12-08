"""Generate an original monochrome folded-map + pin icon (no Amap artwork or logo)."""
from pathlib import Path
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
image = Image.new('1', (224, 224), 1)
draw = ImageDraw.Draw(image)
# Folded map: three panels.
panels = [(24, 70, 82, 200, 52, 186), (82, 56, 142, 186, 112, 200), (142, 70, 200, 200, 172, 186)]
draw.polygon([(24, 70), (82, 56), (142, 70), (200, 56), (200, 186), (142, 200), (82, 186), (24, 200)], outline=0, width=10)
draw.line([(82, 56), (82, 186)], fill=0, width=8)
draw.line([(142, 70), (142, 200)], fill=0, width=8)
# Route: dashed path.
for x in range(40, 120, 18):
    draw.line([(x, 168 - (x - 40) // 3), (x + 9, 165 - (x - 40) // 3)], fill=0, width=7)
# Pin.
draw.ellipse((120, 18, 184, 82), fill=0)
draw.polygon([(126, 64), (178, 64), (152, 118)], fill=0)
draw.ellipse((140, 38, 164, 62), fill=1)
image.save(root / 'icon.png', optimize=True)
print('Generated original icon.png')
