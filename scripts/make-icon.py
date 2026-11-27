#!/usr/bin/env python3
"""WiiSpin Homebrew Channel icon.

Replaces the old arc-mark + hand-built stroke wordmark with the REAL brand
outlines from the README lockup, so the tile and the banner are literally the
same letterforms. Text-only: at 128x48 that yields ~4.1 px stems instead of
the ~2.6 px you get when a mark shares the tile.

Corrections applied on import (the lockup SVG still has these defects):
  * "Wii" cap height 81.5 vs "Spin" 73.8  -> scale 0.9056 about its baseline
  * baselines 104.166 vs 102.744          -> aligned to 102.744
  * word gap 31.2 vs 13.7 letter gap      -> Spin nudged left 16.15

Pipeline: parse M/L/C/Z -> flatten beziers -> nonzero scanline fill at 4x
supersampling -> composite. Pure stdlib: no fonts, no Pillow, no cairo.
The nonzero rule is what makes the 'p' counter a real hole.

Outputs:
  hbc/icon.png      128x48   8-bit RGB   (what the Homebrew Channel loads)
  hbc/icon.svg      128x48   viewBox     (same geometry, vector)
  hbc/icon-4x.png   512x192              (proof sheet, not shipped)

Run:  python3 scripts/make-icon.py
"""
import math
import os
import re
import struct
import zlib

# ---------------------------------------------------------------- config ----
W, H = 128, 48
SS = 4                      # supersamples per output pixel
STEPS = 12                  # bezier subdivisions (chord error < 0.01 px)
BOX = (6.0, 7.0, 122.0, 41.0)   # text area inside the tile

BG      = (26, 26, 26)      # #1a1a1a  — matches the lockup artboard
BORDER  = (35, 111, 143)    # #236F8F  — 1 px tile edge
WII_COL = (204, 204, 204)   # #cccccc
SPIN_COL = (226, 92, 76)    # #e25c4c

# ------------------------------------------------- brand outlines (verbatim) -
WII_D = (
    "M87.78 90.403 L75.038 43.147 L62.135 90.403 C61.132 93.988 60.334 96.559 59.743 98.118 C59.152 99.677 58.121 101.075 56.652 102.312 C55.182 103.548 53.229 104.166 50.792 104.166 C48.821 104.166 47.199 103.799 45.926 103.064 C44.654 102.33 43.624 101.29 42.835 99.946 C42.047 98.602 41.401 97.007 40.9 95.161 C40.398 93.316 39.95 91.604 39.556 90.027 L26.438 36.965 C25.649 33.882 25.255 31.535 25.255 29.922 C25.255 27.879 25.972 26.159 27.406 24.761 C28.839 23.363 30.613 22.664 32.728 22.664 C35.631 22.664 37.584 23.596 38.588 25.46 C39.591 27.323 40.47 30.029 41.222 33.578 L51.544 79.597 L63.103 36.534 C63.963 33.237 64.734 30.728 65.415 29.008 C66.096 27.288 67.207 25.8 68.748 24.546 C70.289 23.291 72.386 22.664 75.038 22.664 C77.726 22.664 79.814 23.318 81.301 24.626 C82.789 25.935 83.819 27.359 84.393 28.9 C84.966 30.442 85.737 32.986 86.704 36.534 L98.371 79.597 L108.693 33.578 C109.195 31.176 109.67 29.295 110.118 27.933 C110.566 26.571 111.336 25.352 112.429 24.277 C113.522 23.202 115.108 22.664 117.187 22.664 C119.266 22.664 121.031 23.354 122.483 24.734 C123.934 26.114 124.66 27.843 124.66 29.922 C124.66 31.391 124.266 33.739 123.477 36.965 L110.36 90.027 C109.463 93.611 108.72 96.237 108.128 97.903 C107.537 99.57 106.533 101.03 105.118 102.285 C103.702 103.539 101.704 104.166 99.123 104.166 C96.686 104.166 94.733 103.557 93.263 102.339 C91.794 101.12 90.772 99.749 90.199 98.226 C89.626 96.703 88.819 94.095 87.78 90.403 Z M148.906 52.824 L148.906 95.242 C148.906 98.181 148.208 100.403 146.81 101.908 C145.412 103.414 143.638 104.166 141.487 104.166 C139.337 104.166 137.59 103.396 136.246 101.855 C134.902 100.314 134.23 98.109 134.23 95.242 L134.23 53.254 C134.23 50.351 134.902 48.165 136.246 46.695 C137.59 45.226 139.337 44.491 141.487 44.491 C143.638 44.491 145.412 45.226 146.81 46.695 C148.208 48.165 148.906 50.208 148.906 52.824 Z M141.649 37.663 C139.606 37.663 137.859 37.036 136.407 35.782 C134.955 34.527 134.23 32.753 134.23 30.459 C134.23 28.381 134.973 26.669 136.461 25.325 C137.948 23.981 139.677 23.309 141.649 23.309 C143.548 23.309 145.233 23.918 146.702 25.137 C148.172 26.356 148.906 28.13 148.906 30.459 C148.906 32.717 148.19 34.483 146.756 35.755 C145.322 37.027 143.62 37.663 141.649 37.663 Z M178.744 52.824 L178.744 95.242 C178.744 98.181 178.045 100.403 176.647 101.908 C175.25 103.414 173.475 104.166 171.325 104.166 C169.175 104.166 167.427 103.396 166.083 101.855 C164.739 100.314 164.067 98.109 164.067 95.242 L164.067 53.254 C164.067 50.351 164.739 48.165 166.083 46.695 C167.427 45.226 169.175 44.491 171.325 44.491 C173.475 44.491 175.25 45.226 176.647 46.695 C178.045 48.165 178.744 50.208 178.744 52.824 Z M171.486 37.663 C169.443 37.663 167.696 37.036 166.245 35.782 C164.793 34.527 164.067 32.753 164.067 30.459 C164.067 28.381 164.811 26.669 166.298 25.325 C167.786 23.981 169.515 23.309 171.486 23.309 C173.386 23.309 175.07 23.918 176.54 25.137 C178.009 26.356 178.744 28.13 178.744 30.459 C178.744 32.717 178.027 34.483 176.594 35.755 C175.16 37.027 173.458 37.663 171.486 37.663 Z"
)

SPIN_D = (
    "M228.693 103.821 C218.757 103.821 210.855 101.667 204.989 97.357 "
    "C199.722 93.466 196.579 88.199 195.562 81.554 C195.502 81.135 195.562 "
    "80.746 195.741 80.387 C195.921 80.028 196.175 79.729 196.505 79.489 "
    "C196.834 79.25 197.208 79.13 197.627 79.13 L210.826 79.13 C211.304 79.13 "
    "211.738 79.28 212.127 79.579 C212.517 79.878 212.771 80.237 212.891 "
    "80.656 C213.729 83.649 215.345 85.954 217.739 87.57 C220.552 89.426 "
    "224.413 90.353 229.322 90.353 C233.751 90.353 237.058 89.68 239.243 "
    "88.333 C241.428 86.986 242.52 84.966 242.52 82.273 C242.52 80.178 "
    "241.847 78.546 240.5 77.379 C239.153 76.212 236.924 75.299 233.811 "
    "74.641 L218.457 71.408 C211.514 69.912 206.366 67.488 203.014 64.136 "
    "C199.662 60.784 197.986 56.384 197.986 50.937 C197.986 44.053 200.605 "
    "38.666 205.842 34.775 C211.08 30.885 218.218 28.939 227.257 28.939 "
    "C236.355 28.939 243.687 30.975 249.254 35.045 C254.163 38.636 257.155 "
    "43.485 258.233 49.59 C258.293 50.009 258.233 50.413 258.053 50.802 "
    "C257.874 51.191 257.604 51.506 257.245 51.745 C256.886 51.985 256.497 "
    "52.104 256.078 52.104 L242.879 52.104 C242.401 52.104 241.982 51.97 "
    "241.622 51.7 C241.263 51.431 240.994 51.087 240.814 50.668 C238.839 "
    "44.802 233.991 41.869 226.269 41.869 C222.618 41.869 219.744 42.512 "
    "217.649 43.799 C215.554 45.086 214.507 46.927 214.507 49.321 C214.507 "
    "52.912 217.081 55.247 222.228 56.324 L238.3 59.646 C245.543 61.143 "
    "250.811 63.597 254.103 67.009 C257.395 70.421 259.041 75.06 259.041 "
    "80.926 C259.041 88.169 256.422 93.795 251.185 97.806 C245.947 101.816 "
    "238.45 103.821 228.693 103.821 Z "
    "M269.636 124.293 L269.636 67.188 C269.636 66.59 269.426 66.081 269.007 "
    "65.662 C268.588 65.243 268.08 65.034 267.481 65.034 L263.71 65.034 "
    "C263.111 65.034 262.603 64.824 262.184 64.405 C261.765 63.986 261.555 "
    "63.477 261.555 62.879 L261.555 51.027 C261.555 50.428 261.765 49.92 "
    "262.184 49.501 C262.603 49.081 263.111 48.872 263.71 48.872 L275.921 "
    "48.872 C276.519 48.872 277.028 49.081 277.447 49.501 C277.866 49.92 "
    "278.076 50.428 278.076 51.027 L278.076 55.696 C278.076 56.294 278.285 "
    "56.803 278.704 57.222 C279.123 57.641 279.632 57.851 280.231 57.851 "
    "L280.68 57.851 C281.039 57.851 281.368 57.761 281.667 57.581 C281.967 "
    "57.402 282.236 57.192 282.475 56.953 C284.331 54.199 286.695 52.044 "
    "289.568 50.488 C292.801 48.692 296.721 47.795 301.331 47.795 C307.017 "
    "47.795 311.776 48.977 315.607 51.341 C319.437 53.706 322.341 56.983 "
    "324.316 61.173 C326.291 65.363 327.279 70.241 327.279 75.808 C327.279 "
    "81.375 326.321 86.268 324.406 90.488 C322.49 94.708 319.707 97.985 "
    "316.056 100.32 C312.404 102.654 307.975 103.821 302.767 103.821 "
    "C298.936 103.821 295.659 103.118 292.935 101.711 C290.212 100.305 "
    "288.072 98.344 286.516 95.83 L286.157 95.83 L286.157 124.293 Z "
    "M298.188 89.456 C302.438 89.456 305.595 88.228 307.66 85.774 C309.726 "
    "83.32 310.758 79.998 310.758 75.808 C310.758 71.618 309.726 68.296 "
    "307.66 65.842 C305.595 63.388 302.438 62.16 298.188 62.16 C294.477 62.16 "
    "291.544 63.193 289.389 65.258 C287.234 67.323 286.157 70.181 286.157 "
    "73.833 L286.157 77.783 C286.157 81.435 287.234 84.293 289.389 86.358 "
    "C291.544 88.423 294.477 89.456 298.188 89.456 Z "
    "M333.295 102.744 L333.295 51.027 C333.295 50.428 333.504 49.92 333.923 "
    "49.501 C334.342 49.081 334.851 48.872 335.449 48.872 L347.66 48.872 "
    "C348.259 48.872 348.768 49.081 349.187 49.501 C349.606 49.92 349.815 "
    "50.428 349.815 51.027 L349.815 102.744 Z "
    "M341.555 44.293 C339.101 44.293 337.006 43.425 335.27 41.689 C333.534 "
    "39.953 332.666 37.858 332.666 35.404 C332.666 32.95 333.534 30.855 "
    "335.27 29.119 C337.006 27.383 339.101 26.515 341.555 26.515 C344.009 "
    "26.515 346.104 27.383 347.84 29.119 C349.576 30.855 350.444 32.95 "
    "350.444 35.404 C350.444 37.858 349.576 39.953 347.84 41.689 C346.104 "
    "43.425 344.009 44.293 341.555 44.293 Z "
    "M363.194 102.744 L363.194 67.188 C363.194 66.59 362.984 66.081 362.565 "
    "65.662 C362.146 65.243 361.637 65.034 361.039 65.034 L357.268 65.034 "
    "C356.669 65.034 356.16 64.824 355.741 64.405 C355.322 63.986 355.113 "
    "63.477 355.113 62.879 L355.113 51.027 C355.113 50.428 355.322 49.92 "
    "355.741 49.501 C356.16 49.081 356.669 48.872 357.268 48.872 L369.479 "
    "48.872 C370.077 48.872 370.586 49.081 371.005 49.501 C371.424 49.92 "
    "371.633 50.428 371.633 51.027 L371.633 55.696 C371.633 56.294 371.843 "
    "56.803 372.262 57.222 C372.681 57.641 373.19 57.851 373.788 57.851 "
    "L374.327 57.851 C374.686 57.851 375 57.776 375.27 57.626 C375.539 "
    "57.477 375.794 57.282 376.033 57.043 C378.008 54.349 380.433 52.164 "
    "383.306 50.488 C386.418 48.692 390.459 47.824 395.427 47.884 C403.089 "
    "47.884 408.97 49.949 413.07 54.08 C417.17 58.21 419.22 63.747 419.22 "
    "70.69 L419.22 102.744 L402.7 102.744 L402.7 73.922 C402.7 70.211 "
    "401.727 67.398 399.782 65.483 C397.836 63.567 394.978 62.609 391.207 "
    "62.609 C387.436 62.609 384.578 63.567 382.632 65.483 C380.687 67.398 "
    "379.714 70.211 379.714 73.922 L379.714 102.744 Z"
)

# ------------------------------------------------------------- matrices -----
# [a, b, c, d, e, f]  ->  x' = a*x + c*y + e ;  y' = b*x + d*y + f
def T(x, y):
    return [1.0, 0.0, 0.0, 1.0, x, y]


def S(s):
    return [s, 0.0, 0.0, s, 0.0, 0.0]


def mm(m, n):
    """m after n (apply n first)."""
    return [
        m[0]*n[0] + m[2]*n[1], m[1]*n[0] + m[3]*n[1],
        m[0]*n[2] + m[2]*n[3], m[1]*n[2] + m[3]*n[3],
        m[0]*n[4] + m[2]*n[5] + m[4], m[1]*n[4] + m[3]*n[5] + m[5],
    ]


def ap(m, x, y):
    return (m[0]*x + m[2]*y + m[4], m[1]*x + m[3]*y + m[5])


# "Wii": scale to Spin's cap height about its own baseline-left, then drop
# the baseline onto Spin's. 81.502 -> 73.805 means 0.9056.
FIX_WII = mm(mm(T(25.255, 102.744), S(0.9056)), T(-25.255, -104.166))
# "Spin": close the word gap from 31.2 down to ~15 (letter gap is 13.7).
FIX_SPIN = T(-16.15, 0.0)

# ---------------------------------------------------------- path parsing ----
NUM = re.compile(r'-?\d*\.?\d+(?:[eE][-+]?\d+)?')
CMD = re.compile(r'([MLCZmlcz])([^MLCZmlcz]*)')


def parse_path(d, fix):
    """M/L/C/Z (abs or rel) -> list of closed polygons, beziers flattened,
    each point pushed through `fix` so downstream work is in lockup space."""
    subs, cur = [], []
    cx = cy = sx = sy = 0.0
    for cmd, body in CMD.findall(d):
        up = cmd.upper()
        rel = cmd != up
        nums = [float(v) for v in NUM.findall(body)]
        if up == 'Z':
            if cur:
                cur.append(ap(fix, sx, sy))
                subs.append(cur)
                cur = []
            cx, cy = sx, sy
            continue
        i, mode = 0, up
        while i < len(nums):
            if mode == 'M':
                x, y = nums[i], nums[i+1]
                i += 2
                if rel:
                    x += cx
                    y += cy
                if cur:
                    subs.append(cur)
                cur = [ap(fix, x, y)]
                sx, sy, cx, cy = x, y, x, y
                mode = 'L'
            elif mode == 'L':
                x, y = nums[i], nums[i+1]
                i += 2
                if rel:
                    x += cx
                    y += cy
                cur.append(ap(fix, x, y))
                cx, cy = x, y
            elif mode == 'C':
                x1, y1, x2, y2, x, y = nums[i:i+6]
                i += 6
                if rel:
                    x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy
                p0 = ap(fix, cx, cy)
                p1 = ap(fix, x1, y1)
                p2 = ap(fix, x2, y2)
                p3 = ap(fix, x, y)
                for k in range(1, STEPS + 1):
                    t = k / STEPS
                    u = 1.0 - t
                    a, b, c, e = u*u*u, 3*u*u*t, 3*u*t*t, t*t*t
                    cur.append((a*p0[0] + b*p1[0] + c*p2[0] + e*p3[0],
                                a*p0[1] + b*p1[1] + c*p2[1] + e*p3[1]))
                cx, cy = x, y
            else:
                break
    if cur:
        subs.append(cur)
    return subs


WII_POLY = parse_path(WII_D, FIX_WII)
SPIN_POLY = parse_path(SPIN_D, FIX_SPIN)


def bbox(polys):
    xs = [p[0] for poly in polys for p in poly]
    ys = [p[1] for poly in polys for p in poly]
    return min(xs), min(ys), max(xs), max(ys)


def fit_matrix():
    """Uniform fit of the corrected lockup into BOX, centred both axes."""
    x0, y0, x1, y1 = bbox(WII_POLY + SPIN_POLY)
    bw, bh = BOX[2] - BOX[0], BOX[3] - BOX[1]
    s = min(bw / (x1 - x0), bh / (y1 - y0))
    tx = BOX[0] + (bw - (x1 - x0) * s) / 2.0 - x0 * s
    ty = BOX[1] + (bh - (y1 - y0) * s) / 2.0 - y0 * s
    return mm(T(tx, ty), S(s)), s


FIT, FIT_S = fit_matrix()

# ------------------------------------------------------------- rasteriser ---
def fill_polys(mask, polys, mat, sw, sh):
    """Nonzero-winding scanline fill. Outer contours and counters wind
    opposite ways, so the 'p' bowl and 'n' arch come out as real holes."""
    rows = [[] for _ in range(sh)]
    for poly in polys:
        pts = [ap(mat, p[0], p[1]) for p in poly]
        n = len(pts)
        for i in range(n):
            ax, ay = pts[i]
            bx, by = pts[(i + 1) % n]
            if ay == by:
                continue
            lo, hi = (ay, by) if ay < by else (by, ay)
            r0 = max(0, int(math.floor(lo * SS - 0.5)))
            r1 = min(sh - 1, int(math.ceil(hi * SS - 0.5)))
            e = (ax, ay, bx, by, 1 if by > ay else -1)
            for r in range(r0, r1 + 1):
                rows[r].append(e)
    for sy in range(sh):
        active = rows[sy]
        if len(active) < 2:
            continue
        y = (sy + 0.5) / SS
        xs = []
        for ax, ay, bx, by, dr in active:
            if (ay <= y < by) or (by <= y < ay):
                t = (y - ay) / (by - ay)
                xs.append((ax + t * (bx - ax), dr))
        if len(xs) < 2:
            continue
        xs.sort()
        wind = 0
        base = sy * sw
        for i in range(len(xs) - 1):
            wind += xs[i][1]
            if wind != 0:
                a = max(0, int(math.ceil(xs[i][0] * SS - 0.5)))
                b = min(sw - 1, int(math.floor(xs[i+1][0] * SS - 0.5)))
                for sx in range(a, b + 1):
                    mask[base + sx] = 1


def render(scale=1):
    ww, hh = W * scale, H * scale
    sw, sh = ww * SS, hh * SS
    mat = mm(S(scale), FIT)
    m0, m1 = bytearray(sw * sh), bytearray(sw * sh)
    fill_polys(m0, WII_POLY, mat, sw, sh)
    fill_polys(m1, SPIN_POLY, mat, sw, sh)

    px = [[BG for _ in range(ww)] for _ in range(hh)]
    t = max(1, scale)
    for x in range(ww):
        for k in range(t):
            px[k][x] = BORDER
            px[hh - 1 - k][x] = BORDER
    for y in range(hh):
        for k in range(t):
            px[y][k] = BORDER
            px[y][ww - 1 - k] = BORDER

    n = float(SS * SS)
    for y in range(hh):
        for x in range(ww):
            b = y * SS * sw + x * SS
            f0 = f1 = 0
            for dy in range(SS):
                row = b + dy * sw
                for dx in range(SS):
                    i = row + dx
                    f0 += m0[i]
                    f1 += m1[i]
            if not f0 and not f1:
                continue
            c = px[y][x]
            if f0:
                a = f0 / n
                c = tuple(int(round(c[j] + (WII_COL[j] - c[j]) * a)) for j in range(3))
            if f1:
                a = f1 / n
                c = tuple(int(round(c[j] + (SPIN_COL[j] - c[j]) * a)) for j in range(3))
            px[y][x] = c
    return px, ww, hh


# ---------------------------------------------------------------- writers ---
def write_png(path, px, ww, hh):
    raw = b''.join(b'\x00' + bytes(v for p in row for v in p) for row in px)

    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data +
                struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))

    out = b'\x89PNG\r\n\x1a\n'
    out += chunk(b'IHDR', struct.pack('>IIBBBBB', ww, hh, 8, 2, 0, 0, 0))
    out += chunk(b'IDAT', zlib.compress(raw, 9))
    out += chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(out)
    return len(out)


def hexc(c):
    return '#%02x%02x%02x' % c


def write_svg(path):
    """Same outlines, same matrices — no fonts, no rasterisation drift."""
    L = ['<?xml version="1.0" encoding="UTF-8"?>',
         '<svg xmlns="http://www.w3.org/2000/svg" width="128" height="48" '
         'viewBox="0 0 128 48" role="img" aria-label="WiiSpin">',
         '  <title>WiiSpin</title>',
         '  <rect width="128" height="48" fill="%s"/>' % hexc(BG),
         '  <rect x="0.5" y="0.5" width="127" height="47" fill="none" stroke="%s"/>'
         % hexc(BORDER)]
    for d, fix, col in ((WII_D, FIX_WII, WII_COL), (SPIN_D, FIX_SPIN, SPIN_COL)):
        m = mm(FIT, fix)
        L.append('  <path d="%s" transform="matrix(%s)" fill="%s"/>'
                 % (d, ' '.join('%.5f' % v for v in m), hexc(col)))
    L.append('</svg>')
    data = ('\n'.join(L) + '\n').encode('utf-8')
    with open(path, 'wb') as f:
        f.write(data)
    return len(data)


if __name__ == '__main__':
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    outdir = os.path.join(root, 'hbc')
    os.makedirs(outdir, exist_ok=True)

    px, ww, hh = render(1)
    n = write_png(os.path.join(outdir, 'icon.png'), px, ww, hh)
    #m = write_svg(os.path.join(outdir, 'icon.svg'))
    #px4, w4, h4 = render(4)
    #n4 = write_png(os.path.join(outdir, 'icon-4x.png'), px4, w4, h4)

    cap = 73.805 * FIT_S
    print('wrote hbc/icon.png     (%dx%d, %d bytes)' % (ww, hh, n))
    #print('wrote hbc/icon.svg     (%d bytes)' % m)
    #print('wrote hbc/icon-4x.png  (%dx%d, %d bytes)' % (w4, h4, n4))
    print('cap height %.2f px | Wii stem %.2f px | Spin stem %.2f px'
          % (cap, 14.676 * 0.9056 * FIT_S, 16.52 * FIT_S))