#!/usr/bin/env python3
"""Turns the Open Robotics cars (CC0) into the .kmesh files the campus loads.

The engine draws cars without textures, so what their textures show becomes geometry:
the shell is rounded, refined along the edges in the texture and cut there, and every
piece goes to one of the car's materials. Wheels are left out; the engine makes its own.

Usage: convert_cars.py MODELS_DIR OUT_DIR
"""
import os
import subprocess
import sys

import numpy as np

from convert_model import write

PAINT, GLASS, DARK, HEAD, TAIL, RIM, PLATE = range(7)  # order of CarMeshes; stored as slot 100 + n
N = 1024

# Regions are polygons on the texture, in units of 1/1500 of its width, from the top left.
CARS = {
    "hybrid": {
        "obj": "prius_hybrid/meshes/Hybrid.obj", "tex": "prius_hybrid/materials/textures/Hybrid.png",
        "body": "Hybrid", "windows": "Hybrid_Windows", "wheels": "Wheel", "length": 4.54,
        "dark": [[(650, 0), (965, 140), (965, 1500), (650, 1500)], [(975, 160), (1240, 160), (1240, 400), (975, 400)],
                 [(975, 485), (1240, 485), (1240, 1222), (975, 1222)]],
        "keep": [[(652, 60), (780, 60), (780, 155), (652, 155)]],  # mirrors
        "glass": [[(985, 1230), (1295, 1230), (1295, 1302), (1065, 1297), (1035, 1270), (1005, 1262)],
                  [(366, 172), (392, 165), (425, 395), (330, 352)], [(337, 915), (358, 912), (408, 952), (385, 1062), (366, 1055), (342, 975)]],
        "lamps": [[(190, 72), (250, 44), (346, 28), (338, 110), (320, 176), (302, 80), (255, 68)],
                  [(955, 1365), (998, 1415), (1036, 1500), (955, 1500)],
                  [(405, 1235), (418, 1196), (440, 1262), (472, 1300), (538, 1350), (450, 1335), (447, 1364), (418, 1335)]],
        "lines": [[(108, 1108), (36, 690), (38, 474), (112, 402), (188, 345), (236, 330), (290, 332), (332, 350)],
                  [(43, 688), (145, 684), (312, 668)], [(106, 1054), (215, 1038), (342, 994)]],
        "plates": [(0.50, 1), (0.78, -1)],
    },
    "hatch": {
        "obj": "hatchback/meshes/hatchback.obj", "tex": "hatchback/materials/textures/hatchback.png",
        "body": "Hatchback", "windows": None, "wheels": "Wheel", "length": 4.0,
        "dark": [[(765, 15), (1118, 15), (1118, 1500), (765, 1500)], [(1130, 15), (1290, 15), (1290, 455), (1130, 455)],
                 [(1388, 505), (1500, 505), (1500, 1000), (1388, 1000)], [(0, 110), (100, 115), (155, 190), (155, 290), (90, 355), (0, 365)],
                 [(0, 1330), (275, 1330), (275, 1500), (0, 1500)]],
        "keep": [],
        "glass": [[(405, 190), (472, 232), (490, 312), (368, 262)], [(362, 318), (410, 308), (488, 338), (506, 545), (354, 575)],
                  [(354, 655), (516, 608), (520, 690), (494, 880), (384, 935), (372, 880)], [(384, 960), (488, 915), (452, 1080), (436, 1080), (392, 990)],
                  [(554, 805), (600, 815), (765, 822), (765, 1168), (610, 1130), (505, 1108), (498, 1095), (510, 1010)],
                  [(1115, 1034), (1270, 1038), (1340, 1052), (1348, 1200), (1115, 1204)]],
        "lamps": [[(404, 1252), (424, 1300), (490, 1370), (580, 1408), (580, 1436), (488, 1428), (412, 1338), (392, 1300)],
                  [(1340, 1035), (1368, 1030), (1400, 1140), (1490, 1170), (1480, 1200), (1400, 1280), (1354, 1296), (1376, 1206), (1352, 1200)]],
        "lines": [[(192, 1052), (135, 1056), (122, 1030), (62, 660), (42, 490), (60, 436), (165, 350), (246, 244), (310, 248), (356, 264)],
                  [(62, 654), (130, 656), (188, 646), (345, 602)], [(192, 1050), (300, 1030), (388, 1008)],
                  [(472, 1262), (472, 1120), (484, 1082)]],
        "plates": [(0.40, 1), (0.72, -1)],
    },
}


def load(path):
    v, t, n, groups, current = [], [], [], {}, None
    for line in open(path):
        w = line.split()
        if not w:
            continue
        if w[0] == "v":
            v.append([float(x) for x in w[1:4]])
        elif w[0] == "vt":
            t.append([float(x) for x in w[1:3]])
        elif w[0] == "vn":
            n.append([float(x) for x in w[1:4]])
        elif w[0] == "g":
            current = groups.setdefault(w[1], [])
        elif w[0] == "f":
            c = [[int(y) - 1 for y in x.split("/")] for x in w[1:]]
            current += [[c[0], c[i], c[i + 1]] for i in range(1, len(c) - 1)]
    return np.array(v), np.array(t), np.array(n), {k: np.array(f) for k, f in groups.items()}


def inside(polygon):
    y, x = (np.mgrid[0:N, 0:N] + 0.5) * 1500 / N
    hit = np.zeros((N, N), bool)
    for (x0, y0), (x1, y1) in zip(polygon, polygon[1:] + polygon[:1]):
        if y0 != y1:
            hit ^= ((y0 > y) != (y1 > y)) & (x < (x1 - x0) * (y - y0) / (y1 - y0) + x0)
    return hit


def blur(a, times=1):
    for _ in range(times):
        for axis in (0, 1):
            a = (np.roll(a, 1, axis) + 2 * a + np.roll(a, -1, axis)) / 4
    return a


def classes(car, folder, front):
    raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", os.path.join(folder, car["tex"]), "-vf", f"scale={N}:{N}",
                          "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], check=True, capture_output=True).stdout
    rgb = np.frombuffer(raw, np.uint8).reshape(N, N, 3) / 255.0
    rgb = np.stack([blur(rgb[..., c], 2) for c in range(3)], 2)
    light = rgb.mean(2)
    kind = np.where(light < 0.23, DARK, PAINT)
    for p in car["dark"]:
        kind[inside(p)] = DARK
    for p in car["keep"]:
        kind[inside(p)] = PAINT
    for p in car["glass"]:
        kind[inside(p)] = GLASS
    # A black seal round the glass.
    seal = kind == GLASS
    for _ in range(7):
        seal = blur(seal.astype(float)) > 0.02
    kind[seal & (kind == PAINT)] = DARK
    for p in car["lamps"]:
        lens = np.where(light > 0.5, HEAD, np.where(light > 0.33, RIM, DARK))
        lens = np.where((rgb[..., 0] > 0.22) & (rgb[..., 0] > 1.45 * rgb[..., 2]), TAIL, lens)
        hit = inside(p)
        # One clean lens in a dark surround, without the texture's speckle.
        edge = blur(hit.astype(float), 9) < 0.93
        lens = np.where(edge, DARK, HEAD if front(np.mean(p, 0) / 1500) else TAIL)
        kind[hit] = lens[hit]
    # How deep each pixel lies in its material, or outside it: straight ramps, so that the
    # place where two materials meet can be found by interpolation along an edge.
    reach = 14
    fields = np.zeros((N, N, 7), np.float32)
    steps = sorted((dx * dx + dy * dy, dx, dy) for dx in range(-reach, reach + 1) for dy in range(-reach, reach + 1) if 0 < dx * dx + dy * dy <= reach * reach)
    for k in range(7):
        is_k = kind == k
        if not is_k.any():
            fields[..., k] = -reach
            continue
        near = np.full((N, N), float(reach), np.float32)
        todo = np.ones((N, N), bool)
        for square, dx, dy in steps:
            other = np.roll(is_k, (dy, dx), (0, 1)) != is_k
            hit = todo & other
            near[hit] = square ** 0.5 - 0.5
            todo &= ~other
        fields[..., k] = blur(np.where(is_k, near, -near), 2)
    edge = np.zeros((N, N), bool)
    for axis in (0, 1):
        edge |= kind != np.roll(kind, 1, axis)
    far = np.where(edge, 0.0, 300.0)
    for _ in range(80):
        for axis in (0, 1):
            far = np.minimum(far, np.minimum(np.roll(far, 1, axis), np.roll(far, -1, axis)) + 1)
    return fields, far


def sample(image, uv):
    x = np.clip(uv[..., 0] * N - 0.5, 0, N - 1.001)
    y = np.clip((1 - uv[..., 1]) * N - 0.5, 0, N - 1.001)
    i, j = y.astype(int), x.astype(int)
    fy, fx = y - i, x - j
    if image.ndim == 3:
        fy, fx = fy[..., None], fx[..., None]
    return (image[i, j] * (1 - fx) + image[i, j + 1] * fx) * (1 - fy) + (image[i + 1, j] * (1 - fx) + image[i + 1, j + 1] * fx) * fy


class Shell:
    """The base triangles, evaluated as rounded (Phong tessellated) patches."""

    def __init__(self, pos, nrm, uv):
        self.p, self.n, self.uv = pos, nrm, uv
        key = np.round(pos.reshape(-1, 3), 4)
        _, at = np.unique(key, axis=0, return_inverse=True)
        at = at.ravel()
        flat = nrm.reshape(-1, 3)
        mean = np.zeros((at.max() + 1, 3))
        np.add.at(mean, at, flat)
        mean /= np.maximum(np.linalg.norm(mean, axis=1, keepdims=True), 1e-9)
        least = np.ones(at.max() + 1)
        np.minimum.at(least, at, (flat * mean[at]).sum(1))
        self.soft = (least > 0.86)[at].reshape(-1, 3)  # a corner where the faces meet at an angle stays put
        self.mean = mean[at].reshape(-1, 3, 3)

    def at(self, base, w):
        p = (self.p[base] * w[..., None]).sum(-2)
        total = 0
        for k in range(3):
            corner, normal = self.p[base][..., k, :], self.mean[base][..., k, :]
            off = ((p - corner) * normal).sum(-1, keepdims=True) * normal * self.soft[base][..., k][..., None]
            total = total + w[..., k][..., None] * off
        return p - 0.6 * total

    def normal(self, base, w):
        n = (self.n[base] * w[..., None]).sum(-2)
        return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)

    def tex(self, base, w):
        return (self.uv[base] * w[..., None]).sum(-2)


def arch_depth(p, arches):
    """How far inside the round trim of a wheel arch each point lies, in metres."""
    depth = np.full(p.shape[:-1], -9.0)
    for y, z, side, radius in arches:
        depth = np.maximum(depth, np.where(np.abs(p[..., 0]) > side, radius - np.hypot(p[..., 1] - y, p[..., 2] - z), -9.0))
    return depth


def refine(shell, far, fine, coarse, texel, arches=()):
    base = np.arange(len(shell.p))
    w = np.repeat(np.eye(3)[None], len(base), 0)
    for _ in range(9):
        b3 = np.repeat(base[:, None], 3, 1)
        p = shell.at(b3, w)
        ends = np.roll(p, -1, 1)
        length = np.linalg.norm(ends - p, axis=2)
        middle = (w + np.roll(w, -1, 1)) / 2
        reach = sample(far, shell.tex(b3, middle)) * texel
        if len(arches):
            reach = np.minimum(reach, np.abs(arch_depth(shell.at(b3, middle), arches)))
        want = length > np.clip(fine + 0.8 * np.maximum(reach - length * 0.5, 0), fine, coarse) * 1.42
        # Both sides of an edge must decide alike.
        a, b = np.round(p, 4), np.round(ends, 4)
        key = np.round((a + b) * 5000).astype(np.int64).reshape(-1, 3)
        _, edge = np.unique(np.concatenate([key, np.round(np.abs(a - b) * 5000).astype(np.int64).reshape(-1, 3)], 1), axis=0, return_inverse=True)
        edge = edge.ravel()
        split = np.bincount(edge, want.ravel()) > 0
        want = split[edge].reshape(-1, 3)
        if not want.any():
            break
        out_base, out_w = [], []
        code = want @ np.array([1, 2, 4])
        for c in range(8):
            rows = code == c
            if not rows.any():
                continue
            t, m, own = w[rows], middle[rows], base[rows]
            A, B, C = t[:, 0], t[:, 1], t[:, 2]
            ab, bc, ca = m[:, 0], m[:, 1], m[:, 2]
            tris = {0: [(A, B, C)], 1: [(A, ab, C), (ab, B, C)], 2: [(A, B, bc), (A, bc, C)], 4: [(A, B, ca), (ca, B, C)],
                    3: [(ab, B, bc), (A, ab, bc), (A, bc, C)], 6: [(bc, C, ca), (A, B, bc), (A, bc, ca)],
                    5: [(A, ab, ca), (ab, B, C), (ab, C, ca)], 7: [(A, ab, ca), (ab, B, bc), (ca, bc, C), (ab, bc, ca)]}[c]
            for tri in tris:
                out_base.append(own)
                out_w.append(np.stack(tri, 1))
        base, w = np.concatenate(out_base), np.concatenate(out_w)
    return base, w


def cut(shell, fields, base, w, arches, texel):
    """Splits triangles where one material takes over from another."""
    f = sample(fields, shell.tex(np.repeat(base[:, None], 3, 1), w))
    trim = np.clip(arch_depth(shell.at(np.repeat(base[:, None], 3, 1), w), arches) / texel, -14, 14)
    for k in range(7):
        f[..., k] = np.maximum(f[..., k], trim) if k == DARK else np.minimum(f[..., k], -trim)
    kind = f.argmax(2)
    out = [[] for _ in range(7)]
    same = (kind[:, 0] == kind[:, 1]) & (kind[:, 1] == kind[:, 2])
    for k in range(7):
        rows = same & (kind[:, 0] == k)
        out[k].append((base[rows], w[rows]))
    loose = [[] for _ in range(7)]
    for i in np.flatnonzero(~same):
        t, g, k = w[i], f[i], kind[i]

        def cross(a, b):
            da, db = g[a][k[a]] - g[a][k[b]], g[b][k[a]] - g[b][k[b]]
            s = np.clip(da / max(da - db, 1e-9), 0.03, 0.97)
            return t[a] * (1 - s) + t[b] * s

        if len(set(k)) == 2:
            lone = next(a for a in range(3) if k[a] != k[(a + 1) % 3] and k[a] != k[(a + 2) % 3])
            a, b, c = lone, (lone + 1) % 3, (lone + 2) % 3
            p, q = cross(a, b), cross(a, c)
            loose[k[a]].append((i, (t[a], p, q)))
            loose[k[b]] += [(i, (p, t[b], t[c])), (i, (p, t[c], q))]
        else:
            centre = t.mean(0)
            for a in range(3):
                b, c = (a + 1) % 3, (a + 2) % 3
                loose[k[a]] += [(i, (t[a], cross(a, b), centre)), (i, (t[a], centre, cross(a, c)))]
    for k in range(7):
        if loose[k]:
            out[k].append((base[[i for i, _ in loose[k]]], np.array([x for _, x in loose[k]])))
    return [(np.concatenate([b for b, _ in o]), np.concatenate([x for _, x in o])) for o in out]


def gather(pos, nrm):
    key = np.concatenate([np.round(pos.reshape(-1, 3), 4), np.round(nrm.reshape(-1, 3), 3)], 1)
    _, first, index = np.unique(key, axis=0, return_index=True, return_inverse=True)
    index = index.ravel().reshape(-1, 3)
    index = index[(index[:, 0] != index[:, 1]) & (index[:, 1] != index[:, 2]) & (index[:, 2] != index[:, 0])]
    return pos.reshape(-1, 3)[first], nrm.reshape(-1, 3)[first], index


def tube(points, normals, radius):
    """A thin square seam along a line on the surface."""
    pos, nrm = [], []
    for i in range(len(points) - 1):
        along = points[i + 1] - points[i]
        size = np.linalg.norm(along)
        if size < 1e-5 or size > 0.15:
            continue
        ring = []
        for p, n in ((points[i], normals[i]), (points[i + 1], normals[i + 1])):
            side = np.cross(n, along / size)
            side /= max(np.linalg.norm(side), 1e-9)
            ring.append([p - side * radius - n * 0.002, p + n * 0.005, p + side * radius - n * 0.002, n])
        for a, b in ((0, 1), (1, 2)):
            pos += [[ring[0][a], ring[0][b], ring[1][b]], [ring[0][a], ring[1][b], ring[1][a]]]
            nrm += [[ring[0][3], ring[0][3], ring[1][3]], [ring[0][3], ring[1][3], ring[1][3]]]
    return np.array(pos).reshape(-1, 3, 3), np.array(nrm).reshape(-1, 3, 3)


def seams(shell, base, lines):
    """Lifts texture lines onto the surface, on each side of the car that uses the texture."""
    uv = shell.uv
    e1, e2 = uv[:, 1] - uv[:, 0], uv[:, 2] - uv[:, 0]
    det = e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]
    good = np.abs(det) > 1e-9
    out = []
    for line in lines:
        q = np.array(line, float) / 1500
        q[:, 1] = 1 - q[:, 1]
        steps = np.concatenate([np.linspace(q[i], q[i + 1], max(2, int(np.linalg.norm(q[i + 1] - q[i]) * 150)), endpoint=False) for i in range(len(q) - 1)] + [q[-1:]])
        for side in (-1, 1):
            mine = good & (np.sign(shell.p[:, :, 0].mean(1)) == side)
            p, n = [], []
            for s in steps:
                d = s - uv[:, 0]
                b = np.where(good, (d[:, 0] * e2[:, 1] - d[:, 1] * e2[:, 0]) / np.where(good, det, 1), -9)
                c = np.where(good, (e1[:, 0] * d[:, 1] - e1[:, 1] * d[:, 0]) / np.where(good, det, 1), -9)
                hit = np.flatnonzero(mine & (b >= -1e-3) & (c >= -1e-3) & (b + c <= 1.001))
                if len(hit):
                    k = hit[:1]
                    w = np.array([[1 - b[k[0]] - c[k[0]], b[k[0]], c[k[0]]]])
                    p.append(shell.at(k, w)[0])
                    n.append(shell.normal(k, w)[0])
            if len(p) > 1:
                out.append(tube(np.array(p), np.array(n), 0.004))
    return out


def box(centre, half, forward):
    c, h = np.array(centre), np.array(half)
    corners = [c + h * np.array(s) for s in ((-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0))]
    n = np.array([0, 0, forward], float)
    quad = np.array([[corners[0], corners[1], corners[2]], [corners[0], corners[2], corners[3]]])
    return quad, np.repeat(np.repeat(n[None, None], 3, 1), 2, 0)


def convert(name, car, folder, out):
    v, t, n, groups = load(os.path.join(folder, car["obj"]))
    faces = groups[car["body"]]
    all_ = v[np.concatenate([faces.reshape(-1, 3)[:, 0]])]
    scale = car["length"] / (all_[:, 1].max() - all_[:, 1].min())
    middle = (all_[:, 1].max() + all_[:, 1].min()) / 2
    tyres = [v[np.unique(f[:, :, 0])] for k, f in groups.items() if k.startswith(car["wheels"])]
    ground = min(w[:, 2].min() for w in tyres)
    turn = lambda a: np.stack([a[..., 0], a[..., 2], -a[..., 1]], -1)
    v = turn((v - [0, middle, ground]) * scale)
    n = turn(n)
    axles = [turn((w - [0, middle, ground]) * scale) for w in tyres]
    print(name, "half length %.3f, half width %.3f, height %.3f" % (car["length"] / 2, np.abs(v[faces[:, :, 0]][..., 0]).max(), v[faces[:, :, 0]][..., 1].max()))
    for a in axles:
        lo, hi = a.min(0), a.max(0)
        print("  wheel x %.3f..%.3f  z %.3f  radius %.3f" % (lo[0], hi[0], (lo[2] + hi[2]) / 2, (hi[1] - lo[1]) / 2))
    half = np.abs(v[faces[:, :, 0]][..., 0]).max()
    arches = []
    for a in axles:
        lo, hi = a.min(0), a.max(0)
        radius = (hi[1] - lo[1]) / 2
        arches.append((lo[1] + radius, (lo[2] + hi[2]) / 2, 0.62 * half, 1.24 * radius))

    def front(at):
        """Whether this part of the texture is on the front half of the car."""
        uv = t[faces[:, :, 1]].mean(1)
        near = np.argsort(np.hypot(uv[:, 0] - at[0], 1 - uv[:, 1] - at[1]))[:6]
        return v[faces[near][:, :, 0]][..., 2].mean() > 0

    fields, far = classes(car, folder, front)
    shell = Shell(v[faces[:, :, 0]], n[faces[:, :, 2]], t[faces[:, :, 1]])
    levels = []
    for fine, coarse in ((0.024, 0.2), (0.07, 0.4), (0.25, 0.9)):
        base, w = refine(shell, far, fine, coarse, 0.0045, arches)
        pieces = []
        for b, x in cut(shell, fields, base, w, arches, 0.0045):
            b3 = np.repeat(b[:, None], 3, 1)
            pieces.append([(shell.at(b3, x), shell.normal(b3, x))])
        if car["windows"]:
            g = groups[car["windows"]]
            pane = Shell(v[g[:, :, 0]], n[g[:, :, 2]], t[g[:, :, 1]])
            b, x = refine(pane, np.full((N, N), 300.0), coarse * 0.7, coarse * 0.7, 0.0045)
            b3 = np.repeat(b[:, None], 3, 1)
            pieces[GLASS].append((pane.at(b3, x), pane.normal(b3, x)))
        if fine < 0.05:
            pieces[DARK] += seams(shell, None, car["lines"])
        skin = np.concatenate([p.reshape(-1, 3) for part in pieces for p, _ in part])
        for y, end in car["plates"]:
            near = skin[(np.abs(skin[:, 0]) < 0.17) & (np.abs(skin[:, 1] - y) < 0.09)]
            z = (near[:, 2] * end).max() * end
            pieces[PLATE].append(box((0, y, z + 0.008 * end), (0.155, 0.077, 0), end))
        level = []
        for k, part in enumerate(pieces):
            p, q, tris = gather(np.concatenate([a for a, _ in part]), np.concatenate([b for _, b in part]))
            if len(tris) == 0:
                p, q, tris = np.zeros((3, 3)), np.tile([0.0, 1.0, 0.0], (3, 1)), np.array([[0, 1, 2]])
            level.append((100 + k, (0, 0, 0), p, q, tris))
        print("  triangles:", [len(x[4]) for x in level], sum(len(x[4]) for x in level))
        levels.append(level)
    write(os.path.join(out, f"car_{name}.kmesh"), levels)


if __name__ == "__main__":
    for key, value in CARS.items():
        convert(key, value, os.path.join(sys.argv[1], "openrobotics_cars"), sys.argv[2])
