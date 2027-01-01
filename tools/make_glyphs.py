#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M5 H6a: cuts the button pictures out of assets/glyphs/source/wiimote-buttons.png into assets/glyphs/*.png.

    python3 -I tools/make_glyphs.py                    run it again after editing the sheet; standard library only
    python3 -I tools/make_glyphs.py SHEET OUTDIR       another sheet, into another folder (to try new art)

The sheet holds seven buttons, each apart from the others on a transparent background. They are told apart by size: the two largest are
the D-pad and A, the next two 1 and 2, the three smallest -, HOME and + (each group read top to bottom, a row left to right). Anything
much smaller, such as a caption's letters, is left out. Every picture comes out with the button's face (its opaque part, without the
shadow) FACE px tall, or its size on the sheet if that is less (nothing is scaled up), with room around it for the shadow: MARGIN px
left and above and TAIL px right and below for a FACE px face, less in proportion for a smaller one. src/gfx/Glyphs.cpp finds the face
in the picture by its opacity.
"""
import os
import struct
import sys
import zlib

FACE, MARGIN, TAIL = 88, 4, 14
# by size, largest group first; inside a group in reading order
GROUPS = [["dpad", "a"], ["one", "two"], ["minus", "home", "plus"]]
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHEET = os.path.join(ROOT, "assets", "glyphs", "source", "wiimote-buttons.png")
OUT = os.path.join(ROOT, "assets", "glyphs")


def read_png(path):
    """(width, height, rows of RGBA bytes) of an 8-bit RGBA, not interlaced PNG."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit(path + ": not a PNG")
    pos, idat, header = 8, [], None
    while pos < len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat.append(body)
        pos += 12 + size
    w, h, depth, colour, _, _, interlace = header
    if (depth, colour, interlace) != (8, 6, 0):
        sys.exit(path + ": export it as 8-bit RGBA, not interlaced")
    raw = zlib.decompress(b"".join(idat))
    stride, prev, rows = w * 4, bytearray(w * 4), []
    for y in range(h):
        at = y * (stride + 1)
        kind, line = raw[at], bytearray(raw[at + 1:at + 1 + stride])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if kind == 1:
                line[i] = (line[i] + a) & 255
            elif kind == 2:
                line[i] = (line[i] + b) & 255
            elif kind == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    return w, h, rows


def write_png(path, w, h, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def pieces(w, h, rows):
    """The boxes of the sheet's separate pictures (runs of pixels that are not clear, joined where they touch)."""
    parent, boxes, above = [], [], []

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for y in range(h):
        alpha, x, here = rows[y][3::4], 0, []
        while x < w:
            if not alpha[x]:
                x += 1
                continue
            x0 = x
            while x < w and alpha[x]:
                x += 1
            me = len(parent)
            parent.append(me)
            boxes.append([x0, y, x, y + 1])
            for ax0, ax1, other in above:
                if ax0 <= x and x0 <= ax1:
                    a, b = find(other), find(me)
                    if a != b:
                        parent[b] = a
                        boxes[a] = [min(boxes[a][0], boxes[b][0]), min(boxes[a][1], boxes[b][1]),
                                    max(boxes[a][2], boxes[b][2]), max(boxes[a][3], boxes[b][3])]
            here.append((x0, x, me))
        above = here
    # Specks (stray pixels of an export) are not pictures.
    return [boxes[i] for i in range(len(parent)) if find(i) == i and (boxes[i][2] - boxes[i][0]) > 16 and (boxes[i][3] - boxes[i][1]) > 16]


def in_reading_order(boxes):
    rows = []
    for b in sorted(boxes, key=lambda b: b[1]):
        if rows and b[1] < max(o[3] for o in rows[-1]):
            rows[-1].append(b)
        else:
            rows.append([b])
    return [b for row in rows for b in sorted(row)]


def face_of(rows, box):
    """The box of the half-opaque-or-more pixels: the button without its shadow."""
    x0, y0, x1, y1 = box
    xs, ys = [], []
    for y in range(y0, y1):
        hit = [x for x in range(x0, x1) if rows[y][4 * x + 3] >= 200]
        if hit:
            ys.append(y)
            xs += (hit[0], hit[-1])
    return min(xs), min(ys), max(xs) + 1, max(ys) + 1


def shrink(rows, box, face):
    """The piece `box`, area-averaged (premultiplied) to the standard layout around `face`, never scaled up."""
    side = min(FACE, face[3] - face[1])
    step = (face[3] - face[1]) / side  # sheet px for one output px
    margin, tail = -(-MARGIN * side // FACE), -(-TAIL * side // FACE)  # rounded up
    width = margin + round((face[2] - face[0]) / step) + tail
    height = margin + side + tail
    for lost, edge in ((box[0], face[0] - margin * step), (box[1], face[1] - margin * step)):
        if lost < edge - 1:
            sys.exit("a shadow reaches further up or left than MARGIN allows")
    if box[2] > face[0] + (width - margin) * step + 1 or box[3] > face[1] + (side + tail) * step + 1:
        sys.exit("a shadow reaches further right or down than TAIL allows")

    def spans(origin, count, lo, hi):
        out = []
        for i in range(count):
            a, b = origin + (i - margin) * step, origin + (i + 1 - margin) * step
            out.append([(s, min(b, s + 1) - max(a, s)) for s in range(max(lo, int(a // 1)), min(hi, int(b // 1) + 1))
                        if min(b, s + 1) > max(a, s)])
        return out

    cols = spans(face[0], width, box[0], box[2])
    lines = spans(face[1], height, box[1], box[3])
    out = []
    for ly in lines:
        row = bytearray(width * 4)
        for i, cx in enumerate(cols):
            r = g = b = a = 0.0
            for y, wy in ly:
                src = rows[y]
                for x, wx in cx:
                    pa = src[4 * x + 3] * wx * wy
                    if pa:
                        r += src[4 * x] * pa
                        g += src[4 * x + 1] * pa
                        b += src[4 * x + 2] * pa
                        a += pa
            if a:
                row[4 * i:4 * i + 4] = bytes((round(r / a), round(g / a), round(b / a), min(255, round(a / (step * step)))))
        out.append(row)
    return width, height, out


def named(boxes):
    """(name, box) for the seven buttons."""
    side = lambda b: min(b[2] - b[0], b[3] - b[1])
    largest = max(map(side, boxes), default=0)
    buttons = [b for b in boxes if side(b) >= largest / 6]
    count = sum(map(len, GROUPS))
    if len(buttons) != count:
        sys.exit("expected %d buttons on the sheet, found %d: %s" % (count, len(buttons), buttons))
    buttons.sort(key=side, reverse=True)
    out, at = [], 0
    for group in GROUPS:
        out += zip(group, in_reading_order(buttons[at:at + len(group)]))
        at += len(group)
    return out


def main():
    sheet, out_dir = (sys.argv[1], sys.argv[2]) if len(sys.argv) == 3 else (SHEET, OUT)
    w, h, rows = read_png(sheet)
    for name, box in named(pieces(w, h, rows)):
        face = face_of(rows, box)
        pw, ph, out = shrink(rows, box, face)
        path = os.path.join(out_dir, name + ".png")
        write_png(path, pw, ph, out)
        print("%-5s face %dx%d on the sheet -> %s %dx%d, %d bytes" % (name, face[2] - face[0], face[3] - face[1], name + ".png", pw, ph, os.path.getsize(path)))


if __name__ == "__main__":
    main()
