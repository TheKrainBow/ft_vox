"""Rebuild original 16 px materials, inventory sprites and mono ambience."""
from pathlib import Path
import math
import random
import wave
from array import array
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
rng = random.Random(704)
tex = root / 'textures'


def palette(s):
    return ['#' + c for c in s.split()]


def stone(colors):
    # Small overlapping angular chips, wrapping both edges of the tile.
    image = Image.new('RGB', (16, 16), colors[1])
    draw = ImageDraw.Draw(image)
    for _ in range(72):
        x, y = rng.randrange(16), rng.randrange(16)
        length = rng.randrange(1, 5)
        k = rng.choice([1, 2, 2, 3])
        for a in (x, x-16):
            for b in (y, y-16):
                draw.line((a, b+1, a+length, b+1), colors[k])
                draw.line((a+1, b, a+length, b), colors[k+1])
                draw.point((a, b+2), colors[k-1])
    return image


rock = stone(palette('351722 542129 752b2b 923837 b75a4c'))
rock.save(tex/'netherrack.png')
d = ImageDraw.Draw(rock)
for x, y in [(1, 4), (5, 2), (10, 7), (3, 12), (12, 14), (7, 9)]:
    d.polygon([(x-1, y+1), (x, y-2), (x+3, y-2), (x+1, y+1)], '#502535')
    d.line((x, y, x+2, y-2), '#fff4da')
    d.line((x+1, y, x+2, y-1), '#c99f95')
rock.save(tex/'quartz_ore.png')
sand = stone(palette('291e22 3f2a28 584139 755649 876958'))
d = ImageDraw.Draw(sand)
for x, y in [(1, 1), (10, 5), (4, 10)]:
    d.arc((x, y, x+4, y+4), 170, 335, '#9d7960')
    d.line((x+1, y+2, x+1, y+3), '#26191d')
    d.point((x+3, y+2), '#26191d')
    d.point((x+2, y+4), '#342127')
sand.save(tex/'soul_sand.png')
lamp = stone(palette('773315 ae5a19 d88326 eba335 f9c958'))
d = ImageDraw.Draw(lamp)
for y in range(1, 16, 4):
    for x in range(1+(y//4 % 2)*2, 16, 5):
        d.rectangle((x-1, y, x+1, y+2), '#ffdf74')
        d.line((x, y, x+1, y+1), '#ffffda')
        d.point((x-1, y+2), '#ffb631')
lamp.save(tex/'glowstone.png')
brick = Image.new('RGB', (16, 16), '#210f1b')
d = ImageDraw.Draw(brick)
for y in range(0, 16, 4):
    for x in range(-4*(y//4 % 2), 16, 8):
        d.rectangle((x, y, x+6, y+2), rng.choice(['#532032', '#461c2a', '#592731']))
        d.line((x, y, x+5, y), '#733440')
        d.line((x+3, y+2, x+6, y+2), '#341421')
        d.point((x+1, y+1), '#612333')
brick.save(tex/'nether_bricks.png')
tile = Image.new('RGB', (16, 16), '#d0bbb4')
d = ImageDraw.Draw(tile)
d.rectangle((0, 0, 14, 14), '#fffaf0')
d.rectangle((1, 1, 14, 14), '#f2e6d9')
for x, y in [(2, 4), (5, 12), (9, 6), (11, 3), (3, 9)]:
    d.line((x, y, x+2, y-1), '#e6d7cd')
    d.point((x+2, y-2), '#fffbf1')
tile.save(tex/'quartz_block.png')


def sprite(name, colors, shape):
    image = Image.new('RGBA', (16, 16))
    colors = palette(colors)
    for y, row in enumerate(shape.strip().split()):
        for x, val in enumerate(row):
            if val != '.':
                image.putpixel((x+1, y+1), tuple(bytes.fromhex(colors[int(val)][1:])) + (255,))
    image.save(tex/'items'/(name+'.png'))


sprite('quartz', '664551 b28785 d7b5ab f7ead5 ffffee', '''
.........000
........0440
.......04430
......044320
.....0433320
..0.04333210
.0304333220
.0433332210.00
.043332210.030
.04333210.0320
.043321003320
..0321233210
...01111100
....00000''')
sprite('nether_brick', '1d0f18 3f1929 68293b 91404b be6456', '''
..............
........00
......004400
....0044333300
..004433333320
00443333332210
04333333221110
02333322111110
0123221111100
01121111100
.00111100
...0100
....0''')
sprite('glowstone_dust', '863e19 c76d1a f19a24 ffd74b ffffc1', '''
.......4
..3.......3
.....30
.....040..4
....04320
...0343310
..042234320
..0334322340
.043121343230
03234323331230
01323212123310
.001213232100
...0011100
.....000''')
steel = '171525 333344 57586c 999ead e1e9ee'
sprite('flint', steel, '''
.........00
........030
.......0430
......03210
.....032120
....0321120
...032112210
..0321221110
.04322111220
.0321112210
.021122110
..0111100
...0000''')
sprite('flint_steel', steel, '''
..00000
.0444430
043222330
0320000320..0
0320..0320.030
.00..0430.0320
....0430.03210
...0430.032120
..0430.0321120
..032003221210
..023032112210
...0232111100
....0011100
......000''')


def effect(name, duration, signal):
    rate = 22050
    path = root/'sounds'/'nether'/name
    path.mkdir(parents=True, exist_ok=True)
    data = array('h')
    for i in range(int(duration*rate)):
        t = i/rate
        fade = min(1., t*15, (duration-t)*7)
        data.append(int(27500*fade*max(-1, min(1, signal(t)))))
    with wave.open(str(path/'01.wav'), 'wb') as sound:
        sound.setparams((1, 2, rate, 0, 'NONE', 'NONE'))
        sound.writeframes(data.tobytes())


sin, tau = math.sin, math.tau
effect('portal', 1., lambda t: .3*sin(tau*78*t+sin(11*t))+.22*sin(tau*81*t)+.09*sin(tau*235*t))
effect('rumble', 4., lambda t: math.sin(math.pi*t/4)**2 * sum(
    sin(tau*f*t + sin(f*t*.07)) for f in (36, 39, 49, 53, 58, 76, 80, 107))*.125)
pops = [(rng.random()*.78, rng.uniform(75, 235)) for _ in range(9)]
effect('bubbles', 1., lambda t: sum(.58*math.exp(-30*(t-a))*sin(tau*f*(t-a)*(1+6*(t-a)))
                                   for a, f in pops if t>a))
sparks = [(rng.random()*.8, rng.uniform(.25, .95)) for _ in range(22)]
effect('crackle', 1., lambda t: rng.uniform(-1, 1)*(.055+sum(
    v*math.exp(-145*(t-a)) for a, v in sparks if t>a)))
