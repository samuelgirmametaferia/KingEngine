// Small procedural mesh builder. Triangles are wound to match the engine
// (FrontCounterClockwise, left handed): the winding is derived from the vertex normals.
#pragma once

#include "hlsl_cpu.h"

#include <cstdint>
#include <initializer_list>
#include <vector>

namespace king::campus
{

using V3 = shading::float3;

struct P2
{
    float a, b;
};

struct Rng
{
    uint32_t s;
    float F() // [0,1)
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return (float)(s >> 8) * (1.0f / 16777216.0f);
    }
    float R(float a, float b) { return a + (b - a) * F(); }
};

struct MeshData
{
    struct Vtx
    {
        V3 p, n;
    };
    std::vector<Vtx> v;
    std::vector<uint32_t> idx;
    std::vector<float> card; // cutout meshes: four per vertex, see Mesh::card

    uint32_t Vert(V3 p, V3 n)
    {
        v.push_back({ p, n });
        return (uint32_t)v.size() - 1;
    }

    void Tri(uint32_t a, uint32_t b, uint32_t c)
    {
        using namespace shading;
        const V3 g = cross(v[b].p - v[a].p, v[c].p - v[a].p);
        if (dot(g, g) < 1e-14f) return;
        if (dot(g, v[a].n + v[b].n + v[c].n) > 0.0f) { const uint32_t t = b; b = c; c = t; }
        idx.push_back(a);
        idx.push_back(b);
        idx.push_back(c);
    }

    void Quad(V3 a, V3 b, V3 c, V3 d, V3 n)
    {
        const uint32_t i = Vert(a, n);
        Vert(b, n);
        Vert(c, n);
        Vert(d, n);
        Tri(i, i + 1, i + 2);
        Tri(i, i + 2, i + 3);
    }

    // faces: 1 +X, 2 -X, 4 +Y, 8 -Y, 16 +Z, 32 -Z
    void Box(V3 lo, V3 hi, int faces = 63)
    {
        const float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
        if (faces & 1) Quad({ x1, y0, z0 }, { x1, y0, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { 1, 0, 0 });
        if (faces & 2) Quad({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 });
        if (faces & 4) Quad({ x0, y1, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 1, 0 });
        if (faces & 8) Quad({ x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 });
        if (faces & 16) Quad({ x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 });
        if (faces & 32) Quad({ x0, y0, z0 }, { x1, y0, z0 }, { x1, y1, z0 }, { x0, y1, z0 }, { 0, 0, -1 });
    }

    // Surface of revolution. profile = (radius, height), listed bottom to top on the outside.
    // Each profile segment has hard edges; the sweep around the axis is smooth.
    void Lathe(V3 c, const std::vector<P2>& profile, int segs)
    {
        using namespace shading;
        for (size_t k = 0; k + 1 < profile.size(); ++k)
        {
            const float r0 = profile[k].a, y0 = profile[k].b, r1 = profile[k + 1].a, y1 = profile[k + 1].b;
            float nr = y1 - y0, ny = -(r1 - r0);
            const float l = std::sqrt(nr * nr + ny * ny);
            if (l < 1e-6f) continue;
            nr /= l;
            ny /= l;
            const uint32_t base = (uint32_t)v.size();
            for (int s = 0; s <= segs; ++s)
            {
                const float t = 6.2831853f * (float)s / (float)segs;
                const float ct = std::cos(t), st = std::sin(t);
                const V3 n(ct * nr, ny, st * nr);
                Vert(c + V3(ct * r0, y0, st * r0), n);
                Vert(c + V3(ct * r1, y1, st * r1), n);
            }
            for (int s = 0; s < segs; ++s)
            {
                const uint32_t i = base + (uint32_t)s * 2;
                Tri(i, i + 2, i + 3);
                Tri(i, i + 3, i + 1);
            }
        }
    }

    // As Lathe, but shallow joints in the profile are shaded smooth; sharp ones stay crisp.
    // flutes > 0 ripples the radius by `depth` around the axis.
    void SmoothLathe(V3 c, const std::vector<P2>& profile, int segs, int flutes = 0, float depth = 0.0f)
    {
        using namespace shading;
        if (profile.size() < 2) return;
        std::vector<P2> face(profile.size() - 1); // outward normal per segment (radial, up)
        for (size_t k = 0; k + 1 < profile.size(); ++k)
        {
            float nr = profile[k + 1].b - profile[k].b, ny = -(profile[k + 1].a - profile[k].a);
            const float l = std::sqrt(nr * nr + ny * ny);
            face[k] = l > 1e-6f ? P2{ nr / l, ny / l } : P2{ 1.0f, 0.0f };
        }
        auto joint = [&](size_t seg, size_t other) {
            const P2 a = face[seg], b = face[other];
            if (a.a * b.a + a.b * b.b < 0.55f) return a;
            const float x = a.a + b.a, y = a.b + b.b, l = std::sqrt(x * x + y * y);
            return P2{ x / l, y / l };
        };
        for (size_t k = 0; k + 1 < profile.size(); ++k)
        {
            const P2 n0 = joint(k, k ? k - 1 : k), n1 = joint(k, k + 2 < profile.size() ? k + 1 : k);
            const uint32_t base = (uint32_t)v.size();
            for (int s = 0; s <= segs; ++s)
            {
                const float t = 6.2831853f * (float)s / (float)segs;
                const float ct = std::cos(t), st = std::sin(t);
                float ripple = 0.0f, slope = 0.0f;
                if (flutes > 0)
                {
                    ripple = depth * std::cos(t * (float)flutes);
                    slope = -depth * (float)flutes * std::sin(t * (float)flutes);
                }
                auto put = [&](const P2& p, const P2& n) {
                    const float r = p.a > 0.001f ? p.a + ripple : 0.0f;
                    const float tangent = r > 0.001f ? slope / r : 0.0f;
                    Vert(c + V3(ct * r, p.b, st * r), normalize(V3((ct + st * tangent) * n.a, n.b, (st - ct * tangent) * n.a)));
                };
                put(profile[k], n0);
                put(profile[k + 1], n1);
            }
            for (int s = 0; s < segs; ++s)
            {
                const uint32_t i = base + (uint32_t)s * 2;
                Tri(i, i + 2, i + 3);
                Tri(i, i + 3, i + 1);
            }
        }
    }

    // Extrudes a profile of (outward offset, height) along a path in the XZ plane with
    // mitred corners. Outward is to the right of the travel direction seen from above.
    void Sweep(const std::vector<P2>& path, const std::vector<P2>& profile, bool closed)
    {
        using namespace shading;
        const size_t n = path.size();
        auto segNormal = [&](size_t i) {
            const P2 a = path[i], b = path[(i + 1) % n];
            const V3 d = normalize(V3(b.a - a.a, 0, b.b - a.b));
            return V3(d.z, 0, -d.x);
        };
        std::vector<V3> miter(n);
        for (size_t i = 0; i < n; ++i)
        {
            const bool hasPrev = closed || i > 0;
            const bool hasNext = closed || i + 1 < n;
            const V3 a = hasPrev ? segNormal((i + n - 1) % n) : segNormal(i);
            const V3 b = hasNext ? segNormal(i) : a;
            miter[i] = (a + b) * (1.0f / max(1.0f + dot(a, b), 0.2f));
        }
        const size_t segs = closed ? n : n - 1;
        for (size_t i = 0; i < segs; ++i)
        {
            const size_t j = (i + 1) % n;
            const V3 out = segNormal(i);
            for (size_t k = 0; k + 1 < profile.size(); ++k)
            {
                const P2 p0 = profile[k], p1 = profile[k + 1];
                const float no = p1.b - p0.b, ny = -(p1.a - p0.a);
                if (no * no + ny * ny < 1e-10f) continue;
                const V3 nn = normalize(out * no + V3(0, ny, 0));
                auto at = [&](size_t idx_, P2 pr) { return V3(path[idx_].a, pr.b, path[idx_].b) + miter[idx_] * pr.a; };
                Quad(at(i, p0), at(j, p0), at(j, p1), at(i, p1), nn);
            }
        }
    }

    // Tapered tube through a list of points, smooth shaded.
    void Tube(const std::vector<V3>& pts, const std::vector<float>& radii, int sides)
    {
        using namespace shading;
        const uint32_t base = (uint32_t)v.size();
        V3 a(0, 0, 0);
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const V3 d = normalize(pts[i + 1 < pts.size() ? i + 1 : i] - pts[i > 0 ? i - 1 : 0]);
            // Each ring is turned as little as possible from the last, so a coil never twists.
            V3 side = a - d * dot(a, d);
            if (dot(side, side) < 1e-6f) side = cross(std::fabs(d.y) < 0.95f ? V3(0, 1, 0) : V3(1, 0, 0), d);
            a = normalize(side);
            const V3 b = cross(d, a);
            for (int s = 0; s <= sides; ++s)
            {
                const float t = 6.2831853f * (float)s / (float)sides;
                const V3 n = a * std::cos(t) + b * std::sin(t);
                Vert(pts[i] + n * radii[i], n);
            }
        }
        const uint32_t ring = (uint32_t)sides + 1;
        for (size_t i = 0; i + 1 < pts.size(); ++i)
            for (int s = 0; s < sides; ++s)
            {
                const uint32_t q = base + (uint32_t)i * ring + (uint32_t)s;
                Tri(q, q + 1, q + ring + 1);
                Tri(q, q + ring + 1, q + ring);
            }
    }

    // Double sided diamond leaf or blade segment, sharing one shading normal.
    void Leaf(V3 c, V3 along, V3 across, V3 n)
    {
        const uint32_t i = Vert(c - along, n);
        Vert(c + across, n);
        Vert(c + along, n);
        Vert(c - across, n);
        for (uint32_t k : { 0u, 1u, 2u, 0u, 2u, 3u }) idx.push_back(i + k);
        for (uint32_t k : { 0u, 2u, 1u, 0u, 3u, 2u }) idx.push_back(i + k);
    }
};

} // namespace king::campus
