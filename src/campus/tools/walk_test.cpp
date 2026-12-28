// Walks every reachable part of the campus and fails if the eye ever gets close enough to
// solid geometry for the near plane to cut into it, passes through a surface, or ends up
// inside a building. Pushes in eight directions from every reachable spot, then jumps.
#include "../campus.h"
#include "../survey_data.h"
// Only the worker count is needed by the registry.
#include "../../king/thread_config.h"
namespace king { const ThreadConfig& GetThreadConfig() { static ThreadConfig c; return c; } }

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <deque>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace king;
using namespace king::campus;

namespace
{
constexpr float kNear = 0.1f;          // the app's near plane
constexpr float kFovY = 60.0f;         // vertical field of view
constexpr float kAspect = 2.0f;        // widest window considered
constexpr float kStep = 0.35f;         // flood fill spacing
constexpr float kCell = 1.0f;

struct V { float x, y, z; };
V operator-(V a, V b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
V operator+(V a, V b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
V operator*(V a, float s) { return { a.x * s, a.y * s, a.z * s }; }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

struct Tri { V a, b, c; int material; };

float Distance(V p, const Tri& t)
{
    const V ab = t.b - t.a, ac = t.c - t.a, ap = p - t.a;
    const float d1 = Dot(ab, ap), d2 = Dot(ac, ap);
    auto len = [](V v) { return std::sqrt(Dot(v, v)); };
    if (d1 <= 0 && d2 <= 0) return len(ap);
    const V bp = p - t.b;
    const float d3 = Dot(ab, bp), d4 = Dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return len(bp);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return len(ap - ab * (d1 / (d1 - d3)));
    const V cp = p - t.c;
    const float d5 = Dot(ab, cp), d6 = Dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return len(cp);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return len(ap - ac * (d2 / (d2 - d6)));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) return len(p - (t.b + (t.c - t.b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))));
    const float den = 1.0f / (va + vb + vc);
    return len(p - (t.a + ab * (vb * den) + ac * (vc * den)));
}

bool Crosses(V p, V q, const Tri& t)
{
    const V d = q - p, e1 = t.b - t.a, e2 = t.c - t.a, h = Cross(d, e2);
    const float det = Dot(e1, h);
    if (std::fabs(det) < 1e-9f) return false;
    const V s = p - t.a, k = Cross(s, e1);
    const float u = Dot(s, h) / det, v = Dot(d, k) / det, w = Dot(e2, k) / det;
    return u >= 0 && v >= 0 && u + v <= 1 && w >= 0 && w <= 1;
}

std::vector<Tri> gTris;
std::unordered_map<int64_t, std::vector<int>> gGrid;
int64_t CellKey(int x, int z) { return ((int64_t)x << 32) ^ (uint32_t)z; }

struct Failure { int count = 0; V at{}; int material = 0; const char* what = ""; };
std::map<std::tuple<int, int, int>, Failure> gFailures;
size_t gChecked = 0, gRays = 0;
float gRadius = 0;

void Fail(V p, int material, const char* what)
{
    Failure& f = gFailures[{ (int)std::floor(p.x / 3), (int)std::floor(p.z / 3), material }];
    if (!f.count++) { f.at = p; f.material = material; f.what = what; }
}

bool InSurveyedBuilding(float x, float z)
{
    if (x > -19.0f && x < 19.0f && z > 69.6f && z < 118.0f) return true; // Building 10 behind the colonnade
    for (const survey::Building& b : survey::buildings)
    {
        if (b.ref[0] == '1' && b.ref[1] == '0') continue;
        if (b.kind == 2) continue;
        bool in = false;
        for (int i = 0, j = b.outline.count - 1; i < b.outline.count; j = i++)
        {
            const float ax = b.outline.xz[2 * i], az = b.outline.xz[2 * i + 1], bx = b.outline.xz[2 * j], bz = b.outline.xz[2 * j + 1];
            if ((az > z) != (bz > z) && x < ax + (z - az) * (bx - ax) / (bz - az)) in = !in;
        }
        if (in) return true;
    }
    return false;
}

void Check(const Campus& c, V from, V to)
{
    ++gChecked;
    const auto it = gGrid.find(CellKey((int)std::floor(to.x / kCell), (int)std::floor(to.z / kCell)));
    if (it != gGrid.end())
        for (int i : it->second)
        {
            const Tri& t = gTris[i];
            if (Distance(to, t) < gRadius) Fail(to, t.material, "near plane cuts surface");
            else if (Crosses(from, to, t)) Fail(to, t.material, "passed through surface");
        }
    (void)c;
    if (InSurveyedBuilding(to.x, to.z)) Fail(to, -1, "inside a building");
}

// A back face with a front face a few centimetres behind it is the lining of a thin
// shell showing at a crease, not a hole: the renderer culls it and draws the other.
bool FrontBehind(V eye, V d, float from)
{
    const V p = eye + d * from;
    const auto it = gGrid.find(CellKey((int)std::floor(p.x / kCell), (int)std::floor(p.z / kCell)));
    if (it == gGrid.end()) return false;
    for (int k : it->second)
    {
        const Tri& t = gTris[k];
        const V e1 = t.b - t.a, e2 = t.c - t.a, h = Cross(d, e2);
        const float det = Dot(e1, h);
        if (std::fabs(det) < 1e-9f || Dot(Cross(e1, e2), d) < 0) continue;
        const V s = eye - t.a, q = Cross(s, e1);
        const float u = Dot(s, h) / det, v = Dot(d, q) / det, w = Dot(e2, q) / det;
        if (u >= 0 && v >= 0 && u + v <= 1 && w > from - 0.001f && w < from + 0.03f) return true;
    }
    return false;
}

// Looks around from a spot. Seeing the back of a surface first means there is a hole.
void Look(V eye)
{
    for (int i = 0; i < 64; ++i)
    {
        const float a = 6.2831853f * (float)(i % 16) / 16.0f + 0.05f;
        const float pitch = i < 48 ? (float)(i / 16 - 1) * 0.35f : 0.95f;
        const V d{ std::sin(a) * std::cos(pitch), std::sin(pitch), std::cos(a) * std::cos(pitch) };
        float best = i < 48 ? 14.0f : 45.0f;
        int hit = -1;
        for (float walked = 0; walked < best; walked += 0.5f)
        {
            const V p = eye + d * walked;
            const auto it = gGrid.find(CellKey((int)std::floor(p.x / kCell), (int)std::floor(p.z / kCell)));
            if (it == gGrid.end()) continue;
            for (int k : it->second)
            {
                const Tri& t = gTris[k];
                const V e1 = t.b - t.a, e2 = t.c - t.a, h = Cross(d, e2);
                const float det = Dot(e1, h);
                if (std::fabs(det) < 1e-9f) continue;
                const V s = eye - t.a, q = Cross(s, e1);
                const float u = Dot(s, h) / det, v = Dot(d, q) / det, w = Dot(e2, q) / det;
                if (u < 0 || v < 0 || u + v > 1 || w <= 0 || w >= best) continue;
                best = w;
                hit = k;
            }
        }
        ++gRays;
        if (hit < 0 || gTris[hit].material == 10 || gTris[hit].material == 8 || gTris[hit].material == 12) continue; // leaf cards and open tube ends
        const Tri& t = gTris[hit];
        // Front faces wind so that cross(b - a, c - a) points into the surface.
        if (Dot(Cross(t.b - t.a, t.c - t.a), d) < 0 && !FrontBehind(eye, d, best))
            Fail(eye + d * best, 100 + t.material, "sees the back of a surface");
    }
}

void Collect(const Scene& scene, const Campus& c)
{
    std::unordered_set<Entity> moving;
    for (const Campus::Mover& m : c.movers) moving.insert(m.part, m.part + m.parts);
    for (Entity e : c.entities)
    {
        if (moving.count(e)) continue;
        const MeshRenderer& r = *scene.reg.renderers.TryGet(e);
        const int id = (int)(r.material.albedo.w + 0.5f) % 32;
        if (id == 24) continue; // leaf cards: cut out, and walked through
        if (id == 0 || id == 5 || id == 9) continue; // sky, grass blades, leaves
        const Transform& t = *scene.reg.transforms.TryGet(e);
        const Mesh& m = *scene.reg.meshes.TryGet(r.mesh);
        const V axis{ t.rotation.x, t.rotation.y, t.rotation.z };
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3)
        {
            V v[3];
            for (int k = 0; k < 3; ++k)
            {
                const VertexPN& q = m.vertices[m.indices[i + k]];
                const float x = q.x * t.scale.x, y = q.y * t.scale.y, z = q.z * t.scale.z;
                // Rotated by the whole quaternion: some trees lean.
                const V turned = V{ x, y, z } + Cross(axis, Cross(axis, V{ x, y, z }) + V{ x, y, z } * t.rotation.w) * 2.0f;
                v[k] = V{ t.position.x, t.position.y, t.position.z } + turned;
            }
            const float lx = std::min({ v[0].x, v[1].x, v[2].x }) - 0.6f, hx = std::max({ v[0].x, v[1].x, v[2].x }) + 0.6f;
            const float lz = std::min({ v[0].z, v[1].z, v[2].z }) - 0.6f, hz = std::max({ v[0].z, v[1].z, v[2].z }) + 0.6f;
            if (hx < -260 || lx > 260 || hz < -260 || lz > 260) continue;
            if (std::min({ v[0].y, v[1].y, v[2].y }) > 40.0f) continue;
            const int index = (int)gTris.size();
            gTris.push_back({ v[0], v[1], v[2], id });
            for (int cx = (int)std::floor(lx / kCell); cx <= (int)std::floor(hx / kCell); ++cx)
                for (int cz = (int)std::floor(lz / kCell); cz <= (int)std::floor(hz / kCell); ++cz)
                    gGrid[CellKey(cx, cz)].push_back(index);
        }
    }
}

V ToV(const Float3& p) { return { p.x, p.y, p.z }; }

// Returns the number of failing places.
size_t Run(Quality q)
{
    Scene scene;
    Campus c;
    c.Build(scene, q);
    c.traffic.clear(); // cars move on; the test is of the fixed scene
    gTris.clear();
    gGrid.clear();
    gFailures.clear();
    gChecked = 0;
    gRays = 0;
    // Test against the most detailed meshes, the ones in place when the walker is near.
    for (const Campus::LodItem& item : c.lods) scene.reg.renderers.TryGet(item.entity)->mesh = item.mesh[0];
    Collect(scene, c);

    std::unordered_set<uint64_t> seen;
    std::deque<Float3> open{ c.spawn };
    std::vector<Float3> visited;
    auto key = [](const Float3& p) {
        const uint64_t x = (uint64_t)(int)std::floor(p.x / kStep + 4000.0f), z = (uint64_t)(int)std::floor(p.z / kStep + 4000.0f);
        const uint64_t y = (uint64_t)(int)std::floor(p.y / 0.6f + 100.0f);
        return (x << 32) | (z << 12) | y;
    };
    seen.insert(key(c.spawn));
    const float diagonal = 0.70710678f;
    const float dirs[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { diagonal, diagonal }, { -diagonal, diagonal }, { diagonal, -diagonal }, { -diagonal, -diagonal } };
    while (!open.empty() && visited.size() < 3000000)
    {
        const Float3 start = open.front();
        open.pop_front();
        visited.push_back(start);
        for (const auto& d : dirs)
        {
            Float3 p = start;
            c.verticalSpeed = 0;
            c.Move(p, { d[0] * 4.0f, 0, d[1] * 4.0f }, 0.1f);
            Check(c, ToV(start), ToV(p));
            if (seen.insert(key(p)).second) open.push_back(p);
        }
    }
    // Jumps while pushing: nothing may be entered from above or below.
    for (size_t i = 0; i < visited.size(); i += 7)
    {
        const auto& d = dirs[(i / 7) % 8];
        Float3 p = visited[i];
        c.verticalSpeed = 0;
        for (int frame = 0; frame < 45; ++frame)
        {
            const V before = ToV(p);
            c.Move(p, { d[0] * 4.0f, frame == 0 ? c.jumpSpeed : 0.0f, d[1] * 4.0f }, 1.0f / 60.0f);
            Check(c, before, ToV(p));
        }
    }

    for (size_t i = 0; i < visited.size(); i += 23) Look(ToV(visited[i]));

    float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
    for (const Float3& p : visited)
    {
        lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x);
        lo[1] = std::min(lo[1], p.z); hi[1] = std::max(hi[1], p.z);
    }
    std::printf("%s: %zu spots reached (x %.0f..%.0f, z %.0f..%.0f), %zu positions checked, %zu triangles, %zu sight lines, %zu failing places\n",
                q == Quality::High ? "high" : "low", visited.size(), lo[0], hi[0], lo[1], hi[1], gChecked, gTris.size(), gRays, gFailures.size());
    int shown = 0;
    for (const auto& f : gFailures)
        if (shown++ < 25)
            std::printf("  %s at (%.2f, %.2f, %.2f), material %d, %d times\n", f.second.what, f.second.at.x, f.second.at.y, f.second.at.z, f.second.material, f.second.count);
    return gFailures.size();
}
}

int main()
{
    const float t = std::tan(kFovY * 0.5f * 3.14159265f / 180.0f);
    gRadius = kNear * std::sqrt(1.0f + t * t * (1.0f + kAspect * kAspect)); // farthest near plane corner
    std::printf("clearance required: %.3f m\n", gRadius);
    const size_t failures = Run(Quality::High) + Run(Quality::Low);
    return failures ? 1 : 0;
}
