// Offline preview: ray traces the real campus geometry with the shader's material
// functions. Primary visibility with back face culling, sun shadows, pool reflection,
// bloom and ACES tonemapping like the engine's post pass.
//   preview outdir [width] [view ...]
#include "../campus.h"
#include "../geom.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>

// Only the worker count is needed by the registry.
#include "../../king/thread_config.h"
namespace king { const ThreadConfig& GetThreadConfig() { static ThreadConfig c; return c; } }

using namespace king;
using namespace king::campus;
using namespace king::campus::shading;

struct AABB
{
    float3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
    void Add(float3 p)
    {
        lo = { min(lo.x, p.x), min(lo.y, p.y), min(lo.z, p.z) };
        hi = { max(hi.x, p.x), max(hi.y, p.y), max(hi.z, p.z) };
    }
};
struct Node
{
    AABB box;
    int left = 0, start = 0, count = 0;
};

static void BuildBvh(std::vector<Node>& nodes, std::vector<int>& order, const std::vector<AABB>& boxes, int node, int start, int count, int leaf)
{
    AABB b, c;
    for (int i = start; i < start + count; ++i)
    {
        const AABB& a = boxes[order[i]];
        b.Add(a.lo);
        b.Add(a.hi);
        c.Add((a.lo + a.hi) * 0.5f);
    }
    nodes[node].box = b;
    const float3 e = c.hi - c.lo;
    const int axis = e.x > e.y && e.x > e.z ? 0 : (e.y > e.z ? 1 : 2);
    auto key = [&](int i) { const float3 m = boxes[i].lo + boxes[i].hi; return axis == 0 ? m.x : axis == 1 ? m.y : m.z; };
    if (count <= leaf || (axis == 0 ? e.x : axis == 1 ? e.y : e.z) < 1e-6f)
    {
        nodes[node].start = start;
        nodes[node].count = count;
        return;
    }
    const int half = count / 2;
    std::nth_element(order.begin() + start, order.begin() + start + half, order.begin() + start + count, [&](int a, int b2) { return key(a) < key(b2); });
    const int l = (int)nodes.size();
    nodes[node].left = l;
    nodes.emplace_back();
    nodes.emplace_back();
    BuildBvh(nodes, order, boxes, l, start, half, leaf);
    BuildBvh(nodes, order, boxes, l + 1, start + half, count - half, leaf);
}

struct Blas
{
    const Mesh* mesh;
    std::vector<Node> nodes;
    std::vector<int> order;
};
struct Inst
{
    int blas, id;
    float3 pos, tint;
    float c, s;
    float3 scale;
    float rough;
    bool shadows;
};

static std::vector<Blas> gBlas;
static std::vector<Inst> gInst;
static std::vector<Node> gTlas;
static std::vector<int> gOrder;

static float HitBox(const AABB& b, float3 o, float3 inv, float tmax)
{
    float t0 = (b.lo.x - o.x) * inv.x, t1 = (b.hi.x - o.x) * inv.x;
    float tn = min(t0, t1), tf = max(t0, t1);
    t0 = (b.lo.y - o.y) * inv.y, t1 = (b.hi.y - o.y) * inv.y;
    tn = max(tn, min(t0, t1)), tf = min(tf, max(t0, t1));
    t0 = (b.lo.z - o.z) * inv.z, t1 = (b.hi.z - o.z) * inv.z;
    tn = max(tn, min(t0, t1)), tf = min(tf, max(t0, t1));
    return tn <= tf && tf > 0 && tn < tmax ? tn : 1e30f;
}

struct Hit
{
    float t = 1e30f, u = 0, v = 0;
    int inst = -1, tri = 0;
};

template <class F>
static bool Traverse(const std::vector<Node>& nodes, float3 o, float3 inv, const float& tmax, F&& leaf)
{
    int stack[64], sp = 0;
    stack[sp++] = 0;
    while (sp)
    {
        const Node& n = nodes[stack[--sp]];
        if (HitBox(n.box, o, inv, tmax) >= 1e30f) continue;
        if (n.count)
        {
            if (leaf(n.start, n.count)) return true;
        }
        else
        {
            const float a = HitBox(nodes[n.left].box, o, inv, tmax), b = HitBox(nodes[n.left + 1].box, o, inv, tmax);
            if (a < b) { if (b < 1e30f) stack[sp++] = n.left + 1; stack[sp++] = n.left; }
            else { if (a < 1e30f) stack[sp++] = n.left; if (b < 1e30f) stack[sp++] = n.left + 1; }
        }
    }
    return false;
}

static float3 Inv(float3 d)
{
    auto f = [](float v) { return 1.0f / (std::fabs(v) > 1e-9f ? v : 1e-9f); };
    return { f(d.x), f(d.y), f(d.z) };
}

// shadow = any hit, two sided, casters only. Otherwise closest front face.
static bool Trace(float3 o, float3 d, Hit& hit, bool shadow)
{
    return Traverse(gTlas, o, Inv(d), hit.t, [&](int s, int n) {
        for (int k = s; k < s + n; ++k)
        {
            const Inst& in = gInst[gOrder[k]];
            if (shadow && !in.shadows) continue;
            const float3 rel = o - in.pos, dir = d;
            const float3 inv(1.0f / in.scale.x, 1.0f / in.scale.y, 1.0f / in.scale.z);
            const float3 lo = float3(in.c * rel.x - in.s * rel.z, rel.y, in.s * rel.x + in.c * rel.z) * inv;
            const float3 ld = float3(in.c * dir.x - in.s * dir.z, dir.y, in.s * dir.x + in.c * dir.z) * inv;
            const Blas& b = gBlas[in.blas];
            const bool stop = Traverse(b.nodes, lo, Inv(ld), hit.t, [&](int ts, int tn) {
                for (int q = ts; q < ts + tn; ++q)
                {
                    const int tri = b.order[q];
                    const auto* ix = &b.mesh->indices[(size_t)tri * 3];
                    const VertexPN &va = b.mesh->vertices[ix[0]], &vb = b.mesh->vertices[ix[1]], &vc = b.mesh->vertices[ix[2]];
                    const float3 a(va.x, va.y, va.z), e1 = float3(vb.x, vb.y, vb.z) - a, e2 = float3(vc.x, vc.y, vc.z) - a;
                    const float3 p = cross(ld, e2);
                    const float det = dot(e1, p);
                    // cross(e1,e2) points away from the visible side; front faces have det < 0.
                    if (shadow ? std::fabs(det) < 1e-12f : det > -1e-12f) continue;
                    const float id = 1.0f / det;
                    const float3 tv = lo - a;
                    const float u = dot(tv, p) * id;
                    if (u < 0 || u > 1) continue;
                    const float3 qv = cross(tv, e1);
                    const float v = dot(ld, qv) * id;
                    if (v < 0 || u + v > 1) continue;
                    const float t = dot(e2, qv) * id;
                    if (t > 1e-3f && t < hit.t)
                    {
                        hit = { t, u, v, gOrder[k], tri };
                        if (shadow) return true;
                    }
                }
                return false;
            });
            if (stop) return true;
        }
        return false;
    });
}

static float3 Radiance(float3 o, float3 d, float3 cam, float3 sun, int depth)
{
    Hit h;
    Trace(o, d, h, false);
    if (h.inst < 0) return SkyFull(d, sun);
    const Inst& in = gInst[h.inst];
    const Mesh& m = *gBlas[in.blas].mesh;
    const auto* ix = &m.indices[(size_t)h.tri * 3];
    float3 n(0, 0, 0);
    const float w[3] = { 1 - h.u - h.v, h.u, h.v };
    for (int k = 0; k < 3; ++k) n = n + float3(m.vertices[ix[k]].nx, m.vertices[ix[k]].ny, m.vertices[ix[k]].nz) * w[k];
    n = n * float3(1.0f / in.scale.x, 1.0f / in.scale.y, 1.0f / in.scale.z);
    n = normalize(float3(in.c * n.x + in.s * n.z, n.y, -in.s * n.x + in.c * n.z));
    const float3 p = o + d * h.t;
    float vis = 1.0f;
    if (in.id != M_SKY)
    {
        Hit s;
        const float3 l = KeyDir(sun);
        if (Trace(p + n * 0.02f + l * 0.01f, l, s, true)) vis = 0.0f;
    }
    float3 refl(0, 0, 0);
    float has = 0;
    if (in.id == M_WATER && depth == 0)
    {
        const float3 nn = MakeSurface(M_WATER, p, n, in.tint, in.rough, length(p - cam) * PIXEL_ANGLE * 3.0f, sun).normal;
        float3 r = d - nn * (2.0f * dot(d, nn));
        r.y = std::fabs(r.y);
        refl = Radiance(p + float3(0, 0.01f, 0), normalize(r), p, sun, 1);
        has = 1;
    }
    return ShadeSurface(in.id, p, n, in.tint, in.rough, cam, sun, vis, refl, has, float3(1, 1, 1));
}

struct View
{
    const char* name;
    float3 pos, target;
    float fov, hours;
};

int main(int argc, char** argv)
{
    const std::string dir = argc > 1 ? argv[1] : ".";
    const int width = argc > 2 ? std::atoi(argv[2]) : 960, height = width * 9 / 16;
    const Quality q = std::getenv("CAMPUS_LOW") ? Quality::Low : Quality::High;
    const int ss = std::getenv("CAMPUS_SS") ? std::atoi(std::getenv("CAMPUS_SS")) : 1;

    Scene scene;
    Campus c;
    c.Build(scene, q);
    const Stats& st = c.stats;
    std::printf("build %.0f ms, meshes %u, instances %u, batches %u, unique tris %llu, instanced tris %llu, lights %zu\n", st.buildMilliseconds, st.meshes,
                st.instances, st.batches, (unsigned long long)st.uniqueTriangles, (unsigned long long)st.instancedTriangles, c.lights.size());

    // Pose the moving things for the first view asked for, as the app would.
    if (argc > 2 && std::string(argv[2]).find("night") != std::string::npos) c.SetTimeOfDay(scene, 21.5f);
    c.Update(scene, c.spawn, 40.0);

    std::unordered_map<Entity, int> blasOf;
    std::vector<AABB> boxes;
    for (Entity e : c.entities)
    {
        const MeshRenderer& r = *scene.reg.renderers.TryGet(e);
        const Transform& t = *scene.reg.transforms.TryGet(e);
        auto it = blasOf.find(r.mesh);
        if (it == blasOf.end())
        {
            it = blasOf.emplace(r.mesh, (int)gBlas.size()).first;
            Blas b;
            b.mesh = scene.reg.meshes.TryGet(r.mesh);
            std::vector<AABB> tris(b.mesh->indices.size() / 3);
            for (size_t i = 0; i < tris.size(); ++i)
                for (int k = 0; k < 3; ++k)
                {
                    const VertexPN& v = b.mesh->vertices[b.mesh->indices[i * 3 + k]];
                    tris[i].Add({ v.x, v.y, v.z });
                }
            b.order.resize(tris.size());
            for (size_t i = 0; i < tris.size(); ++i) b.order[i] = (int)i;
            b.nodes.emplace_back();
            BuildBvh(b.nodes, b.order, tris, 0, 0, (int)tris.size(), 4);
            gBlas.push_back(std::move(b));
        }
        const float yaw = 2.0f * std::atan2(t.rotation.y, t.rotation.w);
        Inst in{ it->second, (int)(r.material.albedo.w + 0.5f) % M_TEXTURED, { t.position.x, t.position.y, t.position.z },
                 { r.material.albedo.x, r.material.albedo.y, r.material.albedo.z }, std::cos(yaw), std::sin(yaw), { t.scale.x, t.scale.y, t.scale.z }, r.material.roughness, r.castsShadows };
        gInst.push_back(in);
        AABB box;
        const AABB l = gBlas[in.blas].nodes[0].box;
        for (int k = 0; k < 8; ++k)
        {
            const float3 p((k & 1) ? l.hi.x : l.lo.x, (k & 2) ? l.hi.y : l.lo.y, (k & 4) ? l.hi.z : l.lo.z);
            const float3 sp = p * in.scale;
            box.Add(in.pos + float3(in.c * sp.x + in.s * sp.z, sp.y, -in.s * sp.x + in.c * sp.z));
        }
        boxes.push_back(box);
    }
    gOrder.resize(boxes.size());
    for (size_t i = 0; i < boxes.size(); ++i) gOrder[i] = (int)i;
    gTlas.emplace_back();
    BuildBvh(gTlas, gOrder, boxes, 0, 0, (int)boxes.size(), 2);

    const View views[] = {
        { "hero_day", { 0, 1.7f, -55 }, { 0, 17, 70 }, 55, 14.8f },
        { "hero_golden", { -4.0f, 1.7f, -42 }, { 0, 17, 70 }, 55, 16.2f },
        { "hero_night", { 0, 1.7f, -55 }, { 0, 17, 70 }, 55, 21.5f },
        { "frieze_far", { 0, 1.7f, -37 }, { 0, 16, 70 }, 50, 12.0f },
        { "portico", { -14, 1.7f, 45 }, { 4, 13, 70 }, 62, 15.0f },
        { "steps", { -30, 1.7f, 48 }, { -8, 4, 68 }, 62, 11.0f },
        { "court", { -40, 1.7f, 30 }, { 20, 8, 20 }, 66, 13.0f },
        { "corner", { -45, 1.7f, 58 }, { -56, 8, 72 }, 75, 13.0f },
        { "side", { 92, 1.7f, 10 }, { 60, 10, 50 }, 66, 13.0f },
        { "aerial", { 90, 120, -110 }, { 0, 10, 70 }, 50, 14.0f },
        { "tree", { -14, 1.7f, -16 }, { -28, 5.5f, 0 }, 62, 14.0f },
        { "canopy", { -27, 1.7f, -6 }, { -31, 7.5f, 3 }, 60, 14.0f },
        { "bench", { -8.6f, 1.35f, -5.6f }, { -11.3f, 0.5f, -3.6f }, 50, 13.0f },
        { "lamp", { -15.0f, 2.6f, -11.5f }, { -17.6f, 3.1f, -8.4f }, 55, 13.0f },
        { "urn", { 19.0f, 3.9f, 55.0f }, { 23.6f, 3.2f, 59.5f }, 45, 11.0f },
        { "west", { -120, 45, -40 }, { -250, 8, 70 }, 66, 15.0f },
        { "massave", { -165, 2.0f, 40 }, { -115, 18, 82 }, 70, 16.0f },
        { "east", { 70, 40, -30 }, { 220, 35, 90 }, 66, 15.0f },
        { "boston", { 40, 26, -150 }, { 150, 40, -700 }, 55, 16.0f },
        { "boston_night", { 40, 26, -150 }, { 150, 40, -700 }, 55, 21.0f },
        { "street", { -138, 3.5f, -20 }, { -158, 1.0f, 30 }, 62, 16.0f },
        { "street_night", { -138, 3.5f, -20 }, { -158, 1.0f, 30 }, 62, 21.0f },
        { "river_boats", { 40, 9, -150 }, { 40, 1, -300 }, 60, 16.0f },
        { "moths_night", { -15.2f, 3.0f, -10.4f }, { -17.6f, 3.75f, -8.4f }, 45, 21.5f },
        { "gulls", { 0, 1.7f, -30 }, { 0, 40, 40 }, 60, 14.0f },
        { "plan", { 0, 420, 59 }, { 0, 0, 60 }, 50, 12.0f },
        { "south", { 0, 30, 60 }, { 0, 4, -300 }, 60, 15.0f },
    };
    std::vector<View> list(std::begin(views), std::end(views));
    std::vector<std::string> names;
    if (std::getenv("CAMPUS_FLY"))
    {
        list.clear();
        names.reserve(64);
        for (float t = 0; t <= c.FlythroughSeconds(); t += 3.5f)
        {
            const CameraKey k = c.SampleCamera(t);
            names.push_back("fly_" + std::to_string(100 + (int)(t * 2)));
            list.push_back({ names.back().c_str(), { k.position.x, k.position.y, k.position.z }, { k.target.x, k.target.y, k.target.z }, k.fovDegrees, 15.8f });
        }
    }
    for (const View& v : list)
    {
        bool wanted = argc <= 3;
        for (int i = 3; i < argc; ++i) wanted |= std::strcmp(argv[i], v.name) == 0;
        if (!wanted) continue;
        const Float3 s = SunDirection(v.hours);
        const float3 sun(s.x, s.y, s.z);
        const float3 f = normalize(v.target - v.pos), r = normalize(cross(float3(0, 1, 0), f)), u = cross(f, r);
        const float th = std::tan(v.fov * 3.14159265f / 360.0f);
        std::vector<float3> hdr((size_t)width * height);
        std::atomic<int> row{ 0 };
        std::vector<std::thread> pool;
        for (int t = 0; t < 6; ++t)
            pool.emplace_back([&] {
                for (int y; (y = row++) < height;)
                    for (int x = 0; x < width; ++x)
                    {
                        float3 sum(0, 0, 0);
                        for (int sy = 0; sy < ss; ++sy)
                            for (int sx = 0; sx < ss; ++sx)
                            {
                                const float px = ((x + (sx + 0.5f) / ss) / width * 2 - 1) * th * width / height;
                                const float py = (1 - (y + (sy + 0.5f) / ss) / height * 2) * th;
                                sum = sum + Radiance(v.pos, normalize(f + r * px + u * py), v.pos, sun, 0);
                            }
                        hdr[(size_t)y * width + x] = sum * (1.0f / (ss * ss));
                    }
            });
        for (auto& t : pool) t.join();

        // Bloom: quarter resolution bright pass with a separable blur.
        const int bw = width / 4, bh = height / 4;
        std::vector<float3> bloom((size_t)bw * bh), tmp(bloom.size());
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x)
            {
                float3 sum(0, 0, 0);
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 4; ++i)
                    {
                        const float3 h = hdr[(size_t)(y * 4 + j) * width + x * 4 + i];
                        const float l = max(h.x, max(h.y, h.z));
                        sum = sum + h * (max(l - 1.6f, 0.0f) / max(l, 1e-4f));
                    }
                bloom[(size_t)y * bw + x] = sum * (1.0f / 16);
            }
        const int radius = std::max(2, width / 190);
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int y = 0; y < bh; ++y)
                for (int x = 0; x < bw; ++x)
                {
                    float3 sum(0, 0, 0);
                    float wsum = 0;
                    for (int k = -radius * 2; k <= radius * 2; ++k)
                    {
                        const int xx = pass ? x : std::min(bw - 1, std::max(0, x + k)), yy = pass ? std::min(bh - 1, std::max(0, y + k)) : y;
                        const float w = std::exp(-0.5f * (k * k) / (float)(radius * radius));
                        sum = sum + (pass ? tmp : bloom)[(size_t)yy * bw + xx] * w;
                        wsum += w;
                    }
                    (pass ? bloom : tmp)[(size_t)y * bw + x] = sum * (1.0f / wsum);
                }
        }

        const std::string path = dir + "/" + v.name + ".ppm";
        FILE* out = std::fopen(path.c_str(), "wb");
        if (!out) return 1;
        std::fprintf(out, "P6\n%d %d\n255\n", width, height);
        const float exposure = 1.0f + 0.5f * LampsOn(sun);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                float3 h = (hdr[(size_t)y * width + x] + bloom[(size_t)std::min(bh - 1, y / 4) * bw + std::min(bw - 1, x / 4)] * 0.55f) * exposure;
                const float nx = (x + 0.5f) / width - 0.5f, ny = (y + 0.5f) / height - 0.5f;
                h = h * (1.0f - 0.35f * std::pow(std::sqrt(nx * nx + ny * ny) * 1.41f, 2.2f));
                const float in[3] = { h.x, h.y, h.z };
                for (float k : in)
                {
                    const float a = saturate((k * (2.51f * k + 0.03f)) / (k * (2.43f * k + 0.59f) + 0.14f));
                    std::fputc((int)(std::pow(a, 1.0f / 2.2f) * 255.0f + 0.5f), out);
                }
            }
        std::fclose(out);
        std::printf("wrote %s\n", path.c_str());
    }
    return 0;
}
