"""Generate an original monochrome house/power icon (no Xiaomi artwork)."""
from pathlib import Path
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
image = Image.new('1', (224, 224), 1)
draw = ImageDraw.Draw(image)
draw.line([(24, 102), (112, 28), (200, 102)], fill=0, width=12)
draw.line([(46, 90), (46, 194), (178, 194), (178, 90)], fill=0, width=12)
draw.arc((78, 105, 146, 173), 300, 240, fill=0, width=10)
draw.line((112, 96, 112, 136), fill=0, width=10)
image.save(root / 'icon.png', optimize=True)
print('Generated original icon.png')
