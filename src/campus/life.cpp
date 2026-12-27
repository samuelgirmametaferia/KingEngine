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
} // namespace

void MakeCar(MeshData& paint, MeshData& glass, MeshData& dark, MeshData& head, MeshData& tail)
{
    // Body shell, then the glazed cabin and a painted roof. Faces +Z.
    Extrude(paint, { { -2.25f, 0.55f }, { -2.05f, 0.32f }, { 2.0f, 0.32f }, { 2.27f, 0.52f }, { 2.22f, 0.74f }, { 1.95f, 0.84f }, { 0.95f, 0.98f }, { -1.55f, 1.02f }, { -2.18f, 0.94f } }, 0.92f, 0.07f, 0.32f, 1.02f);
    Extrude(glass, { { 1.05f, 0.97f }, { 0.35f, 1.42f }, { -1.0f, 1.45f }, { -1.62f, 1.01f } }, 0.83f, 0.17f, 0.97f, 1.45f);
    Extrude(paint, { { 0.40f, 1.40f }, { 0.25f, 1.49f }, { -0.95f, 1.51f }, { -1.08f, 1.43f } }, 0.68f, 0.03f, 1.40f, 1.51f);
    for (float x : { -0.87f, 0.87f })
        for (float z : { -1.45f, 1.45f })
        {
            const float s = x < 0 ? -1.0f : 1.0f;
            const int n = 16;
            for (int i = 0; i < n; ++i)
            {
                const float a = kTau * (float)i / n, b = kTau * (float)(i + 1) / n;
                const V3 pa(0, std::sin(a) * 0.34f, std::cos(a) * 0.34f), pb(0, std::sin(b) * 0.34f, std::cos(b) * 0.34f);
                const V3 c(x, 0.34f, z), out(s * 0.11f, 0, 0);
                dark.Quad(c - out + pa, c + out + pa, c + out + pb, c - out + pb, normalize(pa + pb));
                const uint32_t k = dark.Vert(c + out, { s, 0, 0 });
                dark.Vert(c + out + pa, { s, 0, 0 });
                dark.Vert(c + out + pb, { s, 0, 0 });
                dark.Tri(k, k + 1, k + 2);
            }
        }
    for (float x : { -0.62f, 0.62f })
    {
        head.Box({ x - 0.17f, 0.60f, 2.20f }, { x + 0.17f, 0.74f, 2.285f }, 63);
        tail.Box({ x - 0.19f, 0.70f, -2.285f }, { x + 0.19f, 0.84f, -2.19f }, 63);
    }
}

void MakeBoat(MeshData& hull, MeshData& sail, MeshData& rig)
{
    // A small dinghy, bow toward +Z.
    const std::vector<P2> plan = { { 0.0f, 2.3f }, { 0.55f, 1.3f }, { 0.82f, 0.0f }, { 0.74f, -1.6f }, { 0.62f, -2.0f } };
    for (float s : { -1.0f, 1.0f })
        for (size_t i = 0; i + 1 < plan.size(); ++i)
        {
            const V3 a(s * plan[i].a, 0.45f, plan[i].b), b(s * plan[i + 1].a, 0.45f, plan[i + 1].b);
            const V3 c(s * plan[i + 1].a * 0.45f, -0.1f, plan[i + 1].b * 0.92f), d(s * plan[i].a * 0.45f, -0.1f, plan[i].b * 0.92f);
            hull.Quad(a, b, c, d, normalize(V3(s, -0.5f, 0.15f)));
            TwoSided(hull, V3(0, 0.42f, plan[i].b), a, b, V3(0, 1, 0));
            TwoSided(hull, V3(0, 0.42f, plan[i].b), b, V3(0, 0.42f, plan[i + 1].b), V3(0, 1, 0));
        }
    hull.Quad({ -0.62f, 0.45f, -2.0f }, { 0.62f, 0.45f, -2.0f }, { 0.28f, -0.1f, -1.85f }, { -0.28f, -0.1f, -1.85f }, { 0, 0, -1 });
    rig.Tube({ { 0, 0.4f, 0.35f }, { 0, 6.2f, 0.35f } }, { 0.05f, 0.03f }, 6);
    rig.Tube({ { 0, 1.05f, 0.35f }, { 0.3f, 1.0f, -1.9f } }, { 0.035f, 0.035f }, 5);
    // Sails with a little belly.
    const int n = 8;
    for (int i = 0; i < n; ++i)
    {
        const float t0 = (float)i / n, t1 = (float)(i + 1) / n;
        auto luff = [&](float t) { return V3(0, lerp(1.1f, 6.1f, t), 0.35f); };
        auto leech = [&](float t) { return V3(0.3f * (1.0f - t) + 0.45f * std::sin(t * 3.14159f), lerp(1.05f, 6.1f, t), lerp(-1.85f, 0.35f, t)); };
        TwoSided(sail, luff(t0), leech(t0), leech(t1), V3(1, 0.1f, 0));
        TwoSided(sail, luff(t0), leech(t1), luff(t1), V3(1, 0.1f, 0));
    }
    TwoSided(sail, V3(0, 0.75f, 2.15f), V3(0.25f, 0.95f, 0.45f), V3(0, 4.7f, 0.42f), V3(1, 0.2f, 0.1f));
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
    for (const Campus::Mover& m : c.movers)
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
            yaw = std::atan2(way.x, way.z);
            const float grown = saturate(min(run, length - run) / 10.0f); // no popping at the ends
            scale = V3(grown, grown, grown);
            if (grown > 0.5f && std::fabs(p.x) < 106 && p.z > -178 && p.z < 140)
                for (float at : { -1.45f, 0.0f, 1.45f }) c.traffic.push_back({ p.x + way.x * at, p.z + way.z * at, 0.95f, 0.0f, 1.7f });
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
