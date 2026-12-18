"""Generate the game's 16px ocean tiles and cutout sprites from scratch."""
from pathlib import Path
from random import Random
from PIL import Image, ImageDraw

out = Path(__file__).resolve().parents[1] / 'textures' / 'ocean'
out.mkdir(exist_ok=True)
rng = Random(9281)
palette = [(54, 100, 235), (237, 86, 164), (160, 63, 206), (234, 63, 46), (253, 192, 47)]


def shade(c, n):
    return tuple(max(0, min(255, v + n)) for v in c)


def save(name):
    for y in range(16):
        for x in range(16):
            c = tile.getpixel((x, y))
            if c[3]:
                tile.putpixel((x, y), shade(c[:3], rng.randrange(-16, 17)))
    tile.save(out / (name + '.png'))


for name, base in zip(('clay', 'ice', 'packed', 'blue', 'snow_layer'),
                      [(162, 168, 183), (149, 202, 244), (169, 205, 244), (66, 135, 231), (228, 242, 250)]):
    tile = Image.new('RGBA', (16, 16), base)
    if name not in ('clay', 'snow_layer'):
        for i in range(11):
            a, b = rng.randrange(16), rng.randrange(16)
            ImageDraw.Draw(tile).line((a, b, a+5, b-6), shade(base, rng.choice((-26, 34, 57))), rng.randrange(1, 3))
    save(name)

for k in range(10):
    c = palette[k % 5] if k < 5 else (125 + k, 123 + k, 127 + k)
    tile = Image.new('RGBA', (16, 16), shade(c, -30))
    pen = ImageDraw.Draw(tile)
    for j in range(24):
        x, y = rng.randrange(-2, 15), rng.randrange(-2, 15)
        pen.ellipse((x, y, x+3+k%3, y+4), c, outline=shade(c, 31))
        pen.point((x+2, y+2), shade(c, -54))
    save('block' + str(k))
    for variant in ('sprig', 'fan', 'wall'):
        tile = Image.new('RGBA', (16, 16))
        pen = ImageDraw.Draw(tile)
        for x in range(1, 16, 2):
            end = rng.randrange(1, 6) + (abs(x-8)//2 if variant != 'sprig' else 0)
            mid = (x+8)//2 + rng.randrange(-1, 2)
            pen.line((8, 15, mid, 10, x, end), shade(c, rng.randrange(-32, 22)), 2)
            pen.line((x-1, end, x+1, end), shade(c, 47))
            pen.line((mid, 10, mid+2, 7), c)
        save(variant + str(k))

for k, name in enumerate(('seagrass', 'lower', 'upper', 'kelp', 'tip')):
    tile = Image.new('RGBA', (16, 16))
    pen = ImageDraw.Draw(tile)
    if k < 3:
        for x in range(2, 16, 3):
            y = 0 if k == 1 else rng.randrange(1, 9)
            pen.line((x, 15, x-2, 9, x, y), (47, 133+x*3, 83), 2)
            pen.line((x, y, x-1, y+3), (122, 202, 91))
    else:
        pen.line((8, 15, 8, 0 if k == 3 else 5), (102, 158, 53), 2)
        for y in range(15, 4, -3):
            x = 2 if y%2 else 13
            pen.polygon([(8, y), (x, y-3), (x, y-6), (8, y-2)], (66, 135, 42))
            pen.line((8, y, x, y-5), (149, 183, 62))
    save(name)

for k in range(1, 5):
    tile = Image.new('RGBA', (16, 16))
    pen = ImageDraw.Draw(tile)
    for x in {1: [7], 2: [4, 10], 3: [2, 7, 12], 4: [1, 5, 9, 13]}[k]:
        y = rng.randrange(6, 11)
        pen.rectangle((x-1, y, x+1, 15), (83, 134, 54))
        pen.line((x-1, y, x-1, 15), (157, 184, 70))
        pen.line((x-1, y, x+1, y), (225, 251, 161))
        pen.point((x, y-1), (255, 255, 210))
    save('pickle' + str(k))
