"""Original monochrome launcher marks, on a common 64-unit grid."""
import io
from PIL import Image, ImageDraw


def draw_icon(slug):
    image = Image.new('1', (64, 64), 1)
    pen = ImageDraw.Draw(image)

    def line(*points):
        pen.line(points, fill=0, width=4, joint='curve')

    def dot(x, y, r=3):
        pen.ellipse((x-r, y-r, x+r, y+r), fill=0)

    def circle(x, y, r):
        pen.ellipse((x-r, y-r, x+r, y+r), outline=0, width=4)

    def tile(x, y, w=15, h=15):
        pen.rounded_rectangle((x, y, x+w, y+h), radius=3, outline=0, width=4)

    if slug == '2048':
        tile(8, 21, 20, 20); tile(36, 21, 20, 20)
        line((14, 27), (21, 31), (14, 35)); line((49, 27), (42, 31), (49, 35))
    elif slug == 'pairs':
        tile(8, 13, 24, 32); tile(33, 20, 22, 32)
        dot(20, 28); dot(44, 35)
    elif slug == 'slide':
        for x, y in [(12, 12), (36, 12), (12, 36)]: tile(x, y)
        line((51, 38), (51, 48), (38, 48)); line((42, 42), (37, 48), (43, 53))
    elif slug == 'lights':
        circle(32, 25, 12); line((25, 41), (39, 41)); line((27, 48), (37, 48))
        line((11, 23), (6, 23)); line((53, 23), (58, 23)); line((32, 5), (32, 1))
    elif slug == 'sudoku':
        for k in (25, 39):
            line((k, 9), (k, 54)); line((9, k), (54, k))
        dot(16, 16); dot(32, 32); dot(47, 47)
    elif slug == 'nim':
        for x, y in [(16, 46), (32, 46), (48, 46), (24, 31), (40, 31), (32, 16)]: circle(x, y, 7)
    elif slug == '24':
        # Four operands joined by three branches; no tiny text on the face.
        for x in (9, 24, 39, 54): dot(x, 14, 4)
        line((9, 22), (16, 31), (24, 22)); line((39, 22), (47, 31), (54, 22))
        line((16, 31), (32, 45), (47, 31)); dot(32, 49, 5)
    elif slug == 'calc':
        line((12, 20), (29, 20)); line((20, 12), (20, 29)); line((37, 20), (53, 20))
        line((14, 37), (26, 49)); line((26, 37), (14, 49)); line((37, 43), (53, 43)); dot(45, 36, 2); dot(45, 50, 2)
    elif slug == 'units':
        line((8, 44), (44, 8), (56, 20), (20, 56), (8, 44))
        for x, y in [(18, 34), (25, 27), (32, 20), (39, 13)]: line((x, y), (x+5, y+5))
    elif slug == 'dice':
        tile(11, 11, 42, 42)
        for x, y in [(20, 20), (44, 20), (32, 32), (20, 44), (44, 44)]: dot(x, y)
    elif slug == 'timer':
        circle(32, 36, 22); line((32, 36), (32, 22)); line((32, 36), (42, 42))
        line((26, 6), (38, 6)); line((32, 6), (32, 13))
    elif slug == 'habits':
        tile(9, 9, 46, 46)
        for x in (20, 32, 44):
            line((x, 9), (x, 4))
        line((18, 34), (28, 44), (46, 24))
    elif slug == 'ledger':
        tile(12, 6, 40, 52)
        for y in (20, 30, 40):
            line((20, y), (44, y))
        dot(20, 50, 3)
    else:
        raise ValueError(slug)
    out = io.BytesIO()
    image.save(out, format='PNG')
    return out.getvalue()
