#!/usr/bin/env python3
import os
import struct
import sys
import zlib

W = H = 512
CENTER = W // 2
POINTS = [(-125, -70), (-30, -130), (75, -95), (135, -5),
          (65, 95), (-55, 115), (-135, 35), (0, 0)]
EDGES = [(0, 1), (1, 2), (2, 3), (3, 4), (4, 5), (5, 6), (6, 0),
         (0, 7), (1, 7), (2, 7), (3, 7), (4, 7), (5, 7), (6, 7)]
NODE_RADIUS_SQ = 17 ** 2
EDGE_RADIUS_SQ = 2.6 ** 2
LIT = (70, 205, 255)
# Edge geometry is pixel-independent; compute it once.
SEGMENTS = []
for _i, _j in EDGES:
    _x1, _y1 = POINTS[_i]
    _x2, _y2 = POINTS[_j]
    _vx, _vy = _x2 - _x1, _y2 - _y1
    SEGMENTS.append((_x1, _y1, _vx, _vy, _vx * _vx + _vy * _vy))


def is_lit(dx, dy):
    """A simple original neural-network mark."""
    for ax, ay in POINTS:
        if (dx - ax) ** 2 + (dy - ay) ** 2 < NODE_RADIUS_SQ:
            return True
    for x1, y1, vx, vy, length_sq in SEGMENTS:
        t = max(0, min(1, ((dx - x1) * vx + (dy - y1) * vy) / length_sq))
        px, py = x1 + t * vx, y1 + t * vy
        if (dx - px) ** 2 + (dy - py) ** 2 < EDGE_RADIUS_SQ:
            return True
    return False


def chunk(kind, data):
    return (struct.pack(">I", len(data)) + kind + data
            + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff))


rows = []
for y in range(H):
    row = bytearray([0])
    background = (int(9 + 8 * y / H), int(20 + 12 * y / H),
                  int(42 + 24 * y / H))
    dy = y - CENTER
    for x in range(W):
        row.extend(LIT if is_lit(x - CENTER, dy) else background)
    rows.append(bytes(row))

raw = b"".join(rows)
png = b"\x89PNG\r\n\x1a\n"
png += chunk(b"IHDR", struct.pack(">2I5B", W, H, 8, 2, 0, 0, 0))
png += chunk(b"IDAT", zlib.compress(raw, 9))
png += chunk(b"IEND", b"")
output = sys.argv[1] if len(sys.argv) > 1 else "sce_sys/icon0.png"
os.makedirs(os.path.dirname(output) or ".", exist_ok=True)
with open(output, "wb") as fh:
    fh.write(png)
