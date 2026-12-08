"""Render ui_test.c JSON drawing traces, not hardware screenshots.

Usage: python tools/render_ui.py dist/tests/ui-trace.jsonl
Output stays under dist/layout. Windows system fonts are not redistributed.
"""
import argparse
import json
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--font', type=Path, default=Path('C:/Windows/Fonts/msyh.ttc'))
    args = parser.parse_args()
    if not args.font.is_file():
        parser.error('Provide --font pointing to a local CJK font; no font is downloaded.')
    out = ROOT / 'dist' / 'layout'
    out.mkdir(parents=True, exist_ok=True)
    image = draw = None
    count = 0
    for line in args.trace.read_text(encoding='utf-8').splitlines():
        item = json.loads(line)
        op = item['op']
        if op == 'begin':
            w, h, name = item['width'], item['height'], item['name']
            scale = 1.25 if w > 600 else 1
            image = Image.new('1', (w, h), 1)
            draw = ImageDraw.Draw(image)
            fonts = [ImageFont.truetype(str(args.font), int(n * scale)) for n in (23, 29, 35)]
        elif op == 'clear':
            draw.rectangle((0, 0, w - 1, h - 1), fill=1)
        elif op == 'end':
            font = ImageFont.truetype(str(args.font), int(14 * scale))
            draw.text((int(24 * scale), int(12 * scale)), 'HOST MOCK / NOT HARDWARE', font=font, fill=0)
            target = out / f'{name}-{w}x{h}.png'
            image.save(target, optimize=True)
            assert target.stat().st_size < 100_000
            count += 1
        elif op == 'text':
            font = fonts[item['font']]
            draw.text((item['x'], item['y']), item['text'], fill=0 if item['black'] else 1, font=font, anchor='lt')
        else:
            x, y = item['x'], item['y']
            box = (x, y, x + item['w'] - 1, y + item['h'] - 1)
            a, b = item['a'], item['b']
            if op == 'fill':
                draw.rectangle(box, fill=0 if a else 1)
            elif op == 'rect':
                draw.rectangle(box, outline=0 if b else 1, width=a)
            elif op == 'round':
                draw.rounded_rectangle(box, radius=a, outline=0 if b else 1, width=2)
            elif op == 'roundfill':
                draw.rounded_rectangle(box, radius=a, fill=0 if b else 1)
            elif op == 'line':
                draw.line((x, y, x + item['w'], y + item['h']), fill=0 if b else 1, width=a)
            else:
                raise ValueError(f'Unsupported draw operation: {op}')
    print(f'Rendered {count} synthetic layout previews under {out}')


if __name__ == '__main__':
    main()
