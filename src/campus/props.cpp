#include "props.h"

#include <cmath>

namespace king::campus
{
using namespace shading;

namespace
{
constexpr float kTau = 6.2831853f;

struct Species
{
    float trunk, radius;            // bole height and base radius
    int limbs;
    float reach, rise;              // main limb length and how steeply it climbs
    V3 crown;                       // half extents of the canopy
    float centre;                   // canopy centre height
    float leaf, cluster;            // leaf half length, cluster radius
    int fill;                       // extra clusters inside the crown
};

const Species kSpecies[kTreeKinds] = {
    { 3.6f, 0.30f, 7, 3.6f, 0.75f, V3(4.3f, 3.4f, 4.3f), 7.3f, 0.082f, 0.74f, 60 }, // plane: broad and open
    { 2.8f, 0.34f, 8, 3.2f, 0.55f, V3(4.0f, 3.0f, 4.0f), 6.0f, 0.078f, 0.82f, 66 }, // oak: low and dense
    { 3.0f, 0.24f, 9, 2.4f, 1.10f, V3(2.9f, 4.1f, 2.9f), 7.1f, 0.072f, 0.68f, 60 }, // linden: upright oval
    { 4.2f, 0.17f, 6, 1.9f, 1.35f, V3(2.2f, 3.3f, 2.2f), 7.2f, 0.062f, 0.54f, 42 }, // birch: slight
};

V3 RandomUnit(Rng& r)
{
    V3 o;
    do o = V3(r.R(-1, 1), r.R(-1, 1), r.R(-1, 1));
    while (dot(o, o) > 1.0f || dot(o, o) < 0.04f);
    return normalize(o);
}

// A tapered limb that sweeps from a to b, lifting toward its end.
void Limb(MeshData* wood, V3 a, V3 b, float r0, float r1, float lift, int segments, int sides, Rng& r, std::vector<V3>* along)
{
    std::vector<V3> pts;
    std::vector<float> radii;
    const float length_ = length(b - a);
    const V3 bow(0, lift * length_, 0);
    const V3 wobble = RandomUnit(r) * (0.06f * length_);
    for (int i = 0; i <= segments; ++i)
    {
        const float t = (float)i / (float)segments, s = t * (1.0f - t);
        pts.push_back(lerp(a, b, t) + bow * (s * 1.6f) + wobble * (s * 4.0f));
        radii.push_back(lerp(r0, r1, t));
    }
    if (wood) wood->Tube(pts, radii, sides);
    if (along) *along = pts;
}

// A small leaf folded along its midrib: two triangles, seen from both sides.
void FoldedLeaf(MeshData& m, V3 c, V3 along, V3 across, V3 n)
{
    V3 face = normalize(cross(across, along));
    if (dot(face, n) < 0) face = face * -1.0f;
    const V3 lift = face * (length(across) * 0.45f);
    const uint32_t i = m.Vert(c - along, n);
    m.Vert(c - across + lift, n);
    m.Vert(c + along, n);
    m.Vert(c + across + lift, n);
    for (uint32_t k : { 0u, 1u, 2u, 0u, 2u, 3u }) m.idx.push_back(i + k);
    for (uint32_t k : { 0u, 2u, 1u, 0u, 3u, 2u }) m.idx.push_back(i + k);
}
} // namespace

TreeMesh MakeTree(int kind, uint32_t seed, int level, bool low)
{
    const Species& sp = kSpecies[kind];
    Rng r{ seed * 2654435761u + 12345u };
    TreeMesh out;
    MeshData& wood = out.wood;

    // Bole with a flared foot.
    const V3 top(r.R(-0.15f, 0.15f), sp.trunk, r.R(-0.15f, 0.15f));
    const int trunkSides = level == 0 ? 16 : level == 1 ? 9 : 6;
    wood.Tube({ V3(0, -0.1f, 0), V3(0, 0.12f, 0), V3(0, 0.45f, 0), V3(top.x * 0.4f, sp.trunk * 0.55f, top.z * 0.4f), top },
              { sp.radius * 1.75f, sp.radius * 1.28f, sp.radius, sp.radius * 0.84f, sp.radius * 0.76f }, trunkSides);
    // The leader carries on up through the crown.
    std::vector<V3> leader;
    const V3 peak(r.R(-0.4f, 0.4f), sp.centre + sp.crown.y * 0.55f, r.R(-0.4f, 0.4f));
    Limb(&wood, top, peak, sp.radius * 0.76f, 0.025f, 0.02f, 5, level == 0 ? 10 : 5, r, &leader);

    std::vector<V3> clusters{ peak };
    for (int i = 0; i < sp.limbs; ++i)
    {
        const float a = kTau * ((float)i + r.R(-0.3f, 0.3f)) / (float)sp.limbs;
        const float h = (float)(i % 3) / 3.0f;
        const V3 from = lerp(top, peak, h * 0.55f) - V3(0, r.R(0.0f, 0.5f), 0);
        const V3 dir = normalize(V3(std::cos(a), sp.rise * r.R(0.6f, 1.4f) + h * 0.5f, std::sin(a)));
        const V3 to = from + dir * (sp.reach * r.R(0.8f, 1.15f));
        std::vector<V3> spine;
        const float thick = sp.radius * (0.52f - 0.15f * h);
        Limb(&wood, from, to, thick, thick * 0.22f, 0.10f, level == 0 ? 6 : 3, level == 0 ? 9 : level == 1 ? 5 : 4, r, &spine);
        clusters.push_back(to);
        const int forks = 4;
        for (int k = 0; k < forks; ++k)
        {
            const size_t at = 1 + (size_t)((float)k / (float)forks * (float)(spine.size() - 2));
            const V3 p = spine[min(at, spine.size() - 1)];
            V3 side = normalize(cross(dir, V3(0, 1, 0)));
            if (k % 2) side = side * -1.0f;
            const V3 q = p + normalize(side + dir * 0.6f + V3(0, r.R(0.0f, 0.7f), 0)) * (sp.reach * r.R(0.28f, 0.52f));
            MeshData* twigs = level < 2 ? &wood : nullptr;
            std::vector<V3> branch;
            Limb(twigs, p, q, thick * 0.42f, 0.018f, 0.12f, level == 0 ? 4 : 2, level == 0 ? 6 : 3, r, &branch);
            clusters.push_back(q);
            // Twigs that only show from close by.
            for (int t = 0; t < 2; ++t)
            {
                const V3 tip = q + normalize(RandomUnit(r) + V3(0, 0.5f, 0)) * r.R(0.45f, 0.95f);
                Limb(level == 0 && !low ? &wood : nullptr, branch[branch.size() / 2], tip, 0.028f, 0.008f, 0.1f, 2, 3, r, nullptr);
                if (t == 0) clusters.push_back(tip);
            }
        }
    }
    const V3 centre(0, sp.centre, 0);
    for (int i = 0; i < sp.fill; ++i)
    {
        const V3 o = RandomUnit(r) * std::sqrt(r.R(0.3f, 1.0f));
        clusters.push_back(centre + V3(o.x * sp.crown.x, o.y * sp.crown.y, o.z * sp.crown.z));
    }

    // Leaves: the same clusters at every level, with fewer and larger leaves further off.
    const int per = level == 0 ? (low ? 34 : 112) : level == 1 ? (low ? 12 : 30) : 7;
    const float size = sp.leaf * (level == 0 ? (low ? 1.75f : 1.0f) : level == 1 ? (low ? 2.9f : 1.85f) : 3.6f);
    Rng leaf{ seed * 977u + 5u };
    for (V3 c : clusters)
    {
        // No stray tufts: anything well outside the crown is drawn back into it.
        const V3 q((c.x - centre.x) / sp.crown.x, (c.y - centre.y) / sp.crown.y, (c.z - centre.z) / sp.crown.z);
        if (length(q) > 1.05f) c = centre + (c - centre) * (1.05f / length(q));
        c.y = max(c.y, sp.trunk + 1.1f); // nobody walks into the foliage
        const float cr = sp.cluster * leaf.R(0.72f, 1.2f);
        // Outer and upper clusters are mostly the paler new growth.
        const V3 rel((c.x - centre.x) / sp.crown.x, (c.y - centre.y) / sp.crown.y, (c.z - centre.z) / sp.crown.z);
        MeshData& into = length(rel) * 0.6f + rel.y * 0.4f + leaf.R(-0.35f, 0.35f) > 0.62f ? out.tips : out.leaves;
        for (int i = 0; i < per; ++i)
        {
            const V3 o = RandomUnit(leaf) * std::sqrt(leaf.R(0.03f, 1.0f));
            const V3 p = c + V3(o.x, o.y * 0.7f, o.z) * cr;
            // Normals point out from the crown, so it shades as one soft volume.
            const V3 d = p - centre;
            const V3 outward = normalize(V3(d.x / (sp.crown.x * sp.crown.x), d.y / (sp.crown.y * sp.crown.y), d.z / (sp.crown.z * sp.crown.z)));
            const V3 n = normalize(outward + o * 0.3f + V3(0, 0.25f, 0));
            const V3 along = normalize(V3(leaf.R(-1, 1), leaf.R(-0.9f, 0.4f), leaf.R(-1, 1)));
            const V3 across = normalize(cross(along, normalize(n + RandomUnit(leaf) * 1.1f)));
            const float s = size * leaf.R(0.72f, 1.28f);
            FoldedLeaf(into, p, along * s, across * (s * 0.6f), n);
        }
    }
    return out;
}

// Cast iron post with a moulded base and a glazed lantern, 4.2 m to the finial.
void MakeLamp(MeshData& iron, MeshData& glass, int level)
{
    const int segs = level == 0 ? 32 : level == 1 ? 14 : 8;
    const V3 o(0, 0, 0);
    iron.SmoothLathe(o, { { 0.24f, 0.0f }, { 0.24f, 0.07f }, { 0.20f, 0.10f }, { 0.19f, 0.34f }, { 0.215f, 0.38f }, { 0.19f, 0.43f }, { 0.12f, 0.50f }, { 0.10f, 0.72f },
                          { 0.125f, 0.76f }, { 0.095f, 0.82f } }, segs);
    iron.SmoothLathe(o, { { 0.085f, 0.82f }, { 0.052f, 3.02f } }, segs, level == 0 ? 12 : 0, 0.006f);
    iron.SmoothLathe(o, { { 0.052f, 3.02f }, { 0.085f, 3.06f }, { 0.052f, 3.11f }, { 0.05f, 3.26f }, { 0.11f, 3.34f }, { 0.07f, 3.40f }, { 0.15f, 3.46f }, { 0.16f, 3.50f }, { 0.10f, 3.52f } }, segs);
    glass.SmoothLathe(o, { { 0.10f, 3.52f }, { 0.155f, 3.60f }, { 0.20f, 3.74f }, { 0.205f, 3.82f }, { 0.175f, 3.92f }, { 0.13f, 3.97f } }, segs);
    iron.SmoothLathe(o, { { 0.19f, 3.95f }, { 0.235f, 3.98f }, { 0.22f, 4.00f }, { 0.14f, 4.07f }, { 0.07f, 4.11f }, { 0.04f, 4.12f }, { 0.055f, 4.17f }, { 0.03f, 4.21f }, { 0.0f, 4.27f } }, segs);
    if (level == 2) return;
    for (int i = 0; i < 4; ++i) // ribs of the lantern cage
    {
        const float a = kTau * ((float)i + 0.5f) / 4.0f;
        const V3 d(std::cos(a), 0, std::sin(a));
        iron.Tube({ d * 0.14f + V3(0, 3.50f, 0), d * 0.215f + V3(0, 3.72f, 0), d * 0.22f + V3(0, 3.84f, 0), d * 0.20f + V3(0, 3.97f, 0) }, { 0.013f, 0.011f, 0.011f, 0.012f }, level == 0 ? 8 : 4);
    }
    if (level != 0) return;
    for (int s = -1; s <= 1; s += 2) // scroll brackets under the lantern
    {
        std::vector<V3> pts;
        std::vector<float> radii;
        for (int i = 0; i <= 20; ++i)
        {
            const float t = (float)i / 20.0f, a = t * 4.6f, k = 0.12f * (1.0f - 0.6f * t);
            pts.push_back(V3((float)s * (0.06f + 0.12f - std::cos(a) * k), 3.18f + std::sin(a) * k, 0));
            radii.push_back(0.012f * (1.0f - 0.4f * t));
        }
        iron.Tube(pts, radii, 6);
    }
}

// A park bench: slatted wood on curved iron ends. 1.8 m long, seat 45 cm high, faces -Z.
void MakeBench(MeshData& wood, MeshData& iron, int level)
{
    const float half = 0.9f;
    // A rounded slat from its cross section.
    auto slat = [&](float y, float z, float depth, float thick, float tilt) {
        const float c = std::cos(tilt), s = std::sin(tilt), b = level == 0 ? min(thick, depth) * 0.3f : 0.0f;
        std::vector<P2> loop;
        const float d = depth * 0.5f, t = thick * 0.5f;
        if (level == 0)
            loop = { { -d, -t + b }, { -d + b, -t }, { d - b, -t }, { d, -t + b }, { d, t - b }, { d - b, t }, { -d + b, t }, { -d, t - b } };
        else
            loop = { { -d, -t }, { d, -t }, { d, t }, { -d, t } };
        auto at = [&](float x, const P2& p) { return V3(x, y + p.a * s + p.b * c, z + p.a * c - p.b * s); };
        const size_t n = loop.size();
        for (size_t i = 0; i < n; ++i)
        {
            const P2 p = loop[i], q = loop[(i + 1) % n];
            const P2 m = { (p.a + q.a) * 0.5f, (p.b + q.b) * 0.5f };
            const float l = std::sqrt(m.a * m.a / (d * d * d * d) + m.b * m.b / (t * t * t * t));
            const float nz = m.a / (d * d) / l, ny = m.b / (t * t) / l;
            wood.Quad(at(-half, p), at(half, p), at(half, q), at(-half, q), V3(0, nz * s + ny * c, nz * c - ny * s));
        }
        for (int end = -1; end <= 1; end += 2)
            for (size_t i = 1; i + 1 < n; ++i)
            {
                const V3 normal((float)end, 0, 0);
                const uint32_t k = wood.Vert(at((float)end * half, loop[0]), normal);
                wood.Vert(at((float)end * half, loop[i]), normal);
                wood.Vert(at((float)end * half, loop[i + 1]), normal);
                wood.Tri(k, k + 1, k + 2);
            }
    };
    if (level == 2)
    {
        slat(0.44f, 0.0f, 0.46f, 0.045f, 0.0f);
        slat(0.72f, 0.27f, 0.30f, 0.04f, 1.38f);
    }
    else
    {
        for (int i = 0; i < 5; ++i) slat(0.445f - (i == 0 ? 0.012f : 0.0f), -0.20f + 0.098f * (float)i, 0.078f, 0.032f, i == 0 ? -0.25f : 0.0f);
        for (int i = 0; i < 4; ++i)
        {
            const float t = (float)i / 3.0f;
            slat(0.58f + 0.103f * (float)i, 0.262f + 0.075f * t * t + 0.02f * t, 0.078f, 0.028f, 1.36f - 0.12f * t);
        }
    }
    const int sides = level == 0 ? 10 : level == 1 ? 6 : 4;
    for (float x : { -0.80f, 0.80f })
    {
        // Back leg continuing into the back support, then the front leg curling into the arm.
        iron.Tube({ { x, 0, 0.40f }, { x, 0.20f, 0.30f }, { x, 0.42f, 0.24f }, { x, 0.60f, 0.29f }, { x, 0.78f, 0.34f }, { x, 0.93f, 0.40f } },
                  { 0.030f, 0.027f, 0.030f, 0.026f, 0.023f, 0.020f }, sides);
        iron.Tube({ { x, 0, -0.30f }, { x, 0.12f, -0.23f }, { x, 0.30f, -0.21f }, { x, 0.42f, -0.25f }, { x, 0.55f, -0.28f }, { x, 0.63f, -0.24f }, { x, 0.66f, -0.12f }, { x, 0.66f, 0.10f }, { x, 0.67f, 0.30f } },
                  { 0.030f, 0.027f, 0.025f, 0.028f, 0.024f, 0.026f, 0.028f, 0.026f, 0.022f }, sides);
        iron.Tube({ { x, 0.405f, -0.24f }, { x, 0.405f, 0.27f } }, { 0.022f, 0.022f }, sides);
        if (level == 0)
        {
            std::vector<V3> pts;
            std::vector<float> radii;
            for (int i = 0; i <= 24; ++i) // scroll under the seat
            {
                const float t = (float)i / 24.0f, a = t * 7.5f, k = 0.15f * (1.0f - 0.72f * t);
                pts.push_back(V3(x, 0.235f + std::sin(a) * k * 0.9f, 0.03f + std::cos(a) * k));
                radii.push_back(0.016f * (1.0f - 0.45f * t));
            }
            iron.Tube(pts, radii, 6);
        }
    }
}

// Granite-bowl urn on a square plinth, about 1.3 m.
void MakeUrn(MeshData& m, V3 base)
{
    m.Box(base + V3(-0.42f, 0, -0.42f), base + V3(0.42f, 0.16f, 0.42f), 63 & ~8);
    m.SmoothLathe(base, { { 0.34f, 0.16f }, { 0.36f, 0.21f }, { 0.30f, 0.26f }, { 0.17f, 0.34f }, { 0.15f, 0.44f }, { 0.22f, 0.50f }, { 0.20f, 0.54f } }, 48);
    m.SmoothLathe(base, { { 0.20f, 0.54f }, { 0.34f, 0.58f }, { 0.52f, 0.72f }, { 0.60f, 0.88f }, { 0.60f, 0.98f } }, 96, 24, 0.018f); // gadroons
    m.SmoothLathe(base, { { 0.60f, 0.98f }, { 0.58f, 1.01f }, { 0.56f, 1.08f }, { 0.66f, 1.20f }, { 0.72f, 1.23f }, { 0.73f, 1.27f }, { 0.68f, 1.29f }, { 0.58f, 1.25f }, { 0.50f, 1.16f }, { 0.30f, 1.10f }, { 0.0f, 1.09f } }, 48);
}

// Iron railing 1.05 m high: posts every 2 m, two rails and square balusters.
void MakeRailing(MeshData& m, V3 from, V3 to)
{
    const float l = length(to - from);
    if (l < 0.3f) return;
    const V3 d = (to - from) * (1.0f / l), up(0, 1, 0);
    for (float h : { 0.14f, 0.98f }) m.Tube({ from + up * h, to + up * h }, { 0.022f, 0.022f }, 6);
    m.Tube({ from + up * 1.05f, to + up * 1.05f }, { 0.038f, 0.038f }, 8);
    const int count = (int)(l / 0.16f);
    for (int i = 0; i <= count; ++i)
    {
        const V3 p = from + d * (l * (float)i / (float)(count ? count : 1));
        const bool post = i % 12 == 0;
        if (post)
        {
            m.Tube({ p, p + up * 1.08f }, { 0.035f, 0.035f }, 8);
            m.SmoothLathe(p, { { 0.04f, 1.08f }, { 0.06f, 1.12f }, { 0.04f, 1.17f }, { 0.0f, 1.19f } }, 10);
        }
        else
            m.Tube({ p + up * 0.14f, p + up * 0.98f }, { 0.011f, 0.011f }, 4);
    }
}

} // namespace king::campus
