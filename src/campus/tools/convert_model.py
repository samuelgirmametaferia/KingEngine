#!/usr/bin/env python3
"""Turns a downloaded glTF model into the small .kmesh files the campus loads.

Most meshes in the engine have no texture coordinates, so a model is split into parts that
share a material: colour is averaged from the scan's own colour map, and surfaces that
have a campus material (wood, iron, leaf, bark) use that. Leaf cards are the exception:
they keep their coordinates and are cut out of the atlas by the engine.

Usage: convert_model.py RECIPE MODELS_DIR OUT_DIR
"""
import json
import os
import struct
import subprocess
import sys

import numpy as np

WOOD, IRON, LEAF, BARK, GLASS, PLAIN, TRUNK, CARD = range(8)  # slots read by model.cpp
TEX = 256


class Gltf:
    def __init__(self, path):
        self.folder = os.path.dirname(path)
        self.doc = json.load(open(path))
        self.buffers = [np.fromfile(os.path.join(self.folder, b["uri"]), np.uint8) for b in self.doc["buffers"]]
        self.images = {}

    def accessor(self, i):
        a = self.doc["accessors"][i]
        view = self.doc["bufferViews"][a["bufferView"]]
        kind = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}[a["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
        start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        size = np.dtype(kind).itemsize * width
        stride = view.get("byteStride", size)
        raw = self.buffers[view["buffer"]]
        rows = start + stride * np.arange(a["count"])[:, None] + np.arange(size)[None, :]
        return np.frombuffer(raw[rows].tobytes(), kind).reshape(a["count"], width)

    def colour_map(self, material):
        tex = self.doc["materials"][material]["pbrMetallicRoughness"].get("baseColorTexture")
        if tex is None:
            return None
        uri = self.doc["images"][self.doc["textures"][tex["index"]]["source"]]["uri"]
        if uri not in self.images:
            raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", os.path.join(self.folder, uri),
                                  "-vf", f"scale={TEX}:{TEX}", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                                 check=True, capture_output=True).stdout
            srgb = np.frombuffer(raw, np.uint8).reshape(TEX, TEX, 3) / 255.0
            self.images[uri] = srgb ** 2.2
        return self.images[uri]

    def node(self, name):
        """All primitives of a node, in model space: (material, positions, normals, uvs, triangles)."""
        node = next(n for n in self.doc["nodes"] if n.get("name") == name)
        t = np.array(node.get("translation", [0, 0, 0]), np.float32)
        s = np.array(node.get("scale", [1, 1, 1]), np.float32)
        x, y, z, w = node.get("rotation", [0, 0, 0, 1])
        r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                      [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                      [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]], np.float32)
        out = []
        for p in self.doc["meshes"][node["mesh"]]["primitives"]:
            a = p["attributes"]
            pos = (self.accessor(a["POSITION"]) * s) @ r.T + t
            nrm = self.accessor(a["NORMAL"]) @ r.T
            uv = self.accessor(a["TEXCOORD_0"])
            tris = self.accessor(p["indices"]).reshape(-1, 3).astype(np.int64)
            out.append((p["material"], pos.astype(np.float32), nrm.astype(np.float32), uv, tris))
        return out


def weld(pos, nrm, tris, cell):
    """Merges vertices that fall in one cell (and face the same way), dropping flat triangles."""
    key = np.concatenate([np.floor(pos / cell).astype(np.int64), np.round(nrm * 1.4).astype(np.int64)], 1)
    _, inverse = np.unique(key, axis=0, return_inverse=True)
    inverse = inverse.ravel()
    n = inverse.max() + 1
    count = np.bincount(inverse, minlength=n)[:, None]
    p = np.zeros((n, 3))
    q = np.zeros((n, 3))
    np.add.at(p, inverse, pos)
    np.add.at(q, inverse, nrm)
    p /= count
    q /= np.maximum(np.linalg.norm(q, axis=1, keepdims=True), 1e-9)
    t = inverse[tris]
    t = t[(t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 2] != t[:, 0])]
    _, first = np.unique(np.sort(t, 1), axis=0, return_index=True)
    t = t[np.sort(first)]
    used, t = np.unique(t, return_inverse=True)
    return p[used], q[used], t.reshape(-1, 3)


def packed(values):
    """One column after another as steps from the value before, low bytes first and then
    high bytes: the same size, but it compresses to about half."""
    v = np.asarray(values)
    v = v.reshape(len(v), -1).T
    step = np.diff(v.astype(np.int64), axis=1, prepend=0).ravel()
    if v.dtype.itemsize == 1:
        return (step & 255).astype("u1").tobytes()
    return (step & 255).astype("u1").tobytes() + (step >> 8 & 255).astype("u1").tobytes()


def write(path, levels):
    """levels: lists of parts (slot, colour, positions, normals, triangles), and for leaf
    cards a sixth entry: texture u and v, light and hue of each vertex, all 0 to 1."""
    with open(path, "wb") as f:
        f.write(b"KMD2" + struct.pack("<I", len(levels)))
        chunks = [max(1, -(-len(part[4]) // 20000)) for part in levels[0]]  # 16 bit indices
        for parts in levels:
            split = []
            for part, count in zip(parts, chunks):
                slot, colour, pos, nrm, tris = part[:5]
                for piece in np.array_split(tris, count):
                    used, t = np.unique(piece, return_inverse=True)
                    split.append((slot, colour, pos[used], nrm[used], t.reshape(-1, 3), [a[used] for a in part[5:]]))
            f.write(struct.pack("<I", len(split)))
            for slot, colour, pos, nrm, tris, extra in split:
                lo, hi = pos.min(0), pos.max(0)
                size = np.maximum(hi - lo, 1e-5)
                f.write(struct.pack("<I3f2I6f", slot, *colour, len(pos), tris.size, *lo, *size))
                # Steps of a few millimetres, so that the file compresses well.
                f.write(packed((np.round((pos - lo) / size * 8191) * 8).astype("<u2")))
                f.write(packed(np.clip(np.round(nrm * 127), -127, 127).astype("i1")))
                for values in extra:
                    f.write(packed((np.round(np.clip(values, 0, 1) * 4095) * 16).astype("<u2")))
                f.write(packed(tris.astype("<u2").ravel()))


def bench(models, out):
    g = Gltf(os.path.join(models, "modular_street_seating/modular_street_seating_2k.gltf"))
    # One free-standing section: an end frame at each side (the second is the first mirrored).
    names = ["crossbar", "legs_single", "legs_single mirrored", "back_support_r", "back_support_l",
             "arm_rest_01", "arm_rest_02", "seat", "seat_back"]
    groups = {WOOD: [], IRON: []}
    for name in names:
        for material, pos, nrm, uv, tris in g.node(name.split()[0]):
            if name.endswith("mirrored"):
                pos = pos * np.array([-1, 1, 1], np.float32) + np.array([-2.32, 0, 0], np.float32)
                nrm = nrm * np.array([-1, 1, 1], np.float32)
            # The file spreads the end frames out for display; bring them in under the seat ends.
            if name in ("legs_single", "arm_rest_01"):
                pos = pos + np.array([0.2, 0, 0], np.float32)
            if name in ("legs_single mirrored", "arm_rest_02"):
                pos = pos - np.array([0.2, 0, 0], np.float32)
            slot = WOOD if "timber" in g.doc["materials"][material]["name"] else IRON
            # Centre it and turn it to face -Z like the bench it replaces.
            pos = (pos + np.array([1.16, 0, 0], np.float32)) * np.array([-1, 1, -1], np.float32)
            groups[slot].append((pos, nrm * np.array([-1, 1, -1], np.float32), tris))
    levels = []
    for cell in (0.0005, 0.014, 0.04):
        parts = []
        for slot, list_ in groups.items():
            offset = np.cumsum([0] + [len(p) for p, _, _ in list_])
            pos = np.concatenate([p for p, _, _ in list_])
            nrm = np.concatenate([n for _, n, _ in list_])
            tris = np.concatenate([t + offset[i] for i, (_, _, t) in enumerate(list_)])
            p, n, t = weld(pos, nrm, tris, cell)
            colour = (0.34, 0.19, 0.09) if slot == WOOD else (0.025, 0.027, 0.028)
            parts.append((slot, colour, p, n, t))
        levels.append(parts)
    write(os.path.join(out, "bench.kmesh"), levels)
    print("bench", [sum(len(p[4]) for p in l) for l in levels])


def shrubs(out):
    """Low shrubs made of leaf cards from the oak atlas (see the oak recipe)."""
    # Leafy rectangles of the atlas, as fractions of its side: left, top, right, bottom.
    patches = np.array([(90, 40, 250, 200), (130, 200, 260, 360), (360, 90, 480, 200), (830, 480, 990, 600),
                        (600, 470, 760, 570), (230, 500, 360, 640), (90, 860, 250, 980), (750, 800, 890, 940)]) / 1024.0
    for variant in range(4):
        levels = []
        for count, size in ((170, 0.34), (70, 0.50), (26, 0.76)):
            rng = np.random.default_rng(71 + variant)
            direction = rng.normal(0, 1, (count, 3))
            direction[:, 1] = np.abs(direction[:, 1])
            direction /= np.linalg.norm(direction, axis=1, keepdims=True)
            reach = rng.uniform(0.3, 1.0, count) ** 0.5
            radius = np.array([0.66, 0.78, 0.66]) * rng.uniform(0.85, 1.1)
            centre = direction * radius * reach[:, None] + np.array([0, 0.12, 0])
            face = direction + rng.normal(0, 0.6, (count, 3))
            face /= np.linalg.norm(face, axis=1, keepdims=True)
            along = np.cross(face, rng.normal(0, 1, (count, 3)))
            along /= np.linalg.norm(along, axis=1, keepdims=True)
            across = np.cross(face, along)
            half = size / 2 * rng.uniform(0.75, 1.2, (count, 1))
            pos = np.stack([centre + (along * u + across * v) * half for u, v in ((-1, -1), (1, -1), (1, 1), (-1, 1))], 1).reshape(-1, 3)
            pos[:, 1] = np.maximum(pos[:, 1], 0.01)
            normal = (pos - np.array([0, 0.1, 0])) / radius ** 2
            normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-9)
            normal += np.array([0, 0.4, 0])
            normal /= np.linalg.norm(normal, axis=1, keepdims=True)
            box = patches[rng.integers(0, len(patches), count)]
            uv = np.stack([box[:, [0, 1]], box[:, [2, 1]], box[:, [2, 3]], box[:, [0, 3]]], 1)
            light = np.clip(0.55 + 0.6 * reach * (0.5 + 0.5 * direction[:, 1]) + rng.uniform(-0.12, 0.12, count), 0.2, 1.4)
            shade = np.stack([light / 2, rng.random(count) * 0.8], 1)
            card = np.concatenate([uv, np.repeat(shade[:, None], 4, 1)], 2).reshape(-1, 4)
            tris = (np.arange(count)[:, None, None] * 4 + np.array([[0, 1, 2], [0, 2, 3]])).reshape(-1, 3)
            levels.append([(CARD, (1.0, 1.0, 1.0), pos, normal, tris, card)])
        write(os.path.join(out, f"shrub{variant}.kmesh"), levels)
    print("shrubs written")


class Glb(Gltf):
    """The same, for a single binary file with its images inside."""

    def __init__(self, path):
        with open(path, "rb") as f:
            f.read(12)
            length = int.from_bytes(f.read(4), "little")
            f.read(4)
            self.doc = json.loads(f.read(length))
            f.read(8)
            self.buffers = [np.frombuffer(f.read(), np.uint8)]
        self.images = {}
        self.world = {}

        def walk(i, parent):
            node = self.doc["nodes"][i]
            if "matrix" in node:
                local = np.array(node["matrix"]).reshape(4, 4).T
            else:
                x, y, z, w = node.get("rotation", [0, 0, 0, 1])
                local = np.eye(4)
                local[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                                          [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * node.get("scale", [1, 1, 1])
                local[:3, 3] = node.get("translation", [0, 0, 0])
            self.world[i] = parent @ local
            for child in node.get("children", []):
                walk(child, self.world[i])

        for root in self.doc["scenes"][0]["nodes"]:
            walk(root, np.eye(4))

    def mesh(self, prefix):
        """Positions, normals, uvs and triangles of the node whose name starts so, in world space."""
        i = next(i for i, n in enumerate(self.doc["nodes"]) if "mesh" in n and n.get("name", "").startswith(prefix))
        primitive = self.doc["meshes"][self.doc["nodes"][i]["mesh"]]["primitives"][0]
        a = primitive["attributes"]
        matrix = self.world[i]
        pos = self.accessor(a["POSITION"]) @ matrix[:3, :3].T + matrix[:3, 3]
        nrm = self.accessor(a["NORMAL"]) @ np.linalg.inv(matrix[:3, :3])
        nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9)
        return pos, nrm, self.accessor(a["TEXCOORD_0"]), self.accessor(primitive["indices"]).reshape(-1, 3).astype(np.int64)

    def rgba(self, material, size):
        tex = self.doc["materials"][material]["pbrMetallicRoughness"]["baseColorTexture"]["index"]
        view = self.doc["bufferViews"][self.doc["images"][self.doc["textures"][tex]["source"]]["bufferView"]]
        start = view.get("byteOffset", 0)
        png = self.buffers[0][start:start + view["byteLength"]].tobytes()
        raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "png_pipe", "-i", "-", "-vf", f"scale={size}:{size}",
                              "-f", "rawvideo", "-pix_fmt", "rgba", "-"], input=png, check=True, capture_output=True).stdout
        return np.frombuffer(raw, np.uint8).reshape(size, size, 4) / 255.0


def islands_of(count, tris):
    """A label per triangle, shared by the triangles that share vertices."""
    parent = list(range(count))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for t in tris:
        root = find(t[0])
        parent[find(t[1])] = root
        parent[find(t[2])] = root
    return np.unique([find(t[0]) for t in tris], return_inverse=True)[1]


def cards(pos, uv, tris, keep, extra, grow, rng):
    """The pack's leaf cards: every `keep`th one, `extra` of them repeated beside
    themselves for a fuller crown, each grown about its own middle. Normals point out
    of the crown, so that it shades as a soft volume rather than as flat cards."""
    label = islands_of(len(pos), tris)
    positions, uvs, indices, first = [], [], [], 0
    low, high = np.percentile(pos, 2, 0), np.percentile(pos, 98, 0)
    middle, radius = (low + high) / 2, (high - low) / 2
    chosen = [i for i in range(label.max() + 1) if i % keep == 0]
    again = list(rng.choice(chosen, int(len(chosen) * extra), replace=False)) if extra else []
    for n, island in enumerate(chosen + again):
        mine = tris[label == island]
        used, local = np.unique(mine, return_inverse=True)
        p = pos[used]
        centre = p.mean(0)
        p = (p - centre) * grow
        if n >= len(chosen):
            # A repeat is turned about the upright and set a little way off.
            turn = rng.uniform(0.7, 2.4)
            cs, sn = np.cos(turn), np.sin(turn)
            p = p @ np.array([[cs, 0, -sn], [0, 1, 0], [sn, 0, cs]])
            centre = centre + rng.normal(0, 0.55, 3) - (centre - middle) * rng.uniform(0.0, 0.18)
        p = p + centre
        positions.append(p)
        # x: how much sky the card sees; y: its own lean toward yellow or grey.
        depth = np.clip(np.linalg.norm((centre - middle) / radius), 0.0, 1.1)
        light = (0.55 + 0.45 * depth) * rng.uniform(0.82, 1.18)
        hue = rng.random()
        uvs.append(np.concatenate([np.clip(uv[used], 0, 1), np.tile([light / 2, hue], (len(used), 1))], 1))
        indices.append(local.reshape(-1, 3) + first)
        first += len(used)
    positions = np.concatenate(positions)
    normal = (positions - middle) / radius ** 2
    normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-9)
    normal += np.array([0, 0.35, 0])
    normal /= np.linalg.norm(normal, axis=1, keepdims=True)
    return positions, normal, np.concatenate(indices), np.concatenate(uvs)


def surface_points(pos, tris, step=0.12):
    """Points spread over the triangles, for finding the nearest branch."""
    a, b, c = (pos[tris[:, k]] for k in range(3))
    longest = np.maximum.reduce([np.linalg.norm(b - a, axis=1), np.linalg.norm(c - b, axis=1), np.linalg.norm(a - c, axis=1)])
    n = np.clip(np.ceil(longest / step), 1, 16).astype(int)
    out = []
    for k in np.unique(n):
        i, j = np.meshgrid(np.arange(k + 1), np.arange(k + 1))
        keep = i + j <= k
        u, v = i[keep] / k, j[keep] / k
        pick = n == k
        out.append((a[pick][:, None] + (b - a)[pick][:, None] * u[None, :, None] + (c - a)[pick][:, None] * v[None, :, None]).reshape(-1, 3))
    return np.concatenate(out)


def nearest(points, cloud):
    """Distance to, and position of, the closest cloud point to each point."""
    distance, where = np.empty(len(points)), np.empty((len(points), 3))
    cloud = cloud.astype(np.float32)
    square = (cloud ** 2).sum(1)
    for i in range(0, len(points), 512):
        p = points[i:i + 512].astype(np.float32)
        d = square[None] - 2 * p @ cloud.T + (p ** 2).sum(1)[:, None]
        j = d.argmin(1)
        where[i:i + 512] = cloud[j]
        distance[i:i + 512] = np.linalg.norm(p - cloud[j], axis=1)
    return distance, where


def twig(start, end, r0, r1, rng):
    """A thin, slightly crooked three-sided stick: positions, normals, triangles, texture."""
    along = end - start
    length = np.linalg.norm(along)
    mid = (start + end) / 2 + rng.normal(0, 0.05, 3) * length + np.array([0, 0.06 * length, 0])
    path, radius = [start, mid, end], [r0, (r0 + r1) / 2, r1]
    axis = along / max(length, 1e-6)
    side = np.cross(axis, [0.3, 0.9, 0.2])
    side /= max(np.linalg.norm(side), 1e-6)
    other = np.cross(axis, side)
    pos, nrm, uv, tris = [], [], [], []
    for ring, (p, r) in enumerate(zip(path, radius)):
        for k in range(4):
            angle = k / 3 * 2 * np.pi
            n = side * np.cos(angle) + other * np.sin(angle)
            pos.append(p + n * r)
            nrm.append(n)
            uv.append((k / 3, ring * length / 2 / 1.1))
    for ring in range(2):
        for k in range(3):
            i = ring * 4 + k
            tris += [(i, i + 4, i + 1), (i + 1, i + 4, i + 5)]
    return np.array(pos), np.array(nrm), np.array(tris), np.array(uv)


def attach(pos, nrm, tris, card, bark, grow, radius, rng):
    """Leaf cards that hang in mid air get a twig from the nearest branch, one for each
    bunch of them; those too far out for a twig to be believed are dropped."""
    quads = islands_of(len(pos), tris)
    count = quads.max() + 1
    centre = np.zeros((count, 3))
    index = np.zeros(len(pos), int)
    for t, q in zip(tris, quads):
        index[t] = q
    np.add.at(centre, index, pos)
    centre /= np.bincount(index, minlength=count)[:, None]
    corner_gap, _ = nearest(pos, bark)
    gap, root = nearest(centre, bark)
    closest = np.full(count, np.inf)
    np.minimum.at(closest, index, corner_gap)
    loose = np.minimum(closest, gap) > 0.22 * grow
    drop = np.zeros(count, bool)
    twigs = []
    cells = {}
    for q in np.flatnonzero(loose):
        cells.setdefault(tuple(np.floor(centre[q] / (0.55 * grow)).astype(int)), []).append(q)
    for members in cells.values():
        middle = centre[members].mean(0)
        length, start = nearest(middle[None], bark)
        if length[0] > 1.7 or radius is None and length[0] > 0.7 * grow:
            drop[members] = True
        elif radius is not None:
            twigs.append(twig(start[0], middle, radius, radius * 0.4, rng))
    keep = ~drop[quads]
    used, t = np.unique(tris[keep], return_inverse=True)
    return (pos[used], nrm[used], t.reshape(-1, 3), card[used]), twigs, int(loose.sum()), int(drop.sum())


def bark_uv(pos, uv, tris):
    """The pack's bark coordinates run round a limb (u) and along it (v): scale each limb
    so one texture tile is about 1.1 metres, whole tiles around so there is no seam."""
    label = islands_of(len(pos), tris)
    out = np.zeros((len(pos), 2))
    edges = np.concatenate([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    owner = np.tile(label, 3)
    for island in range(label.max() + 1):
        e = edges[owner == island]
        d3 = np.linalg.norm(pos[e[:, 1]] - pos[e[:, 0]], axis=1)
        du = np.abs(uv[e[:, 1]] - uv[e[:, 0]])
        per = []
        for axis in (0, 1):
            pick = (du[:, axis] > 3 * du[:, 1 - axis]) & (du[:, axis] > 1e-4)
            per.append(np.median(d3[pick] / du[pick, axis]) if pick.any() else 1.0)
        used = np.unique(tris[label == island])
        scaled = uv[used] * np.array([max(1.0, np.round(per[0] / 1.1)), per[1] / 1.1])
        out[used] = scaled - np.floor(scaled.min(0))
    return out


def bark_extra(uv):
    """Stored as the card data of a limb: coordinates, then two zeros that say "bark"."""
    return np.concatenate([(uv + 8) / 64, np.zeros((len(uv), 2))], 1)


def oak(models, out):
    g = Glb(os.path.join(models, "oak_pack/oak_trees_pack_17var_lods_seasons_gameready.glb"))
    size = 2048
    image = g.rgba(2, size)  # summer leaf sprays
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", f"{size}x{size}",
                    "-i", "-", "-pred", "mixed", os.path.join(out, "oak_leaves.png")],
                   input=np.round(image * 255).astype(np.uint8).tobytes(), check=True)
    scale = 0.9

    def foot(p):
        # The pack sets its trees and detail levels out side by side: centre each on its own foot.
        at = p[p[:, 1] < p[:, 1].min() + 0.6].mean(0)
        at[1] = 0
        return at

    # Per level: the pack's level it comes from, every how many cards, the share repeated,
    # their size, and the radius of added twigs (none are drawn far away).
    plan = ((0, 1, 0.75, 1.08, 0.022), (1, 1, 0.3, 1.2, 0.032), (2, 4, 0.0, 2.3, None))
    # Per variant: how far the crown is lifted on the trunk, and how broad and deep it is.
    shapes = ((1, 2.4, 1.00, 1.00), (2, 1.3, 1.14, 0.90), (3, 3.0, 0.86, 1.14), (2, 3.4, 0.92, 1.18))
    # The pack's fourth big oak is left out: it forks at the ground into a wide clump.
    for variant, (tree, lift, broad, deep) in enumerate(shapes):
        name = f"Big_oak_tree__{tree:03d}"
        levels, counts = [], []
        for level, (source, keep, extra, grow, radius) in enumerate(plan):
            bp, bn, buv, bt = g.mesh(f"{name}_LOD{source}_Bark")
            lp, _, uv, lt = g.mesh(f"{name}_LOD{source}_Cluster")
            origin = foot(bp)

            def shape(p):
                # The trunk is drawn out above head height, and the crown goes up with it.
                t = np.clip((p[:, 1] - 1.0) / 3.0, 0, 1)
                crown = np.clip((p[:, 1] - 2.0) / 3.0, 0, 1)
                q = p.copy()
                q[:, 0] *= 1 + (broad - 1) * crown
                q[:, 2] *= 1 + (broad - 1) * crown
                q[:, 1] = p[:, 1] + lift * t * t * (3 - 2 * t) + (deep - 1) * np.maximum(p[:, 1] - 4.0, 0)
                return q

            def moved(p):
                return shape((p - origin) * scale)

            def carried(p, tris):
                # Each leaf card goes with its middle and keeps its own shape: stretched
                # along with the crown, the hanging sprays turn into willow streaks.
                p = (p - origin) * scale
                label = islands_of(len(p), tris)
                index = np.zeros(len(p), int)
                for t, q in zip(tris, label):
                    index[t] = q
                middle = np.zeros((label.max() + 1, 3))
                np.add.at(middle, index, p)
                middle /= np.maximum(np.bincount(index, minlength=len(middle)), 1)[:, None]
                return p + (shape(middle) - middle)[index]

            bp2 = moved(bp)
            bn2 = bn.copy()
            lpos, lnrm, ltris, lcard = cards(carried(lp, lt), uv, lt, keep, extra, grow, np.random.default_rng(31 + variant))
            cloud = surface_points(bp2, bt)
            (lpos, lnrm, ltris, lcard), twigs, loose, dropped = attach(lpos, lnrm, ltris, lcard, cloud, grow, radius,
                                                                      np.random.default_rng(7 + variant))
            positions, normals, triangles, coords = [bp2], [bn2], [bt], [bark_uv(bp2, buv, bt)]
            first = len(bp2)
            for p, n, t, c in twigs:
                positions.append(p)
                normals.append(n)
                triangles.append(t + first)
                coords.append(c)
                first += len(p)
            wood = [np.concatenate(a) for a in (positions, normals, triangles, coords)]
            levels.append([(CARD, (1.0, 1.0, 1.0), lpos, lnrm, ltris, lcard),
                           (TRUNK, (0.11, 0.09, 0.07), wood[0], wood[1], wood[2], bark_extra(wood[3]))])
            counts.append((len(ltris), len(wood[2]), loose, dropped, len(twigs)))
        write(os.path.join(out, f"oak{variant}.kmesh"), levels)
        print("oak", variant, "(leaf, wood, loose, dropped, twigs) per level", counts,
              "height %.1f" % levels[0][0][2][:, 1].max())


if __name__ == "__main__":
    recipe, models, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    if recipe == "oak":
        oak(models, out)
    elif recipe == "bench":
        bench(models, out)
    elif recipe == "shrubs":
        shrubs(out)
