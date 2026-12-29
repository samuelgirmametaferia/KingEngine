#include "room_scene.h"

#include "../campus/geom.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>

namespace king::demo
{
namespace
{
using campus::MeshData;
using campus::Rng;
using campus::V3;
using namespace campus::shading;

// Surface numbers, the same as in room.hlsl.
enum Surface
{
    WALL, BLACK, DOOR, BEZEL, SCREEN, MARBLE, REDWOOD, VELVET, FUR, CHROME, CARPET, PLASTIC,
    DARK, BEIGE, FRAME, ART, GLASS, CLOTH, STICKER, CEILING, GOLD, ALU, PILLOW, KEYS, SURFACES
};
const float kAlbedo[SURFACES] = { .72f, .04f, .78f, .02f, .02f, .45f, .16f, .14f, .75f, .5f, .35f, .75f,
                                  .03f, .55f, .05f, .5f, .1f, .5f, .4f, .8f, .4f, .5f, .55f, .04f };

struct Solid { V3 lo, hi; float albedo; };

struct Builder
{
    std::vector<MeshData> parts = std::vector<MeshData>(SURFACES);
    std::vector<Solid> solids;
    size_t strands = ~(size_t)0; // the first fur vertex that belongs to a strand

    // A flat piece cut into small cells, so that the baked light has somewhere to live.
    void Panel(int m, V3 o, V3 u, V3 v, V3 n, float cell = 0.03f)
    {
        MeshData& d = parts[m];
        const int a = std::clamp((int)std::ceil(length(u) / cell), 1, 220), b = std::clamp((int)std::ceil(length(v) / cell), 1, 220);
        const uint32_t base = (uint32_t)d.v.size();
        for (int j = 0; j <= b; ++j)
            for (int i = 0; i <= a; ++i) d.Vert(o + u * ((float)i / a) + v * ((float)j / b), n);
        for (int j = 0; j < b; ++j)
            for (int i = 0; i < a; ++i)
            {
                const uint32_t q = base + j * (a + 1) + i;
                d.Tri(q, q + 1, q + a + 2);
                d.Tri(q, q + a + 2, q + a + 1);
            }
    }

    // A box with its edges cut at 45 degrees, which is what catches the light on furniture.
    void Box(int m, V3 lo, V3 hi, float cell = 0.03f, bool solid = true, float bevel = 0.003f)
    {
        const V3 s = hi - lo;
        const float e = std::min({ bevel, s.x * 0.4f, s.y * 0.4f, s.z * 0.4f });
        for (int axis = 0; axis < 3; ++axis)
            for (int side = 0; side < 2; ++side)
            {
                auto at = [&](float a, float b, float c) { return axis == 0 ? V3(a, b, c) : axis == 1 ? V3(c, a, b) : V3(b, c, a); };
                auto get = [&](V3 p, int k) { return k == 0 ? p.x : k == 1 ? p.y : p.z; };
                const int u = (axis + 1) % 3, w = (axis + 2) % 3;
                const float f = side ? get(hi, axis) : get(lo, axis);
                const float u0 = get(lo, u) + e, u1 = get(hi, u) - e, w0 = get(lo, w) + e, w1 = get(hi, w) - e;
                const V3 n = at(side ? 1.f : -1.f, 0, 0);
                Panel(m, at(f, u0, w0), at(0, u1 - u0, 0), at(0, 0, w1 - w0), n, cell);
                // Bevels towards the next axis.
                for (int k = 0; k < 2; ++k)
                {
                    const float g = side ? f - e : f + e, h = k ? u1 + e : u0 - e, hi_ = k ? u1 : u0;
                    const V3 bn = normalize(at(side ? 1.f : -1.f, k ? 1.f : -1.f, 0));
                    Panel(m, at(f, hi_, w0), at(g - f, h - hi_, 0), at(0, 0, w1 - w0), bn, cell);
                }
            }
        if (solid) solids.push_back({ lo, hi, kAlbedo[m] });
    }

    // Any smooth shape: p(u, v) with both from 0 to 1, facing away from `middle(u, v)`.
    void Shape(int m, int nu, int nv, const std::function<V3(float, float)>& p, const std::function<V3(float, float)>& middle)
    {
        MeshData& d = parts[m];
        const uint32_t base = (uint32_t)d.v.size();
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i)
            {
                const float u = (float)i / nu, v = (float)j / nv, h = 1e-3f;
                const V3 c = p(u, v);
                V3 n = cross(p(std::min(u + h, 1.f), v) - p(std::max(u - h, 0.f), v), p(u, std::min(v + h, 1.f)) - p(u, std::max(v - h, 0.f)));
                n = dot(n, n) > 1e-16f ? normalize(n) : normalize(c - middle(u, v));
                if (dot(n, c - middle(u, v)) < 0) n = n * -1.0f;
                d.Vert(c, n);
            }
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i)
            {
                const uint32_t q = base + j * (nu + 1) + i;
                d.Tri(q, q + 1, q + nu + 2);
                d.Tri(q, q + nu + 2, q + nu + 1);
            }
    }

    // A soft cushion: a box whose cross-sections are rounded by the power `k`.
    void Cushion(int m, V3 c, V3 half, float k = 0.45f, int res = 60)
    {
        auto sp = [](float x, float e) { return (x < 0 ? -1.f : 1.f) * std::pow(std::fabs(x), e); };
        Shape(m, res * 2, res, [=](float u, float v) {
            const float a = u * 6.2831853f, b = (v - 0.5f) * 3.1415927f;
            return c + V3(half.x * sp(std::cos(b), k) * sp(std::cos(a), k), half.y * sp(std::sin(b), k), half.z * sp(std::cos(b), k) * sp(std::sin(a), k));
        }, [=](float, float) { return c; });
    }

    void Rod(int m, V3 a, V3 b, float r, int sides = 14) { parts[m].Tube({ a, b }, { r, r }, sides); }

    void Ring(int m, V3 c, float ry, float rz, float thick, float depth)
    {
        Shape(m, 72, 18, [=](float u, float v) {
            const float a = u * 6.2831853f, b = v * 6.2831853f;
            const V3 o(0, std::sin(a), std::cos(a));
            return c + V3(std::cos(b) * depth, o.y * (ry + std::sin(b) * thick), o.z * (rz + std::sin(b) * thick));
        }, [=](float u, float) { const float a = u * 6.2831853f; return c + V3(0, std::sin(a) * ry, std::cos(a) * rz); });
    }

    // Strands standing on a surface; each carries the light of the spot it grows from.
    void Fur(const std::function<V3(float, float)>& p, const std::function<V3(float, float)>& up, int count, float len, uint32_t seed)
    {
        MeshData& d = parts[FUR];
        strands = std::min(strands, d.v.size());
        Rng r{ seed };
        for (int i = 0; i < count; ++i)
        {
            const float u = r.F(), v = r.F();
            const V3 n = up(u, v), o = p(u, v);
            // Neighbours lean the same way, which makes tufts.
            const float cl = std::sin(o.x * 41 + std::sin(o.z * 37) * 2) + std::sin(o.z * 53 + o.x * 19), cm = std::cos(o.z * 47 + std::sin(o.x * 29) * 2);
            const V3 lean = normalize(n * 0.75f + V3(0.30f * cl + r.R(-.35f, .35f), -0.12f, 0.45f * cm + r.R(-.35f, .35f)));
            const float l = len * r.R(0.55f, 1.15f);
            V3 side = cross(lean, V3(r.R(-1, 1), r.R(-1, 1), r.R(-1, 1)));
            side = normalize(side) * r.R(0.0009f, 0.0017f);
            const V3 mid = o + lean * (l * 0.55f), tip = o + normalize(lean + V3(0.15f * cl, -0.45f, 0.2f * cm)) * l;
            const V3 nn = normalize(n + lean * 0.7f);
            const uint32_t a = d.Vert(o - side, nn * 0.62f), b = d.Vert(o + side, nn * 0.62f), c = d.Vert(mid - side * .8f, nn), e = d.Vert(mid + side * .8f, nn), t = d.Vert(tip, nn);
            for (uint32_t k : { a, b, c, c, b, e, c, e, t }) d.idx.push_back(k);
            for (uint32_t k : { b, a, c, b, c, e, e, c, t }) d.idx.push_back(k);
        }
    }
};

// Soft light: two bright rectangles (a window behind the viewer and the ceiling light),
// their shadows, and one bounce off everything in the room.
struct Bake
{
    const std::vector<Solid>& solids;
    std::vector<std::pair<V3, float>> lamps; // point, strength
    std::vector<V3> dirs;                    // cosine weighted, around +Z
    static constexpr float X0 = -1.5f, X1 = 2.5f, Y0 = -0.598f, Y1 = 2.05f, Z0 = -5.0f, Z1 = 0.33f;

    explicit Bake(const std::vector<Solid>& s) : solids(s)
    {
        for (int i = 0; i < 48; ++i)
        {
            const float a = (i + .5f) / 48, b = std::fmod((i + .5f) * 0.61803399f, 1.f);
            lamps.push_back({ V3(-1.35f + a * 2.2f, 0.2f + b * 1.6f, Z0 + .02f), 3.3f });
        }
        for (int i = 0; i < 24; ++i)
        {
            const float a = (i + .5f) / 24, b = std::fmod((i + .5f) * 0.61803399f, 1.f);
            lamps.push_back({ V3(-0.6f + a * 0.9f, Y1 - .03f, -2.3f + b * 0.9f), 0.95f });
        }
        for (int i = 0; i < 144; ++i)
        {
            const float r = std::sqrt((i + .5f) / 144), t = i * 2.3999632f;
            dirs.push_back(V3(r * std::cos(t), r * std::sin(t), std::sqrt(std::max(0.f, 1 - r * r))));
        }
    }

    // Distance to the nearest solid; `which` gets its number.
    float Hit(V3 o, V3 d, float far, int* which = nullptr) const
    {
        const V3 inv(1 / (std::fabs(d.x) < 1e-7f ? 1e-7f : d.x), 1 / (std::fabs(d.y) < 1e-7f ? 1e-7f : d.y), 1 / (std::fabs(d.z) < 1e-7f ? 1e-7f : d.z));
        float best = far;
        for (size_t i = 0; i < solids.size(); ++i)
        {
            const Solid& s = solids[i];
            const float x0 = (s.lo.x - o.x) * inv.x, x1 = (s.hi.x - o.x) * inv.x, y0 = (s.lo.y - o.y) * inv.y, y1 = (s.hi.y - o.y) * inv.y,
                        z0 = (s.lo.z - o.z) * inv.z, z1 = (s.hi.z - o.z) * inv.z;
            const float n = std::max({ std::min(x0, x1), std::min(y0, y1), std::min(z0, z1) });
            const float f = std::min({ std::max(x0, x1), std::max(y0, y1), std::max(z0, z1) });
            // Starting inside a solid does not count: soft shapes poke out of their boxes.
            if (n > 1e-4f && n < f && n < best) { best = n; if (which) *which = (int)i; if (!which) return n; }
        }
        return best;
    }

    float Direct(V3 p, V3 n, int step) const
    {
        float sum = 0;
        int count = 0;
        for (size_t i = 0; i < lamps.size(); i += step, ++count)
        {
            V3 d = lamps[i].first - p;
            const float r2 = dot(d, d), r = std::sqrt(r2);
            d = d * (1 / r);
            const float c = dot(n, d);
            if (c <= 0) continue;
            const float own = i < 48 ? std::max(0.f, -d.z) : std::max(0.f, d.y);
            const float e = lamps[i].second * c * own / (0.35f + r2);
            if (e > 1e-4f && Hit(p, d, r - .02f) >= r - .02f) sum += e;
        }
        return count ? sum / count : 0;
    }

    float Irradiance(V3 p, V3 n) const
    {
        p = p + n * 0.0025f;
        const V3 t = normalize(cross(std::fabs(n.y) < .9f ? V3(0, 1, 0) : V3(1, 0, 0), n)), b = cross(n, t);
        float e = Direct(p, n, 1) * 3.2f, bounce = 0;
        for (const V3& q : dirs)
        {
            const V3 d = t * q.x + b * q.y + n * q.z;
            // Walls, floor and ceiling.
            const float tx = d.x > 0 ? (X1 - p.x) / d.x : d.x < 0 ? (X0 - p.x) / d.x : 1e9f, ty = d.y > 0 ? (Y1 - p.y) / d.y : d.y < 0 ? (Y0 - p.y) / d.y : 1e9f,
                        tz = d.z > 0 ? (Z1 - p.z) / d.z : d.z < 0 ? (Z0 - p.z) / d.z : 1e9f;
            const float wall = std::min({ tx, ty, tz });
            int which = -1;
            const float h = Hit(p, d, wall, &which);
            float albedo;
            V3 hn;
            if (which >= 0)
            {
                albedo = solids[which].albedo;
                const V3 x = p + d * h, c = (solids[which].lo + solids[which].hi) * .5f, s = (solids[which].hi - solids[which].lo) * .5f;
                const V3 k((x.x - c.x) / s.x, (x.y - c.y) / s.y, (x.z - c.z) / s.z);
                hn = std::fabs(k.x) > std::fabs(k.y) && std::fabs(k.x) > std::fabs(k.z) ? V3(k.x > 0 ? 1.f : -1.f, 0, 0) : std::fabs(k.y) > std::fabs(k.z) ? V3(0, k.y > 0 ? 1.f : -1.f, 0) : V3(0, 0, k.z > 0 ? 1.f : -1.f);
            }
            else
            {
                albedo = wall == ty && d.y < 0 ? .30f : .72f;
                hn = wall == tx ? V3(d.x > 0 ? -1.f : 1.f, 0, 0) : wall == ty ? V3(0, d.y > 0 ? -1.f : 1.f, 0) : V3(0, 0, d.z > 0 ? -1.f : 1.f);
            }
            bounce += albedo * (Direct(p + d * (h - .004f), hn, 9) * 3.2f + 0.30f);
        }
        return (e + bounce / dirs.size() * 1.15f) * 1.34f;
    }
};

float Bump(float x) { return x < 0 ? 0 : x > 1 ? 1 : x * x * (3 - 2 * x); }

void Furnish(Builder& b)
{
    const float F = Bake::Y0, W = Bake::Z1, L = Bake::X0, FZ = -0.07f;
    // The room itself.
    b.Panel(WALL, { L, F, W }, { 4.0f, 0, 0 }, { 0, 2.65f, 0 }, { 0, 0, -1 }, .02f);
    b.Panel(WALL, { L, F, W }, { 0, 0, -5.33f }, { 0, 2.65f, 0 }, { 1, 0, 0 }, .025f);
    b.Panel(CARPET, { L, F, W }, { 4.0f, 0, 0 }, { 0, 0, -5.33f }, { 0, 1, 0 }, .03f);
    b.Panel(CEILING, { L, 2.05f, W }, { 4.0f, 0, 0 }, { 0, 0, -5.33f }, { 0, -1, 0 }, .08f);

    // Cabinets either side of the television.
    auto cabinet = [&](float x0, float x1, bool handleRight) {
        b.Box(BLACK, { x0, .345f, FZ - .004f }, { x1, .405f, W });               // top with studs
        b.Box(BLACK, { x0, -.19f, FZ + .016f }, { x1, .345f, W });               // body
        const float d0 = handleRight ? x0 : x0 + .008f, d1 = handleRight ? x1 - .004f : x1;
        b.Box(DOOR, { d0, -.165f, FZ }, { d1, .336f, FZ + .015f }, .015f);
        for (int i = 0; i < 4; ++i)
        {
            const float x = x0 + (x1 - x0) * (.085f + .275f * i);
            b.Shape(CHROME, 20, 10, [=](float u, float v) { const float a = u * 6.2831853f, r = std::sin(v * 1.5707963f); return V3(x + .0085f * r * std::cos(a), .372f + .0085f * r * std::sin(a), FZ - .004f - .007f * std::cos(v * 1.5707963f)); },
                    [=](float, float) { return V3(x, .372f, FZ); });
        }
        const float hx = handleRight ? x1 - .042f : x0 + .034f;
        std::vector<V3> path;
        std::vector<float> rad;
        for (int i = 0; i <= 24; ++i)
        {
            const float t = i / 24.f;
            path.push_back({ hx + .006f * std::sin(t * 6.283f), .160f - t * .160f, FZ - .024f * std::pow(std::sin(t * 3.1415927f), .35f) - .002f });
            rad.push_back(.0065f + .003f * std::fabs(std::cos(t * 3.1415927f)));
        }
        b.parts[DARK].Tube(path, rad, 12);
    };
    cabinet(-.990f, -.632f, true);
    cabinet(.574f, .924f, false);
    // The white doors reach further than the dark carcass on the TV side.
    b.Box(BLACK, { -.632f, -.19f, FZ + .02f }, { -.560f, .385f, W });
    b.Box(STICKER, { .772f, .262f, FZ - .001f }, { .806f, .286f, FZ }, .01f, false);

    // Long low unit: top board, back, drawers, open bays and plinth.
    b.Box(BLACK, { -.990f, -.215f, FZ - .012f }, { .960f, -.19f, W });
    b.Box(BLACK, { -.990f, -.46f, FZ + .04f }, { .960f, -.215f, W });
    b.Box(BLACK, { -.990f, -.50f, FZ - .012f }, { .960f, -.46f, W });
    b.Box(BLACK, { -.97f, F, FZ + .05f }, { .94f, -.50f, W });
    for (float x : { -.99f, -.60f, -.285f, .150f, .490f, .936f }) b.Box(BLACK, { x, -.46f, FZ - .004f }, { x + .018f, -.215f, FZ + .05f });
    auto drawer = [&](float x0, float x1) {
        b.Box(DOOR, { x0, -.45f, FZ - .006f }, { x1, -.228f, FZ + .012f }, .015f);
        const float c = (x0 + x1) * .5f;
        std::vector<V3> path;
        std::vector<float> rad;
        for (int i = 0; i <= 20; ++i)
        {
            const float t = i / 20.f;
            path.push_back({ c - .08f + .16f * t, -.330f - .006f * std::sin(t * 3.1415927f), FZ - .006f - .022f * std::pow(std::sin(t * 3.1415927f), .35f) });
            rad.push_back(.0075f);
        }
        b.parts[DARK].Tube(path, rad, 10);
    };
    drawer(-.972f, -.600f);
    drawer(-.272f, .146f);
    drawer(.508f, .934f);

    // Television on its glass shelf.
    const float TW = .565f, TH = .66f, bz = .012f;
    b.Box(BEZEL, { -TW, 0, .003f }, { TW, TH, .035f }, .03f);
    b.Box(BEZEL, { -TW * .8f, .08f, .035f }, { TW * .8f, TH * .8f, .075f }, .04f);
    b.Box(BEZEL, { -TW, 0, -.004f }, { TW, bz * 1.35f, .003f }, .02f, false, .001f);
    b.Box(BEZEL, { -TW, TH - bz, -.004f }, { TW, TH, .003f }, .02f, false, .001f);
    b.Box(BEZEL, { -TW, 0, -.004f }, { -TW + bz, TH, .003f }, .02f, false, .001f);
    b.Box(BEZEL, { TW - bz, 0, -.004f }, { TW, TH, .003f }, .02f, false, .001f);
    b.Panel(SCREEN, { -TW, 0, .001f }, { 2 * TW, 0, 0 }, { 0, TH, 0 }, { 0, 0, -1 }, .03f);
    for (float x : { -.36f, .36f }) { b.Rod(BEZEL, { x, .02f, .02f }, { x - .05f, -.052f, -.05f }, .008f); b.Rod(BEZEL, { x, .02f, .02f }, { x + .05f, -.052f, .11f }, .008f); }
    b.Box(GLASS, { -.66f, -.062f, FZ - .03f }, { .575f, -.054f, W - .03f }, .03f, true, .002f);
    for (float x : { -.45f, .36f })
        for (float z : { FZ + .02f, .15f })
        {
            const float h = -.062f + .19f;
            b.parts[DARK].SmoothLathe({ x, -.19f, z }, { { .026f, 0 }, { .028f, h * .06f }, { .016f, h * .12f }, { .019f, h * .2f }, { .031f, h * .34f }, { .034f, h * .5f }, { .031f, h * .66f }, { .019f, h * .8f }, { .016f, h * .88f }, { .027f, h * .94f }, { .027f, h } }, 28);
            b.solids.push_back({ { x - .025f, -.19f, z - .025f }, { x + .025f, -.062f, z + .025f }, .04f });
        }
    b.Box(DARK, { -.16f, -.188f, -.03f }, { .15f, -.165f, .2f }, .02f);
    b.Box(DARK, { -.15f, -.161f, -.02f }, { .145f, -.140f, .2f }, .02f);
    b.Box(DARK, { .06f, -.053f, .0f }, { .22f, -.028f, .1f }, .02f);
    // Mac mini with its cable.
    b.Box(ALU, { -.705f, -.052f, -.115f }, { -.585f, -.008f, .01f }, .01f, true, .008f);
    b.Box(BLACK, { -.72f, -.066f, -.12f }, { -.55f, -.052f, .1f });
    {
        std::vector<V3> p;
        std::vector<float> r;
        const V3 k[] = { { -.70f, -.03f, -.115f }, { -.735f, -.035f, -.14f }, { -.745f, -.09f, -.15f }, { -.735f, -.20f, -.15f }, { -.72f, -.34f, -.17f }, { -.70f, -.44f, -.24f }, { -.60f, -.45f, -.40f }, { -.47f, -.33f, -.60f }, { -.36f, -.17f, -.71f }, { -.30f, -.142f, -.78f }, { -.255f, -.142f, -.85f }, { -.28f, -.142f, -.92f }, { -.33f, -.142f, -.93f } };
        const int n = (int)(sizeof(k) / sizeof(k[0]));
        for (int i = 0; i < (n - 1) * 8; ++i)
        {
            const int a = i / 8;
            const float t = (i % 8) / 8.f;
            const V3 p0 = k[std::max(a - 1, 0)], p1 = k[a], p2 = k[a + 1], p3 = k[std::min(a + 2, n - 1)];
            p.push_back((p1 * 2.f + (p2 - p0) * t + (p0 * 2.f - p1 * 5.f + p2 * 4.f - p3) * (t * t) + (p1 * 3.f - p0 - p2 * 3.f + p3) * (t * t * t)) * .5f);
            r.push_back(.0032f);
        }
        b.parts[PLASTIC].Tube(p, r, 8);
    }
    // Router and the beige regulator on the left cabinet.
    b.Box(PLASTIC, { -.90f, .407f, .02f }, { -.70f, .437f, .13f }, .02f, true, .006f);
    for (float x : { -.865f, -.735f }) b.Rod(PLASTIC, { x, .43f, .12f }, { x + (x < -.8f ? -.012f : .012f), .625f, .125f }, .005f, 10);
    b.Box(BEIGE, { -.80f, .405f, .16f }, { -.585f, .580f, .32f }, .012f, true, .005f);
    b.Box(BLACK, { -.76f, .580f, .20f }, { -.70f, .588f, .27f }, .02f, false);

    // Pictures across the corner.
    auto picture = [&](V3 a, V3 c, float y0, float y1, float border, float lean) {
        const V3 along = normalize(c - a), out = normalize(V3(along.z, 0, -along.x) * (along.x > -1e-4f ? 1.f : -1.f));
        const float w = length(c - a);
        const V3 up = normalize(V3(0, 1, 0) + out * lean) * (y1 - y0), o(a.x, y0, a.z);
        b.Panel(ART, o + out * .012f, along * w, up, out, .03f);
        auto bar = [&](V3 p, V3 u, V3 v) {
            const float d = .026f;
            b.Panel(FRAME, p + out * d, u, v, out, .02f);
            b.Panel(FRAME, p, u, out * d, normalize(v) * -1.f, .03f);
            b.Panel(FRAME, p + v, u, out * d, normalize(v), .03f);
            b.Panel(FRAME, p, v, out * d, normalize(u) * -1.f, .03f);
            b.Panel(FRAME, p + u, v, out * d, normalize(u), .03f);
        };
        const V3 n = normalize(up);
        bar(o, along * w, n * border);
        bar(o + up - n * border, along * w, n * border);
        bar(o, along * border, up);
        bar(o + along * (w - border), along * border, up);
        // Gold lip inside the frame.
        const float g = .006f;
        for (int k = 0; k < 2; ++k)
        {
            b.Panel(GOLD, o + out * .016f + along * border + n * (k ? (y1 - y0) - border - g : border), along * (w - 2 * border), n * g, out, .05f);
            b.Panel(GOLD, o + out * .016f + n * border + along * (k ? w - border - g : border), along * g, up - n * (2 * border), out, .05f);
        }
    };
    picture({ -1.485f, 0, -.03f }, { -1.165f, 0, .305f }, .58f, 1.12f, .045f, .03f);
    picture({ -1.45f, 0, .02f }, { -1.21f, 0, .275f }, 1.24f, 1.66f, .055f, .03f);
    b.Box(GLASS, { -1.45f, 1.19f, .1f }, { -1.2f, 1.198f, .32f }, .03f, false);
    picture({ L + .002f, 0, -2.06f }, { L + .002f, 0, -1.56f }, .90f, 1.75f, .055f, .02f);

    // Coffee table: thick polished top on a carved red base.
    const float tx0 = -.29f, tx1 = .545f, tz0 = -2.15f, tz1 = -.71f, ty = -.149f;
    {
        const std::vector<campus::P2> rim = { { 0, ty - .058f }, { .004f, ty - .050f }, { .008f, ty - .040f }, { .009f, ty - .028f }, { .008f, ty - .016f }, { .004f, ty - .006f }, { -.001f, ty - .001f }, { -.006f, ty } };
        const std::vector<campus::P2> loop = { { tx0, tz0 }, { tx1, tz0 }, { tx1, tz1 }, { tx0, tz1 } };
        for (size_t i = 0; i < loop.size(); ++i)
        {
            // Cut long edges so the baked light follows them.
            const campus::P2 p = loop[i], q = loop[(i + 1) % 4];
            const V3 e(q.a - p.a, 0, q.b - p.b), out = normalize(V3(e.z, 0, -e.x));
            const float s = dot(out, V3((p.a + q.a) * .5f - (tx0 + tx1) * .5f, 0, (p.b + q.b) * .5f - (tz0 + tz1) * .5f)) > 0 ? 1.f : -1.f;
            for (size_t k = 0; k + 1 < rim.size(); ++k)
            {
                const V3 o0 = out * (s * rim[k].a), o1 = out * (s * rim[k + 1].a);
                const V3 n = normalize(out * (s * (rim[k + 1].b - rim[k].b)) + V3(0, -(rim[k + 1].a - rim[k].a), 0));
                const V3 ce = normalize(e) * std::max(rim[k].a, 0.f);
                b.Panel(MARBLE, V3(p.a, rim[k].b, p.b) + o0 - ce, e + ce * 2.f, V3(0, rim[k + 1].b - rim[k].b, 0) + (o1 - o0), n, .03f);
            }
        }
        b.Panel(MARBLE, { tx0 + .006f, ty, tz0 + .006f }, { tx1 - tx0 - .012f, 0, 0 }, { 0, 0, tz1 - tz0 - .012f }, { 0, 1, 0 }, .012f);
        b.solids.push_back({ { tx0, ty - .058f, tz0 }, { tx1, ty, tz1 }, .42f });
    }
    b.Box(REDWOOD, { tx0 + .02f, -.235f, tz0 + .02f }, { tx1 - .02f, -.207f, tz1 - .02f });
    b.Box(REDWOOD, { tx0 + .05f, F + .03f, tz0 + .05f }, { tx1 - .05f, -.235f, tz1 - .05f });
    for (float x : { tx0 + .055f, tx1 - .055f })
        for (float z : { tz0 + .055f, tz1 - .055f })
            b.parts[REDWOOD].SmoothLathe({ x, F, z }, { { .045f, 0 }, { .05f, .03f }, { .034f, .06f }, { .03f, .10f }, { .05f, .135f }, { .052f, .16f }, { .036f, .185f }, { .038f, .22f }, { .05f, .30f }, { .056f, .36f } }, 36);
    for (float z = tz0 + .16f; z < tz1 - .3f; z += .42f) { b.Box(REDWOOD, { tx1 - .052f, F + .10f, z }, { tx1 - .040f, -.27f, z + .36f }, .03f, false, .006f); b.Rod(DARK, { tx1 - .03f, -.40f, z + .13f }, { tx1 - .03f, -.40f, z + .23f }, .008f); }

    // Keyboard and mouse on the table.
    {
        const V3 o(-.402f, ty, -.987f), u = V3(.268f, 0, -.245f), v = V3(.096f, 0, .100f), n(0, 1, 0);
        const float h = .016f;
        b.Panel(DARK, o + n * h, u, v, n, .01f);
        for (int k = 0; k < 4; ++k)
        {
            const V3 p = k == 0 ? o : k == 1 ? o + u : k == 2 ? o + u + v : o + v, e = k == 0 ? u : k == 1 ? v : k == 2 ? u * -1.f : v * -1.f;
            V3 out = normalize(cross(e, n));
            if (dot(out, p + e * .5f - (o + (u + v) * .5f)) < 0) out = out * -1.f;
            b.Panel(DARK, p, e, n * h, out, .02f);
        }
        for (int r = 0; r < 5; ++r)
            for (int c = 0; c < 15; ++c)
            {
                const float a0 = (c + .10f) / 15 * .96f + .02f, a1 = (c + .90f) / 15 * .96f + .02f, b0 = (r + .12f) / 5 * .92f + .04f, b1 = (r + .88f) / 5 * .92f + .04f;
                const V3 q = o + u * a0 + v * b0 + n * (h + .005f), qu = u * (a1 - a0), qv = v * (b1 - b0);
                b.Panel(KEYS, q, qu, qv, n, .02f);
                for (int s = 0; s < 4; ++s)
                {
                    const V3 p = s == 0 ? q : s == 1 ? q + qu : s == 2 ? q + qu + qv : q + qv, e = s == 0 ? qu : s == 1 ? qv : s == 2 ? qu * -1.f : qv * -1.f;
                    V3 out = normalize(cross(e, n));
                    if (dot(out, p + e * .5f - (q + (qu + qv) * .5f)) < 0) out = out * -1.f;
                    b.Panel(KEYS, p - n * .005f, e, n * .005f, out, .02f);
                }
            }
        const V3 mc(-.262f, ty, -1.622f), mu = normalize(V3(.091f, 0, .052f)), mv = V3(-mu.z, 0, mu.x);
        b.Shape(PLASTIC, 48, 14, [=](float a, float c) { const float t = a * 6.2831853f, r = std::sin(c * 1.5707963f), k = .55f; auto sp = [&](float x) { return (x < 0 ? -1.f : 1.f) * std::pow(std::fabs(x), k + .2f); };
            return mc + mu * (.055f * r * sp(std::cos(t))) + mv * (.028f * r * sp(std::sin(t))) + V3(0, .021f * std::pow(std::cos(c * 1.5707963f), .6f), 0); }, [=](float, float) { return mc; });
    }

    // Grey velvet sofa along the left wall, with rolled arms and red scrolls.
    auto top = [](float z) { return .41f - .43f * std::pow(std::fabs(z + 1.22f) / .90f, 2.3f); };
    b.Shape(VELVET, 120, 80, [=](float u, float v) {
        const float z = -2.10f + u * 1.76f, a = v * 3.1415927f, h = std::max(top(z), -.1f), y0 = -.45f, end = std::pow(std::max(0.f, 1 - std::pow(std::fabs(u * 2 - 1), 9.f)), .5f);
        const float s = std::sin(a), c = std::cos(a);
        const float fold = .012f * std::sin((z + 1.22f) * 9.f) * s;
        return V3(-1.245f - (c < 0 ? -1.f : 1.f) * -.20f * std::pow(std::fabs(c), .55f) * end + fold, y0 + (h - y0) * std::pow(s, .42f), z);
    }, [=](float u, float) { return V3(-1.245f, -.25f, -2.10f + u * 1.76f); });
    b.solids.push_back({ { -1.43f, F, -2.0f }, { -1.07f, .20f, -.5f }, .14f });
    b.solids.push_back({ { -1.40f, .20f, -1.75f }, { -1.10f, .36f, -.75f }, .14f });
    auto arm = [&](float z, float ry, float rz, float y) {
        b.Shape(VELVET, 70, 72, [=](float u, float v) {
            const float a = v * 6.2831853f, x = -1.30f + u * .845f, k = 1 + .10f * std::sin(u * 3.1415927f) - .18f * Bump((u - .93f) / .07f);
            return V3(x, y + .05f * (1 - u) + ry * k * std::sin(a), z + rz * k * std::cos(a));
        }, [=](float u, float) { return V3(-1.30f + u * .845f, y + .05f * (1 - u), z); });
        b.Box(VELVET, { -1.30f, F + .05f, z - rz * .72f }, { -.485f, y, z + rz * .72f }, .03f, false, .02f);
        b.solids.push_back({ { -1.30f, F, z - rz * .8f }, { -.47f, y + ry * .7f, z + rz * .8f }, .14f });
        b.Ring(REDWOOD, { -.452f, y, z }, ry * .84f, rz * .84f, .042f, .03f);
        b.Box(REDWOOD, { -.478f, F + .02f, z - .055f }, { -.440f, y - ry * .8f, z + .055f }, .02f, true, .012f);
        b.Shape(VELVET, 40, 12, [=](float u, float v) { const float a = u * 6.2831853f, r = std::sin(v * 1.5707963f); return V3(-.462f + .018f * std::cos(v * 1.5707963f), y + ry * .84f * r * std::sin(a), z + rz * .84f * r * std::cos(a)); }, [=](float, float) { return V3(-.6f, y, z); });
        b.Ring(GOLD, { -.436f, y - ry * .86f, z }, .024f, .024f, .008f, .008f);
        b.Shape(GOLD, 24, 8, [=](float u, float v) { const float a = u * 6.2831853f, r = std::sin(v * 1.5707963f); return V3(-.436f + .012f * std::cos(v * 1.5707963f), y - ry * .86f + .02f * r * std::sin(a), z + .02f * r * std::cos(a)); }, [=](float, float) { return V3(-.5f, y - ry * .86f, z); });
    };
    arm(-.60f, .165f, .185f, -.115f);
    arm(-2.10f, .185f, .20f, -.12f);
    b.Cushion(VELVET, { -.83f, -.375f, -1.35f }, { .36f, .165f, .60f }, .35f);
    b.solids.push_back({ { -1.1f, F, -1.95f }, { -.50f, -.235f, -.75f }, .4f });
    b.Cushion(VELVET, { -1.09f, -.03f, -1.02f }, { .09f, .19f, .30f }, .5f);
    b.Cushion(VELVET, { -1.09f, -.03f, -1.62f }, { .09f, .19f, .28f }, .5f);
    // White throw over the seat.
    auto seat = [](float u, float v) {
        const float s = v * .84f, z = -1.93f + u * 1.17f;
        const float edge = .56f, w = .012f * std::sin(z * 17) + .008f * std::sin(z * 31 + s * 9);
        if (s < edge) return V3(-1.05f + s, -.200f + .03f * Bump(1 - s / .2f) + w, z);
        const float t = (s - edge) / .28f;
        return V3(-1.05f + edge + .055f * std::sin(std::min(t * 2.2f, 1.f) * 1.5707963f), -.200f + w - .24f * Bump(t * .9f) - .03f * t, z);
    };
    auto seatUp = [=](float u, float v) { const float h = .02f; const V3 n = normalize(cross(seat(u, std::min(v + h, 1.f)) - seat(u, std::max(v - h, 0.f)), seat(std::min(u + h, 1.f), v) - seat(std::max(u - h, 0.f), v))); return n.y + n.x < 0 ? n * -1.f : n; };
    b.Shape(FUR, 90, 70, seat, [=](float u, float v) { return seat(u, v) - seatUp(u, v); });

    // Laptop on the throw.
    {
        const V3 h0(-.93f, -.150f, -1.42f), hu(.17f, .0f, .30f), hv(.225f, .004f, -.115f), n(0, 1, 0);
        const V3 up = normalize(V3(-.30f, 1, .16f)) * .215f, face = normalize(cross(hu, up));
        const V3 f = dot(face, V3(1, 0, -.5f)) > 0 ? face : face * -1.f;
        b.Panel(ALU, h0 + n * .012f, hu, hv, n, .02f);
        b.Panel(ALU, h0 + hv, hu, n * .012f, normalize(V3(hv.x, 0, hv.z)), .03f);
        b.Panel(KEYS, h0 + n * .013f + hu * .06f + hv * .10f, hu * .88f, hv * .48f, n, .02f);
        b.Panel(DARK, h0 + n * .012f + f * .004f, hu, up, f, .03f);
        b.Panel(ALU, h0 + n * .012f, hu, up, f * -1.f, .03f);
    }
    // Pillow against the back.
    b.Shape(PILLOW, 60, 60, [](float u, float v) {
        const float a = u * 2 - 1, c = v * 2 - 1, puff = std::pow(std::max(0.f, (1 - a * a) * (1 - c * c)), .45f);
        const V3 ax = normalize(V3(.25f, .1f, .95f)), ay = normalize(V3(-.45f, .87f, .1f)), n = normalize(cross(ay, ax));
        return V3(-.86f, -.02f, -1.78f) + ax * (a * .20f * (1 - .08f * c * c)) + ay * (c * .18f * (1 - .08f * a * a)) + n * (.06f * puff);
    }, [](float, float) { return V3(-1.2f, -.2f, -1.8f); });

    // The other armchair on the right, with a throw.
    b.Cushion(VELVET, { 1.18f, -.30f, -.93f }, { .34f, .26f, .17f }, .55f);
    b.solids.push_back({ { .9f, F, -1.05f }, { 1.5f, -.09f, -.8f }, .14f });
    auto chair = [](float u, float v) { const float a = (u - .5f) * 2.6f, r = .30f; return V3(1.22f + r * 1.15f * std::sin(a), -.36f + .20f * std::cos(a) + .02f * std::sin(v * 14), -1.10f - v * .7f); };
    b.Shape(FUR, 50, 40, chair, [](float, float v) { return V3(1.22f, -.7f, -1.10f - v * .7f); });
    b.Fur(seat, seatUp, 150000, .058f, 77);
    b.Fur(chair, [=](float u, float) { const float a = (u - .5f) * 2.6f; return normalize(V3(std::sin(a), std::cos(a), 0)); }, 60000, .075f, 131);

    // Woven cloth hanging by the right cabinet.
    b.Shape(CLOTH, 90, 60, [](float u, float v) { const float x = .905f + u * .30f + .05f * v, drop = .20f - .85f * v; return V3(x - .02f * v, drop - .10f * u * (1 - v), -.10f - .10f * u + .018f * std::sin(u * 21 + v * 3) * (.3f + v)); },
            [](float u, float v) { return V3(.9f + u * .3f, .2f - .85f * v, .5f); });
    b.solids.push_back({ { .95f, F, -.16f }, { 1.25f, .1f, -.08f }, .4f });

    // Wall lamp above the pictures.
    b.Shape(PLASTIC, 40, 24, [](float u, float v) { const float a = u * 6.2831853f, r = .035f + .045f * Bump(v); return V3(-1.05f + r * std::cos(a), 1.60f + .14f * v, .22f + r * std::sin(a)); }, [](float, float v) { return V3(-1.05f, 1.6f + .14f * v, .22f); });
    b.Rod(DARK, { -1.05f, 1.55f, .32f }, { -1.05f, 1.60f, .22f }, .014f);
}

} // namespace

void RoomScene::Build(Scene& scene, float aspect)
{
    const auto start = std::chrono::steady_clock::now();
    king::Entity camera = scene.reg.CreateEntity();
    auto& ct = scene.reg.transforms.Emplace(camera);
    ct.position = { .8327f, .8823f, -3.474f };
    auto& cc = scene.reg.cameras.Emplace(camera);
    cc.primary = true;
    king::PerspectiveParams lens;
    lens.aspect = aspect;
    lens.nearZ = 0.01f;
    lens.farZ = 30.0f;
    cc.camera.SetPerspective(lens);
    cc.camera.SetPosition(ct.position);

    std::error_code error;
    const std::string picture = std::filesystem::absolute("assets/room/" + mPicture + ".png", error).string();

    Builder b;
    Furnish(b);

    // Each vertex stores its light in the length of its normal.
    const Bake bake(b.solids);
    std::vector<std::pair<MeshData*, size_t>> jobs;
    size_t total = 0;
    for (MeshData& m : b.parts)
    {
        total += m.v.size();
        for (size_t i = 0; i < m.v.size(); i += 500) jobs.push_back({ &m, i });
    }
    std::atomic<size_t> next{ 0 };
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency()); ++t)
        workers.emplace_back([&] {
            for (size_t j; (j = next++) < jobs.size();)
            {
                MeshData& m = *jobs[j].first;
                const bool fur = &m == &b.parts[FUR];
                float shared = 0;
                for (size_t i = jobs[j].second; i < std::min(m.v.size(), jobs[j].second + 500); ++i)
                {
                    auto& v = m.v[i];
                    const float keep = length(v.n);
                    const V3 n = v.n * (1 / keep);
                    // The five corners of a strand share the light at its root.
                    const bool strand = fur && i >= b.strands;
                    if (!strand || (i - b.strands) % 5 == 0 || i == jobs[j].second)
                        shared = bake.Irradiance(fur ? v.p + V3(0, .03f, 0) : v.p, fur ? normalize(n + V3(0, .6f, 0)) : n);
                    v.n = n * std::max(.004f, shared * keep);
                }
            }
        });
    for (auto& w : workers) w.join();

    for (int s = 0; s < SURFACES; ++s)
    {
        const MeshData& m = b.parts[s];
        // 16-bit indices: cut into pieces.
        std::vector<int> map(m.v.size(), -1);
        std::vector<uint32_t> used;
        king::Mesh* mesh = nullptr;
        auto open = [&] {
            for (uint32_t i : used) map[i] = -1;
            used.clear();
            king::Entity me = scene.reg.CreateEntity();
            mesh = &scene.reg.meshes.Emplace(me);
            mesh->boundsCenter = { 0, 0, -2 };
            mesh->boundsRadius = 12.0f;
            king::Entity e = scene.reg.CreateEntity();
            scene.reg.transforms.Emplace(e);
            auto& r = scene.reg.renderers.Emplace(e);
            r.mesh = me;
            r.material.shader = "room.hlsl";
            r.material.shadingModel = king::MaterialShadingModel::Pbr;
            r.material.blendMode = king::MaterialBlendMode::Opaque;
            r.material.albedo = { 1, 1, 1, (float)s };
            r.material.textures.albedo = picture;
            r.castsShadows = r.receivesShadows = false;
            r.lightMask = 0xFFFFFFFFu;
        };
        for (size_t i = 0; i + 2 < m.idx.size(); i += 3)
        {
            if (!mesh || mesh->vertices.size() > 65000) open();
            for (int k = 0; k < 3; ++k)
            {
                const uint32_t q = m.idx[i + k];
                if (map[q] < 0)
                {
                    map[q] = (int)mesh->vertices.size();
                    used.push_back(q);
                    king::VertexPN v;
                    v.x = m.v[q].p.x; v.y = m.v[q].p.y; v.z = m.v[q].p.z;
                    v.nx = m.v[q].n.x; v.ny = m.v[q].n.y; v.nz = m.v[q].n.z;
                    mesh->vertices.push_back(v);
                }
                mesh->indices.push_back((uint16_t)map[q]);
            }
        }
    }
    std::printf("[Room] %zu vertices lit in %.1f s\n", total, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
}

void RoomScene::Configure(RenderSettings& settings) const
{
    settings.exposure = 1.0f;
    settings.enableShadows = settings.enablePointShadows = settings.enableSsao = settings.enableVignette = settings.enableBloom = false;
    settings.aoStrength = 0.0f;
}

} // namespace king::demo
