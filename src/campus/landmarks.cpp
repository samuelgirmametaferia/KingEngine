#include "landmarks.h"

#include <cmath>

namespace king::campus
{
using namespace shading;

namespace
{
constexpr float kTau = 6.2831853f;
}

void MakeKresge(MeshData& shell, MeshData& glass, MeshData& frame, V3 centre, float reach, float height)
{
    // The sphere through the three feet and the crown.
    const float radius = (reach * reach + height * height) / (2.0f * height);
    const V3 o = centre + V3(0, height - radius, 0);
    V3 foot[3];
    for (int i = 0; i < 3; ++i)
    {
        const float a = kTau * ((float)i / 3.0f + 0.04f);
        foot[i] = centre + V3(std::cos(a) * reach, 0, std::sin(a) * reach);
    }
    const int n = 36;
    auto on = [&](int i, int j, float shrink) { // barycentric point pushed out to the sphere
        const float u = (float)i / n, v = (float)j / n;
        const V3 p = foot[0] * (1.0f - u - v) + foot[1] * u + foot[2] * v;
        return o + normalize(p - o) * (radius - shrink);
    };
    for (int side = 0; side < 2; ++side) // outside, then the soffit
    {
        const float shrink = side ? 0.45f : 0.0f, sign = side ? -1.0f : 1.0f;
        for (int i = 0; i < n; ++i)
            for (int j = 0; i + j < n; ++j)
            {
                auto put = [&](int a, int b) { const V3 p = on(a, b, shrink); return shell.Vert(p, normalize(p - o) * sign); };
                uint32_t q = put(i, j), r = put(i + 1, j), s = put(i, j + 1);
                shell.Tri(q, r, s);
                if (i + j + 1 < n)
                {
                    q = put(i + 1, j);
                    r = put(i + 1, j + 1);
                    s = put(i, j + 1);
                    shell.Tri(q, r, s);
                }
            }
    }
    for (int edge = 0; edge < 3; ++edge) // the rim, and glass walls under each arch
    {
        auto at = [&](int k, float shrink) {
            if (edge == 0) return on(k, 0, shrink);
            if (edge == 1) return on(n - k, k, shrink);
            return on(0, n - k, shrink);
        };
        const V3 mid = (foot[edge] + foot[(edge + 1) % 3]) * 0.5f;
        const V3 out = normalize(mid - centre);
        for (int k = 0; k < n; ++k)
        {
            const V3 a = at(k, 0), b = at(k + 1, 0), c = at(k + 1, 0.45f), d = at(k, 0.45f);
            shell.Quad(a, b, c, d, out);
            V3 g0 = d - out * 1.6f, g1 = c - out * 1.6f;
            if (g0.y < 0.1f && g1.y < 0.1f) continue;
            g0.y = max(g0.y, 0.0f);
            g1.y = max(g1.y, 0.0f);
            glass.Quad(V3(g0.x, 0, g0.z), V3(g1.x, 0, g1.z), g1, g0, out);
            if (k % 2 == 0) frame.Tube({ V3(g0.x, 0, g0.z) + out * 0.08f, g0 + out * 0.08f }, { 0.07f, 0.07f }, 4);
        }
    }
}

void MakeChapel(MeshData& brick, MeshData& metal, V3 centre)
{
    const float r = 7.6f;
    brick.Lathe(centre, { { r, 2.2f }, { r, 10.0f }, { r - 0.4f, 10.0f }, { r - 0.4f, 10.25f }, { 0.0f, 10.6f } }, 56);
    for (int i = 0; i < 14; ++i) // arches: piers with a moulded springing
    {
        const float a = kTau * (float)i / 14.0f;
        const V3 p = centre + V3(std::cos(a), 0, std::sin(a)) * (r - 0.35f);
        brick.SmoothLathe(p, { { 0.62f, -0.4f }, { 0.48f, 0.6f }, { 0.55f, 1.7f }, { 1.35f, 2.25f } }, 12);
    }
    metal.Tube({ centre + V3(0, 10.4f, 0), centre + V3(0, 14.0f, 0) }, { 0.09f, 0.06f }, 8);
    for (int i = 0; i < 9; ++i)
    {
        const float a = 2.4f * (float)i, y = 11.2f + 0.32f * (float)i, w = 1.5f - 0.13f * (float)i;
        const V3 d(std::cos(a), 0, std::sin(a));
        metal.Tube({ centre + V3(0, y, 0) - d * w, centre + V3(0, y + 0.2f, 0) + d * w }, { 0.04f, 0.04f }, 5);
    }
}

void MakeGreenBuilding(MeshData& concrete, MeshData& glass, MeshData& white, MeshData& metal, V3 lo, V3 hi)
{
    const float legs = 9.0f, top = hi.y - 5.0f;
    const float x0 = lo.x, x1 = hi.x, z0 = lo.z, z1 = hi.z;
    for (int i = 0; i <= 6; ++i) // open ground floor
    {
        const float x = lerp(x0 + 0.8f, x1 - 0.8f, (float)i / 6.0f);
        for (float z : { z0 + 0.8f, z1 - 0.8f }) concrete.Box({ x - 0.55f, 0, z - 0.55f }, { x + 0.55f, legs, z + 0.55f }, 1 | 2 | 16 | 32);
    }
    concrete.Box({ x0 + 9.0f, 0, z0 + 3.0f }, { x1 - 9.0f, legs, z1 - 3.0f }, 1 | 2 | 16 | 32);
    concrete.Box({ x0, legs, z0 }, { x1, legs + 1.6f, z1 }, 63);
    // Glazing set back inside a deep concrete grid.
    glass.Box({ x0 + 0.45f, legs + 1.6f, z0 + 0.45f }, { x1 - 0.45f, top, z1 - 0.45f }, 1 | 2 | 16 | 32);
    const int floors = 18, bays = 9;
    for (int f = 0; f <= floors; ++f)
    {
        const float y = lerp(legs + 1.6f, top, (float)f / floors);
        concrete.Box({ x0, y - 0.2f, z0 }, { x1, y + 0.75f, z1 }, 63);
    }
    for (int i = 0; i <= bays; ++i)
    {
        const float x = lerp(x0 + 0.35f, x1 - 0.35f, (float)i / bays);
        concrete.Box({ x - 0.3f, legs, z0 - 0.15f }, { x + 0.3f, top + 0.75f, z0 + 0.5f }, 1 | 2 | 32 | 4);
        concrete.Box({ x - 0.3f, legs, z1 - 0.5f }, { x + 0.3f, top + 0.75f, z1 + 0.15f }, 1 | 2 | 16 | 4);
    }
    for (float x : { x0, x1 - 4.0f }) // blank end towers
        concrete.Box({ x, legs, z0 - 0.05f }, { x + 4.0f, top + 2.2f, z1 + 0.05f }, 63);
    concrete.Box({ x0 + 4.0f, top + 0.75f, z0 + 2.0f }, { x1 - 4.0f, top + 2.0f, z1 - 2.0f }, 63 & ~8);
    const V3 dome((x0 + x1) * 0.5f - 7.0f, top + 2.0f, (z0 + z1) * 0.5f);
    std::vector<P2> ball;
    for (int i = 0; i <= 14; ++i)
    {
        const float a = -0.9f + (1.5708f + 0.9f) * (float)i / 14.0f;
        ball.push_back({ 3.4f * std::cos(a), 2.7f + 3.4f * std::sin(a) });
    }
    white.SmoothLathe(dome, ball, 40);
    for (int i = 0; i < 5; ++i)
    {
        const float x = (x0 + x1) * 0.5f + 1.5f + 2.6f * (float)i;
        metal.Tube({ { x, top + 2.0f, dome.z }, { x, top + 4.0f + 1.7f * (float)((i * 3) % 4), dome.z } }, { 0.12f, 0.04f }, 6);
    }
}

void MakeSmallDome(MeshData& stone, MeshData& glass, V3 base, float radius)
{
    stone.Lathe(base, { { radius * 1.12f, 0.0f }, { radius * 1.12f, 1.2f }, { radius, 1.3f }, { radius, 4.0f }, { radius * 1.07f, 4.2f }, { radius * 1.07f, 4.6f }, { radius * 0.9f, 4.7f },
                        { radius * 0.9f, 5.4f }, { radius * 0.8f, 5.45f }, { radius * 0.8f, 6.1f } }, 64);
    std::vector<P2> cap;
    for (int i = 0; i <= 12; ++i)
    {
        const float a = 1.25f * (float)i / 12.0f;
        cap.push_back({ radius * 0.8f * std::cos(a), 6.1f + radius * 0.34f * std::sin(a) });
    }
    stone.SmoothLathe(base, cap, 64);
    const P2 last = cap.back();
    glass.SmoothLathe(base, { { last.a, last.b }, { last.a * 0.5f, last.b + 0.25f }, { 0.0f, last.b + 0.35f } }, 32);
}

void MakeRowHouse(MeshData& brick, MeshData& trim, MeshData& glass, MeshData& roof, float x0, float x1, float z, float height, Rng& r)
{
    brick.Box({ x0, 0, z - 10.0f }, { x1, height, z }, 1 | 2 | 16 | 32);
    const float mid = (x0 + x1) * 0.5f;
    const bool bay = r.F() < 0.55f;
    const int floors = max(3, (int)(height / 3.4f));
    const float floor = height / (float)floors, half = (x1 - x0) * 0.32f;
    float face = z;
    if (bay) // a projecting bay
    {
        brick.Box({ mid - half, 0, z }, { mid + half, height - floor * 0.6f, z + 1.1f }, 1 | 2 | 16 | 4);
        face = z + 1.1f;
    }
    for (int f = 0; f < floors; ++f)
        for (int i = -1; i <= 1; i += 2)
        {
            const float cx = mid + (float)i * (x1 - x0) * 0.19f, y = floor * (float)f + 0.9f;
            const float wall = bay && y + 1.7f > height - floor * 0.6f ? z : face;
            glass.Quad({ cx - 0.6f, y, wall + 0.04f }, { cx + 0.6f, y, wall + 0.04f }, { cx + 0.6f, y + 1.7f, wall + 0.04f }, { cx - 0.6f, y + 1.7f, wall + 0.04f }, { 0, 0, 1 });
            trim.Box({ cx - 0.75f, y - 0.16f, wall }, { cx + 0.75f, y, wall + 0.16f }, 63 & ~32);
            trim.Box({ cx - 0.75f, y + 1.7f, wall }, { cx + 0.75f, y + 1.95f, wall + 0.12f }, 63 & ~32);
        }
    trim.Box({ x0, height - 0.45f, z - 0.1f }, { x1, height, z + 0.45f }, 63);
    const float ridge = height + r.R(1.6f, 3.2f);
    roof.Quad({ x0, height, z }, { x1, height, z }, { x1, ridge, z - 4.0f }, { x0, ridge, z - 4.0f }, { 0, 4.0f / 4.5f, 2.0f / 4.5f });
    roof.Quad({ x0, ridge, z - 4.0f }, { x1, ridge, z - 4.0f }, { x1, height, z - 10.0f }, { x0, height, z - 10.0f }, { 0, 0.9f, -0.4f });
    for (float x : { x0, x1 }) // gable ends
    {
        const V3 n(x == x0 ? -1.0f : 1.0f, 0, 0);
        const uint32_t k = brick.Vert({ x, height, z }, n);
        brick.Vert({ x, ridge, z - 4.0f }, n);
        brick.Vert({ x, height, z - 10.0f }, n);
        brick.Tri(k, k + 1, k + 2);
    }
    brick.Box({ x0 + 0.3f, height, z - 6.0f }, { x0 + 1.2f, ridge + 1.1f, z - 4.8f }, 63 & ~8);
}

void MakeBridge(MeshData& deck, MeshData& stone, MeshData& iron, float x, float z0, float z1, float width, bool towers)
{
    const float h = width * 0.5f;
    deck.Box({ x - h, -0.55f, z0 }, { x + h, -0.01f, z1 }, 1 | 2 | 4 | 8);
    for (int side = -1; side <= 1; side += 2)
    {
        const float edge = x + (float)side * (h - 0.25f);
        for (float z = z0; z < z1 - 1.0f; z += 6.0f)
        {
            iron.Box({ edge - 0.08f, 0, z - 0.08f }, { edge + 0.08f, 1.1f, z + 0.08f }, 63 & ~8);
            iron.Box({ edge - 0.05f, 1.0f, z }, { edge + 0.05f, 1.1f, min(z + 6.0f, z1) }, 63);
        }
    }
    const float span = 34.0f;
    for (float z = z0 + span; z < z1 - 10.0f; z += span)
    {
        stone.Box({ x - h - 0.4f, -2.2f, z - 2.2f }, { x + h + 0.4f, -0.55f, z + 2.2f }, 1 | 2 | 16 | 32);
        for (int side = -1; side <= 1; side += 2) // rounded cutwaters
            stone.Lathe({ x + (float)side * (h + 0.4f), -2.2f, z }, { { 2.2f, 0.0f }, { 2.2f, 1.65f }, { 0.0f, 2.3f } }, 16);
    }
    if (!towers) return;
    const float mid = (z0 + z1) * 0.5f;
    for (float z : { mid - span * 0.5f, mid + span * 0.5f })
        for (int side = -1; side <= 1; side += 2)
        {
            const V3 base(x + (float)side * (h + 1.2f), -2.2f, z);
            stone.Lathe(base, { { 2.6f, 0.0f }, { 2.3f, 2.4f }, { 2.0f, 9.0f }, { 2.45f, 9.4f }, { 2.45f, 10.1f }, { 1.8f, 10.4f }, { 1.8f, 12.0f }, { 2.1f, 12.3f }, { 1.2f, 13.6f }, { 0.0f, 14.4f } }, 8);
        }
}

} // namespace king::campus
