#!/usr/bin/env python3
"""Shadows must not depend on where the camera looks.

Stands still beside the west wing, turns a full circle in small steps with the
renderer showing only the shadow factor, and checks that every chosen world point
reads the same in all the frames that see it.

usage: tests/shadow_rotation.py [path/to/King]
"""
import math, os, struct, subprocess, sys, tempfile, zlib

EYE = (-27.0, 1.7, 28.0)
STEP_DEG = 15
PITCH_DEG = 12            # down
W, H = 960, 540
TAN_HALF = math.tan(math.radians(30))


def read_png(path):
    data = open(path, 'rb').read()
    pos, idat = 8, b''
    while pos < len(data):
        n, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b'IHDR':
            width, height = struct.unpack('>II', body[:8])
            depth, color = body[8], body[9]
            assert depth == 8 and color in (2, 6), 'expects 8 bit RGB or RGBA'
        elif kind == b'IDAT':
            idat += body
        pos += 12 + n
    data = zlib.decompress(idat)
    bpp = 3 if color == 2 else 4
    stride = width * bpp
    rows, previous = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, row = data[start], bytearray(data[start + 1:start + 1 + stride])
        for i in range(stride):
            left = row[i - bpp] if i >= bpp else 0
            up = previous[i]
            corner = previous[i - bpp] if i >= bpp else 0
            if kind == 1:
                add = left
            elif kind == 2:
                add = up
            elif kind == 3:
                add = (left + up) // 2
            elif kind == 4:
                p = left + up - corner
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - corner)
                add = left if pa <= pb and pa <= pc else up if pb <= pc else corner
            else:
                add = 0
            row[i] = (row[i] + add) & 255
        rows.append(row)
        previous = row
    return width, height, bpp, rows


def project(point, yaw, pitch):
    cy, sy, cp, sp = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch)
    forward = (sy * cp, -sp, cy * cp)
    right = (cy, 0.0, -sy)
    up = (sy * sp, cp, cy * sp)
    d = [point[k] - EYE[k] for k in range(3)]
    dot = lambda a: sum(a[k] * d[k] for k in range(3))
    z = dot(forward)
    if z < 0.5:
        return None
    x = (0.5 + 0.5 * dot(right) / z / (TAN_HALF * W / H)) * W
    y = (0.5 - 0.5 * dot(up) / z / TAN_HALF) * H
    if not (4 <= x < W - 4 and 4 <= y < H - 4):
        return None
    return int(x), int(y)


def main():
    king = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build-mac', 'King')
    # Points on the ground all around the viewer, close enough to stay several pixels wide.
    points = []
    for radius in (3.5, 5, 7, 9, 12, 16):
        for k in range(36):
            a = math.radians(k * 10 + radius)
            points.append((EYE[0] + radius * math.sin(a), 0.0, EYE[2] + radius * math.cos(a)))
    seen = [[] for _ in points]
    env = dict(os.environ, KING_SHADOW_DEBUG='1', KING_CAMPUS_HOUR=os.environ.get('KING_CAMPUS_HOUR', '17.5'))
    with tempfile.TemporaryDirectory() as tmp:
        for yaw in range(0, 360, STEP_DEG):
            path = os.path.join(tmp, 'f.png')
            subprocess.run([king, '--scene', 'campus', '--size', f'{W}x{H}', '--screenshot', path, '--frames', '3',
                            '--camera', f'{EYE[0]},{EYE[1]},{EYE[2]},{yaw},{PITCH_DEG}'],
                           env=env, check=True, stdout=subprocess.DEVNULL)
            width, height, bpp, rows = read_png(path)
            assert (width, height) == (W, H)
            for i, p in enumerate(points):
                at = project(p, math.radians(yaw), math.radians(PITCH_DEG))
                if at:
                    # A 3x3 average hides which side of a pixel the point fell on.
                    total = 0
                    for dy in (-1, 0, 1):
                        for dx in (-1, 0, 1):
                            total += rows[at[1] + dy][(at[0] + dx) * bpp]
                    seen[i].append((total / 9 / 255, yaw))

    checked = [s for s in seen if len(s) >= 3]
    spreads = [max(v for v, _ in s) - min(v for v, _ in s) for s in checked]
    values = [v for s in checked for v, _ in s]
    changed = sum(1 for x in spreads if x > 0.15)
    print(f'{len(checked)} points, {len(values)} samples over {360 // STEP_DEG} headings')
    print(f'factor range seen {min(values):.2f}..{max(values):.2f}')
    print(f'points that change by more than 0.15 while turning: {changed} ({100 * changed / len(checked):.1f}%)')
    print(f'mean spread {sum(spreads) / len(spreads):.4f}')
    # Shadow edges may move a fraction of a pixel; anything beyond that is a fault.
    ok = changed <= len(checked) * 0.02
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
