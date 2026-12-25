#!/usr/bin/env python3
"""Generate the tray icons in client/windows/res/.

Pure Python, no third-party modules. Draws a clipboard with an up arrow
(copier, blue) or down arrow (paster, green), or both at 16, 32 and 48 pixels. The
*_busy variants, shown while a transfer runs, have an orange arrow.

Usage: python3 tools/make_icons.py
"""
import os
import struct

SIZES = (16, 32, 48)
SUB = 4  # supersampling per axis

BOARD = (0x5B, 0x64, 0x70, 255)
CLIP = (0xC0, 0xC6, 0xCF, 255)
PAPER = (0xFF, 0xFF, 0xFF, 255)


def in_round_rect(x, y, x0, y0, x1, y1, r):
    if not (x0 <= x <= x1 and y0 <= y <= y1):
        return False
    cx = min(max(x, x0 + r), x1 - r)
    cy = min(max(y, y0 + r), y1 - r)
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def in_triangle(x, y, a, b, c):
    def side(p, q):
        return (q[0] - p[0]) * (y - p[1]) - (q[1] - p[1]) * (x - p[0])

    d1, d2, d3 = side(a, b), side(b, c), side(c, a)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def shapes(direction, color):
    """Shapes on a 32x32 design canvas, painted in order."""
    s = [
        (lambda x, y: in_round_rect(x, y, 4, 3, 28, 31, 3), BOARD),
        (lambda x, y: in_round_rect(x, y, 7, 7, 25, 28, 1), PAPER),
        (lambda x, y: in_round_rect(x, y, 10.5, 1, 21.5, 7.5, 2), CLIP),
    ]
    if direction == "both":
        # Two adjacent arrows, each wide enough for the 16px tray icon.
        s.append((lambda x, y: 10 <= x <= 13 and 15 <= y <= 25.5, color))
        s.append((lambda x, y: in_triangle(x, y, (7, 16), (16, 16), (11.5, 9)), color))
        s.append((lambda x, y: 19 <= x <= 22 and 9.5 <= y <= 20, color))
        s.append((lambda x, y: in_triangle(x, y, (16, 19), (25, 19), (20.5, 26)), color))
    elif direction == "copier":
        s.append((lambda x, y: 13.5 <= x <= 18.5 and 15 <= y <= 25.5, color))
        s.append((lambda x, y: in_triangle(x, y, (9.5, 16.5), (22.5, 16.5), (16, 9.5)), color))
    else:
        s.append((lambda x, y: 13.5 <= x <= 18.5 and 9.5 <= y <= 20, color))
        s.append((lambda x, y: in_triangle(x, y, (9.5, 18.5), (22.5, 18.5), (16, 25.5)), color))
    return s


def render(size, direction, color):
    sh = shapes(direction, color)
    rows = []
    for py in range(size):
        row = []
        for px in range(size):
            acc = [0, 0, 0, 0]
            for sy in range(SUB):
                for sx in range(SUB):
                    x = (px + (sx + 0.5) / SUB) * 32 / size
                    y = (py + (sy + 0.5) / SUB) * 32 / size
                    c = (0, 0, 0, 0)
                    for f, col in sh:
                        if f(x, y):
                            c = col
                    # accumulate premultiplied
                    a = c[3]
                    acc[0] += c[0] * a
                    acc[1] += c[1] * a
                    acc[2] += c[2] * a
                    acc[3] += a
            n = SUB * SUB
            a = acc[3] / n
            if a == 0:
                row.append((0, 0, 0, 0))
            else:
                row.append(tuple(round(acc[i] / acc[3]) for i in range(3)) + (round(a),))
        rows.append(row)
    return rows


def ico_entry(size, rows):
    hdr = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    pix = b"".join(bytes((r[2], r[1], r[0], r[3])) for row in reversed(rows) for r in row)
    mask_stride = ((size + 31) // 32) * 4
    mask = b"\0" * (mask_stride * size)
    return hdr + pix + mask


def write_ico(path, direction, color):
    images = [ico_entry(s, render(s, direction, color)) for s in SIZES]
    out = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    for s, img in zip(SIZES, images):
        out += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(img), offset)
        offset += len(img)
    out += b"".join(images)
    with open(path, "wb") as f:
        f.write(out)


def main():
    res = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "client", "windows", "res")
    colors = {
        "copier": (0x1E, 0x6F, 0xD9, 255),
        "paster": (0x1F, 0x9D, 0x55, 255),
        "both": (0x7B, 0x3E, 0xC6, 255),
    }
    busy = (0xF0, 0x8C, 0x00, 255)
    for mode, color in colors.items():
        write_ico(os.path.join(res, mode + ".ico"), mode, color)
        write_ico(os.path.join(res, mode + "_busy.ico"), mode, busy)


if __name__ == "__main__":
    main()
