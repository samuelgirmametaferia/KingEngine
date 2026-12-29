#!/usr/bin/env python3
"""Grows the court's big trees and writes them as .kmesh files.

A crown is a heap of overlapping clumps. Branches grow into it by space colonisation:
points scattered through the clumps pull on the nearest limb until something reaches
them. Every limb end then carries small twigs of leaves cut from oak_leaves.png.

Usage: grow_tree.py OUT_DIR
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from convert_model import CARD, TRUNK, bark_extra, write  # noqa: E402

# Twigs in the leaf picture (thousandths): box, and where the stem leaves it (0 bottom, 1 top).
TWIGS = [((712, 688, 975, 990), 0), ((38, 712, 262, 975), 1), ((322, 728, 492, 945), 1), ((82, 446, 268, 692), 0),
         ((560, 420, 700, 582), 1), ((806, 224, 996, 408), 0), ((330, 474, 540, 712), 0), ((690, 420, 975, 618), 1)]

# name, height, trunk to first limbs, crown radius, clumps, how upright the crown is, trunk radius
SHAPES = [("elm0", 25.0, 6.4, 7.6, 34, 1.0, 0.46), ("elm1", 23.5, 5.8, 8.4, 36, 0.9, 0.50),
          ("elm2", 26.5, 7.0, 7.0, 32, 1.1, 0.44), ("elm3", 21.5, 5.2, 7.2, 30, 0.95, 0.40),
          ("young0", 8.0, 3.3, 3.3, 13, 0.8, 0.12)]


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def clumps_of(height, clear, radius, count, rng):
    """Centres and radii of the masses of leaf, mostly near the outside of an egg."""
    middle, tall = (height + clear) / 2, (height - clear) / 2
    out = []
    for i in range(count):
        u = (i + 0.5) / count
        y = 1 - 2 * u
        a = 2.399963 * i + rng.normal(0, 0.25)
        ring = np.sqrt(max(1 - y * y, 0))
        belly = 1.0 + 0.18 * (y < 0.2)
        r = rng.uniform(0.66, 0.82)
        size = radius * rng.uniform(0.26, 0.40)
        out.append((np.array([np.cos(a) * ring * radius * r * belly, middle + y * tall * 0.84, np.sin(a) * ring * radius * r * belly]), size))
    out.append((np.array([0, middle, 0]), radius * 0.45))
    return out


def grow(height, clear, clumps, rng):
    """Limb skeleton: positions and the parent of each point."""
    points = np.concatenate([c + unit(rng.normal(size=(130, 3))) * s * rng.random((130, 1)) ** 0.4 for c, s in clumps])
    step = 0.42
    nodes, parent = [np.zeros(3)], [-1]
    lean = rng.normal(0, 0.02, 2)
    while nodes[-1][1] < clear + 0.25 * (height - clear):
        d = unit(np.array([lean[0] + rng.normal(0, 0.05), 1.0, lean[1] + rng.normal(0, 0.05)]))
        nodes.append(nodes[-1] + d * step)
        parent.append(len(nodes) - 2)
    start = int(clear / step)
    for _ in range(90):
        at = np.array(nodes)
        best, owner = np.full(len(points), np.inf), np.zeros(len(points), int)
        for i in range(start, len(at), 4096):
            d = np.linalg.norm(points[:, None] - at[None, i:i + 4096], axis=2)
            j = d.argmin(1)
            v = d[np.arange(len(points)), j]
            better = v < best
            best[better], owner[better] = v[better], j[better] + i
        near = best < 5.5
        pull = np.zeros_like(at)
        np.add.at(pull, owner[near], unit(points[near] - at[owner[near]]))
        grown = 0
        for i in np.unique(owner[near]):
            back = at[i] - at[parent[i]] if parent[i] >= 0 else np.array([0, 1, 0])
            d = unit(unit(pull[i]) + 0.55 * unit(back) + rng.normal(0, 0.16, 3) + np.array([0, 0.05, 0]))
            new = at[i] + d * step
            if np.linalg.norm(at - new, axis=1).min() < step * 0.5:
                continue
            nodes.append(new)
            parent.append(int(i))
            grown += 1
        points = points[best > 0.75]
        if not grown or not len(points):
            break
    return np.array(nodes), np.array(parent)


def thickness(parent, trunk):
    """Every limb is as thick as what it carries."""
    power, tip = 2.35, 0.012
    load = np.zeros(len(parent))
    children = np.bincount(parent[parent >= 0], minlength=len(parent))
    load[children == 0] = tip ** power
    for i in range(len(parent) - 1, 0, -1):
        load[parent[i]] += load[i]
    r = load ** (1 / power)
    return r * trunk / r[0], children


def limbs(nodes, parent, radius, children, least, sides, rng, skip=1):
    """Tubes along the skeleton, one per run from a fork to its end."""
    kids = [[] for _ in parent]
    for i, p in enumerate(parent):
        if p >= 0:
            kids[p].append(i)
    pos, nrm, uv, tris, first = [], [], [], [], 0
    starts = [(0, None)]
    while starts:
        i, stem = starts.pop()
        run = [stem, i] if stem is not None else [i]
        while kids[i]:
            order = sorted(kids[i], key=lambda k: -radius[k])
            for k in order[1:]:
                if radius[k] >= least:
                    starts.append((k, i))
            if radius[order[0]] < least:
                break
            i = order[0]
            run.append(i)
        if len(run) < 2:
            continue
        if skip > 1 and len(run) > 3:
            run = run[:-1:skip] + [run[-1]]
        path = nodes[run].copy()
        r = radius[run].copy()
        if stem is not None:
            r[0] = min(r[0], r[1] * 1.25)  # a side limb starts inside its parent
        n = sides if r[0] > 0.09 else max(sides // 2, 3)
        if stem is None:
            # Roots flare where the trunk meets the lawn.
            for k, y in enumerate(path[:, 1]):
                r[k] *= 1 + 0.75 * np.exp(-y / 0.45)
            path[0, 1] = -0.15
        along = np.gradient(path, axis=0)
        along = unit(along)
        side = unit(np.cross(along[0], [0.31, 0.2, 0.93]))
        length = 0.0
        around = max(1, round(2 * np.pi * r[0] / 1.1))
        for k in range(len(path)):
            side = unit(side - along[k] * (side @ along[k]))
            other = np.cross(along[k], side)
            if k:
                length += np.linalg.norm(path[k] - path[k - 1])
            for j in range(n + 1):
                a = 2 * np.pi * j / n
                d = side * np.cos(a) + other * np.sin(a)
                lump = 1.0 + (0.10 * np.sin(3 * a + 1.3) + 0.07 * np.sin(5 * a)) * (stem is None) * np.exp(-length / 2.5)
                pos.append(path[k] + d * r[k] * lump)
                nrm.append(d)
                uv.append((j / n * around, length / 1.1))
            if k:
                for j in range(n):
                    a, b = first + (k - 1) * (n + 1) + j, first + k * (n + 1) + j
                    tris += [(a, b, a + 1), (a + 1, b, b + 1)]
        first += len(path) * (n + 1)
    return np.array(pos), np.array(nrm), np.array(tris), np.array(uv)


def leaves(nodes, parent, radius, clumps, count, size, rng, bent=True):
    """Twigs on the thin limbs: a bent pair of quads each, or one flat quad."""
    thin = np.flatnonzero((radius < 0.045) & (parent >= 0))
    centres, sizes = np.array([c for c, _ in clumps]), np.array([s for _, s in clumps])
    # The outside of the crown carries most of the leaf.
    middle = nodes[thin].mean(0)
    spread = np.abs(nodes[thin] - middle).max(0)
    out = np.linalg.norm((nodes[thin] - middle) / spread, axis=1)
    chance = 0.25 + out ** 2
    pick = np.sort(rng.choice(thin, count, p=chance / chance.sum()))  # neighbours together: smaller files
    root = nodes[pick] + (nodes[parent[pick]] - nodes[pick]) * rng.random((count, 1))
    limb = unit(nodes[pick] - nodes[parent[pick]])
    k = np.linalg.norm(root[:, None] - centres[None], axis=2) / sizes[None]
    own = k.argmin(1)
    away = unit(root - centres[own])
    grow_to = unit(limb * 0.5 + away * 0.8 + rng.normal(0, 0.55, (count, 3)) + np.array([0, 0.05, 0]))
    face = unit(away * 0.7 + rng.normal(0, 0.75, (count, 3)) + np.array([0, 0.75, 0]))
    across = unit(np.cross(grow_to, face))
    face = np.cross(across, grow_to)
    # Light falls off into the crown and under each clump.
    depth = np.clip(np.linalg.norm((root - middle) / spread, axis=1), 0, 1.15)
    under = np.clip((root - centres[own])[:, 1] / sizes[own], -1, 1)
    light = np.clip(0.30 + 0.52 * depth ** 1.5 + 0.16 * under, 0.2, 1.05) * rng.uniform(0.85, 1.15, count)
    hue = rng.random(count) ** 1.5 * 0.86
    pos, nrm, tris, card, first = [], [], [], [], 0
    soft = unit(away * 0.9 + unit(root - middle) * 0.6 + np.array([0, 0.35, 0]))
    for i in range(count):
        (x0, y0, x1, y1), top = TWIGS[rng.integers(len(TWIGS))]
        long = size * rng.uniform(0.75, 1.25) * (y1 - y0) / 250.0
        wide = long * (x1 - x0) / (y1 - y0) / 2 * rng.choice([-1, 1])
        droop = face[i] * long * rng.uniform(-0.05, 0.16)
        for row, v in enumerate((0.0, 0.5, 1.0) if bent else (0.0, 1.0)):
            at = root[i] + grow_to[i] * long * v - droop * 4 * (v - 0.5) ** 2 - np.array([0, 0.10, 0]) * long * v * v
            for s in (-1, 1):
                pos.append(at + across[i] * wide * s)
                nrm.append(unit(soft[i] + 0.35 * face[i] + across[i] * s * 0.15 * np.sign(wide)))
                t = v if top else 1 - v
                card.append(((x0 + (x1 - x0) * (0.5 + 0.5 * s)) / 1000, (y0 + (y1 - y0) * t) / 1000, light[i] / 2, hue[i]))
        for row in ((0, 2) if bent else (0,)):
            a = first + row
            tris += [(a, a + 1, a + 2), (a + 2, a + 1, a + 3)]
        first += 6 if bent else 4
    return np.array(pos), np.array(nrm), np.array(tris), np.array(card)


def main(out):
    for number, (name, height, clear, radius, count, _, trunk) in enumerate(SHAPES):
        rng = np.random.default_rng(1200 + number)
        clumps = clumps_of(height, clear, radius, count, rng)
        nodes, parent = grow(height, clear, clumps, rng)
        thick, children = thickness(parent, trunk)
        levels = []
        #        cards  metres  thinnest limb, sides, every nth ring
        plan = ((15000, 0.74, 0.013, 10, 1), (7000, 1.06, 0.030, 6, 2), (2400, 1.80, 0.07, 5, 4))
        if name.startswith("young"):  # small and airy
            plan = ((2600, 0.52, 0.010, 8, 1), (900, 0.85, 0.014, 5, 2), (420, 1.25, 0.03, 4, 4))
        for cards, size, least, sides, skip in plan:
            lp, ln, lt, lc = leaves(nodes, parent, thick, clumps, cards, size, np.random.default_rng(5 + number), sides == 10)
            wp, wn, wt, wu = limbs(nodes, parent, thick, children, least, sides, rng, skip)
            levels.append([(CARD, (1.0, 1.0, 1.0), lp, ln, lt, lc), (TRUNK, (0.11, 0.09, 0.07), wp, wn, wt, bark_extra(wu))])
        write(os.path.join(out, name + ".kmesh"), levels)
        print(name, len(nodes), "limb points,", [(len(l[0][4]), len(l[1][4])) for l in levels], "triangles")


if __name__ == "__main__":
    main(sys.argv[1])
