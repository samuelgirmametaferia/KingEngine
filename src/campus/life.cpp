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
    { 2.27f, 0.905f, 0.30f, 1.43f, -1.386f }, // hybrid, car_hybrid.kmesh
    { 2.00f, 0.955f, 0.32f, 1.197f, -1.319f }, // hatchback, car_hatch.kmesh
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
            if (std::fabs(g[i][j].x - axis.x) < 1e-4f) n.x = 0.0f; // no seam where two halves meet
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
    // The wall of the recess, from the wheel's face out to the lip of the tyre.
    for (int i = 0; i < around; ++i)
    {
        const float a = kTau * (float)i / around, b = kTau * (float)(i + 1) / around;
        const V3 u(0, std::sin(a) * r * 0.68f, std::cos(a) * r * 0.68f), w(0, std::sin(b) * r * 0.68f, std::cos(b) * r * 0.68f);
        const V3 lip = hub + V3(side * 0.11f, 0, 0);
        car.dark.Quad(face + u, lip + u, lip + w, face + w, normalize(V3(0, 0, 0) - u - w));
    }
    Disc(car.dark, face, side, 0.0f, r * 0.68f, around);
    Disc(car.dark, hub - V3(side * 0.11f, 0, 0), -side, 0.0f, r * 0.68f, around);
    const V3 disc(x + side * 0.085f, 0, 0); // the turning part, about the axle
    const V3 front = disc + V3(side * 0.02f, 0, 0);
    Disc(car.wheel, front, side, r * 0.58f, r * 0.69f, around);
    Disc(car.wheel, front + V3(side * 0.008f, 0, 0), side, 0.0f, r * 0.19f, detail == 0 ? 12 : 6);
    if (detail == 2) { Disc(car.wheel, front, side, 0.0f, r * 0.6f, around); return; }
    if (detail == 0) Disc(car.wheel, disc + V3(side * 0.004f, 0, 0), side, r * 0.3f, r * 0.42f, around); // brake disc
    for (int i = 0; i < 10; ++i)
    {
        // Five pairs, each leaning apart towards the rim.
        const float mid = kTau * (float)(i / 2) / 5.0f, lean = i & 1 ? 0.08f : -0.08f;
        const float a = mid + lean, c = mid + lean * 2.3f;
        const V3 u(0, std::sin(a), std::cos(a)), v(0, std::sin(c), std::cos(c)), w(0, std::cos(mid), -std::sin(mid));
        const V3 in = front + V3(side * 0.008f, 0, 0), lip = front;
        car.wheel.Quad(in + u * (r * 0.14f) - w * 0.016f, lip + v * (r * 0.6f) - w * 0.019f,
                     lip + v * (r * 0.6f) + w * 0.019f, in + u * (r * 0.14f) + w * 0.016f, normalize(V3(side, 0, 0) + w * (i & 1 ? 0.25f : -0.25f)));
    }
}

} // namespace

void MakeCar(CarMeshes& car, int style, int detail)
{
    const CarShape& c = kCarShapes[style];
    const float L = c.half, W = c.width, R = c.wheel, arch = R + 0.07f;

    // Stations along the body, close where it curves: the ends, the arches, the glass.
    std::vector<float> at = { c.screen, c.tail, c.roofFront, c.roofRear };
    for (float e : { 0.0f, 0.012f, 0.045f, 0.11f, 0.2f, 0.32f })
        if (detail < 2 || e == 0.0f || e == 0.11f || e == 0.32f)
        {
            at.push_back(-L + e);
            at.push_back(L - e);
        }
    const int archSteps = detail == 0 ? 14 : detail == 1 ? 6 : 2;
    for (float axle : { c.front, c.rear })
        for (int i = 0; i <= archSteps; ++i) at.push_back(axle - std::cos(3.14159265f * (float)i / archSteps) * arch);
    for (float z = -L + 0.4f; z < L - 0.3f; z += detail == 0 ? 0.16f : detail == 1 ? 0.45f : 1.4f) at.push_back(z);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](float a, float b) { return b - a < 0.009f; }), at.end());

    auto ramp = [](float z, float z0, float y0, float z1, float y1) { return lerp(y0, y1, saturate((z - z0) / (z1 - z0))); };
    auto crease = [&](float z) {
        if (z > c.screen) return ramp(z, c.screen, c.sill, L, c.bonnet - 0.06f);
        if (z > c.tail) return ramp(z, c.tail, c.deck, c.screen, c.sill);
        return ramp(z, -L, c.deck - 0.1f, c.tail, c.deck);
    };
    auto rounding = [&](float z) { // 0 at the very nose or tail, 1 a hand's breadth in
        const float e = saturate((L - std::fabs(z)) / 0.32f);
        return std::sqrt(max(1.0f - (1.0f - e) * (1.0f - e), 0.0f));
    };
    // The line of bonnet and boot, eased so that no corner is left in it.
    auto top = [&](float z) {
        const float y = 0.25f * crease(z - 0.14f) + 0.5f * crease(z) + 0.25f * crease(z + 0.14f);
        return y - (1.0f - rounding(z)) * 0.13f;
    };
    auto plan = [&](float z) { // half width: bowed sides and rounded corners
        const float t = saturate((std::fabs(z) - (L - 1.1f)) / 1.1f);
        return W * (1.0f - 0.09f * t * t) * (0.8f + 0.2f * rounding(z));
    };
    auto bottom = [&](float z) {
        float y = 0.24f + (1.0f - rounding(z)) * 0.16f;
        for (float axle : { c.front, c.rear })
            if (std::fabs(z - axle) < arch) y = max(y, R + std::sqrt(max(arch * arch - (z - axle) * (z - axle), 0.0f)));
        return y;
    };
    // One side of a cross section, from the lower edge up over the shoulder to the centre.
    auto section = [&](float z, float s) {
        const float w = plan(z), y0 = bottom(z), y1 = top(z), mid = max(0.62f, y0 + 0.03f);
        const float low = max(y0 + 0.012f, 0.40f), waist = max(y1 - 0.14f, mid + 0.02f);
        return std::vector<V3>{ { s * w * 0.945f, y0, z }, { s * w * 0.99f, low, z }, { s * w, mid, z }, { s * w * 0.992f, waist, z },
                                { s * w * 0.972f, y1 - 0.065f, z }, { s * w * 0.935f, y1 - 0.02f, z }, { s * w * 0.86f, y1 + 0.004f, z },
                                { s * w * 0.55f, y1 + 0.028f, z }, { 0, y1 + 0.045f, z } };
    };

    const size_t paintFrom = car.paint.idx.size(), darkFrom = car.dark.idx.size(), glassFrom = car.glass.idx.size();
    for (float s : { -1.0f, 1.0f })
    {
        std::vector<std::vector<V3>> skin, sill;
        for (float z : at)
        {
            std::vector<V3> row = section(z, s);
            if (detail == 2) row = { row[0], row[2], row[4], row[6], row[8] };
            skin.push_back(row);
            // Tucked under between the axles; level with the bumper at the ends.
            const float under = std::fabs(z) > L - 0.34f ? bottom(z) : min(bottom(z), 0.30f);
            sill.push_back({ row[0], { s * plan(z) * 0.7f, under, z }, { 0, under, z } });
        }
        Loft(car.paint, skin, { 0, 0.55f, 0 });
        Loft(car.dark, sill, { 0, 0.9f, 0 });
        // Close the nose and the tail.
        for (size_t i : { (size_t)0, at.size() - 1 })
        {
            const V3 n(0, 0, i ? 1.0f : -1.0f), hub(0, 0.6f, at[i] + n.z * 0.015f);
            std::vector<V3> ring = { sill[i][2], sill[i][1] };
            ring.insert(ring.end(), skin[i].begin(), skin[i].end());
            for (size_t k = 0; k + 1 < ring.size(); ++k)
            {
                const uint32_t a = car.paint.Vert(hub, n);
                auto bulge = [&](V3 p) { return normalize(n + V3(0.3f * p.x / W, p.y > 0.6f ? 0.3f : -0.3f, 0)); };
                car.paint.Vert(ring[k], bulge(ring[k]));
                car.paint.Vert(ring[k + 1], bulge(ring[k + 1]));
                car.paint.Tri(a, a + 1, a + 2);
            }
        }
    }

    // Greenhouse: a rounded roof on thin pillars, with the glass set just inside them.
    auto upright = [&](float z) { // height of the roof line over the body
        if (z >= c.screen || z <= c.tail) return top(z);
        if (z > c.roofFront)
        {
            const float t = (c.screen - z) / (c.screen - c.roofFront);
            return lerp(top(c.screen), c.roof - 0.035f, t + 0.12f * std::sin(t * 3.14159f));
        }
        if (z >= c.roofRear)
        {
            const float t = (c.roofFront - z) / (c.roofFront - c.roofRear);
            return c.roof - 0.035f + 0.035f * std::sin(t * 3.14159f);
        }
        const float t = (c.roofRear - z) / (c.roofRear - c.tail);
        return lerp(c.roof - 0.035f, top(c.tail), t - 0.12f * std::sin(t * 3.14159f));
    };
    auto corner = [&](float z, float s, int k) { // 0 belt, 1 window middle, 2 cant rail, 3 roof edge, 4 crown
        const float belt = top(z) - 0.01f, h = max(upright(z), belt), w = plan(z);
        const float t = saturate((h - belt) / max(c.roof - c.sill, 0.1f));
        if (k == 0) return V3(s * w * 0.89f, belt, z);
        if (k == 1) return V3(s * w * lerp(0.89f, 0.835f, t), lerp(belt, h, 0.55f), z);
        if (k == 2) return V3(s * w * lerp(0.86f, 0.74f, t), max(h - 0.075f * t, belt), z);
        if (k == 3) return V3(s * w * lerp(0.62f, 0.61f, t), max(h - 0.008f * t, belt + 0.02f), z);
        return V3(0, max(h + 0.045f * t, belt + 0.05f), z);
    };
    std::vector<float> roofline = { c.tail, c.roofRear, c.roofFront, c.screen };
    for (float z : at)
        if (z > c.tail + 0.03f && z < c.screen - 0.03f && std::fabs(z - c.roofFront) > 0.03f && std::fabs(z - c.roofRear) > 0.03f) roofline.push_back(z);
    const float rearPost = lerp(c.roofRear, c.tail, 0.45f);
    // The edges of each pane must be stations themselves, or a slot opens between bands.
    for (float edge : { c.pillar - 0.035f, c.pillar + 0.035f, rearPost - 0.06f, rearPost + 0.06f })
    {
        roofline.erase(std::remove_if(roofline.begin(), roofline.end(), [&](float z) { return std::fabs(z - edge) < 0.012f && z != c.tail && z != c.roofRear; }), roofline.end());
        roofline.push_back(edge);
    }
    std::sort(roofline.begin(), roofline.end());
    for (float s : { -1.0f, 1.0f })
    {
        auto band = [&](MeshData& m, float from, float to, int k0, int k1) {
            std::vector<std::vector<V3>> g;
            for (float z : roofline)
            {
                if (z < from - 0.001f || z > to + 0.001f) continue;
                std::vector<V3> row;
                for (int k = k0; k <= k1; ++k) row.push_back(corner(z, s, k));
                g.push_back(row);
            }
            if (g.size() > 1) Loft(m, g, { 0, 0.8f, 0 });
        };
        // Side glass, broken by a black middle post and a painted rear one.
        band(car.glass, c.tail, rearPost - 0.06f, 0, 2);
        band(car.paint, rearPost - 0.06f, rearPost + 0.06f, 0, 2);
        band(car.glass, rearPost + 0.06f, c.pillar - 0.035f, 0, 2);
        band(car.dark, c.pillar - 0.035f, c.pillar + 0.035f, 0, 2);
        band(car.glass, c.pillar + 0.035f, c.screen, 0, 2);
        band(car.glass, c.roofFront, c.screen, 2, 4);
        band(car.paint, c.roofRear, c.roofFront, 2, 4);
        band(car.glass, c.tail, c.roofRear, 2, 4);
        if (detail == 2) continue;
        const int sides = detail == 0 ? 6 : 3;
        auto along = [&](MeshData& m, float from, float to, int k, float out, float radius) {
            std::vector<V3> rail;
            for (float z : roofline)
                if (z >= from - 0.001f && z <= to + 0.001f) rail.push_back(corner(z, s * out, k));
            if (rail.size() < 2) return;
            std::vector<float> radii(rail.size(), radius);
            // Run each end out to a point; an open tube can be looked into.
            const V3 head = rail.front(), foot = rail.back();
            const V3 before = head + normalize(head - rail[1]) * radius, after = foot + normalize(foot - rail[rail.size() - 2]) * radius;
            rail.insert(rail.begin(), before);
            rail.push_back(after);
            radii.insert(radii.begin(), 0.0f);
            radii.push_back(0.0f);
            m.Tube(rail, radii, sides);
        };
        along(car.paint, c.tail, c.screen, 2, 1.008f, 0.034f);  // cant rail, down the screen and back window
        along(car.dark, c.tail, c.screen, 0, 1.012f, 0.017f);   // seal along the foot of the glass
        // Door mirror on a short stalk, rounded.
        const V3 hub(s * (plan(c.screen) + 0.1f), top(c.screen) + 0.085f, c.screen - 0.17f);
        std::vector<std::vector<V3>> pod;
        for (int i = 0; i <= 6; ++i)
        {
            const float a = 3.14159265f * (float)i / 6.0f - 1.5707963f;
            std::vector<V3> row;
            for (int j = 0; j <= 8; ++j)
            {
                const float t = kTau * (float)j / 8.0f;
                row.push_back(hub + V3(std::sin(a) * 0.115f, std::cos(a) * std::sin(t) * 0.075f, std::cos(a) * std::cos(t) * 0.07f));
            }
            pod.push_back(row);
        }
        Loft(car.paint, pod, hub, false);
        car.dark.Tube({ { s * plan(c.screen) * 0.9f, top(c.screen) + 0.03f, c.screen - 0.16f }, hub - V3(s * 0.05f, 0.03f, 0) }, { 0.022f, 0.022f }, 4);
        if (detail > 0) continue;
        // Shut lines of the doors, and their handles.
        auto skinAt = [&](float z, float y) {
            const std::vector<V3> r = section(z, s);
            for (size_t k = 0; k + 1 < r.size(); ++k)
                if (y >= r[k].y && y <= r[k + 1].y)
                    return V3(lerp(r[k].x, r[k + 1].x, (y - r[k].y) / max(r[k + 1].y - r[k].y, 0.001f)) + s * 0.002f, y, z);
            return V3(r[3].x + s * 0.002f, y, z);
        };
        const float first = c.screen - 0.06f, last = c.rear + arch + 0.02f;
        for (float z : { first, c.pillar, last })
        {
            std::vector<V3> line;
            const float low = max(bottom(z) + 0.07f, 0.38f), high = top(z) - 0.075f;
            for (int i = 0; i <= 4; ++i) line.push_back(skinAt(z, lerp(low, high, (float)i / 4.0f)));
            car.dark.Tube(line, std::vector<float>(line.size(), 0.0045f), 3);
        }
        car.dark.Tube({ skinAt(first, 0.40f), skinAt(c.pillar, 0.40f), skinAt(last, max(bottom(last) + 0.07f, 0.40f)) }, { 0.0045f, 0.0045f, 0.0045f }, 3);
        for (float z : { c.pillar + 0.16f, last + 0.2f })
        {
            const V3 p = skinAt(z, top(z) - 0.15f);
            // Its ends taper shut, so it cannot be seen into.
            car.rim.Tube({ p + V3(s * 0.012f, 0, -0.085f), p + V3(s * 0.012f, 0, -0.07f), p + V3(s * 0.016f, 0, 0.07f), p + V3(s * 0.016f, 0, 0.085f) },
                         { 0.001f, 0.014f, 0.014f, 0.001f }, 5);
        }
    }

    // Line the shell, so a sight line past a wheel or along a seam never looks through a panel.
    Line(car.paint, paintFrom);
    Line(car.dark, darkFrom);
    Line(car.glass, glassFrom);

    // Floor and wheel wells, so nothing is seen through the arches.
    car.dark.Box({ -W + 0.25f, 0.26f, -L + 0.3f }, { W - 0.25f, R * 2.0f + 0.05f, L - 0.3f }, 63);

    // Lamps wrap round the corners; between the front pair is a slatted grille.
    const int round = detail == 0 ? 6 : 3;
    for (float s : { -1.0f, 1.0f })
        for (float end : { 1.0f, -1.0f })
        {
            const float y = end > 0 ? top(L - 0.12f) - 0.085f : top(-L + 0.12f) - 0.1f;
            std::vector<V3> lens = { { s * plan(L) * 0.52f, y, end * (L + 0.004f) } };
            for (float e : { 0.004f, 0.022f, 0.055f, 0.1f, 0.16f }) lens.push_back({ s * (plan(L - e) - 0.008f), y + e * 0.08f, end * (L - e) });
            (end > 0 ? car.head : car.tail).Tube(lens, { 0.034f, 0.038f, 0.038f, 0.036f, 0.028f, 0.012f }, round);
        }
    const float nose = plan(L), grille = top(L - 0.12f) - 0.09f;
    car.dark.Box({ -nose * 0.42f, grille - 0.14f, L - 0.04f }, { nose * 0.42f, grille + 0.03f, L + 0.012f }, 63);
    car.dark.Box({ -nose * 0.7f, 0.36f, L - 0.08f }, { nose * 0.7f, 0.45f, L + 0.008f }, 63);
    if (detail == 0)
        for (int i = 0; i < 3; ++i)
        {
            const float y = grille - 0.11f + 0.05f * (float)i;
            car.rim.Tube({ { -nose * 0.4f, y, L + 0.016f }, { nose * 0.4f, y, L + 0.016f } }, { 0.007f, 0.007f }, 4);
        }
    // Plates front and back.
    car.plate.Box({ -0.155f, c.deck - 0.42f, -L - 0.022f }, { 0.155f, c.deck - 0.27f, -L - 0.012f }, 63);
    car.plate.Box({ -0.155f, 0.45f, L + 0.012f }, { 0.155f, 0.56f, L + 0.022f }, 63);
}

float CarHalfLength(int style) { return kCarShapes[style].half; }

Axles CarAxles(int style) { return { kCarShapes[style].wheel, kCarShapes[style].front, kCarShapes[style].rear }; }

void MakeWheels(CarMeshes& car, int style, int detail)
{
    const CarShape& c = kCarShapes[style];
    CarMeshes rear;
    for (float x : { -1.0f, 1.0f })
    {
        Wheel(car, x * (c.width - 0.145f), c.front, c.wheel, detail);
        rear.dark = std::move(car.dark);
        Wheel(rear, x * (c.width - 0.145f), c.rear, c.wheel, detail);
        car.dark = std::move(rear.dark);
    }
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
    const V3 up(0, 1, 0);
    for (float s : { -1.0f, 1.0f })
    {
        // Long and narrow: level to the wrist, then swept back to a point.
        const V3 rootF(s * 0.05f, 0.02f, 0.13f), rootB(s * 0.05f, 0.02f, -0.09f);
        const V3 wristF(s * 0.42f, 0.17f, 0.17f), wristB(s * 0.44f, 0.16f, -0.02f);
        const V3 handF(s * 0.78f, 0.13f, 0.06f), handB(s * 0.74f, 0.13f, -0.06f), tip(s * 1.05f, 0.05f, -0.13f);
        TwoSided(m, rootF, wristF, rootB, up);
        TwoSided(m, wristF, wristB, rootB, up);
        TwoSided(m, wristF, handF, wristB, up);
        TwoSided(m, handF, handB, wristB, up);
        TwoSided(m, handF, tip, handB, up);
    }
    // A tapered body and a short fan of a tail.
    const V3 beak(0, 0, 0.34f), rump(0, 0, -0.24f);
    for (int i = 0; i < 6; ++i)
    {
        const float a0 = kTau * i / 6.0f, a1 = kTau * (i + 1) / 6.0f;
        const V3 p(std::cos(a0) * 0.065f, std::sin(a0) * 0.06f, 0.08f), q(std::cos(a1) * 0.065f, std::sin(a1) * 0.06f, 0.08f);
        const V3 n = normalize(V3(std::cos(a0) + std::cos(a1), std::sin(a0) + std::sin(a1), 0));
        TwoSided(m, p, beak, q, n);
        TwoSided(m, p, q, rump, n);
    }
    TwoSided(m, V3(0, 0, -0.16f), V3(-0.09f, 0, -0.38f), V3(0.09f, 0, -0.38f), up);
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
    c.underCars = c.parkedCars;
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
            const float half = kCarShapes[m.style].half * grown;
            if (grown > 0.5f) c.underCars.push_back({ p.x, p.z, way.x * half, way.z * half });
            const float dx = p.x - c.eye.x, dz = p.z - c.eye.z, d = std::sqrt(dx * dx + dz * dz);
            const int level = d < 16.0f ? 0 : d < 19.0f ? std::min(m.level, 1) : d < 45.0f ? 1 : d < 52.0f ? std::max(1, m.level) : 2;
            if (level != m.level)
            {
                m.level = level;
                for (int i = 0; i < m.parts; ++i)
                    if (MeshRenderer* r = scene.reg.renderers.TryGet(m.part[i])) r->mesh = c.carMeshes[m.style][level][std::min(i, 7)];
            }
            // The wheels roll with the distance driven.
            const Axles axles = CarAxles(m.style);
            const float turned = 0.5f * (float)std::fmod(m.a + seconds * m.b, (double)(kTau * axles.radius) * 2.0) / axles.radius;
            const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f), cp = std::cos(turned), sp = std::sin(turned);
            for (int i = 7; i < m.parts; ++i)
                if (Transform* t = scene.reg.transforms.TryGet(m.part[i]))
                {
                    const V3 hub = p + way * ((i == 7 ? axles.front : axles.rear) * grown);
                    t->position = { hub.x, p.y + axles.radius * grown, hub.z };
                    t->rotation = { cy * sp, sy * cp, -sy * sp, cy * cp };
                    t->scale = { grown, grown, grown };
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
            const float size = on * 1.1f; // a little over a herring gull's wingspan
            scale = V3(size, size * (std::fabs(flap) < 0.22f ? 0.22f : flap), size);
        }
        const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f), cr = std::cos(roll * 0.5f), sr = std::sin(roll * 0.5f);
        const int fixed = m.kind == Campus::Mover::Car ? std::min(m.parts, 7) : m.parts; // wheels are placed above
        for (int i = 0; i < fixed; ++i)
            if (Transform* t = scene.reg.transforms.TryGet(m.part[i]))
            {
                t->position = { p.x, p.y, p.z };
                t->rotation = { sy * sr, sy * cr, cy * sr, cy * cr };
                t->scale = { scale.x, scale.y, scale.z };
            }
    }
}

} // namespace king::campus
