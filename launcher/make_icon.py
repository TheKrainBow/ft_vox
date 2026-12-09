#!/usr/bin/env python3
"""Writes launcher/ft_vox.ico: an isometric grass block, pixel art, 16 to 256 px.
Run by hand when the design changes (the .ico is committed): python3 launcher/make_icon.py"""
import struct, zlib, os

def block(size):
    # Faces are 8x8 texels; each pixel finds its face and texel by inverting the projection.
    w = size
    cx = w / 2
    top_c = (0.36, 0.67, 0.25); side = (0.55, 0.38, 0.25)
    px = []
    def shade(c, k): return tuple(min(1, max(0, v * k)) for v in c)
    def noise(a, b, f): return 1 + 0.10 * (((a * 7 + b * 13 + f * 5) * 2654435761 >> 7) % 5 - 2) / 2
    for y in range(w):
        row = []
        for x in range(w):
            X, Y = (x + 0.5) / w, (y + 0.5) / w  # 0..1
            # Iso basis: right edge (0.5, 0.25), left edge (-0.5, 0.25), down (0, 0.5); top corner at (0.5, 0.02).
            ox, oy = X - 0.5, Y - 0.02
            a = ox + 2 * oy      # along right edge, 0..1 on the top face
            b = -ox + 2 * oy     # along left edge
            color = None
            if 0 <= a <= 1 and 0 <= b <= 1:
                color = shade(top_c, noise(int(a * 8), int(b * 8), 1))
            if color is None:
                # Side faces: below the top face's lower edges, 0.5 tall.
                if X <= 0.5:
                    s = (0.5 - X) / 0.5          # 0 at the middle, 1 at the left
                    yt = 0.02 + 0.5 - 0.25 * s   # top edge of the left face at this x
                    t = (Y - yt) / 0.48
                    if 0 <= t <= 1 and 0 <= s <= 1:
                        u, v = int(s * 8), int(t * 8)
                        base = top_c if v < 2 or (v == 2 and (u * 3) % 4 == 0) else side
                        color = shade(base, 0.82 * noise(u, v, 2))
                else:
                    s = (X - 0.5) / 0.5
                    yt = 0.02 + 0.5 - 0.25 * s
                    t = (Y - yt) / 0.48
                    if 0 <= t <= 1 and 0 <= s <= 1:
                        u, v = int(s * 8), int(t * 8)
                        base = top_c if v < 2 or (v == 2 and (u * 5) % 4 == 1) else side
                        color = shade(base, 0.62 * noise(u, v, 3))
            row.append(None if color is None else tuple(int(c * 255) for c in color))
        px.append(row)
    # A dark outline one pixel around the block, for small sizes on any background.
    out = []
    for y in range(w):
        r = []
        for x in range(w):
            c = px[y][x]
            if c is None and any(0 <= y + dy < w and 0 <= x + dx < w and px[y + dy][x + dx] for dy, dx in ((0,1),(1,0),(0,-1),(-1,0))):
                r.append((30, 22, 16, 255))
            else:
                r.append((0, 0, 0, 0) if c is None else c + (255,))
        out.append(r)
    return out

def png(img):
    w = len(img)
    raw = b''.join(b'\0' + bytes(v for p in row for v in p) for row in img)
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, w, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')

sizes = [16, 24, 32, 48, 64, 128, 256]
images = [png(block(s)) for s in sizes]
head = struct.pack('<HHH', 0, 1, len(sizes))
offset = 6 + 16 * len(sizes)
entries = b''
for s, data in zip(sizes, images):
    entries += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ft_vox.ico')
open(path, 'wb').write(head + entries + b''.join(images))
