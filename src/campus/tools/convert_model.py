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
    """levels: lists of parts (slot, colour, positions, normals, triangles), and for leaf
    cards a sixth entry: texture u and v, light and hue of each vertex, all 0 to 1."""
    with open(path, "wb") as f:
        f.write(b"KMD1" + struct.pack("<I", len(levels)))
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
                f.write(np.round((pos - lo) / size * 65535).astype("<u2").tobytes())
                f.write(np.clip(np.round(nrm * 127), -127, 127).astype("i1").tobytes())
                for values in extra:
                    f.write(np.round(np.clip(values, 0, 1) * 65535).astype("<u2").tobytes())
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


def oak(models, out):
    g = Glb(os.path.join(models, "oak_pack/oak_trees_pack_17var_lods_seasons_gameready.glb"))
    size = 1024
    image = g.rgba(2, size)  # summer leaf sprays
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", f"{size}x{size}",
                    "-i", "-", "-pred", "mixed", os.path.join(out, "oak_leaves.png")],
                   input=np.round(image * 255).astype(np.uint8).tobytes(), check=True)
    scale = 0.8  # about sixteen metres, the height of the court's trees

    def foot(p):
        # The pack sets its trees and detail levels out side by side: centre each on its own foot.
        at = p[p[:, 1] < p[:, 1].min() + 0.6].mean(0)
        at[1] = 0
        return at

    # Per level: the pack's level it comes from, every how many cards, the share repeated, their size.
    plan = ((0, 1, 0.75, 1.08), (1, 1, 0.3, 1.2), (2, 4, 0.0, 2.3))
    for variant, name in enumerate(("Big_oak_tree__001", "Big_oak_tree__002", "Big_oak_tree__003")):
        levels, counts = [], []
        for level, (source, keep, extra, grow) in enumerate(plan):
            bp, bn, _, bt = g.mesh(f"{name}_LOD{source}_Bark")
            lp, _, uv, lt = g.mesh(f"{name}_LOD{source}_Cluster")
            origin = foot(bp)
            leaves = cards((lp - origin) * scale, uv, lt, keep, extra, grow, np.random.default_rng(31 + variant))
            levels.append([(CARD, (1.0, 1.0, 1.0)) + leaves, (TRUNK, (0.11, 0.09, 0.07), (bp - origin) * scale, bn, bt)])
            counts.append((len(leaves[2]), len(bt)))
        write(os.path.join(out, f"oak{variant}.kmesh"), levels)
        print("oak", variant, "(leaf, bark) triangles per level", counts)


if __name__ == "__main__":
    recipe, models, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    if recipe == "oak":
        oak(models, out)
    elif recipe == "bench":
        bench(models, out)
    elif recipe == "shrubs":
        foliage(models, out, "shrub_02", ["shrub_02_a", "shrub_02_b", "shrub_02_c", "shrub_02_d"], "shrub", [26000, 6000, 1500])
