#!/usr/bin/env python3
"""Draws the placeholder item icons (textures/items/*.png) and the crafting table
(textures/crafting_table_top.png, _side.png): 16x16 pixel art, no dependencies.
Shapes are masks shaded automatically (lit top-left, dark bottom-right, outlined).
Run from the repo root: python3 tools/make_item_textures.py"""
import struct
import zlib

N = 16


def png(path, pixels):  # pixels: N rows of N (r, g, b, a)
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in pixels)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", N, N, 8, 6, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    open(path, "wb").write(data)


# Light, mid, dark, outline.
PALETTE = {
    "wood": [(184, 148, 92), (150, 111, 62), (104, 77, 40), (52, 36, 18)],
    "stone": [(172, 172, 172), (128, 128, 128), (88, 88, 88), (38, 38, 38)],
    "iron": [(246, 246, 246), (214, 214, 214), (160, 160, 168), (56, 56, 62)],
    "gold": [(255, 252, 140), (250, 212, 44), (196, 146, 18), (88, 58, 8)],
    "diamond": [(210, 255, 250), (84, 222, 212), (28, 148, 148), (8, 58, 60)],
    "coal": [(92, 92, 92), (52, 52, 52), (28, 28, 28), (12, 12, 12)],
}
HANDLE = [(150, 112, 46), (110, 82, 32), (52, 36, 18)]


def shade(mask, colors):
    """mask: set of (x, y) -> shaded pixels; the outline around it in colors[3]."""
    out = [[(0, 0, 0, 0)] * N for _ in range(N)]
    for (x, y) in mask:
        up_left = (x - 1, y) not in mask or (x, y - 1) not in mask
        down_right = (x + 1, y) not in mask or (x, y + 1) not in mask
        c = colors[0] if up_left and not down_right else colors[2] if down_right else colors[1]
        out[y][x] = c + (255,)
    return out


def outline(img, color):
    filled = {(x, y) for y in range(N) for x in range(N) if img[y][x][3]}
    for y in range(N):
        for x in range(N):
            if (x, y) not in filled and any((x + dx, y + dy) in filled for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                img[y][x] = color + (255,)
    return img


def layer(base, top):
    return [[t if t[3] else b for b, t in zip(rb, rt)] for rb, rt in zip(base, top)]


def ascii_mask(rows):
    return {(x, y) for y, row in enumerate(rows) for x, c in enumerate(row) if c == "#"}


# Along the handle: a = x - y (bottom-left to top-right), across it: b = x + y.
def diag(a0, a1, b0, b1):
    return {(x, y) for y in range(N) for x in range(N) if a0 <= x - y <= a1 and b0 <= x + y <= b1}


def handle(a0, a1):
    light = diag(a0, a1, 15, 15)
    dark = diag(a0, a1, 16, 16)
    img = [[(0, 0, 0, 0)] * N for _ in range(N)]
    for (x, y) in light: img[y][x] = HANDLE[0] + (255,)
    for (x, y) in dark: img[y][x] = HANDLE[1] + (255,)
    return img


def tool(kind, colors):
    if kind == "pickaxe":
        head = set()
        for b in range(7, 25):  # a bar across the handle's end, curving down at both ends
            bend = round(((b - 15.5) / 8.5) ** 2 * 3)
            head |= diag(3 - bend, 5 - bend, b, b)
        stick = handle(-11, 4)
    elif kind == "axe":
        head = set()
        for a in range(1, 7):  # a blade below the handle, widening outward
            head |= diag(a, a, 17, 22 + (a - 1) // 2)
        stick = handle(-11, 7)
    elif kind == "shovel":
        head = set()
        for a in range(4, 12):
            w = 2 if a in (4, 11) else 3
            head |= diag(a, a, 15 - w, 16 + w)
        stick = handle(-11, 4)
    else:  # sword: blade, guard, grip
        head = diag(-2, 12, 15, 16) - diag(12, 12, 16, 16)
        guard = diag(-4, -3, 12, 19)
        img = outline(layer(handle(-11, -5), shade(head | guard, colors)), colors[3])
        return img
    return outline(layer(stick, shade(head, colors)), colors[3])


ARMOR = {
    "helmet": ["", "", ".....######", "....########", "...##########", "...##########", "...##########", "...###....###", "...##......##", "...##......##"],
    "chestplate": ["", "..###......###", "..####....####", "..############", "..############", "..############",
                   "...##########", "....########", "....########", "....########", "....########", "....########"],
    "leggings": ["", "", "...##########", "...##########", "...####..####", "...###....###", "...###....###",
                 "...###....###", "...###....###", "...###....###", "...###....###", "...###....###"],
    "boots": ["", "", "", "", "", "...###....###", "...###....###", "...###....###", "..####...####", ".#####..#####", ".#####..#####"],
}
INGOT = ["", "", "", "", "", "", ".....######", "....########", "...##########", "..############", ".##############"]
DIAMOND = ["", "", "", "", ".....######", "....########", "...##########", "....########", ".....######",
           "......####", ".......##"]
COAL = ["", "", "", "", ".....####", "...#######", "..#########", "..##########", ".###########", "..##########",
        "...########", ".....####"]


def flat(rows, colors):
    return outline(shade(ascii_mask(rows), colors), colors[3])


def read_ppm(path):
    data = open(path, "rb").read().split(b"\n", 3)
    w, h = map(int, data[1].split())
    px = data[3]
    return [[tuple(px[(y * w + x) * 3:(y * w + x) * 3 + 3]) + (255,) for x in range(N)] for y in range(N)]


def darker(c, k):
    return tuple(int(v * k) for v in c[:3]) + (255,)


def table_textures():
    planks = read_ppm("textures/planks.ppm")
    top = [row[:] for row in planks]
    for y in range(N):
        for x in range(N):
            edge = x in (0, 15) or y in (0, 15)
            grid = x in (5, 10) or y in (5, 10)
            if edge: top[y][x] = darker(planks[y][x], 0.5)
            elif grid: top[y][x] = darker(planks[y][x], 0.72)
            else: top[y][x] = darker(planks[y][x], 1.1 if (x + y) % 7 else 1.0)
    side = [row[:] for row in planks]
    tools = ["", "", "..##........##..", "..##.......####.", "..##........##..", "..##........##..",
             "..##........##..", "..##........##..", "..##........##.."]
    saw = [".#######.......", ".##.#.#.#......"]
    for y in range(N):
        for x in range(N):
            if y in (0, 15) or x in (0, 15): side[y][x] = darker(planks[y][x], 0.5)
            elif y == 1: side[y][x] = darker(planks[y][x], 0.7)
    for y, row in enumerate(tools):
        for x, c in enumerate(row):
            if c == "#": side[y][x] = (70, 70, 74, 255) if y < 4 and x > 8 else HANDLE[1] + (255,)
    for y, row in enumerate(saw):
        for x, c in enumerate(row):
            if c == "#": side[y + 11][x + 2] = (150, 150, 156, 255)
    png("textures/crafting_table_top.png", top)
    png("textures/crafting_table_side.png", side)


def furnace_textures():
    charcoal = [""] * 3 + [".......####", "......######", "....#########", "...#########",
                           "..##########", "..#########", "...#######", "..######", "...####"]
    png("textures/items/charcoal.png", flat(charcoal, [(110, 97, 90), (64, 54, 53), (34, 26, 24), (15, 11, 12)]))
    glass = [[(0, 0, 0, 0)] * N for _ in range(N)]
    for y in range(N):
        for x in range(N):
            if x in (0, 15) or y in (0, 15):
                glass[y][x] = (194, 232, 241, 255) if x == 0 or y == 0 else (120, 169, 192, 255)
            elif (x + y in (7, 23) and 2 <= x <= 13 and 2 <= y <= 13) or (x, y) in ((6, 4), (5, 5), (10, 10)):
                glass[y][x] = (224, 249, 255, 255)
    png("textures/glass.png", glass)

    # Hand-pixelled courses of basalt, iron bands, and a firebrick arch.
    palette = dict(zip("0123456789abcdef", [
        "100f12", "19191d", "24252a", "323338", "41434a", "50535a", "62646a", "77797e",
        "918f8a", "302626", "443532", "59443c", "71584b", "8a705e", "a38b73", "c4ae91",
    ]))
    palette.update(zip("rstuvw", ["61211b", "982d15", "ce4216", "f5781d", "ffb837", "ffe681"]))

    def tile(name, rows):
        assert len(rows) == N and all(len(row) == N for row in rows), name
        png("textures/furnace" + name + ".png",
            [[tuple(bytes.fromhex(palette[c])) + (255,) for c in row] for row in rows])

    # The same cap and foot wrap around the front and sides.
    cap = ["6675655665576555", "4834443344433483", "2312221222122132"]
    foot = ["5765664555656654", "3823433334333282", "2211122112211121"]
    tile("_side", cap + [
        "4655463256554643",
        "3544542143445432",
        "2333321123322321",
        "6542566555246554",
        "4431544454134543",
        "3321333432123322",
        "2122211212221121",
        "5655456526556544",
        "3445444314544543",
        "2333323213233321",
    ] + foot)
    tile("_top", [
        "5667655667566654",
        "6843543443454383",
        "6422221121222243",
        "5327655565655232",
        "6425422222236243",
        "5424235545325243",
        "4324244434425232",
        "5425244343424243",
        "6424243444325243",
        "5325243334324232",
        "6425233433224243",
        "5425332222235243",
        "4324544345443232",
        "6422221222122243",
        "5834434334433482",
        "3332323332333322",
    ])
    tile("_bottom", [
        "3233433332334332",
        "2412222122212141",
        "3114544343444112",
        "3233433233343232",
        "3242322123223242",
        "3231112211111232",
        "2144431434431431",
        "3233321323331322",
        "3232321233221322",
        "2132111112111231",
        "3244342424444242",
        "3233432223332232",
        "3232222322232232",
        "2113443433433111",
        "2412221222122141",
        "2122221122122221",
    ])
    arch = cap + [
        "46543dc8ed3c5543",
        "343ecbaedabce332",
        "23dcba9999abcd32",
    ]
    sill = [
        "23ba98766789ab22",
        "4532111111112353",
        "3421030303031242",
    ] + foot
    tile("", arch + [
        "46cb91000019ac43",
        "34ba100000019b32",
        "23a9101121019a21",
        "45cb124313219b43",
    ] + sill)
    tile("_lit", arch + [
        "46cb9r0rtr0rac43",
        "34bartrsusrt9b32",
        "23a9tusuuvst9a21",
        "45cbuvtvwwvu9b43",
    ] + sill)


def main():
    import os
    os.makedirs("textures/items", exist_ok=True)
    tiers = [("wooden", "wood"), ("stone", "stone"), ("iron", "iron"), ("golden", "gold"), ("diamond", "diamond")]
    for name, pal in tiers:
        for kind in ("pickaxe", "axe", "shovel", "sword"):
            png(f"textures/items/{name}_{kind}.png", tool(kind, PALETTE[pal]))
    for name, pal in (("iron", "iron"), ("golden", "gold"), ("diamond", "diamond")):
        for piece, rows in ARMOR.items():
            png(f"textures/items/{name}_{piece}.png", flat(rows, PALETTE[pal]))
    png("textures/items/iron_ingot.png", flat(INGOT, PALETTE["iron"]))
    png("textures/items/gold_ingot.png", flat(INGOT, PALETTE["gold"]))
    png("textures/items/diamond.png", flat(DIAMOND, PALETTE["diamond"]))
    png("textures/items/coal.png", flat(COAL, PALETTE["coal"]))
    png("textures/items/stick.png", handle(-11, 11))
    table_textures()
    furnace_textures()


if __name__ == "__main__":
    main()
