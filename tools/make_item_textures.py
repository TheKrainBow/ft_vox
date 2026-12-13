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
        for a in range(1, 7):  # a blade on one side of the handle, widening outward
            head |= diag(a, a, 9 - (a - 1) // 2, 14)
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


if __name__ == "__main__":
    main()
