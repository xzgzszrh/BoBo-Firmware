"""Build text-free, 1-bit BoBo firmware artwork from the supplied originals."""
from pathlib import Path

from PIL import Image, ImageDraw, ImageOps

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'src/images/bobo'
WALL_SIZE = (480, 800)
# Masks use the supplied 1024 x 1536 originals. Only typography is removed;
# document strokes, clock hands and other illustration details are retained.
WALLPAPERS = (
    ('WallpaperReadingWorld', 'reading-world', (
        (30, 40, 155, 127, 255),
        (627, 34, 1000, 234, 255),
        (32, 1452, 124, 1503, 255),
        (890, 1327, 976, 1428, 255),
    )),
    ('WallpaperGraduation', 'graduation', (
        (40, 42, 289, 216, 255),
        (845, 42, 988, 330, 255),
        (42, 1388, 248, 1478, 255),
        (807, 1393, 990, 1480, 0),
    )),
)


def mono(image, threshold=190):
    return image.point(lambda p: 0 if p < threshold else 255, '1')


def tile(image, size):
    canvas = Image.new('L', (size, size), 255)
    fitted = ImageOps.contain(image, (size - 16, size - 16), Image.Resampling.LANCZOS)
    canvas.paste(fitted, ((size - fitted.width) // 2, (size - fitted.height) // 2))
    return mono(canvas)


def wallpaper(stem, masks):
    image = Image.open(OUT / f'{stem}-source.png').convert('L')
    if image.size != (1024, 1536):
        raise ValueError(f'{stem}: typography masks require the original 1024 x 1536 artwork')
    draw = ImageDraw.Draw(image)
    for left, top, right, bottom, fill in masks:
        draw.rectangle((left, top, right, bottom), fill=fill)
    # Remove paper texture first; threshold again after proportional resampling.
    clean = image.point(lambda p: 0 if p < 190 else 255)
    fitted = ImageOps.fit(clean, WALL_SIZE, Image.Resampling.LANCZOS)
    result = mono(fitted, 170)
    result.save(OUT / f'{stem}.png')
    result.save(OUT / f'{stem}.bmp')
    return result


def array(name, image):
    data = image.tobytes()
    expected = ((image.width + 7) // 8) * image.height
    if image.mode != '1' or len(data) != expected:
        raise ValueError(f'{name}: invalid monochrome raster')
    rows = '\n'.join(
        '  ' + ', '.join(f'0x{x:02x}' for x in data[i:i + 24]) + ','
        for i in range(0, len(data), 24)
    )
    return (f'inline constexpr int {name}Width = {image.width}, {name}Height = {image.height};\n'
            f'inline constexpr uint8_t {name}[] = {{\n{rows}\n}};\n')


def main():
    logo = Image.open(OUT / 'logo-source.png').convert('L')
    box = logo.point(lambda p: 255 if p < 180 else 0).getbbox()
    crop = logo.crop(box)
    logo256, logo120 = tile(crop, 256), tile(crop, 120)
    symbol = tile(crop.crop((0, 0, crop.width, int(crop.height * .70))), 64)
    logo256.save(OUT / 'logo.png')
    symbol.save(OUT / 'mark.png')
    walls = [(name, wallpaper(stem, masks)) for name, stem, masks in WALLPAPERS]
    assets = [('Logo', logo256), ('Mark', symbol), *walls]
    header = '#pragma once\n#include <cstdint>\nnamespace BoBoAssets {\n'
    header += ''.join(array(name, image) for name, image in assets)
    header += f'inline constexpr int WallpaperWidth = {WALL_SIZE[0]}, WallpaperHeight = {WALL_SIZE[1]};\n'
    header += f'inline constexpr uint8_t WallpaperCount = {len(walls)};\n'
    header += 'inline constexpr const uint8_t* Wallpapers[] = {' + ', '.join(name for name, _ in walls) + '};\n'
    header += '}\n'
    (OUT / 'BoBoAssets.h').write_text(header)
    logo120.save(ROOT / 'src/images/Logo120.png')
    # Legacy square blitter expects a panel-oriented raster.
    (ROOT / 'src/images/Logo120.h').write_text('#pragma once\n#include <cstdint>\n' + array('Logo120', logo120.rotate(90)))
    print(f'Generated {len(walls)} text-free wallpapers, {WALL_SIZE[0]} x {WALL_SIZE[1]}, 1 bit per pixel.')


if __name__ == '__main__':
    main()
