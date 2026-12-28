#include "life.h"

#include "../king/ecs/scene.h"

#include <algorithm>
#include <cmath>

namespace king::campus
{
using namespace shading;

namespace
{
constexpr float kTau = 6.2831853f;

void TwoSided(MeshData& m, V3 a, V3 b, V3 c, V3 n)
{
    const uint32_t i = m.Vert(a, n);
    m.Vert(b, n);
    m.Vert(c, n);
    m.idx.insert(m.idx.end(), { i, i + 1, i + 2, i, i + 2, i + 1 });
}

// A solid with a side outline in (z, y), narrowing from half width w at the foot to top at height y1.
void Extrude(MeshData& m, const std::vector<P2>& side, float w, float taper, float y0, float y1)
{
    auto at = [&](const P2& p, float s) {
        const float t = clamp((p.b - y0) / max(y1 - y0, 0.01f), 0.0f, 1.0f);
        return V3(s * (w - taper * t), p.b, p.a);
    };
    V3 centre(0, 0, 0);
    for (const P2& p : side) centre = centre + V3(0, p.b, p.a) * (1.0f / (float)side.size());
    for (size_t i = 0; i < side.size(); ++i)
    {
        const P2 p = side[i], q = side[(i + 1) % side.size()];
        V3 n = normalize(V3(0, q.a - p.a, p.b - q.b));
        if (dot(n, V3(0, (p.b + q.b) * 0.5f, (p.a + q.a) * 0.5f) - centre) < 0) n = n * -1.0f;
        m.Quad(at(p, -1), at(p, 1), at(q, 1), at(q, -1), n);
        for (float s : { -1.0f, 1.0f })
        {
            const uint32_t k = m.Vert(V3(s * (w - taper * 0.5f), centre.y, centre.z), { s, 0, 0 });
            m.Vert(at(p, s), { s, 0, 0 });
            m.Vert(at(q, s), { s, 0, 0 });
            m.Tri(k, k + 1, k + 2);
        }
    }
}

V3 Along(const Campus::Route& route, float s)
{
    s = clamp(s, 0.0f, route.length.back());
    const size_t i = std::max<size_t>(1, (size_t)(std::lower_bound(route.length.begin(), route.length.end(), s) - route.length.begin()));
    const float seg = max(route.length[i] - route.length[i - 1], 1e-4f);
    const V3 a(route.points[i - 1].x, 0, route.points[i - 1].z), b(route.points[i].x, 0, route.points[i].z);
    return lerp(a, b, (s - route.length[i - 1]) / seg);
}

float Wrap(double v, double length)
{
    const double w = std::fmod(v, length);
    return (float)(w < 0 ? w + length : w);
}
// Proportions of a body style, in metres. The car faces +Z.
struct CarShape
{
    float half, width, wheel, front, rear;   // half length, half width, wheel radius, axles
    float screen, roofFront, roofRear, tail; // foot and top of the windscreen, top and foot of the back window
    float bonnet, sill, deck, roof;          // heights: nose, under the windscreen, under the back window, roof
    float pillar;                            // middle pillar
};

constexpr CarShape kCarShapes[kCarStyles] = {
    { 2.36f, 0.91f, 0.33f, 1.45f, -1.40f, 1.00f, 0.15f, -0.90f, -1.68f, 0.76f, 0.98f, 1.05f, 1.45f, -0.30f }, // saloon
    { 2.12f, 0.89f, 0.32f, 1.30f, -1.30f, 0.90f, 0.12f, -1.42f, -2.02f, 0.76f, 0.99f, 1.04f, 1.50f, -0.35f }, // hatchback
    { 2.32f, 0.96f, 0.37f, 1.45f, -1.40f, 1.00f, 0.40f, -1.90f, -2.24f, 0.92f, 1.13f, 1.19f, 1.77f, -0.42f }, // sport utility
    { 2.50f, 0.99f, 0.36f, 1.65f, -1.55f, 1.85f, 1.25f, -2.34f, -2.46f, 0.96f, 1.20f, 1.26f, 2.12f, 0.45f },  // van
};

// A smooth sheet through rows of points. Normals come from the neighbours and face
// away from `axis` carried along z, so bands meet in a crease only where asked to.
void Loft(MeshData& m, const std::vector<std::vector<V3>>& g, V3 axis, bool followZ = true)
{
    const size_t rows = g.size(), cols = g[0].size();
    const uint32_t base = (uint32_t)m.v.size();
    for (size_t i = 0; i < rows; ++i)
        for (size_t j = 0; j < cols; ++j)
        {
            const V3 du = g[std::min(i + 1, rows - 1)][j] - g[i ? i - 1 : 0][j];
            const V3 dv = g[i][std::min(j + 1, cols - 1)] - g[i][j ? j - 1 : 0];
            const V3 out = g[i][j] - V3(axis.x, axis.y, followZ ? g[i][j].z : axis.z);
            V3 n = cross(du, dv);
            if (dot(n, n) < 1e-10f) n = out;
            if (dot(n, out) < 0) n = n * -1.0f;
            m.Vert(g[i][j], normalize(n));
        }
    for (size_t i = 0; i + 1 < rows; ++i)
        for (size_t j = 0; j + 1 < cols; ++j)
        {
            const uint32_t q = base + (uint32_t)(i * cols + j);
            m.Tri(q, q + 1, q + (uint32_t)cols + 1);
            m.Tri(q, q + (uint32_t)cols + 1, q + (uint32_t)cols);
        }
}

void Disc(MeshData& m, V3 centre, float side, float inner, float outer, int segments)
{
    for (int i = 0; i < segments; ++i)
    {
        const float a = kTau * (float)i / segments, b = kTau * (float)(i + 1) / segments;
        const V3 u(0, std::sin(a), std::cos(a)), w(0, std::sin(b), std::cos(b));
        m.Quad(centre + u * inner, centre + u * outer, centre + w * outer, centre + w * inner, { side, 0, 0 });
    }
}

// Gives every triangle from `first` on an inner face, set just inside so that from
// outside only the outer one is met.
void Line(MeshData& m, size_t first)
{
    for (size_t k = first, end = m.idx.size(); k + 2 < end; k += 3)
    {
        const uint32_t tri[3] = { m.idx[k], m.idx[k + 2], m.idx[k + 1] };
        for (uint32_t i : tri)
        {
            const auto outer = m.v[i];
            m.idx.push_back(m.Vert(outer.p - outer.n * 0.006f, outer.n * -1.0f));
        }
    }
}

void Wheel(CarMeshes& car, float x, float z, float r, int detail)
{
    const float side = x < 0 ? -1.0f : 1.0f;
    const int around = detail == 0 ? 24 : detail == 1 ? 12 : 8;
    const V3 hub(x, r, z);
    // Tyre: (distance from the axle, offset along it), round shouldered.
    const P2 tyre[6] = { { r * 0.68f, -0.11f }, { r - 0.05f, -0.125f }, { r, -0.085f }, { r, 0.085f }, { r - 0.05f, 0.125f }, { r * 0.68f, 0.11f } };
    std::vector<std::vector<V3>> g;
    for (int i = 0; i <= around; ++i)
    {
        const float a = kTau * (float)i / around;
        std::vector<V3> row;
        for (const P2& p : tyre) row.push_back(hub + V3(p.b, std::sin(a) * p.a, std::cos(a) * p.a));
        g.push_back(row);
    }
    // Loft normals face away from a line along z; a tyre's face away from its axle.
    const uint32_t base = (uint32_t)car.dark.v.size();
    Loft(car.dark, g, hub, false);
    for (uint32_t k = base; k < car.dark.v.size(); ++k)
    {
        const V3 d = car.dark.v[k].p - hub;
        const V3 radial = normalize(V3(0, d.y, d.z));
        const float out = clamp(d.x / 0.125f, -1.0f, 1.0f);
        car.dark.v[k].n = normalize(radial * (1.0f - std::fabs(out) * 0.6f) + V3(out, 0, 0));
    }
    const V3 face = hub + V3(side * 0.085f, 0, 0);
    Disc(car.dark, face, side, 0.0f, r * 0.68f, around);
    Disc(car.dark, hub - V3(side * 0.11f, 0, 0), -side, 0.0f, r * 0.68f, around);
    const V3 front = face + V3(side * 0.02f, 0, 0);
    Disc(car.rim, front, side, r * 0.58f, r * 0.69f, around);
    Disc(car.rim, front + V3(side * 0.008f, 0, 0), side, 0.0f, r * 0.19f, detail == 0 ? 12 : 6);
    if (detail == 2) { Disc(car.rim, front, side, 0.0f, r * 0.6f, around); return; }
    for (int i = 0; i < 5; ++i)
    {
        const float a = kTau * (float)i / 5.0f;
        const V3 u(0, std::sin(a), std::cos(a)), w(0, std::cos(a), -std::sin(a));
        car.rim.Quad(front + u * (r * 0.15f) - w * 0.035f, front + u * (r * 0.6f) - w * 0.024f,
                     front + u * (r * 0.6f) + w * 0.024f, front + u * (r * 0.15f) + w * 0.035f, { side, 0, 0 });
    }
}

} // namespace

void MakeCar(CarMeshes& car, int style, int detail)
{
    const CarShape& c = kCarShapes[style];
    const float L = c.half, W = c.width, R = c.wheel, arch = R + 0.07f;

    // Stations along the body, closer together where it curves.
    std::vector<float> at = { -L, -L + 0.05f, -L + 0.16f, L - 0.16f, L - 0.05f, L, c.screen, c.tail };
    const int archSteps = detail == 0 ? 12 : detail == 1 ? 6 : 2;
    for (float axle : { c.front, c.rear })
        for (int i = 0; i <= archSteps; ++i) at.push_back(axle - std::cos(3.14159265f * (float)i / archSteps) * arch);
    for (float z = -L + 0.4f; z < L - 0.3f; z += detail == 0 ? 0.3f : detail == 1 ? 0.6f : 1.4f) at.push_back(z);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](float a, float b) { return b - a < 0.012f; }), at.end());

    auto ramp = [](float z, float z0, float y0, float z1, float y1) { return lerp(y0, y1, saturate((z - z0) / (z1 - z0))); };
    auto top = [&](float z) {
        if (z > L - 0.2f) return ramp(z, L - 0.2f, c.bonnet - 0.03f, L, c.bonnet - 0.2f);
        if (z > c.screen) return ramp(z, c.screen, c.sill, L - 0.2f, c.bonnet - 0.03f);
        if (z > c.tail) return ramp(z, c.tail, c.deck, c.screen, c.sill);
        return ramp(z, -L, c.deck - 0.14f, -L + 0.2f, c.deck);
    };
    auto plan = [&](float z) { // narrows toward nose and tail
        const float t = saturate((std::fabs(z) - (L - 0.75f)) / 0.75f);
        return W * (1.0f - 0.16f * t * t * t);
    };
    auto bottom = [&](float z) {
        float y = z > L - 0.3f ? ramp(z, L - 0.3f, 0.24f, L, 0.38f) : ramp(z, -L, 0.40f, -L + 0.35f, 0.24f);
        for (float axle : { c.front, c.rear })
            if (std::fabs(z - axle) < arch) y = max(y, R + std::sqrt(max(arch * arch - (z - axle) * (z - axle), 0.0f)));
        return y;
    };

    const size_t paintFrom = car.paint.idx.size(), darkFrom = car.dark.idx.size();
    for (float s : { -1.0f, 1.0f })
    {
        std::vector<std::vector<V3>> flank, shoulder, sill;
        for (float z : at)
        {
            const float w = plan(z), y0 = bottom(z), y1 = top(z), mid = max(0.60f, y0 + 0.03f);
            flank.push_back({ { s * w * 0.95f, y0, z }, { s * w * 0.995f, max(y0 + 0.015f, 0.42f), z }, { s * w, mid, z },
                              { s * w * 0.975f, max(y1 - 0.11f, mid + 0.02f), z } });
            shoulder.push_back({ flank.back().back(), { s * w * 0.93f, y1 - 0.025f, z }, { s * w * 0.62f, y1 + 0.015f, z },
                                 { 0, y1 + 0.035f, z } });
            sill.push_back({ flank.back().front(), { s * w * 0.7f, min(y0, 0.30f), z }, { 0, min(y0, 0.30f), z } });
        }
        Loft(car.paint, flank, { 0, 1.1f, 0 }); // seen from high, so the lip over an arch faces down
        Loft(car.paint, shoulder, { 0, 0.3f, 0 });
        Loft(car.dark, sill, { 0, 0.8f, 0 });
        // Close the nose and the tail.
        for (float end : { 0.0f, 1.0f })
        {
            const size_t i = end > 0 ? at.size() - 1 : 0;
            const V3 n(0, 0, end > 0 ? 1.0f : -1.0f), hubline(0, 0.55f, at[i]);
            std::vector<V3> ring(flank[i]);
            ring.insert(ring.end(), shoulder[i].begin() + 1, shoulder[i].end());
            ring.insert(ring.begin(), { sill[i][2], sill[i][1] });
            for (size_t k = 0; k + 1 < ring.size(); ++k)
            {
                const uint32_t a = car.paint.Vert(hubline, n);
                car.paint.Vert(ring[k], n);
                car.paint.Vert(ring[k + 1], n);
                car.paint.Tri(a, a + 1, a + 2);
            }
        }
    }

    // Line the body, so a sight line past a wheel or along a seam never looks through a panel.
    Line(car.paint, paintFrom);
    Line(car.dark, darkFrom);

    // Greenhouse: glass all round under a painted roof, held by thin pillars.
    struct Station { float z, h; };
    const Station house[6] = { { c.screen, top(c.screen) }, { lerp(c.screen, c.roofFront, 0.5f), lerp(c.sill, c.roof, 0.56f) },
                               { c.roofFront, c.roof - 0.02f }, { c.roofRear, c.roof - 0.03f },
                               { lerp(c.roofRear, c.tail, 0.5f), lerp(c.roof, c.deck, 0.44f) }, { c.tail, top(c.tail) } };
    const Station roofMid{ (c.roofFront + c.roofRear) * 0.5f, c.roof + 0.015f };
    auto corner = [&](const Station& a, float s, int k) { // 0 belt, 1 cant rail, 2 roof edge, 3 crown
        const float belt = top(a.z), t = saturate((a.h - belt) / max(c.roof - c.sill, 0.1f));
        const float w = plan(a.z);
        if (k == 0) return V3(s * w * 0.90f, belt, a.z);
        if (k == 1) return V3(s * w * lerp(0.90f, 0.75f, t), max(a.h - 0.07f * t, belt), a.z);
        if (k == 2) return V3(s * w * lerp(0.62f, 0.64f, t), max(a.h - 0.005f, belt + 0.01f), a.z);
        return V3(0, max(a.h + 0.04f * t, belt + 0.035f), a.z);
    };
    for (float s : { -1.0f, 1.0f })
    {
        auto band = [&](MeshData& m, std::initializer_list<Station> list, int k0, int k1) {
            std::vector<std::vector<V3>> g;
            for (const Station& a : list)
            {
                std::vector<V3> row;
                for (int k = k0; k <= k1; ++k) row.push_back(corner(a, s, k));
                g.push_back(row);
            }
            Loft(m, g, { 0, 0.8f, 0 });
        };
        band(car.glass, { house[0], house[1], house[2], roofMid, house[3], house[4], house[5] }, 0, 1);
        band(car.glass, { house[0], house[1], house[2] }, 1, 3);
        band(car.paint, { house[2], roofMid, house[3] }, 1, 3);
        band(car.glass, { house[3], house[4], house[5] }, 1, 3);
        if (detail == 2) continue;
        std::vector<V3> rail;
        for (const Station& a : { house[0], house[1], house[2], roofMid, house[3], house[4], house[5] }) rail.push_back(corner(a, s * 1.005f, 1));
        car.paint.Tube(rail, std::vector<float>(rail.size(), 0.032f), detail == 0 ? 6 : 4);
        const Station middle{ c.pillar, c.roof - 0.02f };
        car.dark.Tube({ corner(middle, s * 1.004f, 0), corner(middle, s * 1.004f, 1) }, { 0.04f, 0.035f }, 4);
        // Door mirror.
        const float y = top(c.screen) + 0.09f, x = s * (W * 0.93f + 0.1f);
        car.paint.Box({ x - 0.085f, y - 0.035f, c.screen - 0.19f }, { x + 0.085f, y + 0.065f, c.screen - 0.1f }, 63);
        car.dark.Box({ min(x, s * W * 0.9f), y - 0.04f, c.screen - 0.17f }, { max(x, s * W * 0.9f), y - 0.01f, c.screen - 0.12f }, 63);
    }

    // Floor and wheel wells, so nothing is seen through the arches.
    car.dark.Box({ -W + 0.25f, 0.26f, -L + 0.3f }, { W - 0.25f, R * 2.0f + 0.05f, L - 0.3f }, 63);
    for (float x : { -1.0f, 1.0f })
        for (float z : { c.front, c.rear }) Wheel(car, x * (W - 0.145f), z, R, detail);

    const float nose = plan(L), back = plan(-L);
    car.dark.Box({ -nose * 0.42f, 0.42f, L - 0.02f }, { nose * 0.42f, c.bonnet - 0.3f, L + 0.012f }, 63);
    car.dark.Box({ -nose * 0.9f, 0.34f, L - 0.06f }, { nose * 0.9f, 0.42f, L + 0.015f }, 63);
    car.dark.Box({ -back * 0.9f, 0.38f, -L - 0.015f }, { back * 0.9f, 0.52f, -L + 0.06f }, 63);
    for (float s : { -1.0f, 1.0f })
    {
        const float x = s * nose * 0.68f, y = c.bonnet - 0.29f;
        car.head.Box({ x - 0.17f, y, L - 0.08f }, { x + 0.17f, y + 0.07f, L + 0.008f }, 63);
        const float tx = s * back * 0.74f, ty = c.deck - 0.33f;
        car.tail.Box({ tx - 0.15f, ty, -L - 0.008f }, { tx + 0.15f, ty + 0.11f, -L + 0.07f }, 63);
    }
    // Plates front and back.
    car.plate.Box({ -0.155f, 0.44f, -L - 0.022f }, { 0.155f, 0.595f, -L - 0.012f }, 63);
    car.plate.Box({ -0.155f, 0.43f, L + 0.01f }, { 0.155f, 0.575f, L + 0.022f }, 63);
}

void MakeBoat(MeshData& hull, MeshData& sail, MeshData& rig)
{
    // A small dinghy, bow toward +Z: a round bilged hull with a side deck and an open cockpit.
    struct Frame { float z, beam, keel, sheer; };
    const Frame frames[8] = { { -2.0f, 0.62f, 0.02f, 0.44f }, { -1.5f, 0.74f, -0.1f, 0.42f }, { -0.6f, 0.83f, -0.17f, 0.40f }, { 0.3f, 0.82f, -0.17f, 0.41f },
                              { 1.0f, 0.68f, -0.13f, 0.44f }, { 1.6f, 0.46f, -0.08f, 0.48f }, { 2.05f, 0.21f, 0.0f, 0.52f }, { 2.35f, 0.01f, 0.2f, 0.56f } };
    for (float s : { -1.0f, 1.0f })
    {
        std::vector<std::vector<V3>> side, deck, well;
        for (const Frame& f : frames)
        {
            const float w = f.beam, inner = max(w - 0.2f, 0.0f);
            side.push_back({ { 0, f.keel, f.z }, { s * w * 0.55f, f.keel + 0.06f, f.z }, { s * w * 0.9f, f.keel + 0.24f, f.z },
                             { s * w, f.sheer - 0.07f, f.z }, { s * w, f.sheer, f.z } });
            deck.push_back({ { s * w, f.sheer, f.z }, { s * inner, f.sheer + 0.02f, f.z } });
            const bool open = f.z > -1.8f && f.z < 0.9f;
            well.push_back({ { s * inner, f.sheer + 0.02f, f.z }, { s * inner * 0.9f, open ? 0.14f : f.sheer + 0.03f, f.z },
                             { 0, open ? 0.14f : f.sheer + 0.06f, f.z } });
        }
        Loft(hull, side, { 0, 0.35f, 0 });
        Loft(hull, deck, { 0, -1.0f, 0 });
        Loft(rig, well, { 0, -1.0f, 0 });
        TwoSided(hull, V3(0, frames[0].keel, -2.0f), V3(s * 0.62f, 0.37f, -2.0f), V3(s * 0.62f, 0.44f, -2.0f), V3(0, 0, -1));
        TwoSided(hull, V3(0, frames[0].keel, -2.0f), V3(s * 0.62f, 0.44f, -2.0f), V3(0, 0.44f, -2.0f), V3(0, 0, -1));
    }
    rig.Box({ -0.025f, -0.25f, -2.3f }, { 0.025f, 0.55f, -2.03f }, 63); // rudder
    rig.Tube({ { 0, 0.55f, -2.12f }, { 0, 0.62f, -1.2f } }, { 0.025f, 0.025f }, 4);
    rig.Tube({ { 0, 0.14f, 0.35f }, { 0, 6.3f, 0.35f } }, { 0.065f, 0.04f }, 8);
    rig.Tube({ { 0, 1.05f, 0.35f }, { 0.3f, 1.0f, -1.95f } }, { 0.05f, 0.045f }, 6);
    rig.Tube({ { 0, 6.25f, 0.35f }, { 0, 0.55f, 2.3f } }, { 0.008f, 0.008f }, 3); // forestay

    // Mainsail: full of wind, deepest a third of the way back, with battens across the leech.
    auto cloth = [](float u, float t) { // u: luff to leech, t: foot to head
        const V3 luff(0, lerp(1.12f, 6.2f, t), 0.34f);
        const V3 leech(0.3f * (1.0f - t), lerp(1.07f, 6.2f, t), lerp(-1.92f, 0.34f, t) - 0.32f * std::sin(t * 3.14159f));
        V3 p = luff + (leech - luff) * u;
        p.x += 0.42f * std::sin(std::pow(u, 0.75f) * 3.14159f) * (1.0f - t * 0.7f);
        return p;
    };
    const int rows = 10, cols = 6;
    std::vector<std::vector<V3>> main;
    for (int i = 0; i <= rows; ++i)
    {
        std::vector<V3> row;
        for (int j = 0; j <= cols; ++j) row.push_back(cloth((float)j / cols, (float)i / rows));
        main.push_back(row);
    }
    auto both = [&](const std::vector<std::vector<V3>>& g) {
        const size_t from = sail.idx.size();
        Loft(sail, g, { -3.0f, 3.0f, 0.0f });
        const size_t to = sail.idx.size();
        for (size_t k = from; k + 2 < to; k += 3) sail.idx.insert(sail.idx.end(), { sail.idx[k], sail.idx[k + 2], sail.idx[k + 1] });
    };
    both(main);
    for (float t : { 0.22f, 0.44f, 0.66f, 0.84f })
        for (float s : { -0.012f, 0.012f })
        {
            std::vector<V3> batten;
            for (int j = 2; j <= cols; ++j) batten.push_back(cloth((float)j / cols, t) + V3(s, 0, 0));
            rig.Tube(batten, std::vector<float>(batten.size(), 0.012f), 3);
        }
    // Jib.
    std::vector<std::vector<V3>> jib;
    for (int i = 0; i <= 6; ++i)
    {
        const float t = (float)i / 6;
        const V3 luff = V3(0, 0.72f, 2.18f) + V3(0, 4.1f, -1.74f) * t;
        const V3 leech = V3(0.32f, 0.9f, 0.5f) + V3(-0.32f, 3.92f, -0.06f) * t;
        std::vector<V3> row;
        for (int j = 0; j <= 4; ++j)
        {
            const float u = (float)j / 4;
            row.push_back(luff + (leech - luff) * u + V3(0.24f * std::sin(u * 3.14159f) * (1.0f - t), 0, 0));
        }
        jib.push_back(row);
    }
    both(jib);
}

void MakeSwarm(MeshData& moths, uint32_t seed)
{
    Rng r{ seed * 7919u + 3u };
    for (int i = 0; i < 12; ++i)
    {
        V3 o;
        do o = V3(r.R(-1, 1), r.R(-1, 1), r.R(-1, 1));
        while (dot(o, o) > 1.0f || dot(o, o) < 0.1f);
        const V3 p = normalize(o) * r.R(0.42f, 0.95f);
        const V3 a = normalize(V3(r.R(-1, 1), r.R(-0.3f, 0.3f), r.R(-1, 1))) * 0.034f;
        TwoSided(moths, p - a, p + V3(0, 0.022f, 0), p, normalize(p));
        TwoSided(moths, p + a, p + V3(0, 0.022f, 0), p, normalize(p));
    }
}

// Wings are raised in the mesh; scaling its height between -1 and 1 flaps them.
void MakeGull(MeshData& m)
{
    for (float s : { -1.0f, 1.0f })
    {
        TwoSided(m, V3(0, 0, 0.16f), V3(s * 0.42f, 0.16f, 0.06f), V3(0, 0, -0.14f), V3(0, 1, 0));
        TwoSided(m, V3(s * 0.42f, 0.16f, 0.06f), V3(s * 0.82f, 0.13f, -0.16f), V3(0, 0, -0.14f), V3(0, 1, 0));
    }
    TwoSided(m, V3(-0.07f, 0, 0), V3(0, 0, 0.36f), V3(0.07f, 0, 0), V3(0, 1, 0));
    TwoSided(m, V3(-0.07f, 0, 0), V3(0.07f, 0, 0), V3(0, 0, -0.34f), V3(0, 1, 0));
}

std::vector<Campus::Route> MakeRoutes()
{
    struct Piece
    {
        std::vector<Float3> points;
        float width;
        bool oneWay, used;
    };
    std::vector<Piece> pieces;
    for (const survey::Road& road : survey::roads)
    {
        if (!road.traffic || road.width < 6.0f) continue;
        Piece p{ {}, road.width, road.oneWay != 0, false };
        for (int i = 0; i < road.line.count; ++i) p.points.push_back({ road.line.xz[2 * i], 0.0f, road.line.xz[2 * i + 1] });
        if (p.points.size() > 1) pieces.push_back(std::move(p));
    }
    auto heading = [](const Float3& a, const Float3& b) { return normalize(V3(b.x - a.x, 0, b.z - a.z)); };
    std::vector<Campus::Route> routes;
    for (Piece& first : pieces)
    {
        if (first.used) continue;
        first.used = true;
        std::vector<Float3> line = first.points;
        for (int end = 0; end < 2; ++end) // grow the far end, then turn round and grow the other
        {
            for (bool grew = true; grew;)
            {
                grew = false;
                const Float3 tail = line.back();
                const V3 way = heading(line[line.size() - 2], tail);
                for (Piece& p : pieces)
                {
                    if (p.used || p.oneWay != first.oneWay) continue;
                    std::vector<Float3> add = p.points;
                    const bool reversedEnd = end == 1; // the line is flipped while growing its start
                    if (p.oneWay ? reversedEnd : std::hypot(add.back().x - tail.x, add.back().z - tail.z) < 1.0f) std::reverse(add.begin(), add.end());
                    if (std::hypot(add.front().x - tail.x, add.front().z - tail.z) > 1.0f || dot(way, heading(add[0], add[1])) < 0.6f) continue;
                    line.insert(line.end(), add.begin() + 1, add.end());
                    p.used = grew = true;
                    break;
                }
            }
            std::reverse(line.begin(), line.end());
        }
        // Massachusetts Avenue carries on over the bridge.
        for (int end = 0; end < 2; ++end)
        {
            const Float3 t = line.back();
            if (std::fabs(t.x + 159.0f) < 9.0f && t.z < -150.0f && t.z > -215.0f) line.push_back({ -159.5f, 0.0f, -558.0f });
            std::reverse(line.begin(), line.end());
        }
        Campus::Route route;
        route.points = std::move(line);
        route.width = first.width;
        route.oneWay = first.oneWay;
        route.length.push_back(0.0f);
        for (size_t i = 1; i < route.points.size(); ++i)
            route.length.push_back(route.length.back() + std::hypot(route.points[i].x - route.points[i - 1].x, route.points[i].z - route.points[i - 1].z));
        if (route.length.back() > 160.0f) routes.push_back(std::move(route));
    }
    return routes;
}

void Animate(Campus& c, Scene& scene, double seconds)
{
    c.traffic.clear();
    for (Campus::Mover& m : c.movers)
    {
        V3 p;
        float yaw = 0, roll = 0;
        V3 scale(1, 1, 1);
        if (m.kind == Campus::Mover::Car)
        {
            const Campus::Route& route = c.routes[(size_t)m.route];
            const float length = route.length.back();
            const float run = Wrap(m.a + seconds * m.b, length); // distance from where this car enters
            const bool back = m.c < 0;
            const float s = back ? length - run : run, sign = back ? -1.0f : 1.0f;
            const V3 ahead = Along(route, s + sign * 2.6f), behind = Along(route, s - sign * 2.6f);
            const V3 way = normalize(ahead - behind);
            const V3 right(way.z, 0, -way.x);
            p = Along(route, s) + right * m.d;
            p.y = kRoadY;
            yaw = std::atan2(way.x, way.z);
            const float grown = saturate(min(run, length - run) / 10.0f); // no popping at the ends
            scale = V3(grown, grown, grown);
            if (grown > 0.5f && std::fabs(p.x) < 106 && p.z > -178 && p.z < 140)
                for (float at : { -1.45f, 0.0f, 1.45f }) c.traffic.push_back({ p.x + way.x * at, p.z + way.z * at, 0.95f, 0.0f, 1.7f });
            // Detail follows the eye, with a margin so it does not flicker at a boundary.
            const float dx = p.x - c.eye.x, dz = p.z - c.eye.z, d = std::sqrt(dx * dx + dz * dz);
            const int level = d < 28.0f ? 0 : d < 31.0f ? std::min(m.level, 1) : d < 85.0f ? 1 : d < 92.0f ? std::max(1, m.level) : 2;
            if (level != m.level)
            {
                m.level = level;
                for (int i = 0; i < m.parts; ++i)
                    if (MeshRenderer* r = scene.reg.renderers.TryGet(m.part[i])) r->mesh = c.carMeshes[m.style][level][i];
            }
        }
        else if (m.kind == Campus::Mover::Boat)
        {
            const float a = m.d + (float)std::fmod(seconds * m.b / m.c, (double)kTau);
            p = V3(m.a + std::cos(a) * m.c, c.river.point.y + 0.03f * std::sin((float)std::fmod(seconds, 1000.0) * 1.7f + m.d), m.e + std::sin(a) * m.c);
            yaw = std::atan2(-std::sin(a), std::cos(a));
            roll = 0.13f + 0.04f * std::sin((float)std::fmod(seconds, 1000.0) * 0.8f + m.d);
        }
        else if (m.kind == Campus::Mover::Insects)
        {
            const float t = (float)std::fmod(seconds, 600.0);
            p = V3(m.a + 0.12f * std::sin(t * 3.1f + m.d), m.b + 0.16f * std::sin(t * 4.7f + m.d * 2.0f), m.e + 0.12f * std::cos(t * 2.3f + m.d));
            yaw = t * m.c + m.d;
            roll = 0.5f * std::sin(t * 1.9f + m.d);
            const float on = c.night ? 1.0f : 0.0f;
            scale = V3(on, on, on);
        }
        else // bird: m.a, m.e centre; m.c radius; m.b speed; m.f height
        {
            const float t = (float)std::fmod(seconds, 3600.0);
            const float a = m.d + (float)std::fmod(seconds * m.b / m.c, (double)kTau);
            p = V3(m.a + std::cos(a) * m.c, m.f + 2.5f * std::sin(t * 0.23f + m.d * 3.0f), m.e + std::sin(a) * m.c);
            yaw = std::atan2(-std::sin(a), std::cos(a));
            if (m.b < 0) yaw += 3.14159265f;
            roll = m.b < 0 ? -0.25f : 0.25f;
            const float effort = saturate(std::sin(t * 0.41f + m.d * 5.0f) * 3.0f + 0.6f); // flap, then glide
            const float flap = lerp(0.45f, std::sin(t * 9.0f + m.d * 11.0f), effort);
            const float on = c.night ? 0.0f : 1.0f;
            scale = V3(on, on * (std::fabs(flap) < 0.08f ? 0.08f : flap), on);
        }
        const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f), cr = std::cos(roll * 0.5f), sr = std::sin(roll * 0.5f);
        for (int i = 0; i < m.parts; ++i)
            if (Transform* t = scene.reg.transforms.TryGet(m.part[i]))
            {
                t->position = { p.x, p.y, p.z };
                t->rotation = { sy * sr, sy * cr, cy * sr, cy * cr };
                t->scale = { scale.x, scale.y, scale.z };
            }
    }
}

} // namespace king::campus
