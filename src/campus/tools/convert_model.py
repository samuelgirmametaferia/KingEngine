#!/usr/bin/env python3
"""Turns a downloaded glTF model into the small .kmesh files the campus loads.

The engine has no texture coordinates on meshes, so each model is split into parts that
share a material: colour is averaged from the scan's own colour map, and surfaces that
have a campus material (wood, iron, leaf, bark) use that.

Usage: convert_model.py RECIPE MODELS_DIR OUT_DIR
"""
import json
import os
import struct
import subprocess
import sys

import numpy as np

WOOD, IRON, LEAF, BARK, GLASS, PLAIN, TRUNK = range(7)  # slots read by model.cpp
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


def islands(tris, count):
    """Labels each triangle with the connected piece (a leaf, a stem) it belongs to."""
    parent = np.arange(count)
    while True:
        low = parent[tris].min(1)
        before = parent.copy()
        for k in range(3):
            np.minimum.at(parent, tris[:, k], low)
        parent = parent[parent]
        if np.array_equal(parent, before):
            break
    return np.unique(parent[tris[:, 0]], return_inverse=True)[1].ravel()


def thin(pos, nrm, tris, label, keep, rng):
    """Keeps a share of the leaves and enlarges them so the plant covers as much as before."""
    pieces = label.max() + 1
    chosen = rng.random(pieces) < keep
    pos = pos.copy()
    centre = np.zeros((pieces, 3))
    total = np.zeros(pieces)
    for k in range(3):
        np.add.at(centre, label, pos[tris[:, k]])
        np.add.at(total, label, 1)
    centre /= total[:, None]
    owner = np.zeros(len(pos), np.int64)
    owner[tris.ravel()] = np.repeat(label, 3)
    pos = centre[owner] + (pos - centre[owner]) / np.sqrt(keep)
    t = tris[chosen[label]]
    used, t = np.unique(t, return_inverse=True)
    return pos[used], nrm[used], t.reshape(-1, 3)


def write(path, levels):
    """levels: lists of parts, either (slot, colour, positions, normals, triangles) or, for loose
    leaves, (LEAF, colour, count, records) with the records given at the first level only."""
    with open(path, "wb") as f:
        f.write(b"KMD1" + struct.pack("<I", len(levels)))
        chunks = [1 if isinstance(part[2], int) else max(1, -(-len(part[4]) // 20000)) for part in levels[0]]  # 16 bit indices
        for parts in levels:
            split = []
            for part, count in zip(parts, chunks):
                if isinstance(part[2], int):
                    split.append(part)
                    continue
                slot, colour, pos, nrm, tris = part
                for piece in np.array_split(tris, count):
                    used, t = np.unique(piece, return_inverse=True)
                    split.append((slot, colour, pos[used], nrm[used], t.reshape(-1, 3)))
            f.write(struct.pack("<I", len(split)))
            for part in split:
                slot, colour = part[:2]
                if isinstance(part[2], int):
                    records = part[3]
                    centre = records[0] if records else np.zeros((1, 3))
                    lo, hi = centre.min(0), centre.max(0)
                    size = np.maximum(hi - lo, 1e-5)
                    f.write(struct.pack("<I3f2I6f", slot, *colour, part[2], 0, *lo, *size))
                    if records:
                        pos = np.round((centre - lo) / size * 65535).astype("<u2")
                        axes = np.clip(np.round(np.concatenate([records[1], records[2]], 1) * 254), -127, 127)  # up to 0.5 m
                        rest = np.concatenate([axes, np.clip(np.round(records[3] * 127), -127, 127)], 1).astype("i1")
                        f.write(np.concatenate([pos.view(np.uint8).reshape(len(pos), 6), rest.view(np.uint8)], 1).tobytes())
                    continue
                pos, nrm, tris = part[2:]
                lo, hi = pos.min(0), pos.max(0)
                size = np.maximum(hi - lo, 1e-5)
                f.write(struct.pack("<I3f2I6f", slot, *colour, len(pos), tris.size, *lo, *size))
                f.write(np.round((pos - lo) / size * 65535).astype("<u2").tobytes())
                f.write(np.clip(np.round(nrm * 127), -127, 127).astype("i1").tobytes())
                f.write(tris.astype("<u2").tobytes())


def colours(gltf, material, uv, tris):
    image = gltf.colour_map(material)
    if image is None:
        return np.full((len(tris), 3), 0.2)
    c = np.mod(uv[tris].mean(1), 1.0)
    return image[(c[:, 1] * (TEX - 1)).astype(int), (c[:, 0] * (TEX - 1)).astype(int)]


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


def foliage(models, out, asset, nodes, name, budgets):
    """A plant made of real leaf and twig geometry: split by scanned colour, thinned by level."""
    g = Gltf(os.path.join(models, asset, asset + "_1k.gltf"))
    rng = np.random.default_rng(5)
    plants = [g.node(node)[0] for node in nodes]
    for index in range(len(nodes)):
        material = plants[0][0]
        members = []
        base = 0
        for k in range(7):
            _, p, n, u, t = plants[(index + k) % len(plants)]
            p = p - np.array([(p[:, 0].min() + p[:, 0].max()) / 2, p[:, 1].min(), (p[:, 2].min() + p[:, 2].max()) / 2], np.float32)
            angle = rng.uniform(0, 2 * np.pi)
            turn = np.array([[np.cos(angle), 0, np.sin(angle)], [0, 1, 0], [-np.sin(angle), 0, np.cos(angle)]], np.float32)
            away = 0.0 if k == 0 else 0.42
            offset = np.array([np.cos(k * 1.05) * away, 0, np.sin(k * 1.05) * away], np.float32)
            height = rng.uniform(0.75, 1.0) * 1.1 / max(p[:, 1].max(), 0.5)
            members.append(((p * min(height, 1.0)) @ turn.T + offset, n @ turn.T, u, t + base))
            base += len(p)
        pos, nrm, uv, tris = (np.concatenate([m[i] for m in members]).astype(np.float32 if i < 3 else np.int64) for i in range(4))
        pos = pos - np.array([(pos[:, 0].min() + pos[:, 0].max()) / 2, 0, (pos[:, 2].min() + pos[:, 2].max()) / 2], np.float32)
        pos[:, 1] -= pos[:, 1].min()
        label = islands(tris, len(pos))
        sample = colours(g, material, uv, tris)
        pieces = label.max() + 1
        mean = np.zeros((pieces, 3))
        np.add.at(mean, label, sample)
        mean /= np.bincount(label)[:, None]
        # Three colour groups: twigs (redder than green), darker leaves and paler leaves.
        wood = mean[:, 0] > mean[:, 1] * 1.08
        light = mean[:, 1] > np.median(mean[~wood, 1]) if (~wood).any() else wood
        group = np.where(wood, 0, np.where(light, 2, 1))
        levels = []
        for budget in budgets:
            keep = min(1.0, budget / len(tris))
            parts = []
            for k in range(3):
                pick = group[label] == k
                if not pick.any():
                    continue
                used, t = np.unique(tris[pick], return_inverse=True)
                p, n, t = pos[used], nrm[used], t.reshape(-1, 3)
                if keep < 1.0:
                    p, n, t = thin(p, n, t, islands(t, len(p)), keep, rng)
                colour = mean[group == k].mean(0)
                # Leaves are seen from both sides.
                p2 = np.concatenate([p, p])
                n2 = np.concatenate([n, n])
                t2 = np.concatenate([t, t[:, ::-1] + len(p)])
                parts.append((BARK if k == 0 else LEAF, tuple(colour), p2, n2, t2))
            levels.append(parts)
        write(os.path.join(out, f"{name}{index}.kmesh"), levels)
        print(name, index, [sum(len(p[4]) for p in l) for l in levels], "height %.2f" % pos[:, 1].max(),
              "colours", [tuple(np.round(p[1], 3)) for p in levels[0]])


def diamonds(centre, along, across, outward):
    """Leaf records as stored: centre, the two half axes of the diamond and the shading normal."""
    face = np.cross(across, along)
    face /= np.maximum(np.linalg.norm(face, axis=1, keepdims=True), 1e-9)
    face *= np.where((face * outward).sum(1) < 0, -1.0, 1.0)[:, None]
    # Shade with the shape of the crown as much as with the leaf, for soft volume.
    normal = outward * 0.75 + face * 0.45 + np.array([0, 0.2, 0])
    normal /= np.linalg.norm(normal, axis=1, keepdims=True)
    return centre, along, across, normal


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


def oak(models, out):
    g = Glb(os.path.join(models, "oak_pack/oak_trees_pack_17var_lods_seasons_gameready.glb"))
    size = 1024
    image = g.rgba(2, size)  # summer leaf sprays
    # Leaf texels: opaque and greener than the twigs drawn with them.
    leafy = (image[..., 3] > 0.5) & (image[..., 1] > image[..., 0] * 1.08)
    scale = 0.8  # about sixteen metres, the height of the court's trees
    for variant, name in enumerate(("Big_oak_tree__001", "Big_oak_tree__002", "Big_oak_tree__003")):
        rng = np.random.default_rng(31 + variant)
        barks = [g.mesh(f"{name}_LOD{level}_Bark") for level in range(3)]
        # The pack sets its trees and their detail levels out side by side: centre each on its own foot.
        def foot(p):
            at = p[p[:, 1] < p[:, 1].min() + 0.6].mean(0)
            at[1] = 0
            return at
        origin = foot(barks[0][0])
        pos, _, uv, tris = g.mesh(f"{name}_LOD0_Cluster")
        pos = (pos - origin) * scale
        corner = pos[tris]
        cross = np.cross(corner[:, 1] - corner[:, 0], corner[:, 2] - corner[:, 0])
        area = np.linalg.norm(cross, axis=1) / 2
        # Scatter points over the cards and keep those that land on a leaf.
        tries = 200000
        pick = rng.choice(len(tris), tries, p=area / area.sum())
        r1, r2 = np.sqrt(rng.random(tries)), rng.random(tries)
        w = np.stack([1 - r1, r1 * (1 - r2), r1 * r2], 1)
        texel = np.mod((uv[tris[pick]] * w[..., None]).sum(1), 1.0)
        x, y = (texel[:, 0] * (size - 1)).astype(int), (texel[:, 1] * (size - 1)).astype(int)
        on = np.flatnonzero(leafy[y, x])
        covered = area.sum() * len(on) / tries
        count = 26000
        on = on[:count]
        centre = (corner[pick[on]] * w[on][..., None]).sum(1)
        colour = image[y[on], x[on], :3] ** 2.2
        flat = cross[pick[on]] / np.maximum(np.linalg.norm(cross[pick[on]], axis=1, keepdims=True), 1e-9)
        # Each leaf lies near its card, tipped so the crown has no visible planes.
        flat += rng.normal(0, 0.55, flat.shape)
        flat /= np.linalg.norm(flat, axis=1, keepdims=True)
        along = np.cross(flat, rng.normal(0, 1, flat.shape))
        along /= np.maximum(np.linalg.norm(along, axis=1, keepdims=True), 1e-9)
        across = np.cross(flat, along)
        half = np.sqrt(covered * 1.15 / count / 1.24)  # a diamond of half length h, half width 0.62 h, covers 1.24 h^2
        half = min(half, 0.2) * rng.uniform(0.75, 1.25, (len(on), 1))
        lo, hi = np.percentile(centre, 2, 0), np.percentile(centre, 98, 0)
        middle, radius = (lo + hi) / 2, (hi - lo) / 2
        outward = (centre - middle) / radius ** 2
        outward /= np.maximum(np.linalg.norm(outward, axis=1, keepdims=True), 1e-9)
        height = (centre[:, 1] - middle[1]) / radius[1]
        reach = np.linalg.norm((centre - middle) / radius, axis=1)
        pale = reach * 0.6 + height * 0.4 + rng.uniform(-0.35, 0.35, len(on)) > 0.6
        records = diamonds(centre, along * half, across * half * 0.62, outward)
        levels = []
        for level, total in enumerate((count, 6000, 1400)):
            parts = []
            for bright in (False, True):
                pool = np.flatnonzero(pale == bright)
                tone = colour[pool].mean(0) * ((1.5, 1.4, 0.95) if bright else (1.05, 1.1, 1.0))
                # Groups small enough that each mesh stays within 16 bit index counts.
                for group in np.array_split(pool, 2):
                    share = max(1, round(total * len(group) / len(on)))
                    parts.append((LEAF, tuple(tone), share, [r[group] for r in records] if level == 0 else None))
            p, n, _, t = barks[level]
            parts.append((TRUNK, (0.11, 0.09, 0.07), (p - foot(p)) * scale, n, t))
            levels.append(parts)
        write(os.path.join(out, f"oak{variant}.kmesh"), levels)
        print("oak", variant, "leaf half %.3f" % half.mean(), "covered %.0f m2" % covered, "height %.1f" % centre[:, 1].max(),
              "bark tris", [len(b[3]) for b in barks])


if __name__ == "__main__":
    recipe, models, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    if recipe == "oak":
        oak(models, out)
    elif recipe == "bench":
        bench(models, out)
    elif recipe == "shrubs":
        foliage(models, out, "shrub_02", ["shrub_02_a", "shrub_02_b", "shrub_02_c", "shrub_02_d"], "shrub", [26000, 6000, 1500])
