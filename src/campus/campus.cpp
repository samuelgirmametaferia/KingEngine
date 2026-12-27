#include "campus.h"
#include "geom.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>

namespace king::campus
{
namespace
{
using namespace shading;

constexpr float kPi = 3.14159265f;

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

// Surface look: material id plus a tint. Every unique (mesh, look) pair is one draw.
struct Look
{
    int id;
    V3 tint;
    float rough;
};

const Look kStone{ M_STONE, { 0.50f, 0.44f, 0.345f }, 0.82f };
const Look kTrim{ M_TRIM, { 0.54f, 0.48f, 0.385f }, 0.8f };
const Look kDome{ M_TRIM, { 0.50f, 0.46f, 0.39f }, 0.8f };
const Look kGlass{ M_GLASS, { 0.03f, 0.04f, 0.05f }, 0.05f };
const Look kFrame{ M_FRAME, { 0.05f, 0.06f, 0.055f }, 0.45f };
const Look kGranite{ M_GRANITE, { 0.34f, 0.32f, 0.30f }, 0.7f };
const Look kPaver{ M_PAVER, { 0.30f, 0.27f, 0.24f }, 0.6f };
const Look kRoof{ M_ROOF, { 0.16f, 0.16f, 0.17f }, 0.6f };
const Look kBronze{ M_BRONZE, { 0.23f, 0.14f, 0.07f }, 0.4f };
const Look kLetter{ M_LETTER, { 0.032f, 0.027f, 0.019f }, 0.6f };

class Builder
{
public:
    Scene& scene;
    Campus& campus;
    bool high;
    std::map<std::tuple<int, int, int>, std::pair<MeshData, Look>> merged; // (look, cell)

    // Static geometry is merged per material and per 48 m cell so culling still works.
    MeshData& Static(const Look& look, float x, float z)
    {
        const int cell = (int)std::floor(x / 48.0f + 0.5f) * 1000 + (int)std::floor(z / 48.0f);
        const int key = look.id * 1000000 + (int)(look.tint.x * 255) * 1000 + (int)(look.tint.z * 255);
        auto& slot = merged[{ key, cell, 0 }];
        slot.second = look;
        return slot.first;
    }

    // Uploads mesh data, splitting wherever the 16 bit index range would overflow.
    std::vector<Entity> Upload(const MeshData& data)
    {
        std::vector<Entity> out;
        std::vector<int> remap(data.v.size(), -1);
        std::vector<uint32_t> used;
        size_t tri = 0;
        while (tri < data.idx.size())
        {
            const Entity e = scene.reg.CreateEntity();
            Mesh& m = scene.reg.meshes.Emplace(e);
            V3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            used.clear();
            for (; tri < data.idx.size() && m.vertices.size() < 65530; tri += 3)
                for (int k = 0; k < 3; ++k)
                {
                    const uint32_t src = data.idx[tri + k];
                    if (remap[src] < 0)
                    {
                        remap[src] = (int)m.vertices.size();
                        used.push_back(src);
                        const auto& s = data.v[src];
                        m.vertices.push_back({ s.p.x, s.p.y, s.p.z, s.n.x, s.n.y, s.n.z });
                        lo = { min(lo.x, s.p.x), min(lo.y, s.p.y), min(lo.z, s.p.z) };
                        hi = { max(hi.x, s.p.x), max(hi.y, s.p.y), max(hi.z, s.p.z) };
                    }
                    m.indices.push_back((uint16_t)remap[src]);
                }
            for (uint32_t u : used) remap[u] = -1;
            const V3 c = (lo + hi) * 0.5f;
            m.boundsCenter = { c.x, c.y, c.z };
            m.boundsRadius = length(hi - c);
            out.push_back(e);
        }
        return out;
    }

    // Mesh to be instanced with rotation about Y: its bounds centre must lie on the Y axis.
    std::vector<Entity> UploadInstanced(const MeshData& data)
    {
        auto ids = Upload(data);
        for (Entity e : ids)
        {
            Mesh& m = *scene.reg.meshes.TryGet(e);
            const float off = std::sqrt(m.boundsCenter.x * m.boundsCenter.x + m.boundsCenter.z * m.boundsCenter.z);
            m.boundsCenter.x = 0;
            m.boundsCenter.z = 0;
            m.boundsRadius += off;
        }
        return ids;
    }

    std::string TextureFor(int id) const
    {
        const char* name = id == M_STONE || id == M_TRIM ? "stone" : id == M_PAVER ? "paving" : id == M_GRANITE ? "granite" :
                           id == M_LAWN ? "grass" : id == M_BARK ? "bark" : id == M_BRONZE ? "bronze" : nullptr;
        if (!name || campus.textureDirectory.empty()) return {};
        const std::string path = campus.textureDirectory + "/" + name + ".jpg";
        if (FILE* f = std::fopen(path.c_str(), "rb"))
        {
            std::fclose(f);
            return path;
        }
        return {};
    }

    Entity Instance(Entity mesh, const Look& look, V3 pos = V3(0, 0, 0), float yaw = 0, float scale = 1, bool shadows = true)
    {
        const Entity e = scene.reg.CreateEntity();
        Transform& t = scene.reg.transforms.Emplace(e);
        t.position = { pos.x, pos.y, pos.z };
        t.rotation = { 0, std::sin(yaw * 0.5f), 0, std::cos(yaw * 0.5f) };
        t.scale = { scale, scale, scale };
        MeshRenderer& r = scene.reg.renderers.Emplace(e);
        r.mesh = mesh;
        r.material.albedo = { look.tint.x, look.tint.y, look.tint.z, (float)look.id };
        const std::string texture = TextureFor(look.id);
        if (!texture.empty())
        {
            r.material.textures.albedo = texture;
            r.material.albedo.w += (float)M_TEXTURED;
        }
        r.material.roughness = look.rough;
        r.material.metallic = 0.0f;
        r.material.shader = "campus.hlsl";
        r.castsShadows = shadows && look.id != M_SKY && look.id != M_WATER;
        r.receivesShadows = look.id != M_SKY;
        campus.entities.push_back(e);
        if (look.id == M_GLASS || look.id == M_LAMP || look.id == M_SKYLINE) campus.emissive.push_back(e);
        return e;
    }

    void Instances(const std::vector<Entity>& meshes, const Look& look, V3 pos, float yaw = 0, float scale = 1, bool shadows = true)
    {
        for (Entity m : meshes) Instance(m, look, pos, yaw, scale, shadows);
    }

    void Flush()
    {
        for (auto& kv : merged)
        {
            const Look look = kv.second.second;
            for (Entity m : Upload(kv.second.first))
            {
                const Entity e = Instance(m, look);
                if (look.id == M_WATER)
                {
                    const bool isRiver = scene.reg.meshes.TryGet(m)->boundsCenter.y < -0.5f;
                    (isRiver ? campus.river : campus.pool).surfaces.push_back(e);
                }
            }
        }
        merged.clear();
    }

    void Solid(float x0, float z0, float x1, float z1, float y0, float y1) { campus.boxes.push_back({ x0, z0, x1, z1, y0, y1 }); }
    void Post(float x, float z, float r, float y0, float y1) { campus.posts.push_back({ x, z, r, y0, y1 }); }
};

// ---------------------------------------------------------------------------
// Facade bay: 4.2 m wide, 21 m tall, front face on z = 0 looking toward -Z.
struct BayMeshes
{
    std::vector<Entity> stone, trim, glass, frame;
};

void WindowGrid(MeshData& frame, float x0, float x1, float y0, float y1, float z, int cols, float paneH)
{
    const float t = 0.055f;
    for (int c = 0; c <= cols; ++c)
    {
        const float x = lerp(x0 + t, x1 - t, (float)c / (float)cols);
        frame.Box({ x - t, y0, z - 0.05f }, { x + t, y1, z + 0.03f }, 1 | 2 | 32);
    }
    const int rows = (int)std::floor((y1 - y0) / paneH + 0.5f);
    for (int r = 0; r <= rows; ++r)
    {
        const float y = lerp(y0 + t, y1 - t, (float)r / (float)rows);
        frame.Box({ x0, y - t * 0.7f, z - 0.035f }, { x1, y + t * 0.7f, z + 0.03f }, 4 | 8 | 32);
    }
}

// Wall rectangle on z = front with an opening, plus reveals running back to z = back.
void WallWithHole(MeshData& m, float x0, float x1, float y0, float y1, float hx0, float hx1, float hy0, float hy1, float front, float back)
{
    const V3 n(0, 0, -1);
    auto quad = [&](float a, float b, float c, float d) {
        if (b - a > 0.001f && d - c > 0.001f) m.Quad({ a, c, front }, { b, c, front }, { b, d, front }, { a, d, front }, n);
    };
    quad(x0, hx0, y0, y1);
    quad(hx1, x1, y0, y1);
    quad(hx0, hx1, y0, hy0);
    quad(hx0, hx1, hy1, y1);
    m.Quad({ hx0, hy0, front }, { hx0, hy0, back }, { hx0, hy1, back }, { hx0, hy1, front }, { 1, 0, 0 });
    m.Quad({ hx1, hy0, front }, { hx1, hy0, back }, { hx1, hy1, back }, { hx1, hy1, front }, { -1, 0, 0 });
    m.Quad({ hx0, hy0, front }, { hx1, hy0, front }, { hx1, hy0, back }, { hx0, hy0, back }, { 0, 1, 0 });
    m.Quad({ hx0, hy1, front }, { hx1, hy1, front }, { hx1, hy1, back }, { hx0, hy1, back }, { 0, -1, 0 });
}

// Horizontal moulding running the width of a bay. profile = (projection, height).
void Moulding(MeshData& m, float x0, float x1, const std::vector<P2>& profile)
{
    m.Sweep({ { x0, 0.0f }, { x1, 0.0f } }, profile, false);
}

BayMeshes MakeBay(Builder& b)
{
    MeshData stone, trim, glass, frame;
    const float w = 2.1f;

    // Rusticated ground storey: banded courses with deep channels.
    for (int i = 0; i < 6; ++i)
    {
        const float y0 = 0.62f * (float)i + 0.55f, y1 = y0 + 0.55f;
        const bool win = y0 < 3.45f && y1 > 1.25f;
        if (win)
        {
            stone.Box({ -w, y0, -0.16f }, { -0.85f, y1, 0.0f }, 32 | 4 | 8 | 1);
            stone.Box({ 0.85f, y0, -0.16f }, { w, y1, 0.0f }, 32 | 4 | 8 | 2);
        }
        else
            stone.Box({ -w, y0, -0.16f }, { w, y1, 0.0f }, 32 | 4 | 8);
    }
    stone.Box({ -w, 0.0f, -0.24f }, { w, 0.55f, 0.0f }, 32 | 4);
    WallWithHole(stone, -w, w, 0.55f, 4.6f, -0.8f, 0.8f, 1.2f, 3.5f, -0.09f, 0.38f);
    glass.Quad({ -0.8f, 1.2f, 0.36f }, { 0.8f, 1.2f, 0.36f }, { 0.8f, 3.5f, 0.36f }, { -0.8f, 3.5f, 0.36f }, { 0, 0, -1 });
    WindowGrid(frame, -0.8f, 0.8f, 1.2f, 3.5f, 0.34f, 3, 0.57f);
    trim.Box({ -0.95f, 1.02f, -0.26f }, { 0.95f, 1.2f, 0.0f });
    // Belt course.
    Moulding(trim, -w, w, { { 0.0f, 4.6f }, { 0.22f, 4.62f }, { 0.22f, 4.78f }, { 0.38f, 4.90f }, { 0.38f, 5.10f }, { 0.0f, 5.14f } });

    // Upper storeys: one tall recessed window bay with two spandrels.
    WallWithHole(stone, -w, w, 5.1f, 17.2f, -1.28f, 1.28f, 5.9f, 16.3f, 0.0f, 0.55f);
    Moulding(trim, -1.45f, 1.45f, { { 0.0f, 16.3f }, { 0.12f, 16.34f }, { 0.12f, 16.52f }, { 0.20f, 16.60f }, { 0.0f, 16.66f } });
    trim.Box({ -1.45f, 5.72f, -0.18f }, { 1.45f, 5.9f, 0.0f });
    glass.Quad({ -1.28f, 5.9f, 0.53f }, { 1.28f, 5.9f, 0.53f }, { 1.28f, 16.3f, 0.53f }, { -1.28f, 16.3f, 0.53f }, { 0, 0, -1 });
    const float floors[4] = { 5.9f, 9.25f, 12.75f, 16.3f };
    for (int f = 0; f < 3; ++f)
    {
        const float y0 = floors[f] + (f ? 0.45f : 0.0f), y1 = floors[f + 1] - (f < 2 ? 0.45f : 0.0f);
        WindowGrid(frame, -1.28f, 1.28f, y0, y1, 0.50f, 3, 0.95f);
        if (f < 2)
        {
            const float s0 = floors[f + 1] - 0.45f, s1 = floors[f + 1] + 0.45f;
            trim.Box({ -1.28f, s0, 0.30f }, { 1.28f, s1, 0.53f }, 32 | 4 | 8);
            trim.Box({ -1.05f, s0 + 0.18f, 0.25f }, { 1.05f, s1 - 0.18f, 0.30f }, 32 | 4 | 8 | 1 | 2);
        }
    }
    // Entablature, dentils, cornice and parapet.
    Moulding(trim, -w, w, { { 0.0f, 17.2f }, { 0.34f, 17.22f }, { 0.34f, 17.62f }, { 0.40f, 17.66f }, { 0.40f, 17.76f }, { 0.30f, 17.78f },
                            { 0.30f, 18.55f }, { 0.44f, 18.62f }, { 0.44f, 18.78f } });
    for (int i = 0; i < 12; ++i)
    {
        const float x = -w + 0.35f * (float)i + 0.08f;
        trim.Box({ x, 18.78f, -0.66f }, { x + 0.19f, 19.0f, -0.44f }, 1 | 2 | 8 | 32);
    }
    Moulding(trim, -w, w, { { 0.44f, 18.78f }, { 0.44f, 19.0f }, { 0.92f, 19.02f }, { 0.92f, 19.24f }, { 1.02f, 19.38f }, { 1.02f, 19.46f }, { 0.05f, 19.6f } });
    stone.Box({ -w, 19.55f, -0.05f }, { w, 20.75f, 0.45f }, 32 | 16);
    trim.Box({ -w, 20.75f, -0.14f }, { w, 21.0f, 0.55f }, 32 | 16 | 4 | 8);

    // Pilaster on the left bay edge (the facade's far end gets its own).
    BayMeshes out;
    out.stone = b.UploadInstanced(stone);
    out.glass = b.UploadInstanced(glass);
    out.frame = b.UploadInstanced(frame);
    out.trim = b.UploadInstanced(trim);
    return out;
}

std::vector<Entity> MakePilaster(Builder& b)
{
    MeshData m;
    m.Box({ -0.62f, 5.1f, -0.42f }, { 0.62f, 5.65f, 0.0f }, 63 & ~16);
    m.Box({ -0.52f, 5.65f, -0.36f }, { 0.52f, 5.95f, 0.0f }, 63 & ~16);
    m.Box({ -0.45f, 5.95f, -0.30f }, { 0.45f, 16.35f, 0.0f }, 1 | 2 | 32);
    for (int i = -1; i <= 1; ++i) // raised reeds read as fluting
        m.Box({ (float)i * 0.23f - 0.07f, 6.25f, -0.345f }, { (float)i * 0.23f + 0.07f, 16.05f, -0.30f }, 1 | 2 | 4 | 8 | 32);
    m.Box({ -0.52f, 16.35f, -0.38f }, { 0.52f, 16.55f, 0.0f }, 63 & ~16);
    m.Box({ -0.60f, 16.55f, -0.44f }, { 0.60f, 16.95f, 0.0f }, 63 & ~16);
    for (int s = -1; s <= 1; s += 2) // small volute rolls
        m.Tube({ { (float)s * 0.52f, 16.68f, -0.50f }, { (float)s * 0.52f, 16.68f, -0.40f } }, { 0.19f, 0.19f }, 10),
        m.Box({ (float)s * 0.52f - 0.11f, 16.57f, -0.52f }, { (float)s * 0.52f + 0.11f, 16.79f, -0.49f });
    m.Box({ -0.72f, 16.95f, -0.50f }, { 0.72f, 17.2f, 0.0f }, 63 & ~16);
    return b.UploadInstanced(m);
}

// Places a run of bays. start = left end as seen from outside, yaw rotates local -Z outward.
struct Facades
{
    BayMeshes bay;
    std::vector<Entity> pilaster;

    void Run(Builder& b, V3 start, float yaw, int count) const
    {
        const V3 right(std::cos(yaw), 0, -std::sin(yaw));
        for (int i = 0; i < count; ++i)
        {
            const V3 c = start + right * (4.2f * (float)i + 2.1f);
            b.Instances(bay.stone, kStone, c, yaw);
            b.Instances(bay.trim, kTrim, c, yaw);
            b.Instances(bay.glass, kGlass, c, yaw);
            b.Instances(bay.frame, kFrame, c, yaw);
        }
        for (int i = 0; i <= count; ++i)
            b.Instances(pilaster, kTrim, start + right * (4.2f * (float)i), yaw);
    }
};

// ---------------------------------------------------------------------------
// Ionic column, origin at the underside of the plinth, 15.6 m tall.
std::vector<Entity> MakeColumn(Builder& b)
{
    MeshData m;
    const int flutes = 24, per = b.high ? 6 : 4, segs = flutes * per, rings = b.high ? 18 : 10;
    const float y0 = 0.85f, y1 = 14.35f, r0 = 0.86f;
    auto radius = [&](float theta, float t) {
        const float taper = r0 * (1.0f - 0.155f * std::pow(t, 1.75f)) + 0.012f * std::sin(t * kPi); // entasis
        const float ph = frac(theta / 6.2831853f * (float)flutes);
        const float x = ph / 0.84f * 2.0f - 1.0f;
        const float groove = std::fabs(x) < 1.0f ? std::sqrt(1.0f - x * x) : 0.0f;
        const float ends = smoothstep(0.0f, 0.018f, t) * smoothstep(1.0f, 0.975f, t);
        return taper - 0.062f * groove * ends;
    };
    auto point = [&](float theta, float t) {
        const float r = radius(theta, t);
        return V3(std::cos(theta) * r, lerp(y0, y1, t), std::sin(theta) * r);
    };
    for (int j = 0; j <= rings; ++j)
    {
        // Concentrate rings near both ends where the flutes die out.
        const float u = (float)j / (float)rings;
        const float t = u * u * (3.0f - 2.0f * u) * 0.6f + u * 0.4f;
        for (int i = 0; i <= segs; ++i)
        {
            const float th = 6.2831853f * (float)i / (float)segs;
            const float e = 0.004f;
            const V3 du = point(th + e, t) - point(th - e, t);
            const V3 dv = point(th, min(t + e, 1.0f)) - point(th, max(t - e, 0.0f));
            V3 n = normalize(cross(dv, du));
            if (n.x * std::cos(th) + n.z * std::sin(th) < 0) n = n * -1.0f;
            m.Vert(point(th, t), n);
        }
    }
    for (int j = 0; j < rings; ++j)
        for (int i = 0; i < segs; ++i)
        {
            const uint32_t q = (uint32_t)(j * (segs + 1) + i);
            m.Tri(q, q + 1, q + segs + 2);
            m.Tri(q, q + segs + 2, q + segs + 1);
        }
    // Attic base: plinth, torus, scotia, torus.
    m.Box({ -1.18f, 0.0f, -1.18f }, { 1.18f, 0.28f, 1.18f });
    m.Lathe({ 0, 0, 0 }, { { 1.02f, 0.28f }, { 1.13f, 0.34f }, { 1.16f, 0.43f }, { 1.11f, 0.52f }, { 0.99f, 0.56f }, { 0.95f, 0.62f }, { 0.95f, 0.66f },
                           { 1.01f, 0.69f }, { 1.03f, 0.76f }, { 0.98f, 0.82f }, { 0.89f, 0.85f }, { 0.85f, 0.87f } }, 40);
    // Capital: necking, echinus, canalis, abacus.
    m.Lathe({ 0, 0, 0 }, { { 0.72f, 14.30f }, { 0.80f, 14.36f }, { 0.73f, 14.42f }, { 0.74f, 14.62f }, { 0.90f, 14.82f }, { 0.95f, 14.95f } }, 40);
    m.Box({ -0.95f, 14.92f, -0.86f }, { 0.95f, 15.24f, 0.86f });
    m.Box({ -1.20f, 15.24f, -1.08f }, { 1.20f, 15.34f, 1.08f });
    m.Box({ -1.30f, 15.34f, -1.16f }, { 1.30f, 15.60f, 1.16f });
    for (int side = -1; side <= 1; side += 2)
    {
        const float cx = (float)side * 0.98f, cy = 14.70f;
        // Side bolster, pinched in the middle.
        m.Tube({ { cx, cy, -0.84f }, { cx, cy, -0.45f }, { cx, cy, -0.1f }, { cx, cy, 0.1f }, { cx, cy, 0.45f }, { cx, cy, 0.84f } },
               { 0.52f, 0.45f, 0.36f, 0.36f, 0.45f, 0.52f }, 20);
        for (int face = -1; face <= 1; face += 2)
        {
            const float z = (float)face * 0.86f;
            // Disc behind the spiral.
            const uint32_t c = m.Vert({ cx, cy, z }, { 0, 0, (float)face });
            for (int i = 0; i <= 24; ++i)
            {
                const float t = 6.2831853f * (float)i / 24.0f;
                m.Vert({ cx + 0.55f * std::cos(t), cy + 0.55f * std::sin(t), z }, { 0, 0, (float)face });
                if (i) m.Tri(c, c + i, c + i + 1);
            }
            // Raised spiral fillet, winding outward from the eye.
            std::vector<V3> pts;
            std::vector<float> rad;
            const int steps = b.high ? 72 : 36;
            for (int i = 0; i <= steps; ++i)
            {
                const float u = (float)i / (float)steps;
                const float ang = kPi * 0.5f - (float)side * (1.0f - u) * 5.6f * kPi;
                const float r = 0.085f * std::pow(6.0f, u);
                pts.push_back({ cx + r * std::cos(ang), cy + r * std::sin(ang), z + (float)face * 0.04f });
                rad.push_back(0.022f + 0.028f * u);
            }
            m.Tube(pts, rad, 7);
            m.Lathe({ cx, cy - 0.07f, z + (float)face * 0.05f }, { { 0.07f, 0.0f }, { 0.09f, 0.07f }, { 0.07f, 0.14f }, { 0.0f, 0.14f } }, 10);
        }
    }
    return b.UploadInstanced(m);
}

// ---------------------------------------------------------------------------
// Raised Roman capitals. Each glyph is a set of stroke centre lines in a unit cap height.
// The strokes are solid geometry with no reduced level, so none can drop out at a distance.
struct Glyph
{
    char c;
    float width;
    std::vector<std::vector<P2>> strokes;
};

const Glyph* FindGlyph(char c)
{
    static const Glyph glyphs[] = {
        { 'A', 0.84f, { { { 0.000f, 0.000f }, { 0.420f, 1.000f }, { 0.840f, 0.000f } }, { { 0.170f, 0.330f }, { 0.670f, 0.330f } } } },
        { 'C', 0.74f, { { { 0.732f, 0.835f }, { 0.647f, 0.921f }, { 0.545f, 0.977f }, { 0.435f, 1.000f }, { 0.323f, 0.987f }, { 0.219f, 0.939f }, { 0.128f, 0.860f }, { 0.059f, 0.755f }, { 0.015f, 0.632f }, { 0.000f, 0.500f }, { 0.015f, 0.368f }, { 0.059f, 0.245f }, { 0.128f, 0.140f }, { 0.219f, 0.061f }, { 0.323f, 0.013f }, { 0.435f, 0.000f }, { 0.545f, 0.023f }, { 0.647f, 0.079f }, { 0.732f, 0.165f } } } },
        { 'E', 0.54f, { { { 0.540f, 1.000f }, { 0.000f, 1.000f }, { 0.000f, 0.000f }, { 0.540f, 0.000f } }, { { 0.000f, 0.520f }, { 0.450f, 0.520f } } } },
        { 'F', 0.52f, { { { 0.520f, 1.000f }, { 0.000f, 1.000f }, { 0.000f, 0.000f } }, { { 0.000f, 0.520f }, { 0.430f, 0.520f } } } },
        { 'G', 0.80f, { { { 0.732f, 0.835f }, { 0.646f, 0.921f }, { 0.544f, 0.978f }, { 0.432f, 1.000f }, { 0.320f, 0.986f }, { 0.215f, 0.936f }, { 0.125f, 0.856f }, { 0.056f, 0.749f }, { 0.013f, 0.625f }, { 0.000f, 0.491f }, { 0.017f, 0.358f }, { 0.063f, 0.236f }, { 0.135f, 0.132f }, { 0.228f, 0.055f }, { 0.334f, 0.011f }, { 0.447f, 0.001f }, { 0.558f, 0.028f }, { 0.658f, 0.088f }, { 0.742f, 0.179f }, { 0.800f, 0.200f }, { 0.800f, 0.470f }, { 0.500f, 0.470f } } } },
        { 'H', 0.70f, { { { 0.000f, 0.000f }, { 0.000f, 1.000f } }, { { 0.700f, 0.000f }, { 0.700f, 1.000f } }, { { 0.000f, 0.520f }, { 0.700f, 0.520f } } } },
        { 'I', 0.00f, { { { 0.000f, 0.000f }, { 0.000f, 1.000f } } } },
        { 'L', 0.50f, { { { 0.000f, 1.000f }, { 0.000f, 0.000f }, { 0.500f, 0.000f } } } },
        { 'M', 0.96f, { { { 0.000f, 0.000f }, { 0.090f, 1.000f }, { 0.480f, 0.120f }, { 0.870f, 1.000f }, { 0.960f, 0.000f } } } },
        { 'N', 0.72f, { { { 0.000f, 0.000f }, { 0.000f, 1.000f }, { 0.720f, 0.000f }, { 0.720f, 1.000f } } } },
        { 'O', 0.88f, { { { 0.880f, 0.500f }, { 0.869f, 0.611f }, { 0.836f, 0.717f }, { 0.784f, 0.812f }, { 0.714f, 0.891f }, { 0.631f, 0.950f }, { 0.538f, 0.987f }, { 0.440f, 1.000f }, { 0.342f, 0.987f }, { 0.249f, 0.950f }, { 0.166f, 0.891f }, { 0.096f, 0.812f }, { 0.044f, 0.717f }, { 0.011f, 0.611f }, { 0.000f, 0.500f }, { 0.011f, 0.389f }, { 0.044f, 0.283f }, { 0.096f, 0.188f }, { 0.166f, 0.109f }, { 0.249f, 0.050f }, { 0.342f, 0.013f }, { 0.440f, 0.000f }, { 0.538f, 0.013f }, { 0.631f, 0.050f }, { 0.714f, 0.109f }, { 0.784f, 0.188f }, { 0.836f, 0.283f }, { 0.869f, 0.389f }, { 0.880f, 0.500f } } } },
        { 'S', 0.56f, { { { 0.510f, 0.880f }, { 0.451f, 0.945f }, { 0.372f, 0.987f }, { 0.283f, 1.000f }, { 0.195f, 0.983f }, { 0.119f, 0.937f }, { 0.063f, 0.869f }, { 0.033f, 0.786f }, { 0.034f, 0.698f }, { 0.066f, 0.616f }, { 0.124f, 0.549f }, { 0.202f, 0.505f }, { 0.290f, 0.490f }, { 0.375f, 0.476f }, { 0.459f, 0.436f }, { 0.521f, 0.374f }, { 0.555f, 0.298f }, { 0.556f, 0.218f }, { 0.525f, 0.141f }, { 0.464f, 0.078f }, { 0.382f, 0.036f }, { 0.287f, 0.020f }, { 0.192f, 0.032f }, { 0.107f, 0.070f }, { 0.043f, 0.130f } } } },
        { 'T', 0.68f, { { { 0.000f, 1.000f }, { 0.680f, 1.000f } }, { { 0.340f, 1.000f }, { 0.340f, 0.000f } } } },
        { 'V', 0.80f, { { { 0.000f, 1.000f }, { 0.400f, 0.000f }, { 0.800f, 1.000f } } } },
        { 'Y', 0.76f, { { { 0.000f, 1.000f }, { 0.380f, 0.480f }, { 0.760f, 1.000f } }, { { 0.380f, 0.480f }, { 0.380f, 0.000f } } } },
    };
    for (const Glyph& g : glyphs)
        if (g.c == c) return &g;
    return nullptr;
}

// One stroke as a mitred ribbon with a front face and both sides, from z (front) back to z + depth.
void Stroke(MeshData& m, const std::vector<V3>& line, float half, float depth)
{
    const size_t n = line.size();
    const bool closed = n > 2 && length(line.front() - line.back()) < 1e-4f;
    auto normal = [&](size_t i) { // left normal of segment i
        const V3 d = normalize(line[i + 1] - line[i]);
        return V3(-d.y, d.x, 0);
    };
    std::vector<V3> offset(n);
    for (size_t i = 0; i < n; ++i)
    {
        const V3 a = i > 0 ? normal(i - 1) : (closed ? normal(n - 2) : normal(0));
        const V3 b = i + 1 < n ? normal(i) : (closed ? normal(0) : a);
        offset[i] = (a + b) * (half / max(1.0f + dot(a, b), 0.45f)); // limited mitre
    }
    const V3 front(0, 0, -1), back(0, 0, depth);
    for (size_t i = 0; i + 1 < n; ++i)
    {
        V3 a = line[i], b = line[i + 1];
        const V3 d = normalize(b - a), side = normal(i);
        if (!closed && i == 0) a = a - d * (half * 0.55f);
        if (!closed && i + 2 == n) b = b + d * (half * 0.55f);
        const V3 al = a + offset[i], ar = a - offset[i], bl = b + offset[i + 1], br = b - offset[i + 1];
        m.Quad(al, bl, br, ar, front);
        m.Quad(al, bl, bl + back, al + back, side);
        m.Quad(ar, br, br + back, ar + back, side * -1.0f);
        if (!closed && i == 0) m.Quad(al, ar, ar + back, al + back, d * -1.0f);
        if (!closed && i + 2 == n) m.Quad(bl, br, br + back, bl + back, d);
    }
}

// Sets text centred on centreX with its baseline at y, `span` metres wide.
void Lettering(MeshData& m, const char* text, float centreX, float y, float z, float height, float span, float depth)
{
    const float half = height * 0.072f, gap = 0.30f, space = 0.52f; // in cap heights
    float total = -gap;
    for (const char* p = text; *p; ++p)
    {
        const Glyph* g = FindGlyph(*p);
        total += (g ? g->width : space) + gap;
    }
    const float unit = span / total; // horizontal metres per cap height unit
    float x = centreX - span * 0.5f;
    for (const char* p = text; *p; ++p)
    {
        const Glyph* g = FindGlyph(*p);
        if (g)
            for (const auto& stroke : g->strokes)
            {
                std::vector<V3> line;
                for (const P2& q : stroke)
                    line.push_back({ x + q.a * unit, y + half + q.b * (height - 2.0f * half), z });
                Stroke(m, line, half, depth);
            }
        x += ((g ? g->width : space) + gap) * unit;
    }
}

// Rectangular block: stone walls with a swept cornice and a roof.
void Block(Builder& b, float x0, float x1, float z0, float z1, float y0, float y1, float cornice)
{
    const float cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f;
    b.Static(kStone, cx, cz).Box({ x0, y0, z0 }, { x1, y1, z1 }, 1 | 2 | 16 | 32);
    b.Static(kRoof, cx, cz).Box({ x0, y0, z0 }, { x1, y1, z1 }, 4);
    const float c = cornice;
    // Path runs so that "right of travel" is outward.
    b.Static(kTrim, cx, cz).Sweep({ { x0, z0 }, { x1, z0 }, { x1, z1 }, { x0, z1 } },
        { { 0.0f, y1 - 1.3f * c }, { 0.25f * c, y1 - 1.25f * c }, { 0.25f * c, y1 - 0.7f * c }, { 0.7f * c, y1 - 0.45f * c },
          { 0.7f * c, y1 - 0.1f * c }, { 0.85f * c, y1 + 0.05f * c }, { 0.0f, y1 + 0.2f * c } }, true);
}

void BuildingTen(Builder& b, const Facades& f)
{
    const float colZ = 66.4f, wallZ = 70.8f, base = TERRACE_Y;
    const auto column = MakeColumn(b);
    for (int i = 0; i < 10; ++i)
    {
        const float x = ((float)i - 4.5f) * 4.2f;
        b.Instances(column, kTrim, { x, base, colZ });
        b.Post(x, colZ, 1.15f, base, base + 15.6f);
    }

    // Recessed wall behind the colonnade: tall windows over bronze doors.
    for (int k = -4; k <= 4; ++k)
    {
        const float x = 4.2f * (float)k;
        MeshData& s = b.Static(kStone, x, wallZ);
        MeshData& t = b.Static(kTrim, x, wallZ);
        WallWithHole(s, x - 2.1f, x + 2.1f, base, base + 5.2f, x - 1.25f, x + 1.25f, base, base + 4.3f, wallZ, wallZ + 0.6f);
        WallWithHole(s, x - 2.1f, x + 2.1f, base + 5.2f, base + 15.7f, x - 1.35f, x + 1.35f, base + 5.7f, base + 14.3f, wallZ, wallZ + 0.6f);
        b.Static(kGlass, x, wallZ).Quad({ x - 1.35f, base + 5.7f, wallZ + 0.55f }, { x + 1.35f, base + 5.7f, wallZ + 0.55f },
                                       { x + 1.35f, base + 14.3f, wallZ + 0.55f }, { x - 1.35f, base + 14.3f, wallZ + 0.55f }, { 0, 0, -1 });
        WindowGrid(b.Static(kFrame, x, wallZ), x - 1.35f, x + 1.35f, base + 5.7f, base + 14.3f, wallZ + 0.52f, 3, 1.05f);
        b.Static(kGlass, x, wallZ).Quad({ x - 1.25f, base, wallZ + 0.55f }, { x + 1.25f, base, wallZ + 0.55f },
                                       { x + 1.25f, base + 4.3f, wallZ + 0.55f }, { x - 1.25f, base + 4.3f, wallZ + 0.55f }, { 0, 0, -1 });
        MeshData& br = b.Static(kBronze, x, wallZ);
        WindowGrid(br, x - 1.25f, x + 1.25f, base, base + 3.2f, wallZ + 0.48f, 2, 1.6f);
        br.Box({ x - 1.25f, base + 3.2f, wallZ + 0.42f }, { x + 1.25f, base + 3.45f, wallZ + 0.55f });
        WindowGrid(br, x - 1.25f, x + 1.25f, base + 3.45f, base + 4.3f, wallZ + 0.50f, 4, 0.85f);
        // Door and window surrounds.
        t.Sweep({ { x - 1.55f, wallZ }, { x + 1.55f, wallZ } }, { { 0.0f, base + 4.35f }, { 0.18f, base + 4.4f }, { 0.18f, base + 4.65f }, { 0.34f, base + 4.8f }, { 0.34f, base + 4.95f }, { 0.0f, base + 5.0f } }, false);
        t.Box({ x - 1.55f, base + 5.45f, wallZ - 0.2f }, { x + 1.55f, base + 5.7f, wallZ });
        t.Sweep({ { x - 1.55f, wallZ }, { x + 1.55f, wallZ } }, { { 0.0f, base + 14.35f }, { 0.14f, base + 14.4f }, { 0.14f, base + 14.6f }, { 0.28f, base + 14.75f }, { 0.0f, base + 14.85f } }, false);
    }
    // Portico ceiling with a coffer grid, and the floor behind the columns.
    b.Static(kStone, 0, 68).Box({ -20.4f, base + 15.6f, 65.45f }, { 20.4f, base + 16.0f, wallZ }, 8);
    for (int k = -5; k <= 5; ++k)
        b.Static(kTrim, 0, 68).Box({ 4.2f * (float)k - 0.45f, base + 15.25f, 67.5f }, { 4.2f * (float)k + 0.45f, base + 15.6f, wallZ }, 1 | 2 | 8 | 32);
    // Antae closing the portico.
    for (int s = -1; s <= 1; s += 2)
    {
        b.Solid((float)s * 20.4f - 0.6f, 66.9f, (float)s * 20.4f + 0.6f, wallZ, base, base + 15.7f);
        b.Static(kStone, 20.0f * (float)s, 69).Box({ (float)s * 20.4f - 0.55f, base, 67.0f }, { (float)s * 20.4f + 0.55f, base + 15.7f, wallZ }, 1 | 2 | 32);
    }

    // Entablature around the portico: architrave fasciae, frieze, cornice with dentils.
    const float y = base + 15.6f, front = 65.45f;
    const std::vector<P2> entab = {
        { 0.0f, y }, { 0.0f, y + 0.38f }, { 0.07f, y + 0.40f }, { 0.07f, y + 0.78f }, { 0.14f, y + 0.80f }, { 0.14f, y + 1.08f }, { 0.26f, y + 1.18f }, { 0.26f, y + 1.30f },
        { 0.04f, y + 1.32f }, { 0.04f, y + 2.90f }, { 0.20f, y + 2.98f }, { 0.20f, y + 3.12f }, { 0.34f, y + 3.20f }, { 0.34f, y + 3.55f },
        { 1.05f, y + 3.58f }, { 1.05f, y + 3.90f }, { 1.22f, y + 4.12f }, { 1.22f, y + 4.22f }, { 0.0f, y + 4.40f } };
    b.Static(kTrim, 0, front).Sweep({ { -20.3f, 67.2f }, { -20.3f, front }, { 20.3f, front }, { 20.3f, 67.2f } }, entab, false);
    b.Static(kStone, 0, 68).Box({ -20.3f, y, front }, { 20.3f, y + 4.35f, wallZ }, 4);
    for (int i = 0; i < 100; ++i)
    {
        const float x = -20.2f + 0.406f * (float)i + 0.05f;
        b.Static(kTrim, x, front).Box({ x, y + 3.22f, front - 0.72f }, { x + 0.22f, y + 3.55f, front - 0.34f }, 1 | 2 | 8 | 32);
    }
    Lettering(b.Static(kLetter, 0, front), "MASSACHVSETTS INSTITVTE OF TECHNOLOGY", 0.0f, y + 1.47f, front - 0.04f - 0.09f, 1.30f, 38.5f, 0.09f);

    // Side pavilions: four bays each side, with a matching upper storey.
    f.Run(b, { -37.8f, 0, 67.2f }, 0.0f, 4);
    f.Run(b, { 21.0f, 0, 67.2f }, 0.0f, 4);
    for (int s = -1; s <= 1; s += 2)
    {
        const float x0 = s < 0 ? -37.8f : 20.3f, x1 = s < 0 ? -20.3f : 37.8f;
        b.Static(kStone, (x0 + x1) * 0.5f, 67.2f).Box({ s < 0 ? -21.0f : 20.3f, 0, 67.2f }, { s < 0 ? -20.3f : 21.0f, 21.0f, 68.0f }, 32 | 1 | 2 | 4);
        b.Static(kRoof, (x0 + x1) * 0.5f, 84).Box({ x0, 20.0f, 67.6f }, { x1, 20.4f, 100.0f }, 4);
        b.Static(kStone, (x0 + x1) * 0.5f, 84).Box({ x0, 0, 67.7f }, { x1, 20.6f, 100.0f }, 16 | (s < 0 ? 2 : 1));
    }

    // Stepped attic, drum and saucer dome.
    Block(b, -21.5f, 21.5f, 67.8f, 101.0f, y + 4.3f, 27.2f, 0.75f);
    Block(b, -18.0f, 18.0f, 68.6f, 102.0f, 27.2f, 29.6f, 0.55f);
    // Attic windows.
    for (int k = -4; k <= 4; ++k)
    {
        const float x = 4.2f * (float)k;
        b.Static(kGlass, x, 67.8f).Quad({ x - 0.9f, 23.9f, 67.76f }, { x + 0.9f, 23.9f, 67.76f }, { x + 0.9f, 25.5f, 67.76f }, { x - 0.9f, 25.5f, 67.76f }, { 0, 0, -1 });
        WindowGrid(b.Static(kFrame, x, 67.8f), x - 0.9f, x + 0.9f, 23.9f, 25.5f, 67.74f, 3, 0.8f);
        b.Static(kTrim, x, 67.8f).Box({ x - 1.15f, 25.5f, 67.55f }, { x + 1.15f, 25.8f, 67.8f });
        b.Static(kTrim, x, 67.8f).Box({ x - 1.15f, 23.65f, 67.6f }, { x + 1.15f, 23.9f, 67.8f });
    }
    const V3 c(0, 0, 85.0f);
    const int segs = b.high ? 144 : 72;
    MeshData& drum = b.Static(kDome, 0, c.z);
    drum.Lathe(c, { { 16.3f, 29.6f }, { 16.3f, 30.6f }, { 15.6f, 30.7f }, { 15.6f, 34.6f }, { 15.9f, 34.75f }, { 15.9f, 35.1f }, { 16.55f, 35.35f }, { 16.55f, 35.8f }, { 15.6f, 36.1f },
                    { 15.25f, 36.1f }, { 15.25f, 36.95f }, { 14.55f, 37.0f }, { 14.55f, 37.85f }, { 13.85f, 37.9f }, { 13.85f, 38.7f }, { 13.2f, 38.75f }, { 13.2f, 39.45f } }, segs);
    for (int i = 0; i < 40; ++i) // engaged piers around the drum
    {
        const float a = 6.2831853f * ((float)i + 0.5f) / 40.0f;
        const V3 n(std::cos(a), 0, std::sin(a)), t(-n.z, 0, n.x);
        const V3 p = c + n * 15.75f;
        const float hw = 0.42f;
        drum.Quad(p - t * hw + V3(0, 30.7f, 0), p + t * hw + V3(0, 30.7f, 0), p + t * hw + V3(0, 34.6f, 0), p - t * hw + V3(0, 34.6f, 0), n);
        for (int s = -1; s <= 1; s += 2)
        {
            const V3 e = p + t * (hw * (float)s), back = e - n * 0.25f;
            drum.Quad(e + V3(0, 30.7f, 0), back + V3(0, 30.7f, 0), back + V3(0, 34.6f, 0), e + V3(0, 34.6f, 0), t * (float)s);
        }
    }
    // Shallow cap: an ellipse quadrant from the top step up to the oculus.
    std::vector<P2> cap;
    const float rBase = 13.2f, yBase = 39.45f, rise = 7.6f, rOc = 4.1f;
    const float aEnd = std::acos(rOc / rBase);
    for (int i = 0; i <= 18; ++i)
    {
        const float a = aEnd * (float)i / 18.0f;
        cap.push_back({ rBase * std::cos(a), yBase + rise * std::sin(a) });
    }
    drum.Lathe(c, cap, segs);
    for (int i = 0; i < 48; ++i) // ribs
    {
        const float th = 6.2831853f * (float)i / 48.0f;
        std::vector<V3> pts;
        std::vector<float> rr;
        for (const P2 p : cap)
        {
            pts.push_back(c + V3(std::cos(th) * p.a, p.b, std::sin(th) * p.a));
            rr.push_back(0.07f);
        }
        drum.Tube(pts, rr, 5);
    }
    const float yOc = yBase + rise * std::sin(aEnd);
    drum.Lathe(c, { { rOc, yOc - 0.2f }, { rOc + 0.55f, yOc }, { rOc + 0.55f, yOc + 0.55f }, { rOc + 0.2f, yOc + 0.75f }, { rOc - 0.15f, yOc + 0.75f } }, 64);
    b.Static(kGlass, 0, c.z).Lathe(c, { { rOc - 0.15f, yOc + 0.72f }, { 2.0f, yOc + 1.45f }, { 0.0f, yOc + 1.75f } }, 48);
    MeshData& ribs = b.Static(kFrame, 0, c.z);
    for (int i = 0; i < 16; ++i)
    {
        const float th = 6.2831853f * (float)i / 16.0f;
        ribs.Tube({ c + V3(std::cos(th) * (rOc - 0.15f), yOc + 0.76f, std::sin(th) * (rOc - 0.15f)), c + V3(std::cos(th) * 2.0f, yOc + 1.49f, std::sin(th) * 2.0f), c + V3(0, yOc + 1.8f, 0) }, { 0.07f, 0.07f, 0.07f }, 5);
    }

    // Front steps: 21 risers up to the terrace.
    for (int i = 0; i < 21; ++i)
    {
        const float z0 = 56.8f + 0.36f * (float)i, y0 = 0.15f * (float)i, y1 = y0 + 0.15f;
        MeshData& g = b.Static(kGranite, 0, z0);
        g.Quad({ -20.0f, y0, z0 }, { 20.0f, y0, z0 }, { 20.0f, y1 - 0.035f, z0 }, { -20.0f, y1 - 0.035f, z0 }, { 0, 0, -1 });
        g.Box({ -20.0f, y1 - 0.035f, z0 - 0.04f }, { 20.0f, y1, z0 + 0.36f - (i < 20 ? 0.04f : 0.0f) }, 4 | 8 | 32);
        b.Solid(-20.0f, z0, 20.0f, wallZ, 0.0f, y1);
    }
    b.Static(kGranite, 0, 68).Box({ -20.0f, 0, 64.3f }, { 20.0f, base, wallZ }, 4);
    for (int s = -1; s <= 1; s += 2)
    {
        const float x0 = s < 0 ? -23.6f : 20.0f, x1 = s < 0 ? -20.0f : 23.6f, cx = (x0 + x1) * 0.5f;
        MeshData& g = b.Static(kGranite, cx, 62);
        g.Box({ x0, 0, 56.4f }, { x1, base + 0.35f, 67.2f }, 63 & ~8);
        g.Box({ x0 - 0.15f, base + 0.35f, 56.25f }, { x1 + 0.15f, base + 0.6f, 67.25f });
        b.Solid(x0, 56.4f, x1, 67.2f, 0, base + 0.6f);
        MeshData& br = b.Static(kBronze, cx, 58);
        br.Lathe({ cx, base + 0.6f, 58.0f }, { { 0.75f, 0 }, { 0.75f, 0.2f }, { 0.3f, 0.45f }, { 0.55f, 0.9f }, { 0.95f, 1.45f }, { 1.0f, 1.55f }, { 0.8f, 1.6f }, { 0.0f, 1.5f } }, 28);
    }
    // Collision for the building itself.
    b.Solid(-20.4f, wallZ, 20.4f, 102.0f, 0, 30);
    b.Solid(-37.8f, 67.2f, -20.3f, 102.0f, 0, 25);
    b.Solid(20.3f, 67.2f, 37.8f, 102.0f, 0, 25);
}

void Wings(Builder& b, const Facades& f)
{
    const float half = kPi * 0.5f;
    // Inner wings (Buildings 3 and 4), facing the court across the upper lawn.
    f.Run(b, { -37.8f, 0, 16.8f }, -half, 12); // west, faces +X
    f.Run(b, { 37.8f, 0, 67.2f }, half, 12);   // east, faces -X
    // Step walls and outer wings (Buildings 1 and 2), opening toward the river.
    f.Run(b, { -50.4f, 0, 16.8f }, 0.0f, 3);
    f.Run(b, { 37.8f, 0, 16.8f }, 0.0f, 3);
    f.Run(b, { -50.4f, 0, -63.0f }, -half, 19);
    f.Run(b, { 50.4f, 0, 16.8f }, half, 19);
    f.Run(b, { -71.4f, 0, -63.0f }, 0.0f, 5);
    f.Run(b, { 50.4f, 0, -63.0f }, 0.0f, 5);

    // Rooftops: skylight monitors and plant, so the wings read well from above.
    Rng roof{ 31u };
    for (int s = -1; s <= 1; s += 2)
        for (int i = 0; i < 26; ++i)
        {
            const bool inner = i < 12;
            const float x = (float)s * (inner ? roof.R(40.0f, 41.5f) : roof.R(52.5f, 54.5f));
            const float z = inner ? 20.0f + 6.4f * (float)i : -58.0f + 5.2f * (float)(i - 12);
            const float h = roof.R(0.5f, 1.3f);
            b.Static(kRoof, x, z).Box({ x - 0.9f, 20.4f, z }, { x + 0.9f, 20.4f + h, z + roof.R(1.6f, 3.6f) }, 63 & ~8);
            if (i % 3 == 0) b.Static(kGlass, x, z).Box({ x - 0.7f, 20.4f + h, z + 0.2f }, { x + 0.7f, 20.75f + h, z + 1.4f }, 63 & ~8);
        }
    for (int s = -1; s <= 1; s += 2)
    {
        auto sx = [&](float a, float c, float& lo, float& hi) { lo = s < 0 ? -c : a; hi = s < 0 ? -a : c; };
        float x0, x1;
        const int outerFace = s < 0 ? 2 : 1;
        sx(38.2f, 58.0f, x0, x1);
        b.Static(kRoof, (float)s * 48, 60).Box({ x0, 20.0f, 17.2f }, { x1, 20.4f, 100.0f }, 4);
        b.Static(kStone, (float)s * 48, 60).Box({ x0, 0, 17.2f }, { x1, 20.6f, 100.0f }, 16 | outerFace);
        sx(50.8f, 71.4f, x0, x1);
        b.Static(kRoof, (float)s * 60, -23).Box({ x0, 20.0f, -62.6f }, { x1, 20.4f, 17.2f }, 4);
        b.Static(kStone, (float)s * 60, -23).Box({ x0, 0, -62.6f }, { x1, 20.6f, 17.2f }, 32 | outerFace);
        sx(37.8f, 72.0f, x0, x1);
        b.Solid(x0, 16.8f, x1, 102.0f, 0, 21);
        sx(50.4f, 72.0f, x0, x1);
        b.Solid(x0, -63.0f, x1, 16.8f, 0, 21);
        // Set back upper storeys give the roofline some depth.
        sx(43.0f, 56.0f, x0, x1);
        Block(b, x0, x1, 30.0f, 66.0f, 20.2f, 24.2f, 0.5f);
        sx(56.0f, 68.0f, x0, x1);
        Block(b, x0, x1, -48.0f, 2.0f, 20.2f, 23.8f, 0.5f);
    }
}

// ---------------------------------------------------------------------------
void Ground(Builder& b)
{
    const float xs[] = { -460, -240, -120, -100, -72, -50.4f, -38, -36, -23.6f, -20, -15.6f, -12, -7, -5.4f, -4.9f, 4.9f, 5.4f, 7, 12, 15.6f, 20, 23.6f, 36, 38, 50.4f, 72, 100, 120, 240, 460 };
    const float zs[] = { -620, -430, -418, -330, -240, -150, -101, -95, -92, -83, -80, -72, -66, -48, -46.5f, -44.5f, -44, -38, -24, -12, 0, 12, 17.5f, 18, 18.5f, 24, 36, 45, 52, 57, 72, 102, 170, 300, 460 };
    const Look road{ M_ROAD, { 0.05f, 0.05f, 0.055f }, 0.9f };
    const Look lawn{ M_LAWN, { 0.08f, 0.14f, 0.03f }, 0.95f };
    const Look water{ M_WATER, { 0.01f, 0.02f, 0.02f }, 0.03f };
    for (size_t j = 0; j + 1 < sizeof(zs) / sizeof(float); ++j)
        for (size_t i = 0; i + 1 < sizeof(xs) / sizeof(float); ++i)
        {
            const float x0 = xs[i], x1 = xs[i + 1], z0 = zs[j], z1 = zs[j + 1];
            const float x = (x0 + x1) * 0.5f, z = (z0 + z1) * 0.5f, ax = std::fabs(x);
            Look look = lawn;
            float y = 0.0f;
            if (z < -101 && z > -418) { look = water; y = RIVER_Y; }
            else if (z < -418) look = road;
            else if (z < -95) look = kPaver;
            else if (z < -83 && z > -92) look = road;
            else if (z < -80) look = kPaver;
            else if (ax > 100 || z > 102) look = road;
            else if (ax < 4.9f && z > -44 && z < 18) { look = water; y = WATER_Y; }
            else if (ax < 7.0f && z > -48 && z < 24) look = kPaver;
            else if (ax > 12.0f && ax < 20.0f && z > -72 && z < 57) look = kPaver;
            else if (z > 45 && z < 57 && ax < 36) look = kPaver;
            else if (z > -72 && z < -66 && ax < 50) look = kPaver;
            else if (z > 36 && z < 45 && ax < 12) look = kPaver;
            else if (ax > 36 && ax < 38 && z > 18) look = kPaver;
            b.Static(look, x, z).Quad({ x0, y, z0 }, { x1, y, z0 }, { x1, y, z1 }, { x0, y, z1 }, { 0, 1, 0 });
        }
    // Pool coping and basin walls.
    MeshData& g = b.Static(kGranite, 0, -10);
    g.Box({ -5.4f, 0, -44.5f }, { -4.9f, 0.24f, 18.5f }, 63 & ~8);
    g.Box({ 4.9f, 0, -44.5f }, { 5.4f, 0.24f, 18.5f }, 63 & ~8);
    g.Box({ -4.9f, 0, -44.5f }, { 4.9f, 0.24f, -44.0f }, 4 | 16 | 32);
    g.Box({ -4.9f, 0, 18.0f }, { 4.9f, 0.24f, 18.5f }, 4 | 16 | 32);
    b.Solid(-5.4f, -44.5f, -4.9f, 18.5f, 0, 0.6f);
    b.Solid(4.9f, -44.5f, 5.4f, 18.5f, 0, 0.6f);
    b.Solid(-4.9f, -44.5f, 4.9f, -44.0f, 0, 0.6f);
    b.Solid(-4.9f, 18.0f, 4.9f, 18.5f, 0, 0.6f);
    // River embankment.
    b.Solid(-460, -101.6f, 460, -99.0f, 0, 1.2f);
    MeshData& wall = b.Static(kGranite, 0, -101);
    wall.Box({ -460, RIVER_Y - 0.5f, -101.6f }, { 460, 0.35f, -101.0f }, 4 | 32 | 16);
    wall.Box({ -460, RIVER_Y - 0.5f, -418.0f }, { 460, 0.3f, -417.4f }, 4 | 16);

    b.campus.pool.point = { 0, WATER_Y, -13 };
    b.campus.pool.normal = { 0, 1, 0 };
    b.campus.pool.boundsMin = { -4.9f, WATER_Y, -44.0f };
    b.campus.pool.boundsMax = { 4.9f, WATER_Y, 18.0f };
    b.campus.river.point = { 0, RIVER_Y, -260 };
    b.campus.river.normal = { 0, 1, 0 };
    b.campus.river.boundsMin = { -460, RIVER_Y, -418 };
    b.campus.river.boundsMax = { 460, RIVER_Y, -101 };
}

// ---------------------------------------------------------------------------
struct TreeVariant
{
    std::vector<Entity> wood, leaves;
};

TreeVariant MakeTree(Builder& b, uint32_t seed, bool detailed)
{
    Rng r{ seed };
    MeshData wood, leaves;
    const float trunkH = r.R(3.2f, 3.9f);
    wood.Tube({ { 0, -0.1f, 0 }, { 0, 0.25f, 0 }, { 0, 0.8f, 0 }, { r.R(-.08f, .08f), trunkH * 0.65f, r.R(-.08f, .08f) }, { 0, trunkH, 0 }, { r.R(-.2f, .2f), trunkH + 2.6f, r.R(-.2f, .2f) } },
              { 0.52f, 0.36f, 0.29f, 0.25f, 0.23f, 0.09f }, 12);
    std::vector<V3> clusters;
    const int limbs = 7;
    for (int i = 0; i < limbs; ++i)
    {
        const float a = 6.2831853f * ((float)i + r.R(-0.3f, 0.3f)) / (float)limbs;
        const V3 dir(std::cos(a), 0, std::sin(a));
        const float y0 = trunkH - 0.5f + 1.6f * r.F(), reach = r.R(2.4f, 3.7f), rise = r.R(1.6f, 3.9f);
        const V3 p0(0, y0, 0), p1 = dir * (reach * 0.45f) + V3(0, y0 + rise * 0.55f, 0), p2 = dir * reach + V3(0, y0 + rise, 0);
        wood.Tube({ p0, p1, p2 }, { 0.15f, 0.09f, 0.035f }, 7);
        clusters.push_back(p2);
        clusters.push_back((p1 + p2) * 0.5f + V3(0, 0.5f, 0));
        for (int k = 0; k < 2; ++k)
        {
            const float a2 = a + r.R(-1.1f, 1.1f);
            const V3 q = p1 + V3(std::cos(a2), r.R(0.3f, 1.0f), std::sin(a2)) * r.R(0.9f, 1.8f);
            wood.Tube({ p1, q }, { 0.06f, 0.02f }, 5);
            clusters.push_back(q);
        }
    }
    const V3 centre(0, trunkH + 3.4f, 0);
    const int extra = 30;
    for (int i = 0; i < extra; ++i)
    {
        const float u = r.R(-0.85f, 1.0f), a = r.R(0, 6.2831853f), s = std::sqrt(max(0.0f, 1.0f - u * u)), rad = r.R(0.55f, 0.98f);
        clusters.push_back(centre + V3(std::cos(a) * s * 3.9f, u * 3.3f, std::sin(a) * s * 3.9f) * rad);
    }
    const int leavesPer = detailed ? 88 : 24;
    const float size = detailed ? 0.92f : 1.75f;
    for (const V3& c : clusters)
    {
        const float cr = r.R(0.75f, 1.15f);
        for (int i = 0; i < leavesPer; ++i)
        {
            V3 o;
            do o = V3(r.R(-1, 1), r.R(-1, 1), r.R(-1, 1));
            while (dot(o, o) > 1.0f);
            const V3 p = c + V3(o.x, o.y * 0.7f, o.z) * cr;
            // Shade with the canopy's shape, not the leaf card's, for soft volume.
            const V3 n = normalize(normalize(p - centre) * 0.8f + o * 0.5f + V3(0, 0.25f, 0));
            const V3 along = normalize(V3(r.R(-1, 1), r.R(-0.7f, 0.5f), r.R(-1, 1)));
            const V3 across = normalize(cross(along, V3(r.R(-0.5f, 0.5f), 1.0f, r.R(-0.5f, 0.5f))));
            leaves.Leaf(p, along * (0.19f * size * r.R(0.8f, 1.25f)), across * (0.105f * size), n);
        }
    }
    return { b.UploadInstanced(wood), b.UploadInstanced(leaves) };
}

void Planting(Builder& b)
{
    const Look bark{ M_BARK, { 0.12f, 0.09f, 0.07f }, 0.95f };
    const Look leafA{ M_LEAF, { 0.50f, 0.50f, 0.50f }, 0.6f };
    const Look leafB{ M_LEAF, { 0.62f, 0.54f, 0.42f }, 0.6f };
    const Look leafC{ M_LEAF, { 0.40f, 0.48f, 0.56f }, 0.6f };
    const Look leaf[3] = { leafA, leafB, leafC };
    const TreeVariant trees[3] = { MakeTree(b, 0x1234567u, b.high), MakeTree(b, 0x89abcdfu, b.high), MakeTree(b, 0x5f3759dfu, b.high) };
    const TreeVariant farTree = MakeTree(b, 0x2468aceu, false);
    Rng r{ 77u };
    auto place = [&](float x, float z, float scale) {
        const int v = (int)(r.F() * 2.999f);
        const TreeVariant& tree = z < -70 || std::fabs(x) > 40 ? farTree : trees[v];
        const float yaw = r.R(0, 6.28f);
        b.Instances(tree.wood, bark, { x, 0, z }, yaw, scale);
        b.Instances(tree.leaves, leaf[(int)(r.F() * 2.999f)], { x, 0, z }, yaw, scale);
        if (std::fabs(x) < 101 && z > -102) b.Post(x, z, 0.45f * scale, 0, 4);
    };
    for (int s = -1; s <= 1; s += 2)
    {
        for (int i = 0; i < (int)TREE_COUNT; ++i)
        {
            const float z = TREE_Z0 + TREE_DZ * (float)i;
            // Keep the sight line to the portico open near the building.
            if (z < 42) place((float)s * TREE_X0 + r.R(-.4f, .4f), z + r.R(-.5f, .5f), r.R(0.86f, 1.08f));
            if (z < 46) place((float)s * TREE_X1 + r.R(-.5f, .5f), z + 5.25f + r.R(-.6f, .6f), r.R(0.95f, 1.2f));
        }
        for (int i = 0; i < 4; ++i)
            place((float)s * (43.5f + r.R(-1, 1)), -52.0f + 17.0f * (float)i, r.R(0.9f, 1.1f));
    }
    for (int i = -12; i <= 12; ++i) // Memorial Drive
    {
        const float x = 11.0f * (float)i + r.R(-2, 2);
        if (std::fabs(x) > 24) place(x, -76.0f, r.R(0.75f, 0.95f));
        if (std::fabs(x) > 14) place(x + 4, -97.5f, r.R(0.55f, 0.8f));
    }

    // Grass blades on the lawns a walker sees up close.
    const Look blade{ M_BLADE, { 0.10f, 0.17f, 0.03f }, 0.6f };
    std::vector<Entity> patches[3];
    for (int v = 0; v < 3; ++v)
    {
        MeshData m;
        Rng g{ 1000u + (uint32_t)v * 77u };
        const int tufts = b.high ? 110 : 40;
        for (int t = 0; t < tufts; ++t)
        {
            const V3 o(g.R(-1, 1), 0, g.R(-1, 1));
            for (int k = 0; k < 4; ++k)
            {
                const V3 base = o + V3(g.R(-.06f, .06f), 0, g.R(-.06f, .06f));
                const float h = g.R(0.055f, 0.125f), a = g.R(0, 6.28f), lean = g.R(0.01f, 0.06f);
                const V3 side = V3(std::cos(a), 0, std::sin(a)) * (b.high ? 0.0065f : 0.012f);
                const V3 bend = V3(-std::sin(a), 0, std::cos(a)) * lean;
                const V3 tip = base + bend + V3(0, h, 0);
                const V3 n = normalize(V3(bend.x * 3, 1.0f, bend.z * 3));
                const uint32_t i = m.Vert(base - side, n);
                m.Vert(base + side, n);
                m.Vert(tip, n);
                for (uint32_t q : { 0u, 1u, 2u, 0u, 2u, 1u }) m.idx.push_back(i + q);
            }
        }
        patches[v] = b.UploadInstanced(m);
    }
    const float zMax = b.high ? 0.0f : -26.0f;
    auto lawnAt = [](float x, float z) {
        const float ax = std::fabs(x);
        if (ax < 7.0f) return z > -66 && z < -48;
        if (ax < 12.0f) return z > -66 && z < 36;
        return ax > 20.0f && ax < 36.0f && z > -66 && z < 45;
    };
    for (float z = -65; z < zMax; z += 2.0f)
        for (float x = -27; x <= 27; x += 2.0f)
        {
            // Every corner of the patch must be on grass.
            if (!(lawnAt(x - 0.98f, z - 0.98f) && lawnAt(x + 0.98f, z - 0.98f) && lawnAt(x - 0.98f, z + 0.98f) && lawnAt(x + 0.98f, z + 0.98f))) continue;
            if (std::fabs(x) > 20 && z > -30) continue;
            b.Instances(patches[(int)(r.F() * 2.999f)], blade, { x, 0, z }, (float)(int)(r.F() * 3.999f) * kPi * 0.5f, 1.0f, false);
        }
    // Clipped hedges with a leafy surface.
    const Look hedge{ M_HEDGE, { 0.50f, 0.50f, 0.50f }, 0.8f };
    auto hedgeRun = [&](float x, float z0, float z1) {
        MeshData& m = b.Static(hedge, x, (z0 + z1) * 0.5f);
        m.Box({ x - 0.55f, 0, z0 }, { x + 0.55f, 0.95f, z1 }, 63 & ~8);
        const int n = (int)((z1 - z0) * (b.high ? 90 : 20));
        const float size = b.high ? 1.0f : 1.8f;
        for (int i = 0; i < n; ++i)
        {
            const float u = r.F();
            V3 p(x, r.R(0.1f, 0.98f), r.R(z0, z1)), nn(0, 1, 0);
            if (u < 0.36f) { p.x = x - 0.57f; nn = V3(-1, 0.2f, 0); }
            else if (u < 0.72f) { p.x = x + 0.57f; nn = V3(1, 0.2f, 0); }
            else { p.x = x + r.R(-0.56f, 0.56f); p.y = 0.97f + r.R(0, 0.05f); }
            const V3 along = normalize(V3(r.R(-1, 1), r.R(-1, 1), r.R(-1, 1)));
            m.Leaf(p, along * (0.065f * size), normalize(cross(along, nn)) * (0.04f * size), normalize(nn));
        }
        b.Solid(x - 0.55f, z0, x + 0.55f, z1, 0, 0.98f);
    };
    for (int s = -1; s <= 1; s += 2)
    {
        for (int i = 0; i < 4; ++i) hedgeRun((float)s * 35.4f, 18.5f + 11.6f * (float)i, 27.5f + 11.6f * (float)i);
        for (int i = 0; i < 6; ++i) hedgeRun((float)s * 48.4f, -60.0f + 12.6f * (float)i, -49.5f + 12.6f * (float)i);
    }
}

void Furniture(Builder& b)
{
    const Look globe{ M_LAMP, { 0.55f, 0.52f, 0.45f }, 0.2f };
    const Look wood{ M_WOOD, { 0.22f, 0.11f, 0.05f }, 0.5f };
    MeshData post, lamp;
    post.Lathe({ 0, 0, 0 }, { { 0.26f, 0 }, { 0.24f, 0.18f }, { 0.14f, 0.34f }, { 0.11f, 0.8f }, { 0.075f, 0.95f }, { 0.055f, 3.3f }, { 0.11f, 3.38f }, { 0.07f, 3.45f }, { 0.2f, 3.52f } }, 16);
    post.Lathe({ 0, 0, 0 }, { { 0.2f, 3.98f }, { 0.28f, 4.02f }, { 0.12f, 4.16f }, { 0.04f, 4.22f }, { 0.05f, 4.3f }, { 0.0f, 4.38f } }, 16);
    for (int i = 0; i < 4; ++i)
    {
        const float a = kPi * 0.25f + kPi * 0.5f * (float)i;
        const V3 d(std::cos(a) * 0.23f, 0, std::sin(a) * 0.23f);
        post.Tube({ V3(d.x * 0.85f, 3.5f, d.z * 0.85f), V3(d.x * 1.05f, 3.75f, d.z * 1.05f), V3(d.x * 0.85f, 4.0f, d.z * 0.85f) }, { 0.014f, 0.014f, 0.014f }, 4);
    }
    lamp.Lathe({ 0, 0, 0 }, { { 0.13f, 3.52f }, { 0.2f, 3.66f }, { 0.21f, 3.8f }, { 0.17f, 3.95f }, { 0.12f, 3.99f } }, 16);
    const auto pm = b.UploadInstanced(post), lm = b.UploadInstanced(lamp);
    auto addLamp = [&](float x, float z) {
        b.Instances(pm, kBronze, { x, 0, z });
        b.Instances(lm, globe, { x, 0, z }, 0, 1, false);
        b.Post(x, z, 0.28f, 0, 4);
        b.campus.lights.push_back({ { x, LAMP_Y, z }, { 1.0f, 0.66f, 0.34f }, 7.0f, 14.0f });
    };
    for (int i = 0; i < (int)LAMP_COUNT; ++i)
    {
        addLamp(-LAMP_X, LAMP_Z0 + LAMP_DZ * (float)i);
        addLamp(LAMP_X, LAMP_Z0 + LAMP_DZ * (float)i);
    }
    for (int i = -3; i <= 2; ++i) // facade floods, matching the shader
        b.campus.lights.push_back({ { (float)i * 8.4f, 3.5f, 63.2f }, { 1.0f, 0.72f, 0.42f }, 2.6f, 30.0f });

    // Benches facing the pool.
    MeshData seat, legs;
    for (int i = 0; i < 3; ++i) seat.Box({ -1.1f, 0.44f, -0.24f + 0.17f * (float)i }, { 1.1f, 0.49f, -0.10f + 0.17f * (float)i });
    for (int i = 0; i < 3; ++i) seat.Box({ -1.1f, 0.60f + 0.14f * (float)i, 0.30f + 0.025f * (float)i }, { 1.1f, 0.71f + 0.14f * (float)i, 0.34f + 0.025f * (float)i });
    for (float x : { -0.95f, 0.0f, 0.95f })
    {
        legs.Tube({ { x, 0, -0.2f }, { x, 0.44f, -0.18f } }, { 0.035f, 0.035f }, 6);
        legs.Tube({ { x, 0, 0.36f }, { x, 0.44f, 0.27f }, { x, 1.0f, 0.40f } }, { 0.035f, 0.035f, 0.03f }, 6);
        legs.Tube({ { x, 0.42f, -0.24f }, { x, 0.42f, 0.28f } }, { 0.025f, 0.025f }, 6);
    }
    const auto sm = b.UploadInstanced(seat), lg = b.UploadInstanced(legs);
    for (int s = -1; s <= 1; s += 2)
        for (int i = 0; i < 4; ++i)
        {
            const float x = (float)s * 11.2f, z = -34.0f + 15.0f * (float)i;
            const float yaw = s < 0 ? -kPi * 0.5f : kPi * 0.5f; // open side faces the pool
            b.Instances(sm, wood, { x, 0, z }, yaw);
            b.Instances(lg, kBronze, { x, 0, z }, yaw);
            b.Solid(x - 0.45f, z - 1.15f, x + 0.45f, z + 1.15f, 0, 1.0f);
        }
}

void Distance(Builder& b)
{
    Rng r{ 99u };
    auto box = [&](const Look& look, float x, float z, float w, float d, float h) {
        b.Static(look, 0, z < -200 ? -500.0f : 250.0f).Box({ x - w * 0.5f, 0, z - d * 0.5f }, { x + w * 0.5f, h, z + d * 0.5f }, 63 & ~8);
        if (std::fabs(x) - w * 0.5f < 101 && std::fabs(z) - d * 0.5f < 103) b.Solid(x - w * 0.5f, z - d * 0.5f, x + w * 0.5f, z + d * 0.5f, 0, h);
    };
    const Look sky1{ M_SKYLINE, { 0.11f, 0.14f, 0.18f }, 0.5f }, sky2{ M_SKYLINE, { 0.20f, 0.15f, 0.12f }, 0.5f }, sky3{ M_SKYLINE, { 0.24f, 0.23f, 0.22f }, 0.5f };
    const Look* sky[3] = { &sky1, &sky2, &sky3 };
    // Back Bay across the river, with a few towers.
    for (float x = -430; x < 430; x += r.R(11, 24))
    {
        const float h = r.F() < 0.08f ? r.R(55, 110) : r.R(9, 34);
        box(*sky[(int)(r.F() * 2.999f)], x, -440 - r.R(0, 70), r.R(9, 20), r.R(10, 22), h);
    }
    box(sky1, 118, -500, 24, 16, 150);
    box(sky3, -165, -520, 26, 26, 118);
    // Campus and city blocks around the court.
    const Look brick{ M_BRICK, { 0.30f, 0.11f, 0.07f }, 0.9f };
    for (int i = 0; i < 240; ++i)
    {
        const float x = r.R(-430, 430), z = r.R(118, 440);
        if (x > 60 && x < 195 && z < 248) continue;
        box(i % 3 ? *sky[(int)(r.F() * 2.999f)] : brick, x, z, r.R(16, 40), r.R(14, 30), r.R(9, 24));
    }
    for (int s = -1; s <= 1; s += 2)
        for (int i = 0; i < 6; ++i)
            box(i % 2 ? sky3 : brick, (float)s * r.R(110, 150), -50.0f + 30.0f * (float)i, r.R(20, 30), r.R(18, 26), r.R(12, 22));
    for (int i = 0; i < 160; ++i)
    {
        const float x = (i % 2 ? 1.0f : -1.0f) * r.R(175, 440), z = r.R(-78, 115);
        box(i % 3 ? *sky[(int)(r.F() * 2.999f)] : brick, x, z, r.R(16, 36), r.R(14, 30), r.R(8, 20));
    }

    // A loose evocation of the Stata Center: leaning metal and brick volumes.
    const Look steel{ M_METAL, { 0.55f, 0.57f, 0.60f }, 0.3f }, copper{ M_METAL, { 0.55f, 0.38f, 0.22f }, 0.35f };
    // Volumes that lean and twist as they rise: a mix of rounded drums and skewed prisms,
    // with strip windows on the brick ones.
    const Look warmGlass{ M_SKYLINE, { 0.16f, 0.19f, 0.23f }, 0.3f };
    for (int i = 0; i < 17; ++i)
    {
        const bool tall = i < 7;
        const float x = 135 + r.R(-34, 34), z = 195 + (tall ? r.R(0, 30) : r.R(-32, 2));
        const float h = tall ? r.R(26, 46) : r.R(10, 22), w = r.R(4.5f, 8.5f);
        const Look& look = i % 3 == 0 ? brick : (i % 3 == 1 ? steel : copper);
        MeshData& m = b.Static(look, 135, 195);
        const int sides = i % 4 == 1 ? 20 : 4;
        const int levels = 7;
        const float phase = r.R(0, 1.57f), twist = r.R(-0.45f, 0.45f), leanX = r.R(-5, 5), leanZ = r.R(-6, 2), bulge = r.R(-0.18f, 0.28f), slope = r.R(-3.5f, 3.5f);
        auto ring = [&](int level, int k) {
            const float t = (float)level / (float)levels, a = phase + twist * t + 6.2831853f * (float)k / (float)sides;
            const float rad = w * (1.0f + bulge * std::sin(t * kPi));
            const float squash = sides == 4 ? 0.75f : 1.0f;
            const V3 o(std::cos(a) * rad, 0, std::sin(a) * rad * squash);
            return V3(x + leanX * t * t, h * t + (level == levels ? slope * std::cos(a) : 0.0f), z + leanZ * t * t) + o;
        };
        for (int l = 0; l < levels; ++l)
            for (int k = 0; k < sides; ++k)
            {
                const V3 p0 = ring(l, k), p1 = ring(l, k + 1), p2 = ring(l + 1, k + 1), p3 = ring(l + 1, k);
                V3 n = normalize(cross(p1 - p0, p3 - p0));
                const V3 centre(x + leanX * (float)(l * l) / (levels * levels), p0.y, z + leanZ * (float)(l * l) / (levels * levels));
                if (dot(n, (p0 + p1) * 0.5f - centre) < 0) n = n * -1.0f;
                m.Quad(p0, p1, p2, p3, n);
                if (look.id == M_BRICK || i % 5 == 2) // ribbon window just proud of the wall
                {
                    MeshData& g = b.Static(warmGlass, 135, 195);
                    const V3 o = n * 0.07f;
                    g.Quad(lerp(p0, p3, 0.3f) + o, lerp(p1, p2, 0.3f) + o, lerp(p1, p2, 0.72f) + o, lerp(p0, p3, 0.72f) + o, n);
                }
            }
        V3 mid(0, 0, 0);
        for (int k = 0; k < sides; ++k) mid = mid + ring(levels, k) * (1.0f / (float)sides);
        for (int k = 0; k < sides; ++k)
        {
            const uint32_t q = m.Vert(mid, { 0, 1, 0 });
            m.Vert(ring(levels, k), { 0, 1, 0 });
            m.Vert(ring(levels, k + 1), { 0, 1, 0 });
            m.Tri(q, q + 1, q + 2);
        }
    }
    box(brick, 135, 195, 82, 64, 7.0f);
}

void SkyDome(Builder& b)
{
    MeshData m;
    const int rows = 24, cols = 48;
    const float radius = 1500.0f;
    for (int j = 0; j <= rows; ++j)
        for (int i = 0; i <= cols; ++i)
        {
            const float phi = kPi * (float)j / rows, th = 6.2831853f * (float)i / cols;
            const V3 d(std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th));
            m.Vert(d * radius, d * -1.0f);
        }
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i)
        {
            const uint32_t q = (uint32_t)(j * (cols + 1) + i);
            m.Tri(q, q + 1, q + cols + 2);
            m.Tri(q, q + cols + 2, q + cols + 1);
        }
    const Look sky{ M_SKY, { 0, 0, 0 }, 1.0f };
    b.Instances(b.Upload(m), sky, { 0, 0, 0 }, 0, 1, false);
}

} // namespace

// ---------------------------------------------------------------------------
void Campus::Build(Scene& scene, Quality q)
{
    const auto t0 = std::chrono::steady_clock::now();
    const std::string textures = textureDirectory;
    *this = Campus{};
    textureDirectory = textures;
    quality = q;
    Builder b{ scene, *this, q == Quality::High, {} };

    Facades facades{ MakeBay(b), MakePilaster(b) };
    BuildingTen(b, facades);
    Wings(b, facades);
    Ground(b);
    Planting(b);
    Furniture(b);
    Distance(b);
    SkyDome(b);
    b.Flush();

    sunEntity = scene.reg.CreateEntity();
    scene.reg.transforms.Emplace(sunEntity);
    {
        Light& l = scene.reg.lights.Emplace(sunEntity);
        l.type = LightType::Directional;
        l.castsShadows = true;
    }
    skyInfoEntity = scene.reg.CreateEntity();
    scene.reg.transforms.Emplace(skyInfoEntity);
    {
        Light& l = scene.reg.lights.Emplace(skyInfoEntity);
        l.type = LightType::Spot;
        l.groupMask = 0; // lights nothing; carries the sun direction
        l.intensity = 0;
        l.range = 0.001f;
    }
    SetTimeOfDay(scene, 15.8f);

    flythrough = {
        { 0.0f, { 0.0f, 1.3f, -58.0f }, { 0.0f, 14.0f, 66.0f }, 58 },
        { 7.0f, { -0.5f, 1.6f, -40.0f }, { 0.0f, 19.0f, 75.0f }, 55 },
        { 14.0f, { -14.0f, 2.2f, -16.0f }, { 2.0f, 17.0f, 70.0f }, 55 },
        { 21.0f, { -16.5f, 6.0f, 20.0f }, { 2.0f, 16.0f, 68.0f }, 55 },
        { 28.0f, { -15.0f, 5.2f, 50.0f }, { -2.0f, 17.5f, 68.0f }, 60 },
        { 35.0f, { -2.1f, 5.0f, 63.0f }, { 8.0f, 15.0f, 70.0f }, 68 },
        { 42.0f, { 17.0f, 9.0f, 45.0f }, { -4.0f, 22.0f, 75.0f }, 58 },
        { 50.0f, { 12.0f, 34.0f, -5.0f }, { 0.0f, 28.0f, 85.0f }, 50 },
        { 58.0f, { 0.0f, 20.0f, -52.0f }, { 0.0f, 18.0f, 66.0f }, 52 },
    };

    // Statistics.
    std::map<std::tuple<Entity, int, int>, int> batchKeys;
    for (Entity e : entities)
    {
        const MeshRenderer& r = *scene.reg.renderers.TryGet(e);
        const Mesh& m = *scene.reg.meshes.TryGet(r.mesh);
        stats.instancedTriangles += m.indices.size() / 3;
        batchKeys[{ r.mesh, (int)r.material.albedo.w % M_TEXTURED, (int)(r.material.albedo.x * 1000 + r.material.albedo.z * 7) }]++;
        stats.instances++;
    }
    for (Entity e : scene.reg.meshes.Entities())
    {
        stats.meshes++;
        stats.uniqueTriangles += scene.reg.meshes.TryGet(e)->indices.size() / 3;
    }
    stats.batches = (uint32_t)batchKeys.size();
    stats.buildMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void Campus::SetTimeOfDay(Scene& scene, float hours)
{
    const Float3 s = SunDirection(hours);
    const V3 sun(s.x, s.y, s.z);
    const V3 key = shading::KeyDir(sun), col = shading::KeyColor(sun);
    if (Light* l = scene.reg.lights.TryGet(sunEntity))
    {
        const float peak = max(max(col.x, col.y), max(col.z, 1e-4f));
        l->direction = { -key.x, -key.y, -key.z };
        l->color = { col.x / peak, col.y / peak, col.z / peak };
        l->intensity = peak;
    }
    if (Transform* t = scene.reg.transforms.TryGet(skyInfoEntity)) t->position = s;
    if (Light* l = scene.reg.lights.TryGet(skyInfoEntity)) l->direction = { -s.x, -s.y, -s.z };
}

bool Campus::Move(Float3& position, Float3 velocity, float dt)
{
    const float eye = 1.7f, radius = 0.35f, stepUp = 0.45f;
    dt = min(max(dt, 0.0f), 0.1f);
    float feet = position.y - eye;
    auto groundAt = [&](float x, float z, float from) {
        float g = 0.0f;
        for (const Box& b : boxes)
            if (x > b.x0 - 0.1f && x < b.x1 + 0.1f && z > b.z0 - 0.1f && z < b.z1 + 0.1f && b.y1 <= from + stepUp) g = max(g, b.y1);
        return g;
    };
    const int steps = 1 + (int)(std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z) * dt / 0.15f);
    const float h = dt / (float)steps;
    bool grounded = false;
    if (velocity.y > 0.0f && feet <= groundAt(position.x, position.z, feet) + 0.02f) verticalSpeed = velocity.y;
    for (int s = 0; s < steps; ++s)
    {
        float x = position.x + velocity.x * h, z = position.z + velocity.z * h;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (const Box& b : boxes)
            {
                if (b.y1 <= feet + stepUp || b.y0 >= feet + eye) continue;
                const float cx = clamp(x, b.x0, b.x1), cz = clamp(z, b.z0, b.z1);
                const float dx = x - cx, dz = z - cz, d2 = dx * dx + dz * dz;
                if (d2 >= radius * radius) continue;
                if (d2 > 1e-8f)
                {
                    const float d = std::sqrt(d2);
                    x = cx + dx / d * radius;
                    z = cz + dz / d * radius;
                }
                else // centre is inside: leave by the nearest side
                {
                    const float l = x - b.x0, r = b.x1 - x, n = z - b.z0, f = b.z1 - z, m = min(min(l, r), min(n, f));
                    if (m == l) x = b.x0 - radius;
                    else if (m == r) x = b.x1 + radius;
                    else if (m == n) z = b.z0 - radius;
                    else z = b.z1 + radius;
                }
            }
            for (const Post& p : posts)
            {
                if (p.y1 <= feet + stepUp || p.y0 >= feet + eye) continue;
                const float dx = x - p.x, dz = z - p.z, d2 = dx * dx + dz * dz, r = radius + p.radius;
                if (d2 < r * r && d2 > 1e-8f)
                {
                    const float d = std::sqrt(d2);
                    x = p.x + dx / d * r;
                    z = p.z + dz / d * r;
                }
            }
        }
        position.x = clamp(x, -99.0f, 99.0f);
        position.z = clamp(z, -100.0f, 101.0f);

        const float ground = groundAt(position.x, position.z, feet);
        verticalSpeed -= 9.81f * h;
        float next = feet + verticalSpeed * h;
        // Stick to steps when walking down.
        if (verticalSpeed <= 0.0f && (next <= ground || (feet - ground < stepUp && feet >= ground)))
        {
            next = ground > feet ? min(ground, feet + 3.0f * h) : max(ground, feet - 3.0f * h);
            verticalSpeed = 0.0f;
            grounded = true;
        }
        feet = next;
    }
    position.y = feet + eye;
    return grounded;
}

CameraKey Campus::SampleCamera(float seconds) const
{
    if (flythrough.empty()) return { 0, spawn, { 0, 10, 66 }, 60 };
    const size_t n = flythrough.size();
    seconds = clamp(seconds, flythrough.front().time, flythrough.back().time);
    size_t i = 0;
    while (i + 2 < n && flythrough[i + 1].time <= seconds) ++i;
    const CameraKey &p1 = flythrough[i], &p2 = flythrough[i + 1], &p0 = flythrough[i ? i - 1 : i], &p3 = flythrough[i + 2 < n ? i + 2 : i + 1];
    const float len = p2.time - p1.time, t = (seconds - p1.time) / len, t2 = t * t, t3 = t2 * t;
    // Hermite with time aware tangents: no speed jumps at the keys.
    auto curve = [&](float a0, float a1, float a2, float a3) {
        const float m1 = (a2 - a0) / max(p2.time - p0.time, 0.001f) * len;
        const float m2 = (a3 - a1) / max(p3.time - p1.time, 0.001f) * len;
        return (2 * t3 - 3 * t2 + 1) * a1 + (t3 - 2 * t2 + t) * m1 + (-2 * t3 + 3 * t2) * a2 + (t3 - t2) * m2;
    };
    CameraKey k;
    k.time = seconds;
    k.position = { curve(p0.position.x, p1.position.x, p2.position.x, p3.position.x), curve(p0.position.y, p1.position.y, p2.position.y, p3.position.y),
                   curve(p0.position.z, p1.position.z, p2.position.z, p3.position.z) };
    k.target = { curve(p0.target.x, p1.target.x, p2.target.x, p3.target.x), curve(p0.target.y, p1.target.y, p2.target.y, p3.target.y),
                 curve(p0.target.z, p1.target.z, p2.target.z, p3.target.z) };
    k.fovDegrees = curve(p0.fovDegrees, p1.fovDegrees, p2.fovDegrees, p3.fovDegrees);
    return k;
}

} // namespace king::campus
