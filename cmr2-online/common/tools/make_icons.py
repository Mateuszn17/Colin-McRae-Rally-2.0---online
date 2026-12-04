"""Draws the CMR2 Online icons (no image libraries needed).

    python common/tools/make_icons.py

Writes CMR2-server/res/server.ico and CMR2-multiplayer-extension/updater/res/updater.ico:
a rounded square with a checkered rally flag; blue for the server, orange with a
down arrow for the updater. Sizes 16, 24, 32, 48, 64, 256 (32-bit BMP entries).
"""
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SS = 4  # supersampling per axis


def inside_rounded(x, y, r):
    # unit square [0,1], corner radius r
    cx = min(max(x, r), 1 - r)
    cy = min(max(y, r), 1 - r)
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def shade(x, y, bg, arrow):
    """Colour (r,g,b,a) of point (x,y) in [0,1]^2, y down."""
    if not inside_rounded(x, y, 0.2):
        return (0, 0, 0, 0)
    # subtle vertical gradient
    t = y
    base = tuple(int(c * (1.08 - 0.22 * t)) for c in bg)
    base = tuple(min(255, c) for c in base)
    # flag pole
    if 0.22 <= x <= 0.28 and 0.18 <= y <= 0.86:
        return (245, 245, 245, 255)
    # waving checkered flag: 4x3 squares between x .28-.80, y .20-.56 with a sine wave
    import math
    fx0, fx1 = 0.28, 0.80
    if fx0 <= x <= fx1:
        u = (x - fx0) / (fx1 - fx0)
        wave = 0.04 * math.sin(u * math.pi * 2.0)
        fy0, fy1 = 0.20 + wave, 0.56 + wave
        if fy0 <= y <= fy1:
            v = (y - fy0) / (fy1 - fy0)
            cell = (int(u * 4) + int(v * 3)) % 2
            return (250, 250, 250, 255) if cell == 0 else (25, 25, 30, 255)
    if arrow:
        # down arrow at bottom right
        ax, ay = 0.66, 0.60
        if ax - 0.06 <= x <= ax + 0.06 and ay <= y <= ay + 0.14:
            return (255, 255, 255, 255)
        dy = y - (ay + 0.12)
        if 0 <= dy <= 0.16 and abs(x - ax) <= 0.17 * (1 - dy / 0.16):
            return (255, 255, 255, 255)
    return base + (255,)


def render(size, bg, arrow):
    px = []
    for j in range(size):
        row = []
        for i in range(size):
            acc = [0, 0, 0, 0]
            for sj in range(SS):
                for si in range(SS):
                    x = (i + (si + 0.5) / SS) / size
                    y = (j + (sj + 0.5) / SS) / size
                    r, g, b, a = shade(x, y, bg, arrow)
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            n = SS * SS
            a = acc[3] / n
            if acc[3]:
                row.append((acc[0] / acc[3], acc[1] / acc[3], acc[2] / acc[3], a))
            else:
                row.append((0, 0, 0, 0))
        px.append(row)
    return px


def bmp_entry(size, px):
    header = struct.pack('<IiiHHIIiiII', 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    data = bytearray()
    for j in reversed(range(size)):  # bottom-up
        for (r, g, b, a) in px[j]:
            data += bytes((int(b), int(g), int(r), int(round(a))))
    mask_row = ((size + 31) // 32) * 4
    data += bytes(mask_row * size)  # AND mask unused with alpha
    return header + bytes(data)


def write_ico(path, bg, arrow):
    sizes = [16, 24, 32, 48, 64, 256]
    images = [bmp_entry(s, render(s, bg, arrow)) for s in sizes]
    out = struct.pack('<HHH', 0, 1, len(sizes))
    offset = 6 + 16 * len(sizes)
    for s, img in zip(sizes, images):
        out += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(img), offset)
        offset += len(img)
    for img in images:
        out += img
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(out)
    print(path, len(out), 'bytes')


write_ico(os.path.join(ROOT, 'CMR2-server', 'res', 'server.ico'), (30, 90, 170), False)
write_ico(os.path.join(ROOT, 'CMR2-multiplayer-extension', 'updater', 'res', 'updater.ico'), (215, 110, 20), True)
