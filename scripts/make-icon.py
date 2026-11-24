#!/usr/bin/env python3
"""Generate hbc/icon.png - the Homebrew Channel icon (128x48, 8-bit RGB).

Pure stdlib: a PNG is just a signature, an IHDR header, a zlib-deflated
IDAT scanline block, and IEND. Each chunk carries a CRC32. Every scanline
is prefixed with filter byte 0 (no filtering).
"""
import os
import struct
import zlib

W, H = 128, 48

BG      = (13, 17, 23)
BORDER  = (31, 41, 55)
BODY    = (230, 232, 234)
EDGE    = (200, 204, 208)
STAND   = (75, 85, 99)
LED_HI  = (147, 197, 253)
LED_MID = (59, 130, 246)
LED_LO  = (30, 64, 175)
BAR_LO  = (22, 163, 74)
BAR_MID = (34, 197, 94)
BAR_CAP = (134, 239, 172)
PEAK    = (240, 253, 244)
FLOOR   = (20, 83, 45)

px = [[BG for _ in range(W)] for _ in range(H)]


def rect(x0, y0, x1, y1, c):
    """Filled rectangle, inclusive coordinates, clipped to the canvas."""
    for y in range(max(0, y0), min(H, y1 + 1)):
        for x in range(max(0, x0), min(W, x1 + 1)):
            px[y][x] = c


# 1 px frame so the icon has an edge on light backgrounds
rect(0, 0, W - 1, 0, BORDER)
rect(0, H - 1, W - 1, H - 1, BORDER)
rect(0, 0, 0, H - 1, BORDER)
rect(W - 1, 0, W - 1, H - 1, BORDER)

# Wii console, standing upright
rect(8, 4, 36, 43, BODY)
rect(34, 4, 36, 43, EDGE)            # right-hand shading
rect(14, 44, 30, 45, STAND)          # stand

# glowing disc-slot LED (vertical because the console stands)
rect(19, 10, 19, 34, LED_LO)
rect(20, 10, 22, 34, LED_MID)
rect(21, 11, 21, 33, LED_HI)
rect(23, 10, 23, 34, LED_LO)

# spectrum analyser: 11 bars, 5 px wide, 7 px pitch
heights = [10, 18, 28, 36, 24, 32, 40, 30, 20, 14, 8]
BASE = 43
for i, h in enumerate(heights):
    x0 = 46 + i * 7
    x1 = x0 + 4
    top = BASE - h + 1
    rect(x0, top, x1, BASE, BAR_MID)
    rect(x0, BASE - 3, x1, BASE, BAR_LO)     # darker toward the floor
    rect(x0, top, x1, top + 1, BAR_CAP)      # bright cap
rect(46, 44, 120, 44, FLOOR)

# detached peak-hold markers, like the app's "--" indicators
for i in (1, 4, 8):
    x0 = 46 + i * 7
    top = BASE - heights[i] + 1
    rect(x0, top - 4, x0 + 4, top - 3, PEAK)


def write_png(path):
    raw = b''.join(b'\x00' + bytes(v for p in row for v in p) for row in px)

    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data +
                struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))

    out = b'\x89PNG\r\n\x1a\n'
    # width, height, bit depth 8, colour type 2 (RGB), deflate, filter, no interlace
    out += chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
    out += chunk(b'IDAT', zlib.compress(raw, 9))
    out += chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(out)
    return len(out)


if __name__ == '__main__':
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    dest = os.path.join(root, 'hbc', 'icon.png')
    n = write_png(dest)
    print('wrote %s (%dx%d, %d bytes)' % (dest, W, H, n))