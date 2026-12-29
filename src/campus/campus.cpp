#include "campus.h"
#include "geom.h"
#include "landmarks.h"
#include "life.h"
#include "model.h"
#include "props.h"
#include "survey_data.h"

#include <array>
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


// Surface look: material id plus a tint. Every unique (mesh, look) pair is one draw.
struct Look
{
    int id;
    V3 tint;
    float rough;
};

const Look kStone{ M_STONE, { 0.425f, 0.400f, 0.335f }, 0.82f };
const Look kTrim{ M_TRIM, { 0.395f, 0.378f, 0.325f }, 0.8f };
const Look kDome{ M_TRIM, { 0.262f, 0.248f, 0.218f }, 0.8f };
const Look kGlass{ M_GLASS, { 0.03f, 0.04f, 0.05f }, 0.05f };
const Look kFrame{ M_FRAME, { 0.05f, 0.06f, 0.055f }, 0.45f };
const Look kGranite{ M_GRANITE, { 0.62f, 0.50f, 0.42f }, 0.7f };
const Look kPaver{ M_PAVER, { 0.255f, 0.25f, 0.24f }, 0.6f };
constexpr float kShore = -178.0f; // north bank of the Charles
// Paths over the open lawn, which the photographed court does without, and the turf under them.
const Look kCourtPath{ M_PAVER, { 0.250f, 0.245f, 0.231f }, 0.6f };
const Look kCourtTurf{ M_LAWN, { 0.10f, 0.13f, 0.041f }, 0.95f };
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

    // Static geometry is merged per material and per cell: 110 m around the court so that culling
    // still works, one coarse cell per quadrant beyond it, where draw calls matter more.
    MeshData& Static(const Look& look, float x, float z)
    {
        const bool near = std::fabs(x) < 165.0f && z > -125.0f && z < 205.0f;
        const int cell = near ? (int)std::floor(x / 110.0f + 0.5f) * 1000 + (int)std::floor((z + 15.0f) / 110.0f)
                              : 100000 + (x < 0 ? 0 : 1) * 1000 + (z < 40.0f ? 0 : 1);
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
                        if (!data.card.empty())
                            m.card.insert(m.card.end(), data.card.begin() + (size_t)src * 4, data.card.begin() + (size_t)src * 4 + 4);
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

    Entity Instance(Entity mesh, const Look& look, V3 pos = V3(0, 0, 0), float yaw = 0, float scale = 1, float height = 0, bool shadows = true)
    {
        const Entity e = scene.reg.CreateEntity();
        Transform& t = scene.reg.transforms.Emplace(e);
        t.position = { pos.x, pos.y, pos.z };
        t.rotation = { 0, std::sin(yaw * 0.5f), 0, std::cos(yaw * 0.5f) };
        t.scale = { scale, scale, scale };
        if (height > 0) t.scale = { scale, height, 1.0f };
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

    // A height above zero stretches: scale then applies to width only.
    void Instances(const std::vector<Entity>& meshes, const Look& look, V3 pos, float yaw = 0, float scale = 1, float height = 0, bool shadows = true)
    {
        for (Entity m : meshes) Instance(m, look, pos, yaw, scale, height, shadows);
    }

    void Flush()
    {
        for (auto& kv : merged)
        {
            const Look look = kv.second.second;
            for (Entity m : Upload(kv.second.first))
            {
                const Entity e = Instance(m, look);
                if (look.tint.z == kCourtPath.tint.z) campus.poolParts.push_back(e);
                if (look.tint.z == kCourtTurf.tint.z) campus.turf.push_back(e);
                if (look.id == M_WATER)
                {
                    const bool isRiver = scene.reg.meshes.TryGet(m)->boundsCenter.y < -0.5f;
                    (isRiver ? campus.river : campus.pool).surfaces.push_back(e);
                }
            }
        }
        merged.clear();
    }

    struct Spot { float x, z, tx, tz; }; // a place on the ground and the way it faces
    std::vector<Spot> parked, bays;
    void Solid(float x0, float z0, float x1, float z1, float y0, float y1) { campus.boxes.push_back({ x0, z0, x1, z1, y0, y1 }); }
    void Post(float x, float z, float r, float y0, float y1) { campus.posts.push_back({ x, z, r, y0, y1 }); }
    void Segment(float x0, float z0, float x1, float z1, float r, float y0, float y1) { campus.walls.push_back({ x0, z0, x1, z1, r, y0, y1 }); }
};

// ---------------------------------------------------------------------------
// Facade bay: 4.2 m wide, 21 m tall, front face on z = 0 looking toward -Z.
struct BayMeshes
{
    std::vector<Entity> stone, trim, glass, frame;
};

void WindowGrid(MeshData& frame, float x0, float x1, float y0, float y1, float z, int cols, float paneH, float t = 0.055f)
{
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

// Shared by the bays and the corners: (projection, height).
const std::vector<P2> kBelt = { { 0.0f, 4.6f }, { 0.22f, 4.62f }, { 0.22f, 4.78f }, { 0.38f, 4.90f }, { 0.38f, 5.10f }, { 0.0f, 5.14f } };
const std::vector<P2> kFrieze = { { 0.0f, 17.2f }, { 0.34f, 17.22f }, { 0.34f, 17.62f }, { 0.40f, 17.66f }, { 0.40f, 17.76f }, { 0.30f, 17.78f },
                                  { 0.30f, 18.55f }, { 0.44f, 18.62f }, { 0.44f, 18.78f } };
const std::vector<P2> kCornice = { { 0.44f, 18.78f }, { 0.44f, 19.0f }, { 0.92f, 19.02f }, { 0.92f, 19.24f }, { 1.02f, 19.38f }, { 1.02f, 19.46f }, { 0.05f, 19.6f } };
const std::vector<P2> kAtticCornice = { { 0.0f, 4.7f }, { 0.12f, 4.74f }, { 0.12f, 4.95f }, { 0.42f, 5.1f }, { 0.42f, 5.3f }, { 0.0f, 5.4f } };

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
    Moulding(trim, -w, w, kBelt);

    // Upper storeys: one tall recessed window bay with two spandrels.
    WallWithHole(stone, -w, w, 5.1f, 17.2f, -1.28f, 1.28f, 5.9f, 16.3f, 0.0f, 0.55f);
    trim.Sweep({ { -1.45f, 0.1f }, { -1.45f, 0.0f }, { 1.45f, 0.0f }, { 1.45f, 0.1f } }, { { 0.0f, 16.3f }, { 0.12f, 16.34f }, { 0.12f, 16.52f }, { 0.20f, 16.60f }, { 0.0f, 16.66f } }, false);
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
    Moulding(trim, -w, w, kFrieze);
    for (int i = 0; i < 12; ++i)
    {
        const float x = -w + 0.35f * (float)i + 0.08f;
        trim.Box({ x, 18.78f, -0.66f }, { x + 0.19f, 19.0f, -0.44f }, 1 | 2 | 8 | 32);
    }
    Moulding(trim, -w, w, kCornice);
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

// The bays either side of the great portico: a window two storeys tall with a smaller one
// above it, set between broad flat piers that stand on a low base.
BayMeshes MakeTallBay(Builder& b)
{
    MeshData stone, trim, glass, frame;
    const float w = 2.8f, hw = 1.45f;
    stone.Box({ -w, 0.0f, -0.55f }, { w, 1.0f, 0.0f }, 32 | 4);
    trim.Box({ -w, 1.0f, -0.60f }, { w, 1.18f, 0.0f }, 32 | 4 | 8);
    WallWithHole(stone, -w, w, 1.18f, 11.4f, -hw, hw, 1.45f, 10.5f, 0.0f, 0.60f);
    WallWithHole(stone, -w, w, 11.4f, 17.2f, -hw, hw, 12.5f, 15.6f, 0.0f, 0.60f);
    trim.Box({ -hw - 0.1f, 1.18f, -0.12f }, { hw + 0.1f, 1.45f, 0.1f });
    trim.Box({ -hw - 0.1f, 12.3f, -0.10f }, { hw + 0.1f, 12.5f, 0.1f });
    const float opening[2][2] = { { 1.45f, 10.5f }, { 12.5f, 15.6f } };
    for (const auto& o : opening)
    {
        glass.Quad({ -hw, o[0], 0.56f }, { hw, o[0], 0.56f }, { hw, o[1], 0.56f }, { -hw, o[1], 0.56f }, { 0, 0, -1 });
        // A raised border round the opening.
        for (float s : { -1.0f, 1.0f }) trim.Box({ s < 0 ? -hw - 0.16f : hw, o[0], -0.05f }, { s < 0 ? -hw : hw + 0.16f, o[1] + 0.16f, 0.02f });
        trim.Box({ -hw, o[1], -0.05f }, { hw, o[1] + 0.16f, 0.02f });
    }
    WindowGrid(frame, -hw, hw, 1.45f, 5.6f, 0.52f, 5, 0.69f, 0.045f);
    WindowGrid(frame, -hw, hw, 6.15f, 10.5f, 0.52f, 5, 0.72f, 0.045f);
    WindowGrid(frame, -hw, hw, 12.5f, 15.6f, 0.52f, 5, 0.77f, 0.045f);
    frame.Box({ -hw, 5.6f, 0.42f }, { hw, 6.15f, 0.56f }, 32 | 4 | 8);
    // Half a pier on each side; neighbours complete it.
    for (float s : { -1.0f, 1.0f })
    {
        const float in = 0.85f;
        auto pier = [&](float half, float y0, float y1, float out) {
            const float a = s < 0 ? -w : w - half, c = s < 0 ? -w + half : w;
            stone.Box({ a, y0, -out }, { c, y1, 0.0f }, 32 | 4 | 8 | (s < 0 ? 1 : 2));
        };
        pier(in, 1.9f, 16.5f, 0.28f);
        pier(in + 0.14f, 1.18f, 1.55f, 0.46f);
        pier(in + 0.07f, 1.55f, 1.9f, 0.37f);
        pier(in + 0.08f, 16.5f, 16.8f, 0.36f);
        pier(in + 0.16f, 16.8f, 17.2f, 0.45f);
    }
    Moulding(trim, -w, w, kFrieze);
    for (int i = 0; i < 16; ++i)
    {
        const float x = -w + 0.35f * (float)i + 0.08f;
        trim.Box({ x, 18.78f, -0.66f }, { x + 0.19f, 19.0f, -0.44f }, 1 | 2 | 8 | 32);
    }
    Moulding(trim, -w, w, kCornice);
    stone.Box({ -w, 19.55f, -0.05f }, { w, 20.75f, 0.45f }, 32 | 16);
    trim.Box({ -w, 20.75f, -0.14f }, { w, 21.0f, 0.55f }, 32 | 16 | 4 | 8);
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
    m.Box({ -0.62f, 5.1f, -0.42f }, { 0.62f, 5.65f, 0.0f }, 63);
    m.Box({ -0.52f, 5.65f, -0.36f }, { 0.52f, 5.95f, 0.0f }, 63);
    m.Box({ -0.45f, 5.95f, -0.30f }, { 0.45f, 16.35f, 0.0f }, 1 | 2 | 16 | 32);
    for (int i = -1; i <= 1; ++i) // raised reeds read as fluting
        m.Box({ (float)i * 0.23f - 0.07f, 6.25f, -0.345f }, { (float)i * 0.23f + 0.07f, 16.05f, -0.30f }, 1 | 2 | 4 | 8 | 32);
    m.Box({ -0.52f, 16.35f, -0.38f }, { 0.52f, 16.55f, 0.0f }, 63);
    m.Box({ -0.60f, 16.55f, -0.44f }, { 0.60f, 16.95f, 0.0f }, 63);
    for (int s = -1; s <= 1; s += 2) // small volute rolls
    {
        const float x = (float)s * 0.52f;
        m.Tube({ { x, 16.68f, -0.50f }, { x, 16.68f, -0.40f } }, { 0.19f, 0.19f }, 10);
        for (float z : { -0.50f, -0.40f }) // closed ends
        {
            const V3 n(0, 0, z < -0.45f ? -1.0f : 1.0f);
            const uint32_t centre = m.Vert({ x, 16.68f, z }, n);
            for (int i = 0; i <= 10; ++i)
            {
                const float t = 6.2831853f * (float)i / 10.0f;
                m.Vert({ x + 0.19f * std::cos(t), 16.68f + 0.19f * std::sin(t), z }, n);
                if (i) m.Tri(centre, centre + i, centre + i + 1);
            }
        }
        m.Box({ x - 0.11f, 16.57f, -0.52f }, { x + 0.11f, 16.79f, -0.49f });
    }
    m.Box({ -0.72f, 16.95f, -0.50f }, { 0.72f, 17.2f, 0.0f }, 63);
    return b.UploadInstanced(m);
}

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
        m.Tube({ { cx, cy, -0.86f }, { cx, cy, -0.45f }, { cx, cy, -0.1f }, { cx, cy, 0.1f }, { cx, cy, 0.45f }, { cx, cy, 0.86f } },
               { 0.52f, 0.45f, 0.36f, 0.36f, 0.45f, 0.52f }, 20);
        for (int face = -1; face <= 1; face += 2)
        {
            const float z = (float)face * 0.86f;
            // Disc behind the spiral.
            const uint32_t c = m.Vert({ cx, cy, z }, { 0, 0, (float)face });
            for (int i = 0; i <= 20; ++i) // the same ring as the bolster's end
            {
                const float t = 6.2831853f * (float)i / 20.0f;
                m.Vert({ cx + 0.52f * std::cos(t), cy + 0.52f * std::sin(t), z }, { 0, 0, (float)face });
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
            // Draw both ends to a point so the fillet cannot be seen into.
            pts.insert(pts.begin(), pts.front() + (pts.front() - pts[1]) * 0.3f);
            rad.insert(rad.begin(), 0.001f);
            pts.push_back(pts.back() + (pts.back() - pts[pts.size() - 2]) * 0.3f);
            rad.push_back(0.001f);
            m.Tube(pts, rad, 7);
            m.Lathe({ cx, cy - 0.07f, z + (float)face * 0.05f }, { { 0.0f, 0.0f }, { 0.07f, 0.0f }, { 0.09f, 0.07f }, { 0.07f, 0.14f }, { 0.0f, 0.14f } }, 10);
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
        { 'X', 0.76f, { { { 0.000f, 1.000f }, { 0.760f, 0.000f } }, { { 0.000f, 0.000f }, { 0.760f, 1.000f } } } },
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
    const float half = height * 0.052f, gap = 0.48f, space = 0.95f; // in cap heights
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

// ---------------------------------------------------------------------------
// Plan geometry. Outlines are counter clockwise in (x, z); outward is to the right of travel.
using Outline = std::vector<P2>;

Outline Points(const survey::Shape& s)
{
    Outline out;
    for (int i = 0; i < s.count; ++i) out.push_back({ s.xz[2 * i], s.xz[2 * i + 1] });
    return out;
}

bool Inside(const Outline& o, float x, float z)
{
    bool in = false;
    for (size_t i = 0, j = o.size() - 1; i < o.size(); j = i++)
        if ((o[i].b > z) != (o[j].b > z) && x < o[i].a + (z - o[i].b) * (o[j].a - o[i].a) / (o[j].b - o[i].b)) in = !in;
    return in;
}

float SegmentDistance(float x, float z, float x0, float z0, float x1, float z1)
{
    const float dx = x1 - x0, dz = z1 - z0, l2 = dx * dx + dz * dz;
    const float t = l2 > 0 ? clamp(((x - x0) * dx + (z - z0) * dz) / l2, 0.0f, 1.0f) : 0.0f;
    const float px = x0 + dx * t - x, pz = z0 + dz * t - z;
    return std::sqrt(px * px + pz * pz);
}

// Ear clipping: a flat cap over a simple polygon.
void Cap(MeshData& m, const Outline& o, float y)
{
    std::vector<size_t> left(o.size());
    for (size_t i = 0; i < o.size(); ++i) left[i] = i;
    auto turn = [&](const P2& a, const P2& b, const P2& c) { return (b.a - a.a) * (c.b - a.b) - (b.b - a.b) * (c.a - a.a); };
    int guard = 0;
    while (left.size() >= 3 && guard++ < 4000)
    {
        bool clipped = false;
        for (size_t i = 0; i < left.size() && !clipped; ++i)
        {
            const P2 a = o[left[(i + left.size() - 1) % left.size()]], b = o[left[i]], c = o[left[(i + 1) % left.size()]];
            if (turn(a, b, c) <= 1e-5f) continue;
            bool ear = true;
            for (size_t k : left)
            {
                const P2 p = o[k];
                if (turn(a, b, p) > 1e-4f && turn(b, c, p) > 1e-4f && turn(c, a, p) > 1e-4f) { ear = false; break; }
            }
            if (!ear) continue;
            const V3 up(0, 1, 0);
            const uint32_t q = m.Vert({ a.a, y, a.b }, up);
            m.Vert({ b.a, y, b.b }, up);
            m.Vert({ c.a, y, c.b }, up);
            m.Tri(q, q + 1, q + 2);
            left.erase(left.begin() + (long)i);
            clipped = true;
        }
        if (!clipped) break;
    }
}

struct Edge
{
    V3 a, along, out;
    float length;
};

Edge MakeEdge(const Outline& o, size_t i)
{
    const P2 p = o[i], q = o[(i + 1) % o.size()];
    const float dx = q.a - p.a, dz = q.b - p.b, l = std::sqrt(dx * dx + dz * dz);
    const V3 along(dx / max(l, 1e-4f), 0, dz / max(l, 1e-4f));
    return { V3(p.a, 0, p.b), along, V3(along.z, 0, -along.x), l };
}

void WallQuad(MeshData& m, V3 a, V3 b, float y0, float y1, V3 n)
{
    m.Quad(a + V3(0, y0, 0), b + V3(0, y0, 0), b + V3(0, y1, 0), a + V3(0, y1, 0), n);
}

// Box aligned with an edge: s along it, o outward from it.
void EdgeBox(MeshData& m, const Edge& e, float s0, float s1, float o0, float o1, float y0, float y1)
{
    auto at = [&](float s, float o) { return e.a + e.along * s + e.out * o; };
    const V3 up(0, 1, 0);
    WallQuad(m, at(s0, o1), at(s1, o1), y0, y1, e.out);
    WallQuad(m, at(s0, o0), at(s1, o0), y0, y1, e.out * -1.0f);
    WallQuad(m, at(s0, o0), at(s0, o1), y0, y1, e.along * -1.0f);
    WallQuad(m, at(s1, o0), at(s1, o1), y0, y1, e.along);
    m.Quad(at(s0, o0) + V3(0, y1, 0), at(s1, o0) + V3(0, y1, 0), at(s1, o1) + V3(0, y1, 0), at(s0, o1) + V3(0, y1, 0), up);
    m.Quad(at(s0, o0) + V3(0, y0, 0), at(s1, o0) + V3(0, y0, 0), at(s1, o1) + V3(0, y0, 0), at(s0, o1) + V3(0, y0, 0), up * -1.0f);
}

// ---------------------------------------------------------------------------
// The attic storey that stands on the 21 m bays: 4.2 m wide, 6 m tall before scaling.
BayMeshes MakeAttic(Builder& b)
{
    MeshData stone, trim, glass, frame;
    const float w = 2.1f;
    WallWithHole(stone, -w, w, 0.0f, 5.4f, -0.95f, 0.95f, 1.1f, 3.7f, 0.0f, 0.4f);
    glass.Quad({ -0.95f, 1.1f, 0.38f }, { 0.95f, 1.1f, 0.38f }, { 0.95f, 3.7f, 0.38f }, { -0.95f, 3.7f, 0.38f }, { 0, 0, -1 });
    WindowGrid(frame, -0.95f, 0.95f, 1.1f, 3.7f, 0.36f, 3, 0.85f);
    trim.Box({ -1.1f, 0.9f, -0.14f }, { 1.1f, 1.1f, 0.0f });
    trim.Box({ -1.1f, 3.7f, -0.12f }, { 1.1f, 3.92f, 0.0f });
    Moulding(trim, -w, w, kAtticCornice);
    stone.Box({ -w, 5.4f, -0.05f }, { w, 6.0f, 0.4f }, 32 | 16);
    trim.Box({ -w, 5.9f, -0.12f }, { w, 6.0f, 0.45f }, 32 | 16 | 4 | 8);
    BayMeshes out;
    out.stone = b.UploadInstanced(stone);
    out.glass = b.UploadInstanced(glass);
    out.frame = b.UploadInstanced(frame);
    out.trim = b.UploadInstanced(trim);
    return out;
}

struct Facades
{
    BayMeshes bay, attic, tall;
    std::vector<Entity> pilaster;
};

struct Footprint
{
    Outline outline;
    float height;
    int kind;
};

bool Covered(const std::vector<Footprint>& all, size_t self, V3 p)
{
    for (size_t i = 0; i < all.size(); ++i)
        if (i != self && Inside(all[i].outline, p.x, p.z)) return true;
    return false;
}

// Bosworth's limestone buildings: instanced bays on every exposed face.
void Classical(Builder& b, const Facades& f, const std::vector<Footprint>& all, size_t self, bool portico)
{
    const Footprint& fp = all[self];
    const Outline& o = fp.outline;
    const float attic = fp.height > 22.5f ? fp.height - 21.0f : 0.0f;
    const float base = min(fp.height / 21.0f, 1.0f); // shorter buildings squash the bay
    for (size_t i = 0; i < o.size(); ++i)
    {
        const Edge e = MakeEdge(o, i);
        // The wall behind the colonnade is modelled with the portico.
        if (portico && e.a.z > 69.0f && e.a.z < 70.0f && e.out.z < -0.9f) continue;
        const float top = attic > 0 ? fp.height : 21.0f * base;
        const V3 mid = e.a + e.along * (e.length * 0.5f);
        MeshData& wall = b.Static(kStone, mid.x, mid.z);
        // The fronts on either side of the portico, seen from the court.
        const bool front = e.out.z < -0.9f && mid.z > 66.0f && mid.z < 71.0f && std::fabs(mid.x) < 55.0f && e.length > 20.0f;
        const BayMeshes& bay = front ? f.tall : f.bay;
        const float pitch = front ? 5.6f : 4.2f;
        const int n = e.length < 3.0f ? 0 : max(1, (int)(e.length / pitch + 0.5f));
        const float width = n ? e.length / (float)n : e.length;
        const float yaw = std::atan2(-e.out.x, -e.out.z);
        bool previous = false;
        for (int k = 0; k < max(n, 1); ++k)
        {
            const V3 c = e.a + e.along * (width * ((float)k + 0.5f));
            const bool hidden = Covered(all, self, c + e.out * 0.7f);
            const bool bays = n > 0 && !hidden;
            if (bays)
            {
                const float sx = width / pitch, ax = width / 4.2f;
                b.Instances(bay.stone, kStone, c, yaw, sx, base);
                b.Instances(bay.trim, kTrim, c, yaw, sx, base);
                b.Instances(bay.glass, kGlass, c, yaw, sx, base);
                b.Instances(bay.frame, kFrame, c, yaw, sx, base);
                if (attic > 0)
                {
                    const V3 up = c + V3(0, 21.0f, 0);
                    const float sy = attic / 6.0f;
                    b.Instances(f.attic.stone, kStone, up, yaw, ax, sy);
                    b.Instances(f.attic.trim, kTrim, up, yaw, ax, sy);
                    b.Instances(f.attic.glass, kGlass, up, yaw, ax, sy);
                    b.Instances(f.attic.frame, kFrame, up, yaw, ax, sy);
                }
                if (!front) b.Instances(f.pilaster, kTrim, c - e.along * (width * 0.5f), yaw, 1.0f, base);
            }
            else
            {
                const V3 a = e.a + e.along * (width * (float)k);
                WallQuad(wall, a, a + e.along * width, 0.0f, top, e.out);
                EdgeBox(b.Static(kTrim, mid.x, mid.z), e, width * (float)k, width * (float)(k + 1), -0.1f, 0.18f, top - 0.45f, top);
            }
            if (previous && !bays && !front) b.Instances(f.pilaster, kTrim, c - e.along * (width * 0.5f), yaw, 1.0f, base);
            previous = bays;
        }
        if (previous && !front) b.Instances(f.pilaster, kTrim, e.a + e.along * e.length, yaw, 1.0f, base);

        // Pier that closes the corner between two faces.
        const Edge before = MakeEdge(o, (i + o.size() - 1) % o.size());
        const bool convex = before.along.x * e.along.z - before.along.z * e.along.x > 0.2f;
        if (convex && !Covered(all, self, e.a + (e.out + before.out) * 0.5f))
        {
            const V3 n0 = before.out, n1 = e.out;
            const float h = 0.24f, in = 0.6f;
            const V3 c[4] = { e.a + (n0 + n1) * h, e.a + n0 * h - n1 * in, e.a - (n0 + n1) * in, e.a - n0 * in + n1 * h };
            MeshData& pier = b.Static(kTrim, e.a.x, e.a.z);
            V3 centre = (c[0] + c[1] + c[2] + c[3]) * 0.25f;
            for (int k = 0; k < 4; ++k)
            {
                const V3 p = c[k], q = c[(k + 1) % 4];
                V3 face = normalize(cross(q - p, V3(0, 1, 0)));
                if (dot(face, (p + q) * 0.5f - centre) < 0) face = face * -1.0f;
                WallQuad(pier, p, q, 0.0f, top + 0.02f, face);
            }
            pier.Quad(c[0] + V3(0, top + 0.02f, 0), c[1] + V3(0, top + 0.02f, 0), c[2] + V3(0, top + 0.02f, 0), c[3] + V3(0, top + 0.02f, 0), { 0, 1, 0 });
            // Carry the bays' mouldings round the corner.
            const Outline turn = { { e.a.x - before.along.x * 0.02f, e.a.z - before.along.z * 0.02f }, { e.a.x, e.a.z }, { e.a.x + e.along.x * 0.02f, e.a.z + e.along.z * 0.02f } };
            for (const std::vector<P2>& profile : { kBelt, kFrieze, kCornice })
            {
                std::vector<P2> scaled;
                for (const P2& q : profile) scaled.push_back({ q.a, q.b * base });
                pier.Sweep(turn, scaled, false);
            }
            if (attic > 0)
            {
                std::vector<P2> scaled;
                for (const P2& q : kAtticCornice) scaled.push_back({ q.a, 21.0f + q.b * attic / 6.0f });
                pier.Sweep(turn, scaled, false);
            }
        }
    }
}

// Everything else: a wall per face with a window per floor and bay.
// Near buildings get real openings, with reveals, a sill and glass set back; distant ones
// keep their glass just proud of the wall, clear enough not to flicker.
void Modern(Builder& b, const std::vector<Footprint>& all, size_t self, const Look& wallLook, int style, bool recess)
{
    const Footprint& fp = all[self];
    const Outline& o = fp.outline;
    const Look pane{ M_GLASS, { 0.1f, 0.13f, 0.17f }, 0.1f };
    const int floors = max(1, (int)(fp.height / 3.8f));
    const float floor = fp.height / (float)floors;
    // 0 punched windows, 1 ribbon windows, 2 curtain wall.
    const float margin = style == 0 ? 0.18f : style == 1 ? 0.02f : 0.04f;
    for (size_t i = 0; i < o.size(); ++i)
    {
        const Edge e = MakeEdge(o, i);
        const V3 mid = e.a + e.along * (e.length * 0.5f);
        MeshData& wall = b.Static(wallLook, mid.x, mid.z);
        auto at = [&](float s, float out) { return e.a + e.along * s + e.out * out; };
        auto face = [&](float s0, float s1, float y0, float y1) {
            if (s1 - s0 > 0.001f && y1 - y0 > 0.001f) WallQuad(wall, at(s0, 0), at(s1, 0), y0, y1, e.out);
        };
        EdgeBox(b.Static(kTrim, mid.x, mid.z), e, 0.0f, e.length, -0.2f, 0.12f, fp.height - 0.25f, fp.height + 0.35f);
        const int n = (int)(e.length / (style == 1 ? 7.0f : style == 2 ? 2.6f : 3.4f));
        const float width = n ? e.length / (float)n : 0.0f;
        if (!n || !recess) face(0.0f, e.length, 0.0f, fp.height);
        for (int k = 0; k < n; ++k)
        {
            const float left = width * (float)k, right = width * (float)(k + 1);
            const float s0 = left + width * margin, s1 = right - width * margin;
            if (Covered(all, self, at(left + width * 0.5f, 0.7f)))
            {
                if (recess) face(left, right, 0.0f, fp.height);
                continue;
            }
            const float depth = recess ? (style == 2 ? 0.12f : 0.24f) : -0.09f;
            float solid = 0.0f; // height up to which the column has been built
            for (int f = 0; f < floors; ++f)
            {
                const float y0 = floor * (float)f + (style == 2 ? 0.25f : 1.0f), y1 = floor * (float)(f + 1) - (style == 2 ? 0.2f : 0.55f);
                const float g = -depth;
                WallQuad(b.Static(pane, mid.x, mid.z), at(s0, g), at(s1, g), y0, y1, e.out);
                if (recess)
                {
                    face(s0, s1, solid, y0);
                    solid = y1;
                    wall.Quad(at(s0, 0) + V3(0, y0, 0), at(s0, g) + V3(0, y0, 0), at(s0, g) + V3(0, y1, 0), at(s0, 0) + V3(0, y1, 0), e.along);
                    wall.Quad(at(s1, 0) + V3(0, y0, 0), at(s1, g) + V3(0, y0, 0), at(s1, g) + V3(0, y1, 0), at(s1, 0) + V3(0, y1, 0), e.along * -1.0f);
                    wall.Quad(at(s0, 0) + V3(0, y0, 0), at(s1, 0) + V3(0, y0, 0), at(s1, g) + V3(0, y0, 0), at(s0, g) + V3(0, y0, 0), { 0, 1, 0 });
                    wall.Quad(at(s0, 0) + V3(0, y1, 0), at(s1, 0) + V3(0, y1, 0), at(s1, g) + V3(0, y1, 0), at(s0, g) + V3(0, y1, 0), { 0, -1, 0 });
                }
                MeshData& frame = b.Static(kFrame, mid.x, mid.z);
                const float fo = g + 0.05f;
                EdgeBox(frame, e, (s0 + s1) * 0.5f - 0.04f, (s0 + s1) * 0.5f + 0.04f, g - 0.01f, fo, y0, y1);
                if (recess)
                {
                    EdgeBox(frame, e, s0, s1, g - 0.01f, fo - 0.01f, y0 + (y1 - y0) * 0.68f, y0 + (y1 - y0) * 0.68f + 0.07f);
                    EdgeBox(b.Static(kTrim, mid.x, mid.z), e, s0 - 0.08f, s1 + 0.08f, -0.06f, 0.11f, y0 - 0.14f, y0 + 0.01f);
                }
                else
                    EdgeBox(b.Static(kTrim, mid.x, mid.z), e, s0 - 0.08f, s1 + 0.08f, 0.0f, 0.16f, y0 - 0.14f, y0);
            }
            if (recess)
            {
                face(left, s0, 0.0f, fp.height);
                face(s1, right, 0.0f, fp.height);
                face(s0, s1, solid, fp.height);
            }
        }
    }
}

void StataCentre(Builder& b, float cx, float cz);

// Air handlers with their fans, duct runs and vent pipes, set back from the edges of
// a flat roof.
void RoofPlant(Builder& b, const Outline& o, float roof, uint32_t seed, int units)
{
    const Look casing{ 22, { 0.34f, 0.35f, 0.34f }, 0.45f }, dark{ 22, { 0.03f, 0.032f, 0.035f }, 0.6f }, zinc{ M_METAL, { 0.30f, 0.31f, 0.32f }, 0.5f };
    Rng r{ seed };
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (const P2& p : o) { x0 = min(x0, p.a); x1 = max(x1, p.a); z0 = min(z0, p.b); z1 = max(z1, p.b); }
    auto fits = [&](float x, float z, float w, float d) {
        return Inside(o, x - w, z - d) && Inside(o, x + w, z - d) && Inside(o, x - w, z + d) && Inside(o, x + w, z + d);
    };
    for (int k = 0, made = 0; k < units * 8 && made < units; ++k)
    {
        const float x = r.R(x0, x1), z = r.R(z0, z1), w = r.R(0.7f, 2.0f), d = r.R(0.6f, 1.3f), h = r.R(0.7f, 1.6f);
        if (!fits(x, z, w + 2.0f, d + 2.0f)) continue;
        ++made;
        b.Static(dark, x, z).Box({ x - w * 0.9f, roof, z - d * 0.9f }, { x + w * 0.9f, roof + 0.18f, z + d * 0.9f }, 63 & ~8);
        b.Static(casing, x, z).Box({ x - w, roof + 0.18f, z - d }, { x + w, roof + h, z + d }, 63 & ~8);
        for (float fan = -w + d * 0.8f; fan <= w - d * 0.7f; fan += d * 1.6f)
        {
            MeshData& m = b.Static(dark, x, z);
            const V3 c(x + fan, roof + h + 0.01f, z);
            const uint32_t mid = m.Vert(c, { 0, 1, 0 });
            for (int i = 0; i <= 12; ++i)
            {
                const float a = 6.2831853f * (float)i / 12.0f;
                m.Vert(c + V3(std::cos(a) * d * 0.65f, 0, std::sin(a) * d * 0.65f), { 0, 1, 0 });
            }
            for (int i = 0; i < 12; ++i) m.Tri(mid, mid + 1 + i, mid + 2 + i);
        }
        if (made % 2 == 0)
        {
            const float run = r.R(3.0f, 9.0f) * (r.F() < 0.5f ? -1.0f : 1.0f);
            if (fits(x + run, z, 1.0f, 1.0f))
                b.Static(zinc, x, z).Box({ min(x, x + run), roof + 0.25f, z + d }, { max(x, x + run), roof + 0.7f, z + d + 0.45f }, 63);
        }
        for (int i = 0; i < 2; ++i)
        {
            const float px = x + r.R(-6.0f, 6.0f), pz = z + r.R(-6.0f, 6.0f), tall = r.R(0.4f, 1.3f);
            if (!fits(px, pz, 0.8f, 0.8f)) continue;
            b.Static(zinc, px, pz).Tube({ { px, roof, pz }, { px, roof + tall, pz }, { px, roof + tall + 0.12f, pz } }, { 0.14f, 0.14f, 0.24f }, 8);
        }
    }
}

void City(Builder& b)
{
    const Facades facades{ MakeBay(b), MakeAttic(b), MakeTallBay(b), MakePilaster(b) };
    std::vector<Footprint> all;
    // Building 10, with its front pulled back behind the colonnade.
    all.push_back({ { { -21.9f, 69.5f }, { -21.9f, 67.2f }, { -25.8f, 67.2f } }, 21.0f, 0 });
    all[0].outline = { { 19.0f, 118.6f }, { -19.8f, 118.6f }, { -19.8f, 82.1f }, { -25.8f, 82.1f }, { -25.8f, 67.2f }, { -24.4f, 67.2f },
                       { -24.4f, 69.5f }, { 24.4f, 69.5f }, { 24.4f, 67.2f }, { 25.2f, 67.2f }, { 25.2f, 82.7f }, { 19.0f, 82.7f } };
    {
        float area = 0;
        const Outline& o = all[0].outline;
        for (size_t i = 0, j = o.size() - 1; i < o.size(); j = i++) area += o[j].a * o[i].b - o[i].a * o[j].b;
        if (area < 0) std::reverse(all[0].outline.begin(), all[0].outline.end());
    }
    std::vector<const char*> refs{ "10" };
    float lobbyRoof = 22.0f; // Building 7
    float stataX = 0, stataZ = 0;
    int stata = 0;
    for (const survey::Building& s : survey::buildings)
    {
        if (std::strcmp(s.ref, "10") == 0) continue;
        Outline o = Points(s.outline);
        if (s.kind == 2)
        {
            for (const P2& p : o) { stataX += p.a; stataZ += p.b; ++stata; }
            continue;
        }
        float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (const P2& p : o) { x0 = min(x0, p.a); x1 = max(x1, p.a); z0 = min(z0, p.b); z1 = max(z1, p.b); }
        const float cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f;
        if (std::strcmp(s.ref, "W16") == 0)
        {
            const Look copper{ M_METAL, { 0.42f, 0.44f, 0.40f }, 0.35f }, pane{ M_GLASS, { 0.1f, 0.13f, 0.17f }, 0.1f };
            MakeKresge(b.Static(copper, cx, cz), b.Static(pane, cx, cz), b.Static(kFrame, cx, cz), { cx, 0, cz }, 31.0f, s.height);
            continue;
        }
        if (std::strcmp(s.ref, "W15") == 0)
        {
            const Look red{ M_BRICK, { 0.34f, 0.12f, 0.07f }, 0.9f };
            MakeChapel(b.Static(red, cx, cz), b.Static(kBronze, cx, cz), { cx, 0, cz });
            continue;
        }
        if (std::strcmp(s.ref, "54") == 0)
        {
            const Look concrete{ M_STONE, { 0.36f, 0.33f, 0.28f }, 0.9f }, pane{ M_GLASS, { 0.1f, 0.13f, 0.17f }, 0.1f }, white{ 22, { 0.72f, 0.72f, 0.70f }, 0.4f };
            MakeGreenBuilding(b.Static(concrete, cx, cz), b.Static(pane, cx, cz), b.Static(white, cx, cz), b.Static(kBronze, cx, cz), { x0, 0, z0 }, { x1, s.height, z1 });
            b.Solid(x0, z0, x1, z1, 0, s.height);
            continue;
        }
        if (std::strcmp(s.ref, "7") == 0) lobbyRoof = s.height > 22.5f ? s.height - 0.3f : 20.6f * min(s.height / 21.0f, 1.0f);
        all.push_back({ std::move(o), s.height, s.kind });
        refs.push_back(s.ref);
    }

    const Look brick{ M_BRICK, { 0.30f, 0.11f, 0.07f }, 0.9f }, concrete{ M_STONE, { 0.33f, 0.31f, 0.28f }, 0.9f };
    const Look sky1{ M_SKYLINE, { 0.11f, 0.14f, 0.18f }, 0.5f }, sky2{ M_SKYLINE, { 0.20f, 0.15f, 0.12f }, 0.5f }, sky3{ M_SKYLINE, { 0.24f, 0.23f, 0.22f }, 0.5f };
    const Look sky4{ M_SKYLINE, { 0.21f, 0.135f, 0.11f }, 0.6f }, sky5{ M_SKYLINE, { 0.38f, 0.33f, 0.24f }, 0.6f }, sky6{ M_SKYLINE, { 0.06f, 0.11f, 0.13f }, 0.3f },
        sky7{ M_SKYLINE, { 0.42f, 0.42f, 0.41f }, 0.6f };
    const Look* far[7] = { &sky1, &sky4, &sky3, &sky5, &sky2, &sky7, &sky6 };
    const Look roofs[4] = { kRoof, { M_ROOF, { 0.035f, 0.037f, 0.042f }, 0.9f }, { M_ROOF, { 0.36f, 0.36f, 0.35f }, 0.7f }, { M_ROOF, { 0.20f, 0.14f, 0.09f }, 0.95f } };
    for (size_t i = 0; i < all.size(); ++i)
    {
        const Footprint& fp = all[i];
        const Outline& o = fp.outline;
        float x = 0, z = 0;
        for (const P2& p : o) { x += p.a / (float)o.size(); z += p.b / (float)o.size(); }
        const bool near = std::fabs(x) < 170 && z > -120 && z < 240;
        if (fp.kind == 0 && near)
            Classical(b, facades, all, i, i == 0);
        else if (near || (std::fabs(x) < 270 && z > -120 && z < 320))
        {
            // Ribbon windows on the Student Center and its like, glass on the tall laboratories.
            const bool ribbons = std::strcmp(refs[i], "W20") == 0 || std::strcmp(refs[i], "9") == 0 || std::strcmp(refs[i], "13") == 0 || i % 7 == 3;
            const int style = fp.height > 34.0f ? 2 : ribbons ? 1 : 0;
            Modern(b, all, i, style ? concrete : i % 3 ? concrete : brick, style, std::fabs(x) < 170 && z > -120 && z < 240);
        }
        else
        {
            const Look& look = *far[(i * 5 + i / 3) % 7];
            for (size_t k = 0; k < o.size(); ++k)
            {
                const Edge e = MakeEdge(o, k);
                WallQuad(b.Static(look, x, z), e.a, e.a + e.along * e.length, 0.0f, fp.height, e.out);
            }
        }
        const bool classical = fp.kind == 0 && near;
        const Look& roofing = classical ? roofs[1] : roofs[(i * 7 + i / 4) % 4];
        Cap(b.Static(roofing, x, z), o, fp.kind == 0 && near ? (fp.height > 22.5f ? fp.height - 0.3f : 20.6f * min(fp.height / 21.0f, 1.0f)) : fp.height);
        // Parapets, penthouses and plant, so that no two roofs read alike from above.
        if (!classical)
        {
            Rng r{ 500u + (uint32_t)i };
            float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
            for (const P2& p : o) { x0 = min(x0, p.a); x1 = max(x1, p.a); z0 = min(z0, p.b); z1 = max(z1, p.b); }
            auto fits = [&](float px, float pz, float hw, float hd) {
                return Inside(o, px - hw, pz - hd) && Inside(o, px + hw, pz - hd) && Inside(o, px - hw, pz + hd) && Inside(o, px + hw, pz + hd);
            };
            const bool modern = near || (std::fabs(x) < 270 && z > -120 && z < 320);
            if (!modern)
                for (size_t k = 0; k < o.size(); ++k)
                {
                    const Edge e = MakeEdge(o, k);
                    EdgeBox(b.Static(i % 2 ? kTrim : kRoof, x, z), e, 0.0f, e.length, -0.3f, 0.05f, fp.height - 0.05f, fp.height + 0.8f);
                }
            const Look* tops[3] = { far[(i + 2) % 7], far[(i + 5) % 7], &roofs[(i + 1) % 4] };
            int large = 0, small = 0;
            const int wantLarge = 1 + (int)(r.F() * 2.999f), wantSmall = 4 + (int)(r.F() * 10.0f);
            for (int k = 0; k < 60 && (large < wantLarge || small < wantSmall); ++k)
            {
                const bool big = large < wantLarge;
                const float px = r.R(x0, x1), pz = r.R(z0, z1);
                const float hw = big ? r.R(3.0f, 8.0f) : r.R(0.6f, 1.8f), hd = big ? r.R(2.5f, 6.0f) : r.R(0.6f, 1.8f);
                const float h = big ? r.R(2.2f, 4.5f) : r.R(0.5f, 1.5f);
                if (!fits(px, pz, hw + 1.0f, hd + 1.0f)) continue;
                b.Static(big ? *tops[k % 3] : roofs[k % 4], x, z).Box({ px - hw, fp.height, pz - hd }, { px + hw, fp.height + h, pz + hd }, 63 & ~8);
                big ? ++large : ++small;
            }
            RoofPlant(b, o, fp.height, 900u + (uint32_t)i, modern ? 6 : 2);
        }
        // Walls for the walker. Mouldings stand up to 0.26 m proud of the outline.
        for (size_t k = 0; k < o.size(); ++k)
        {
            const P2 p = o[k], q = o[(k + 1) % o.size()];
            if (i == 0 && p.b > 69.0f && p.b < 70.0f && q.b > 69.0f && q.b < 70.0f)
            {
                b.Segment(p.a, 69.35f, q.a, 69.35f, 0.55f, 0.0f, fp.height);
                continue;
            }
            b.Segment(p.a, p.b, q.a, q.b, fp.kind == 0 ? 0.6f : 0.45f, 0.0f, fp.height);
        }
        // Skylights and plant on the flat roofs.
        if (fp.kind == 0 && near && i != 0)
            RoofPlant(b, o, fp.height > 22.5f ? fp.height - 0.3f : 20.6f, 31u + (uint32_t)i, 14);
    }
    if (stata) StataCentre(b, stataX / (float)stata, stataZ / (float)stata);

    const auto column = MakeColumn(b);
    for (int i = 0; i < 4; ++i)
    {
        const V3 p(-126.1f, 4.9f, 70.6f + 5.6f * (float)i);
        b.Instances(column, kTrim, p, kPi * 0.5f, 1.0f, 0.82f);
    }
    b.Static(kTrim, -126, 79).Box({ -127.4f, 17.7f, 68.6f }, { -125.4f, 20.6f, 89.4f }, 63);
    b.Static(kGranite, -126, 79).Box({ -127.6f, 4.3f, 68.6f }, { -125.4f, 4.9f, 89.4f }, 63);
    const Look pane{ M_GLASS, { 0.1f, 0.13f, 0.17f }, 0.1f };
    MakeSmallDome(b.Static(kDome, -108, 79), b.Static(pane, -108, 79), { -108.0f, lobbyRoof, 79.0f }, 10.5f);
}

// The city beyond the surveyed blocks: streets of low buildings with a few towers and
// clumps of trees, out to where the haze takes over. None of it is surveyed.
void FarCity(Builder& b)
{
    const Look walls[6] = { { M_SKYLINE, { 0.20f, 0.14f, 0.12f }, 0.7f }, { M_SKYLINE, { 0.33f, 0.31f, 0.27f }, 0.7f }, { M_SKYLINE, { 0.42f, 0.42f, 0.41f }, 0.6f },
                            { M_SKYLINE, { 0.11f, 0.14f, 0.18f }, 0.4f }, { M_SKYLINE, { 0.25f, 0.19f, 0.15f }, 0.7f }, { M_SKYLINE, { 0.16f, 0.17f, 0.19f }, 0.5f } };
    const Look tops[4] = { { M_ROOF, { 0.16f, 0.16f, 0.17f }, 0.8f }, { M_ROOF, { 0.045f, 0.047f, 0.052f }, 0.9f }, { M_ROOF, { 0.33f, 0.33f, 0.32f }, 0.7f },
                           { M_ROOF, { 0.17f, 0.12f, 0.09f }, 0.95f } };
    const Look ground{ M_PAVER, { 0.12f, 0.12f, 0.11f }, 0.9f }, crown{ 22, { 0.035f, 0.065f, 0.022f }, 0.95f };
    Rng r{ 4242u };
    auto slab = [&](float x0, float x1, float z0, float z1) {
        for (float z = z0; z < z1; z += 200.0f)
            for (float x = x0; x < x1; x += 200.0f)
                b.Static(ground, x + 100.0f, z + 100.0f).Quad({ x, -0.03f, z }, { min(x + 200.0f, x1), -0.03f, z }, { min(x + 200.0f, x1), -0.03f, min(z + 200.0f, z1) },
                                                             { x, -0.03f, min(z + 200.0f, z1) }, { 0, 1, 0 });
    };
    slab(-1500, -500, kShore, 460);
    slab(500, 1500, kShore, 460);
    slab(-1500, 1500, 460, 1600);
    slab(-1500, 1500, -1600, -900);
    auto district = [&](float x0, float x1, float z0, float z1) {
        for (float z = z0; z < z1; z += 38.0f)
            for (float x = x0; x < x1; x += 46.0f)
            {
                const float px = x + r.R(-9.0f, 9.0f), pz = z + r.R(-7.0f, 7.0f), kind = r.F();
                if (kind < 0.28f)
                {
                    for (int i = 0; i < 5; ++i)
                    {
                        const float tx = px + r.R(-16.0f, 16.0f), tz = pz + r.R(-12.0f, 12.0f), s = r.R(3.0f, 5.5f);
                        b.Static(crown, tx, tz).SmoothLathe({ tx, 0, tz }, { { 0.3f, s * 0.3f }, { s, s * 1.1f }, { 0.0f, s * 2.0f } }, 5);
                    }
                    continue;
                }
                const float w = r.R(13.0f, 36.0f), d = r.R(11.0f, 28.0f);
                const float h = r.F() < 0.018f ? r.R(32.0f, 70.0f) : r.R(7.0f, 22.0f);
                const Look& wall = walls[(int)(r.F() * 5.999f)];
                const Look& top = tops[(int)(r.F() * 3.999f)];
                b.Static(wall, px, pz).Box({ px - w * 0.5f, 0, pz - d * 0.5f }, { px + w * 0.5f, h, pz + d * 0.5f }, 1 | 2 | 16 | 32);
                b.Static(top, px, pz).Box({ px - w * 0.5f, 0, pz - d * 0.5f }, { px + w * 0.5f, h, pz + d * 0.5f }, 4);
                b.Static(top, px, pz).Box({ px - w * 0.2f, h, pz - d * 0.2f }, { px + w * 0.1f, h + r.R(1.5f, 4.0f), pz + d * 0.15f }, 63 & ~8);
            }
    };
    district(-1400, 1400, 470, 1450);
    district(-1400, -560, kShore + 50, 470);
    district(560, 1400, kShore + 50, 470);
    district(-1400, 1400, -1450, -660);
}

// ---------------------------------------------------------------------------
constexpr float kTerrace = 1.05f; // seven risers
constexpr float kColumn = 15.1f;
constexpr float kBackWall = 69.5f;
constexpr float kSpacing = 5.0f;  // between column centres
constexpr float kPortico = 23.45f; // half its width

void BuildingTen(Builder& b)
{
    // Proportions follow photographs of the real front, scaled by the survey.
    const Look soot{ M_TRIM, { 0.060f, 0.064f, 0.064f }, 0.9f };    // stone the rain has blackened
    const Look slate{ M_TRIM, { 0.235f, 0.235f, 0.225f }, 0.8f };   // steps of the dome
    const Look copper{ M_TRIM, { 0.115f, 0.205f, 0.165f }, 0.75f }; // green with age
    const float colZ = 66.2f, wallZ = 69.3f, base = kTerrace;
    const Look doorcase{ M_METAL, { 0.030f, 0.026f, 0.022f }, 0.5f };
    auto column = MakeColumn(b);
    for (int i = 0; i < 10; ++i)
    {
        const float x = ((float)i - 4.5f) * kSpacing;
        b.Instances(column, kTrim, { x, base, colZ }, 0.0f, 1.05f, kColumn / 15.6f);
        b.Post(x, colZ, 1.2f, base, base + kColumn);
    }

    // Behind the columns: five bays of glass from floor to ceiling, three with doors, and
    // two bays of ordinary windows at either end.
    const float head = base + kColumn;
    for (int k = -4; k <= 4; ++k)
    {
        const float x = kSpacing * (float)k, h = kSpacing * 0.5f;
        MeshData& s = b.Static(kStone, x, wallZ);
        MeshData& t = b.Static(kTrim, x, wallZ);
        MeshData& glass = b.Static(kGlass, x, wallZ);
        MeshData& frame = b.Static(kFrame, x, wallZ);
        auto pane = [&](float half, float y0, float y1, float z) {
            glass.Quad({ x - half, y0, z }, { x + half, y0, z }, { x + half, y1, z }, { x - half, y1, z }, { 0, 0, -1 });
        };
        if (std::abs(k) >= 3)
        {
            const float w = 1.06f, rows[4][2] = { { 2.2f, 5.0f }, { 6.3f, 10.7f }, { 12.8f, 14.9f }, { head, head } };
            float from = base;
            for (int i = 0; i < 3; ++i)
            {
                const float to = i < 2 ? (rows[i][1] + rows[i + 1][0]) * 0.5f : head;
                WallWithHole(s, x - h, x + h, from, to, x - w, x + w, rows[i][0], rows[i][1], wallZ, wallZ + 0.42f);
                pane(w, rows[i][0], rows[i][1], wallZ + 0.40f);
                WindowGrid(frame, x - w, x + w, rows[i][0], rows[i][1], wallZ + 0.36f, 4, 0.72f, 0.034f);
                t.Box({ x - w - 0.12f, rows[i][0] - 0.18f, wallZ - 0.12f }, { x + w + 0.12f, rows[i][0], wallZ });
                from = to;
            }
            // Panel between the storeys.
            t.Box({ x - w - 0.05f, 11.3f, wallZ - 0.05f }, { x + w + 0.05f, 12.2f, wallZ }, 1 | 2 | 4 | 8 | 32);
            continue;
        }
        const float w = 1.68f, y0 = 2.0f, y1 = 15.6f;
        const bool door = std::abs(k) <= 1;
        WallWithHole(s, x - h, x + h, base, head, x - w, x + w, door ? base : y0, y1, wallZ, wallZ + 0.55f);
        pane(w, door ? base : y0, y1, wallZ + 0.50f);
        WindowGrid(frame, x - w, x + w, door ? 5.7f : y0, y1, wallZ + 0.46f, 6, 0.85f, 0.034f);
        if (!door) continue;
        WindowGrid(frame, x - w, x - 1.2f, base, 5.7f, wallZ + 0.46f, 1, 0.85f);
        WindowGrid(frame, x + 1.2f, x + w, base, 5.7f, wallZ + 0.46f, 1, 0.85f);
        // A dark bronze doorcase with a crest along the top.
        MeshData& br = b.Static(doorcase, x, wallZ);
        for (float side : { -1.0f, 1.0f })
            br.Box({ min(x + side * 0.95f, x + side * 1.2f), base, wallZ + 0.12f }, { max(x + side * 0.95f, x + side * 1.2f), 5.0f, wallZ + 0.5f });
        br.Box({ x - 1.32f, 4.75f, wallZ + 0.05f }, { x + 1.32f, 5.25f, wallZ + 0.5f });
        for (int i = -4; i <= 4; ++i)
            br.Box({ x + 0.28f * (float)i - 0.07f, 5.25f, wallZ + 0.1f }, { x + 0.28f * (float)i + 0.07f, i % 2 ? 5.42f : 5.6f, wallZ + 0.2f });
        WindowGrid(br, x - 0.95f, x + 0.95f, base, base + 2.5f, wallZ + 0.34f, 2, 1.25f);
        br.Box({ x - 0.95f, base + 2.5f, wallZ + 0.25f }, { x + 0.95f, base + 2.72f, wallZ + 0.42f });
        WindowGrid(br, x - 0.95f, x + 0.95f, base + 2.72f, 4.75f, wallZ + 0.34f, 3, 0.95f);
        for (int side = -1; side <= 1; side += 2) // door pulls at hand height
            br.Box({ x + (float)side * 0.16f - 0.025f, base + 0.95f, wallZ + 0.22f }, { x + (float)side * 0.16f + 0.025f, base + 1.35f, wallZ + 0.28f });
    }
    // Ends of that wall, half columns against it, and a coffered ceiling.
    for (int s = -1; s <= 1; s += 2)
    {
        MeshData& st = b.Static(kStone, 22.5f * (float)s, 68);
        WallQuad(st, { (float)s * 22.5f, 0, wallZ }, { (float)s * 24.6f, 0, wallZ }, 0.0f, head, { 0, 0, -1 });
        st.Box({ (float)s * 23.75f - 0.65f, 0.0f, 67.2f }, { (float)s * 23.75f + 0.65f, head, kBackWall }, 1 | 2 | 32);
        b.Solid((float)s * 23.75f - 0.7f, 67.1f, (float)s * 23.75f + 0.7f, kBackWall, 0.0f, head);
    }
    for (int i = 0; i < 10; ++i) // pilasters that answer the columns
    {
        const float x = ((float)i - 4.5f) * kSpacing;
        MeshData& t = b.Static(kTrim, x, wallZ);
        t.Box({ x - 0.62f, base, wallZ - 0.28f }, { x + 0.62f, head - 0.7f, wallZ }, 1 | 2 | 32);
        t.Box({ x - 0.78f, base, wallZ - 0.38f }, { x + 0.78f, base + 0.5f, wallZ }, 63);
        t.Box({ x - 0.80f, head - 0.7f, wallZ - 0.40f }, { x + 0.80f, head, wallZ }, 63);
    }
    b.Static(kStone, 0, 68).Box({ -kPortico, head, 65.35f }, { kPortico, head + 0.4f, kBackWall }, 8);
    for (int i = 0; i < 10; ++i)
    {
        const float x = ((float)i - 4.5f) * kSpacing;
        b.Static(kTrim, 0, 68).Box({ x - 0.45f, head - 0.35f, 67.2f }, { x + 0.45f, head, wallZ }, 1 | 2 | 8 | 32);
    }

    // Entablature: architrave in three bands, frieze, dentils and a weathered cornice.
    const float y = head, front = 65.35f;
    const std::vector<P2> path = { { -kPortico, 67.2f }, { -kPortico, front }, { kPortico, front }, { kPortico, 67.2f } };
    b.Static(kTrim, 0, front).Sweep(path, {
        { 0.0f, y }, { 0.0f, y + 0.34f }, { 0.07f, y + 0.36f }, { 0.07f, y + 0.70f }, { 0.14f, y + 0.72f }, { 0.14f, y + 0.98f }, { 0.26f, y + 1.08f }, { 0.26f, y + 1.18f },
        { 0.04f, y + 1.20f }, { 0.04f, y + 2.78f }, { 0.20f, y + 2.86f }, { 0.20f, y + 3.00f }, { 0.34f, y + 3.08f }, { 0.34f, y + 3.38f } }, false);
    b.Static(soot, 0, front).Sweep(path, { { 0.34f, y + 3.38f }, { 1.05f, y + 3.42f }, { 1.05f, y + 3.78f }, { 1.12f, y + 3.84f }, { 1.26f, y + 4.16f }, { 1.26f, y + 4.26f }, { 0.0f, y + 4.42f } }, false);
    b.Static(kStone, 0, 68).Box({ -kPortico, y, front }, { kPortico, y + 4.4f, kBackWall }, 4 | 1 | 2);
    const int dentils = 116;
    for (int i = 0; i < dentils; ++i)
    {
        const float x = lerp(-kPortico - 0.2f, kPortico + 0.2f, ((float)i + 0.5f) / (float)dentils);
        b.Static(kTrim, x, front).Box({ x - 0.11f, y + 3.08f, front - 0.70f }, { x + 0.11f, y + 3.38f, front - 0.34f }, 1 | 2 | 8 | 32);
    }
    for (int i = 0; i < 10; ++i) // a lion's head over every column
    {
        const V3 at(((float)i - 4.5f) * kSpacing, y + 3.86f, front - 1.12f);
        MeshData& t = b.Static(kTrim, at.x, front);
        t.SmoothLathe(at, { { 0.0f, -0.24f }, { 0.13f, -0.20f }, { 0.22f, -0.06f }, { 0.24f, 0.06f }, { 0.17f, 0.20f }, { 0.0f, 0.25f } }, 12);
        t.SmoothLathe(at + V3(0, -0.10f, -0.17f), { { 0.0f, -0.11f }, { 0.10f, -0.07f }, { 0.12f, 0.02f }, { 0.07f, 0.09f }, { 0.0f, 0.11f } }, 10);
    }
    for (float side : { -1.0f, 1.0f }) // wreaths at the ends of the frieze
    {
        std::vector<V3> ring;
        std::vector<float> thick;
        for (int i = 0; i <= 48; ++i)
        {
            const float a = 6.2831853f * (float)i / 48.0f;
            ring.push_back({ side * 22.45f + 0.50f * std::cos(a), y + 1.99f + 0.50f * std::sin(a), front - 0.08f });
            thick.push_back(i % 2 ? 0.075f : 0.13f);
        }
        b.Static(kTrim, side * 22.5f, front).Tube(ring, thick, 7);
    }
    Lettering(b.Static(kLetter, 0, front), "MASSACHVSETTS INSTITVTE OF TECHNOLOGY", 0.0f, y + 1.48f, front - 0.04f - 0.05f, 1.0f, 40.4f, 0.05f);

    // The blank attic, with a taller block standing back behind it.
    const float attic = y + 4.4f;
    Block(b, -26.3f, 26.3f, 68.6f, 82.6f, attic, 25.95f, 0.42f);
    Block(b, -20.0f, 20.0f, 82.6f, 118.2f, attic, 25.95f, 0.42f);
    b.Static(kTrim, 0, 68.6f).Box({ -24.4f, attic, 68.0f }, { 24.4f, attic + 0.72f, 68.6f }, 1 | 2 | 4 | 32);
    b.Static(soot, 0, 68.6f).Box({ -26.6f, 25.95f, 68.25f }, { 26.6f, 26.2f, 82.9f }, 63);
    Block(b, -20.2f, 20.2f, 79.9f, 119.9f, 25.95f, 28.25f, 0.2f);
    b.Static(soot, 0, 79.9f).Box({ -20.4f, 28.25f, 79.7f }, { 20.4f, 28.7f, 120.1f }, 63);

    // Two drums, a skirt of copper and stone steps, and the shallow dome.
    const V3 c(0, 0, 100.0f);
    const int segs = b.high ? 200 : 84;
    MeshData& drum = b.Static(kDome, 0, c.z);
    drum.Lathe(c, { { 18.9f, 28.6f }, { 18.9f, 31.75f }, { 19.05f, 31.8f }, { 19.05f, 31.95f }, { 18.95f, 32.0f }, { 18.95f, 33.35f }, { 19.15f, 33.42f }, { 19.15f, 33.6f } }, segs);
    drum.Lathe(c, { { 19.15f, 33.6f }, { 19.55f, 33.7f }, { 19.6f, 34.0f }, { 19.45f, 34.1f } }, segs);
    b.Static(slate, 0, c.z).Lathe(c, { { 19.45f, 34.1f }, { 18.1f, 34.55f }, { 18.1f, 34.75f }, { 17.1f, 34.8f } }, segs);
    drum.Lathe(c, { { 17.1f, 34.8f }, { 17.1f, 36.95f }, { 17.2f, 37.0f }, { 17.2f, 37.2f }, { 17.4f, 37.32f }, { 17.4f, 37.45f } }, segs);
    b.Static(copper, 0, c.z).Lathe(c, { { 17.4f, 37.45f }, { 17.4f, 37.62f }, { 17.15f, 37.66f }, { 17.15f, 38.05f }, { 16.9f, 38.15f } }, segs);
    const int rings = 9;
    for (int i = 0; i < rings; ++i)
    {
        const float u0 = (float)i / (float)rings, u1 = (float)(i + 1) / (float)rings;
        const float r0 = lerp(16.9f, 9.8f, u0), r1 = lerp(16.9f, 9.8f, u1), h0 = lerp(38.15f, 42.1f, u0), h1 = lerp(38.15f, 42.1f, u1);
        // Upright faces have weathered dark, the treads stay grey.
        b.Static(soot, 0, c.z).Lathe(c, { { r0, h0 }, { r0, h0 + (h1 - h0) * 0.05f } }, segs);
        b.Static(slate, 0, c.z).Lathe(c, { { r0, h0 + (h1 - h0) * 0.05f }, { r0, h0 + (h1 - h0) * 0.80f } }, segs);
        b.Static(soot, 0, c.z).Lathe(c, { { r0, h0 + (h1 - h0) * 0.80f }, { r0 - 0.05f, h1 } }, segs);
        b.Static(slate, 0, c.z).Lathe(c, { { r0 - 0.05f, h1 }, { r1, h1 + 0.01f } }, segs);
    }
    std::vector<P2> cap;
    for (int i = 0; i <= 20; ++i)
    {
        const float u = (float)i / 20.0f;
        cap.push_back({ lerp(9.82f, 4.0f, u), 42.05f + 3.15f * (1.32f * u - 0.32f * u * u) });
    }
    drum.SmoothLathe(c, cap, segs);
    b.Static(copper, 0, c.z).Lathe(c, { { 4.0f, 45.1f }, { 4.15f, 45.2f }, { 4.15f, 45.55f }, { 3.9f, 45.65f }, { 2.0f, 45.95f }, { 0.0f, 46.05f } }, 72);
    const int groups = 72;
    for (int i = 0; i < groups; ++i) // three upright bars at a time round the lower drum
    {
        const float a = 6.2831853f * ((float)i + 0.5f) / (float)groups;
        const V3 n(std::cos(a), 0, std::sin(a)), t(-n.z, 0, n.x);
        for (int k = -1; k <= 1; ++k)
        {
            const V3 p = c + n * 19.04f + t * (0.17f * (float)k);
            const float hw = 0.055f;
            drum.Quad(p - t * hw + V3(0, 32.25f, 0), p + t * hw + V3(0, 32.25f, 0), p + t * hw + V3(0, 33.4f, 0), p - t * hw + V3(0, 33.4f, 0), n);
            for (float s : { -1.0f, 1.0f })
            {
                const V3 e = p + t * (hw * s), back = e - n * 0.12f;
                drum.Quad(e + V3(0, 32.25f, 0), back + V3(0, 32.25f, 0), back + V3(0, 33.4f, 0), e + V3(0, 33.4f, 0), t * s);
            }
        }
    }
    // The year, on a framed tablet.
    const float tabletZ = c.z - 19.12f;
    MeshData& tablet = b.Static(kDome, 0, tabletZ);
    tablet.Box({ -2.9f, 29.15f, tabletZ }, { 2.9f, 31.25f, tabletZ + 0.5f });
    for (float s : { -1.0f, 1.0f })
    {
        tablet.Box({ -2.9f, s < 0 ? 29.15f : 31.09f, tabletZ - 0.08f }, { 2.9f, s < 0 ? 29.31f : 31.25f, tabletZ });
        tablet.Box({ s < 0 ? -2.9f : 2.74f, 29.31f, tabletZ - 0.08f }, { s < 0 ? -2.74f : 2.9f, 31.09f, tabletZ });
    }
    Lettering(b.Static(kLetter, 0, tabletZ), "MCMXVI", 0.0f, 29.68f, tabletZ - 0.04f, 1.06f, 4.4f, 0.04f);

    // One flight of seven 15 cm risers, as wide as the front.
    const float half = 26.0f, tread = 0.40f, z0 = 61.6f;
    const int count = 7;
    for (int i = 0; i < count; ++i)
    {
        const float z = z0 + tread * (float)i, low = 0.15f * (float)i, y1 = low + 0.15f;
        MeshData& g = b.Static(kGranite, 0, z);
        WallQuad(g, { -half, 0, z }, { half, 0, z }, low, y1 - 0.035f, { 0, 0, -1 });
        g.Box({ -half, y1 - 0.035f, z - 0.04f }, { half, y1, z + 0.02f }, 8 | 32);
        const float back = i + 1 < count ? z + tread - 0.04f : kBackWall;
        g.Box({ -half, y1 - 0.01f, z - 0.04f }, { half, y1, back }, 4 | 1 | 2);
        g.Box({ -half, low, z }, { half, y1, back }, 1 | 2);
        b.Solid(-half, z, half, kBackWall, 0.0f, y1);
    }
}

// ---------------------------------------------------------------------------
constexpr float kPoolZ0 = -18.0f, kPoolZ1 = 38.0f, kPoolX = 4.9f;

// A flat ribbon along a polyline, with round-ish joints.
void Ribbon(Builder& b, const Look& look, const Outline& line, float width, float y)
{
    const float h = width * 0.5f;
    for (size_t i = 0; i + 1 < line.size(); ++i)
    {
        const P2 p = line[i], q = line[i + 1];
        const float dx = q.a - p.a, dz = q.b - p.b, l = std::sqrt(dx * dx + dz * dz);
        if (l < 0.05f) continue;
        const float tx = dx / l, tz = dz / l;
        const int parts = 1 + (int)(l / 20.0f);
        for (int k = 0; k < parts; ++k)
        {
            const float s0 = l * (float)k / (float)parts - (k ? 0.0f : h * 0.6f);
            const float s1 = l * (float)(k + 1) / (float)parts + (k + 1 < parts ? 0.0f : h * 0.6f);
            const V3 a(p.a + tx * s0, y, p.b + tz * s0), c(p.a + tx * s1, y, p.b + tz * s1), side(-tz * h, 0, tx * h);
            b.Static(look, a.x, a.z).Quad(a - side, c - side, c + side, a + side, { 0, 1, 0 });
        }
    }
}

constexpr float kLawnY = 0.035f;

bool AcrossLawn(const Outline& line)
{
    for (size_t i = 0; i + 1 < line.size(); ++i)
        if (SegmentDistance(0.0f, line[i].b, line[i].a, line[i].b, line[i + 1].a, line[i + 1].b) < 2.0f && line[i].b > -75.0f && line[i].b < 50.0f) return true;
    return false;
}

// Whether a point lies on a street that crosses the direction (tx, tz): kerbs and
// painted lines stop there.
bool OnCrossStreet(float x, float z, float tx, float tz, float margin)
{
    for (const survey::Road& r : survey::roads)
    {
        const Outline line = Points(r.line);
        for (size_t i = 0; i + 1 < line.size(); ++i)
        {
            if (SegmentDistance(x, z, line[i].a, line[i].b, line[i + 1].a, line[i + 1].b) > r.width * 0.5f - margin) continue;
            const float dx = line[i + 1].a - line[i].a, dz = line[i + 1].b - line[i].b;
            const float l = std::sqrt(dx * dx + dz * dz);
            if (l > 0.01f && std::fabs(dx * tx + dz * tz) / l < 0.9f) return true;
        }
    }
    return false;
}

// Walks a line `offset` to one side of a street and calls fn(from, to) for each stretch
// clear of crossing streets. Dashed lines give a dash length and a period.
template <class Fn>
void Along(const Outline& line, float offset, float dash, float period, Fn&& fn, const std::vector<Builder::Spot>* gaps = nullptr)
{
    float phase = 0.0f;
    for (size_t i = 0; i + 1 < line.size(); ++i)
    {
        const float dx = line[i + 1].a - line[i].a, dz = line[i + 1].b - line[i].b, l = std::sqrt(dx * dx + dz * dz);
        if (l < 0.05f) continue;
        const float tx = dx / l, tz = dz / l, ox = line[i].a - tz * offset, oz = line[i].b + tx * offset;
        float start = -1.0f;
        for (float s = 0.0f;; s += 0.5f)
        {
            const float at = min(s, l);
            const bool painted = period <= 0.0f || std::fmod(phase + at, period) < dash;
            const float x = ox + tx * at, z = oz + tz * at;
            bool open = painted && !OnCrossStreet(x, z, tx, tz, 0.3f);
            if (open && gaps)
                for (const Builder::Spot& g : *gaps)
                    open = open && (std::fabs((x - g.x) * g.tx + (z - g.z) * g.tz) > 2.9f || std::fabs((z - g.z) * g.tx - (x - g.x) * g.tz) > 1.4f);
            if (open && start < 0.0f) start = at;
            // Long runs are cut so that each piece stays in a nearby batch.
            if (start >= 0.0f && (!open || at >= l || at - start > 16.0f))
            {
                if (at - start > 0.2f) fn(V3(ox + tx * start, 0, oz + tz * start), V3(ox + tx * at, 0, oz + tz * at));
                start = open && at < l ? at : -1.0f;
            }
            if (s >= l) break;
        }
        phase += l;
    }
}

void Strip(MeshData& m, V3 a, V3 c, float width, float y)
{
    const V3 t = normalize(c - a);
    const V3 side(-t.z * width * 0.5f, 0, t.x * width * 0.5f);
    const V3 up(0, y, 0);
    m.Quad(a - side + up, c - side + up, c + side + up, a + side + up, { 0, 1, 0 });
}

// A closed granite upstand from a to c, standing on the road.
void Kerb(MeshData& m, V3 a, V3 c)
{
    const V3 t = normalize(c - a), side(-t.z * 0.09f, 0, t.x * 0.09f), up(0, 0.22f, 0);
    m.Quad(a - side + up, c - side + up, c + side + up, a + side + up, { 0, 1, 0 });
    m.Quad(a - side, c - side, c - side + up, a - side + up, normalize(side * -1.0f));
    m.Quad(a + side, c + side, c + side + up, a + side + up, normalize(side));
    m.Quad(a - side, a + side, a + side + up, a - side + up, t * -1.0f);
    m.Quad(c - side, c + side, c + side + up, c - side + up, t);
}

bool NearPath(float x, float z, float reach)
{
    for (const survey::Path& p : survey::paths)
    {
        const Outline line = Points(p.line);
        for (size_t i = 0; i + 1 < line.size(); ++i)
            if (SegmentDistance(x, z, line[i].a, line[i].b, line[i + 1].a, line[i + 1].b) < p.width * 0.5f + reach) return true;
    }
    return false;
}

// Painted lines, granite kerbs, drain grates, manhole covers, zebra crossings and
// parking. The survey gives only centre lines and widths, so the layout follows the
// usual practice on Memorial Drive and Massachusetts Avenue.
void Streets(Builder& b)
{
    const Look white{ 22, { 0.46f, 0.46f, 0.43f }, 0.75f }, yellow{ 22, { 0.52f, 0.33f, 0.035f }, 0.75f };
    const Look iron{ 22, { 0.060f, 0.055f, 0.050f }, 0.8f }, hole{ 22, { 0.006f, 0.006f, 0.006f }, 0.9f };
    const Look asphalt{ M_ROAD, { 0.075f, 0.074f, 0.072f }, 0.9f };
    std::vector<V3> crossings;
    Rng rng{ 77u };

    for (const survey::Road& r : survey::roads)
    {
        if (!r.traffic || r.width < 6.0f) continue;
        const Outline line = Points(r.line);
        const float half = r.width * 0.5f;
        auto paint = [&](const Look& look, float offset, float width, float dash, float period) {
            Along(line, offset, dash, period, [&](V3 a, V3 c) { Strip(b.Static(look, a.x, a.z), a, c, width, 0.135f); });
        };
        // Offsets are positive to the left of the direction the points are listed in.
        if (r.oneWay)
        {
            paint(yellow, half - 0.3f, 0.12f, 0, 0);
            paint(white, -(half - 0.3f), 0.12f, 0, 0);
            paint(white, 0.0f, 0.12f, 3.0f, 9.0f);
        }
        else
        {
            paint(yellow, 0.11f, 0.11f, 0, 0);
            paint(yellow, -0.11f, 0.11f, 0, 0);
            for (float s : { -1.0f, 1.0f })
            {
                if (r.width > 11.0f) paint(white, s * (half - 2.35f), 0.12f, 0, 0); // parking and cycle lane
                else paint(white, s * (half - 0.3f), 0.12f, 0, 0);
            }
        }

        // Parking. Wide avenues park inside the painted line; the river road has a bay
        // on its campus side wherever no path or tree is in the way.
        const bool avenue = !r.oneWay && r.width > 11.0f;
        const bool river = r.oneWay && r.width < 8.0f && line[0].b < -105.0f && line[0].b > -160.0f;
        if (avenue || river)
        for (size_t i = 0; i + 1 < line.size(); ++i)
        {
            const float dx = line[i + 1].a - line[i].a, dz = line[i + 1].b - line[i].b, l = std::sqrt(dx * dx + dz * dz);
            if (l < 8.0f) continue;
            const V3 t(dx / l, 0, dz / l), n(-t.z, 0, t.x), from(line[i].a, 0, line[i].b);
            for (float side : { -1.0f, 1.0f })
            {
                if (river && side * n.z < 0.0f) continue;
                const float offset = side * (avenue ? half - 1.15f : half + 1.3f);
                for (float d = 4.0f; d < l - 3.0f; d += 5.8f)
                {
                    const V3 c = from + t * d + n * offset;
                    if (OnCrossStreet(c.x, c.z, t.x, t.z, -3.0f)) continue;
                    bool blocked = false;
                    for (const V3& q : crossings) blocked = blocked || (std::fabs(q.x - c.x) < 6.0f && std::fabs(q.z - c.z) < 8.0f);
                    if (river)
                    {
                        for (float e : { -2.4f, 0.0f, 2.4f }) blocked = blocked || NearPath(c.x + t.x * e, c.z + t.z * e, 1.0f);
                        for (const survey::Point& tree : survey::trees)
                            blocked = blocked || (std::fabs(tree.x - c.x) < 2.8f && std::fabs(tree.z - c.z) < 1.8f);
                        if (blocked) continue;
                        Strip(b.Static(asphalt, c.x, c.z), c - t * 2.9f, c + t * 2.9f, 2.7f, 0.123f);
                        b.bays.push_back({ c.x, c.z, t.x, t.z });
                        Strip(b.Static(white, c.x, c.z), c - t * 2.9f - n * (side * 1.15f), c - t * 2.9f + n * (side * 1.15f), 0.1f, 0.135f);
                        // Kerb behind the bay.
                        const V3 back = c + n * (side * 1.34f);
                        Kerb(b.Static(kGranite, back.x, back.z), back - t * 2.9f, back + t * 2.9f);
                    }
                    if (blocked || rng.F() > 0.5f) continue;
                    // Cars face the way the traffic beside them runs.
                    const float facing = r.oneWay ? 1.0f : -side;
                    b.parked.push_back({ c.x, c.z, t.x * facing, t.z * facing });
                }
            }
        }

        // Kerbs: a granite upstand along both edges.
        for (float s : { -1.0f, 1.0f })
            Along(line, s * (half + 0.08f), 0, 0, [&](V3 a, V3 c) {
                Kerb(b.Static(kGranite, a.x, a.z), a, c);
            }, &b.bays);

        // Drain grates by the kerb and covers in the lanes.
        for (size_t i = 0; i + 1 < line.size(); ++i)
        {
            const float dx = line[i + 1].a - line[i].a, dz = line[i + 1].b - line[i].b, l = std::sqrt(dx * dx + dz * dz);
            if (l < 4.0f) continue;
            const V3 t(dx / l, 0, dz / l), n(-t.z, 0, t.x), from(line[i].a, 0, line[i].b);
            for (float d = 9.0f; d < l; d += 27.0f)
            {
                const V3 c = from + t * d - n * (half - 0.27f);
                if (OnCrossStreet(c.x, c.z, t.x, t.z, 0.0f)) continue;
                Strip(b.Static(iron, c.x, c.z), c - t * 0.36f, c + t * 0.36f, 0.4f, 0.137f);
                for (int k = -3; k <= 3; ++k)
                {
                    const V3 q = c + t * (0.092f * (float)k);
                    Strip(b.Static(hole, q.x, q.z), q - n * 0.15f, q + n * 0.15f, 0.045f, 0.139f);
                }
            }
            for (float d = rng.R(8.0f, 40.0f); d < l; d += rng.R(30.0f, 70.0f))
            {
                const V3 c = from + t * d + n * (rng.F() < 0.5f ? -0.22f : 0.22f) * r.width + V3(0, 0.137f, 0);
                MeshData& m = b.Static(iron, c.x, c.z);
                const uint32_t mid = m.Vert(c, { 0, 1, 0 });
                for (int k = 0; k <= 20; ++k)
                {
                    const float a = 6.2831853f * (float)k / 20.0f;
                    m.Vert(c + V3(std::cos(a) * 0.38f, 0, std::sin(a) * 0.38f), { 0, 1, 0 });
                }
                for (int k = 0; k < 20; ++k) m.Tri(mid, mid + 1 + k, mid + 2 + k);
                // The cast pattern: worn bars across the lid inside a ring, with a dark joint round it.
                MeshData& joint = b.Static(hole, c.x, c.z);
                auto ring = [&](MeshData& to, float inner, float outer, float up) {
                    for (int k = 0; k < 28; ++k)
                    {
                        const float a0 = 6.2831853f * (float)k / 28.0f, a1 = 6.2831853f * (float)(k + 1) / 28.0f;
                        const V3 d0(std::cos(a0), 0, std::sin(a0)), d1(std::cos(a1), 0, std::sin(a1)), y(0, up, 0);
                        const uint32_t v0 = to.Vert(c + d0 * inner + y, { 0, 1, 0 }), v1 = to.Vert(c + d0 * outer + y, { 0, 1, 0 }),
                                       v2 = to.Vert(c + d1 * outer + y, { 0, 1, 0 }), v3 = to.Vert(c + d1 * inner + y, { 0, 1, 0 });
                        to.Tri(v0, v2, v1);
                        to.Tri(v0, v3, v2);
                    }
                };
                ring(joint, 0.335f, 0.35f, 0.002f);
                for (int row = -3; row <= 3; ++row)
                {
                    const float o = 0.085f * (float)row, reach = std::sqrt(0.3f * 0.3f - o * o);
                    const V3 q = V3(c.x, 0, c.z) + n * o;
                    for (float s = -reach + (row % 2 ? 0.05f : 0.0f); s < reach - 0.05f; s += 0.13f)
                        Strip(joint, q + t * s, q + t * std::min(s + 0.085f, reach), 0.03f, 0.139f);
                }
            }

            // Zebra crossings where a footpath meets the street.
            for (const survey::Path& p : survey::paths)
            {
                const Outline walk = Points(p.line);
                for (size_t j = 0; j + 1 < walk.size(); ++j)
                {
                    const float ex = walk[j + 1].a - walk[j].a, ez = walk[j + 1].b - walk[j].b;
                    const float den = dx * ez - dz * ex;
                    if (std::fabs(den) < 0.3f * l * std::sqrt(ex * ex + ez * ez)) continue;
                    const float ax = walk[j].a - line[i].a, az = walk[j].b - line[i].b;
                    const float u = (ax * ez - az * ex) / den, v = (ax * dz - az * dx) / den;
                    if (u < 0 || u > 1 || v < -0.15f || v > 1.15f) continue;
                    const V3 at = from + t * (u * l);
                    bool taken = false;
                    for (const V3& q : crossings) taken = taken || (std::fabs(q.x - at.x) < 7.0f && std::fabs(q.z - at.z) < 7.0f);
                    if (taken || OnCrossStreet(at.x, at.z, t.x, t.z, 0.0f)) continue;
                    crossings.push_back(at);
                    for (float w = -half + 0.7f; w < half - 0.6f; w += 1.1f)
                        Strip(b.Static(white, at.x, at.z), at + n * w - t * 1.5f, at + n * w + t * 1.5f, 0.55f, 0.141f);
                }
            }
        }


    }
}

void Ground(Builder& b)
{
    const Look road{ M_ROAD, { 0.05f, 0.05f, 0.055f }, 0.9f };
    const Look lawn{ M_LAWN, { 0.08f, 0.14f, 0.03f }, 0.95f };
    const Look water{ M_WATER, { 0.01f, 0.02f, 0.02f }, 0.03f };
    const Look mark{ 22, { 0.55f, 0.53f, 0.45f }, 0.8f };
    auto plane = [&](const Look& look, float x0, float x1, float z0, float z1, float y, float cell) {
        for (float z = z0; z < z1; z += cell)
            for (float x = x0; x < x1; x += cell)
            {
                const float xa = x, xb = min(x + cell, x1), za = z, zb = min(z + cell, z1);
                b.Static(look, (xa + xb) * 0.5f, (za + zb) * 0.5f).Quad({ xa, y, za }, { xb, y, za }, { xb, y, zb }, { xa, y, zb }, { 0, 1, 0 });
            }
    };
    // Ground layers sit a few centimetres apart so that they do not flicker when seen from far off.
    plane(kPaver, -500, 500, kShore, 460, 0.0f, 48.0f);
    plane(road, -900, 900, -900, -560, 0.0f, 300.0f);
    plane(water, -900, 900, -560, kShore, RIVER_Y, 190.0f);
    for (const survey::Shape& g : survey::grass)
    {
        const Outline o = Points(g);
        Cap(b.Static(lawn, o[0].a, o[0].b), o, kLawnY);
    }
    for (const survey::Path& p : survey::paths) {
        const bool open = AcrossLawn(Points(p.line));
        Ribbon(b, open ? kCourtPath : kPaver, Points(p.line), p.width, 0.055f);
        if (open) Ribbon(b, kCourtTurf, Points(p.line), p.width, 0.036f);
    }
    for (const survey::Road& r : survey::roads)
    {
        const Outline line = Points(r.line);
        Ribbon(b, road, line, r.width, 0.125f);
    }
    Streets(b);
    // Reflecting pool down the middle of the court. Artistic licence: the real lawn has none.
    // Campus::SetPool swaps it for plain grass.
    plane(water, -kPoolX, kPoolX, kPoolZ0, kPoolZ1, WATER_Y, 14.0f);
    MeshData g;
    const float o = kPoolX + 0.5f;
    g.Box({ -o, 0, kPoolZ0 - 0.5f }, { -kPoolX, 0.24f, kPoolZ1 + 0.5f }, 63 & ~8);
    g.Box({ kPoolX, 0, kPoolZ0 - 0.5f }, { o, 0.24f, kPoolZ1 + 0.5f }, 63 & ~8);
    g.Box({ -kPoolX, 0, kPoolZ0 - 0.5f }, { kPoolX, 0.24f, kPoolZ0 }, 4 | 16 | 32);
    g.Box({ -kPoolX, 0, kPoolZ1 }, { kPoolX, 0.24f, kPoolZ1 + 0.5f }, 4 | 16 | 32);
    for (Entity m : b.Upload(g)) b.campus.poolParts.push_back(b.Instance(m, kGranite));
    b.campus.poolBox = b.campus.boxes.size();
    b.Solid(-o, kPoolZ0 - 0.5f, o, kPoolZ1 + 0.5f, 0, 1.4f);
    MeshData turf;
    turf.Quad({ -o, kLawnY, kPoolZ0 - 0.5f }, { o, kLawnY, kPoolZ0 - 0.5f }, { o, kLawnY, kPoolZ1 + 0.5f }, { -o, kLawnY, kPoolZ1 + 0.5f }, { 0, 1, 0 });
    for (Entity m : b.Upload(turf)) b.campus.turf.push_back(b.Instance(m, lawn));
    // River embankment.
    MeshData& wall = b.Static(kGranite, 0, kShore);
    wall.Box({ -900, RIVER_Y - 0.5f, kShore - 0.6f }, { 900, 0.35f, kShore }, 4 | 32 | 16);
    wall.Box({ -900, RIVER_Y - 0.5f, -560.0f }, { 900, 0.3f, -559.4f }, 4 | 16);

    b.campus.pool.point = { 0, WATER_Y, 0.5f * (kPoolZ0 + kPoolZ1) };
    b.campus.pool.normal = { 0, 1, 0 };
    b.campus.pool.boundsMin = { -kPoolX, WATER_Y, kPoolZ0 };
    b.campus.pool.boundsMax = { kPoolX, WATER_Y, kPoolZ1 };
    b.campus.river.point = { 0, RIVER_Y, -360 };
    b.campus.river.normal = { 0, 1, 0 };
    b.campus.river.boundsMin = { -900, RIVER_Y, -560 };
    b.campus.river.boundsMax = { 900, RIVER_Y, kShore };

    // Where grass grows comes from the survey. It records no mowing or heights, so every
    // length here is an estimate: 5 cm on the court, 9 cm elsewhere, 16 cm on the river
    // side and 18 cm round tree trunks. Blades start below the lawn surface, hence kLawnY.
    Campus::GrassMap& map = b.campus.grass;
    map.originX = -150;
    map.originZ = -180;
    map.cellSize = 0.5f;
    map.width = 600;
    map.depth = 640;
    map.density.assign((size_t)map.width * map.depth, 0);
    map.height.assign((size_t)map.width * map.depth, 0.0f);
    auto stamp = [&](float x0, float z0, float x1, float z1, auto&& fn) {
        const int i0 = max(0, (int)((x0 - map.originX) / map.cellSize)), i1 = min(map.width - 1, (int)((x1 - map.originX) / map.cellSize));
        const int j0 = max(0, (int)((z0 - map.originZ) / map.cellSize)), j1 = min(map.depth - 1, (int)((z1 - map.originZ) / map.cellSize));
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i)
                fn((size_t)j * map.width + i, map.originX + ((float)i + 0.5f) * map.cellSize, map.originZ + ((float)j + 0.5f) * map.cellSize);
    };
    for (const survey::Shape& s : survey::grass)
    {
        const Outline shape = Points(s);
        float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (const P2& p : shape) { x0 = min(x0, p.a); x1 = max(x1, p.a); z0 = min(z0, p.b); z1 = max(z1, p.b); }
        stamp(x0, z0, x1, z1, [&](size_t k, float x, float z) {
            if (!Inside(shape, x, z)) return;
            map.density[k] = 255;
            // Mown court lawns are short; verges toward the river grow longer.
            map.height[k] = kLawnY + (z < -100.0f ? 0.16f : (std::fabs(x) < 50 && z > -80 ? 0.05f : 0.09f));
        });
    }
    for (const survey::Point& t : survey::trees) // longer around tree bases
        stamp(t.x - 1.2f, t.z - 1.2f, t.x + 1.2f, t.z + 1.2f, [&](size_t k, float x, float z) {
            if (map.density[k] && (x - t.x) * (x - t.x) + (z - t.z) * (z - t.z) < 1.44f) map.height[k] = kLawnY + 0.18f;
        });
    auto clear = [&](const Outline& line, float width, bool open = false) {
        const float h = width * 0.5f;
        for (size_t i = 0; i + 1 < line.size(); ++i)
            stamp(min(line[i].a, line[i + 1].a) - h, min(line[i].b, line[i + 1].b) - h, max(line[i].a, line[i + 1].a) + h, max(line[i].b, line[i + 1].b) + h,
                  [&](size_t k, float x, float z) {
                      if (SegmentDistance(x, z, line[i].a, line[i].b, line[i + 1].a, line[i + 1].b) >= h) return;
                      if (open) b.campus.poolCells.push_back((uint32_t)k);
                      map.density[k] = 0;
                  });
    };
    for (const survey::Path& p : survey::paths) clear(Points(p.line), p.width, AcrossLawn(Points(p.line)));
    for (const survey::Road& r : survey::roads) clear(Points(r.line), r.width);
    for (const Builder::Spot& s : b.bays) clear({ { s.x - s.tx * 3.0f, s.z - s.tz * 3.0f }, { s.x + s.tx * 3.0f, s.z + s.tz * 3.0f } }, 3.0f);
    stamp(-kPoolX - 1.0f, kPoolZ0 - 1.0f, kPoolX + 1.0f, kPoolZ1 + 1.0f, [&](size_t k, float, float) { b.campus.poolCells.push_back((uint32_t)k); });
}

// ---------------------------------------------------------------------------
// Registers an object whose mesh is swapped with distance.
void Detailed(Builder& b, const std::array<Entity, kLodLevels>& meshes, const Look& look, V3 pos, float yaw, float scale, int level,
              float near, float far, bool shadows = true)
{
    const Entity e = b.Instance(meshes[level], look, pos, yaw, scale, 0, shadows);
    b.campus.lods.push_back({ e, { meshes[0], meshes[1], meshes[2] }, pos.x, pos.z, near, far, (uint8_t)level });
}

// One mesh per level; each prop stays well inside the 16 bit index range.
std::array<Entity, kLodLevels> Levels(Builder& b, const MeshData (&data)[kLodLevels])
{
    std::array<Entity, kLodLevels> out{};
    for (int i = 0; i < kLodLevels; ++i) out[i] = b.UploadInstanced(data[i]).front();
    return out;
}

// How detailed something starts out, before the first Update: by distance from the court.
int StartLevel(float x, float z, float near, float far)
{
    const float dx = max(std::fabs(x) - 30.0f, 0.0f), dz = max(max(-45.0f - z, z - 45.0f), 0.0f);
    const float d = std::sqrt(dx * dx + dz * dz);
    return d < near * 0.35f ? 0 : d < far * 0.8f ? 1 : 2;
}

// A converted model ready to place: one mesh per level for each of its parts.
struct Placed
{
    struct Part { Look look; std::array<Entity, kLodLevels> mesh; };
    std::vector<Part> parts;
    explicit operator bool() const { return !parts.empty(); }
};

Placed LoadPlaced(Builder& b, const char* name)
{
    Placed out;
    Model model;
    if (!LoadModel(b.campus.modelDirectory + "/" + name + ".kmesh", model) || model.levels.size() < kLodLevels) return out;
    for (size_t k = 0; k < model.levels[0].size(); ++k)
    {
        const ModelPart& part = model.levels[0][k];
        const V3 c = part.colour;
        Look look{ M_PAINT, c, 0.6f };
        if (part.slot == kModelWood) look = { M_WOOD, { 0.20f, 0.10f, 0.05f }, 0.5f };
        if (part.slot == kModelIron) look = { M_METAL, { 0.03f, 0.032f, 0.034f }, 0.4f };
        // The leaf and bark shading multiplies a green or brown of its own by twice the tint.
        if (part.slot == kModelLeaf) look = { M_LEAF, { c.x * 3.6f, c.y * 3.3f, c.z * 5.0f }, 0.6f };
        if (part.slot == kModelTrunk) look = { M_BARK, { c.x, c.y, c.z }, 0.95f };
        if (part.slot == kModelBark) look = { M_BARK, { c.x * 0.8f, c.y * 0.8f, c.z * 0.8f }, 0.95f };
        if (part.slot == kModelCard) look = { M_CARD, { 1.0f, 1.0f, 1.0f }, 0.68f };
        Placed::Part placed{ look, {} };
        for (int level = 0; level < kLodLevels; ++level)
        {
            const auto& list = model.levels[(size_t)level];
            placed.mesh[(size_t)level] = b.UploadInstanced(list[std::min(k, list.size() - 1)].mesh).front();
        }
        out.parts.push_back(placed);
    }
    return out;
}

void Place(Builder& b, const Placed& model, V3 pos, float yaw, float scale, float near, float far, bool dissolve = false)
{
    const int level = StartLevel(pos.x, pos.z, near, far);
    for (const Placed::Part& part : model.parts)
    {
        // Trees dissolve between levels; small plants swap like everything else.
        if (part.look.id != M_CARD || !dissolve)
        {
            Detailed(b, part.mesh, part.look, pos, yaw, scale, level, near, far);
            continue;
        }
        for (int k = 0; k < kLodLevels; ++k)
        {
            const Entity mesh = part.mesh[(size_t)k];
            const Entity e = b.Instance(mesh, part.look, pos, yaw, scale);
            // The shader reads the level from here (CardKeep in campus.hlsl).
            b.scene.reg.renderers.TryGet(e)->material.metallic = 0.25f * (float)(k + 1);
            b.campus.lods.push_back({ e, { mesh, mesh, mesh }, pos.x, pos.z, near, far, (uint8_t)level, (int8_t)k });
        }
    }
}

void Planting(Builder& b)
{
    const Look bark{ M_BARK, { 0.12f, 0.09f, 0.07f }, 0.95f };
    const Look birchBark{ M_BARK, { 0.34f, 0.31f, 0.27f }, 0.9f };
    const Look leaf[kTreeKinds] = { { M_LEAF, { 0.52f, 0.52f, 0.50f }, 0.6f }, { M_LEAF, { 0.42f, 0.46f, 0.50f }, 0.6f },
                                    { M_LEAF, { 0.62f, 0.56f, 0.42f }, 0.6f }, { M_LEAF, { 0.66f, 0.62f, 0.46f }, 0.6f } };
    constexpr int kSeeds = 2;
    std::array<Entity, kLodLevels> wood[kTreeKinds][kSeeds], leaves[kTreeKinds][kSeeds], tips[kTreeKinds][kSeeds];
    for (int k = 0; k < kTreeKinds; ++k)
        for (int v = 0; v < kSeeds; ++v)
        {
            MeshData w[kLodLevels], l[kLodLevels], n[kLodLevels];
            for (int level = 0; level < kLodLevels; ++level)
            {
                TreeMesh t = MakeTree(k, 41u + (uint32_t)(k * 7 + v), level, !b.high);
                w[level] = std::move(t.wood);
                l[level] = std::move(t.leaves);
                n[level] = std::move(t.tips);
            }
            wood[k][v] = Levels(b, w);
            leaves[k][v] = Levels(b, l);
            tips[k][v] = Levels(b, n);
        }
    Look tip[kTreeKinds];
    for (int k = 0; k < kTreeKinds; ++k) tip[k] = { M_LEAF, { leaf[k].tint.x * 1.45f, leaf[k].tint.y * 1.3f, leaf[k].tint.z * 0.8f }, 0.6f };
    // Grown trees (tools/grow_tree.py) stand wherever the survey has a tree; the procedural ones are the
    // fallback if the models are missing.
    const Placed oaks[4] = { LoadPlaced(b, "elm0"), LoadPlaced(b, "elm1"), LoadPlaced(b, "elm2"), LoadPlaced(b, "elm3") };
    const Placed small = LoadPlaced(b, "young0");
    Rng r{ 77u };
    // No two neighbours stand alike: each tree is broader or taller than the next and
    // leans a little its own way.
    Rng own{ 913u };
    auto vary = [&](size_t first) {
        const float wide = own.R(0.92f, 1.10f), tall = own.R(0.95f, 1.10f), lean = own.R(0.0f, 0.07f), way = own.R(0.0f, 6.28f);
        const float ax = std::cos(way) * std::sin(lean * 0.5f), az = std::sin(way) * std::sin(lean * 0.5f), aw = std::cos(lean * 0.5f);
        for (size_t i = first; i < b.campus.entities.size(); ++i)
        {
            Transform& at = *b.scene.reg.transforms.TryGet(b.campus.entities[i]);
            at.scale = { at.scale.x * wide, at.scale.y * tall, at.scale.z * wide };
            // The lean, applied after the turn about the upright.
            const float y = at.rotation.y, w = at.rotation.w;
            at.rotation = { ax * w - az * y, aw * y, az * w + ax * y, aw * w };
        }
        // How far the trunk now reaches from its foot, up to head height, per unit of scale.
        return 0.58f * wide + 2.2f * std::sin(lean);    };
    for (const survey::Point& t : survey::trees)
    {
        if (std::fabs(t.x) > 230 || t.z < -185 || t.z > 260) continue;
        // The court's rows are planes; elsewhere the kinds mix, with birches near the river.
        const bool court = std::fabs(t.x) < 45 && t.z > -35 && t.z < 70;
        const int pick = (int)(r.F() * 3.999f);
        const int kind = court ? (pick == 3 ? 2 : 0) : (t.z < -110 ? (pick % 2 ? 3 : 1) : pick);
        const int v = (int)(r.F() * 1.999f);
        const float yaw = r.R(0, 6.28f), scale = r.R(0.82f, 1.05f);
        const int level = StartLevel(t.x, t.z, 32.0f, 85.0f);
        const V3 p(t.x, 0, t.z);
        const Placed& big = oaks[(int)(own.F() * 3.999f)];
        // The few before the steps are young ones, which leave the lettering clear.
        const bool young = small && std::fabs(t.x) < 30 && t.z > 45 && t.z < 70;
        const Placed& oak = young ? small : big;
        if (oak)
        {
            const size_t first = b.campus.entities.size();
            const float size = scale * (young ? 1.05f : court ? 1.16f : 0.92f);
            Place(b, oak, p, yaw, size, 31.0f, 84.0f, true);
            const float reach = vary(first) * size;
            if (std::fabs(t.x) < 101 && t.z > -174 && t.z < 137) b.Post(t.x, t.z, (young ? 0.35f * reach + 0.14f : reach) + 0.28f, 0, 4);
            // Where the survey's tree stood that day: { survey x, survey z, x, size }.
            constexpr float kThatDay[][4] = { { -25.9f, -2.9f, -25.9f, 0 }, { -25.9f, 8.0f, -26.8f, 1.30f }, { -25.7f, 18.0f, 0, 0 }, { -25.9f, 29.0f, -26.8f, 1.05f },
                                              { 26.6f, -2.6f, 27.2f, 1.30f }, { 26.9f, 8.9f, 0, 0 }, { 27.1f, 20.0f, 0, 0 }, { 27.6f, 30.8f, 27.9f, 0.85f },
                                              { 17.4f, 55.1f, 21.4f, 0.80f }, { 25.2f, 52.5f, 0, 0 }, { -15.9f, 54.0f, -15.9f, 1.05f } };
            for (const auto& s : kThatDay)
                if (std::fabs(s[0] - t.x) < 0.3f && std::fabs(s[1] - t.z) < 0.3f)
                    for (size_t i = first; i < b.campus.entities.size(); ++i)
                    {
                        const Transform& at = *b.scene.reg.transforms.TryGet(b.campus.entities[i]);
                        b.campus.staged.push_back({ b.campus.entities[i], at.position, at.scale, s[2], s[3] });
                    }
            continue;
        }
        Detailed(b, wood[kind][v], kind == 3 ? birchBark : bark, p, yaw, scale, level, 32.0f, 85.0f);
        Detailed(b, leaves[kind][v], leaf[kind], p, yaw, scale, level, 32.0f, 85.0f);
        Detailed(b, tips[kind][v], tip[kind], p, yaw, scale, level, 32.0f, 85.0f);
        if (std::fabs(t.x) < 101 && t.z > -174 && t.z < 137) b.Post(t.x, t.z, 0.5f * scale, 0, 4);
    }

    // The Esplanade's trees on the Boston bank.
    for (float x = -620; x < 620; x += r.R(9.0f, 17.0f))
    {
        if (std::fabs(x + 159.5f) < 16 || std::fabs(x - 780) < 16) continue;
        const int kind = (int)(r.F() * 3.999f);
        const V3 at(x, 0, -566.0f - r.R(0.0f, 9.0f));
        const float yaw = r.R(0, 6.28f), scale = r.R(0.8f, 1.15f);
        if (const Placed& oak = oaks[kind])
        {
            // Across the river: the coarsest level only.
            const size_t first = b.campus.entities.size();
            for (const Placed::Part& part : oak.parts) b.Instance(part.mesh[2], part.look, at, yaw, scale, 0, false);
            vary(first);
            continue;
        }
        b.Instance(wood[kind][0][2], bark, at, yaw, scale, 0, false);
        b.Instance(leaves[kind][0][2], leaf[kind], at, yaw, scale, 0, false);
        b.Instance(tips[kind][0][2], tip[kind], at, yaw, scale, 0, false);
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
        b.Solid(x - 0.6f, z0, x + 0.6f, z1, 0, 1.4f);
    };
    // Planting beds at the foot of the court facades. Artistic licence.
    const Placed shrubs[4] = { LoadPlaced(b, "shrub0"), LoadPlaced(b, "shrub1"), LoadPlaced(b, "shrub2"), LoadPlaced(b, "shrub3") };
    for (float wall : { -52.6f, 53.2f })
        for (int i = 0; i < 6; ++i)
        {
            const float z0 = -18.0f + 13.5f * (float)i, z1 = z0 + 11.0f;
            if (!shrubs[0])
            {
                hedgeRun(wall, z0, z1);
                continue;
            }
            // Dark mulch under the planting, edged in granite.
            b.Static(Look{ M_ROOF, { 0.045f, 0.028f, 0.018f }, 0.95f }, wall, z0).Box({ wall - 0.85f, 0, z0 }, { wall + 0.85f, 0.09f, z1 }, 63 & ~8);
            for (float edge : { wall - 0.93f, wall + 0.85f })
                b.Static(Look{ M_GRANITE, { 0.34f, 0.33f, 0.31f }, 0.7f }, wall, z0).Box({ edge, 0, z0 }, { edge + 0.08f, 0.13f, z1 }, 63 & ~8);
            for (float z = z0 + 0.6f; z < z1 - 0.3f; z += r.R(0.95f, 1.2f))
            {
                const int kind = (int)(r.F() * 3.999f);
                if (shrubs[kind]) Place(b, shrubs[kind], { wall + r.R(-0.12f, 0.12f), 0.06f, z }, r.R(0, 6.28f), r.R(0.8f, 1.05f), 14.0f, 40.0f);
            }
            b.Solid(wall - 0.9f, z0, wall + 0.9f, z1, 0, 1.4f);
        }
}

void Furniture(Builder& b)
{
    const Look globe{ M_LAMP, { 0.55f, 0.52f, 0.45f }, 0.2f };
    const Look wood{ M_WOOD, { 0.22f, 0.11f, 0.05f }, 0.5f };
    const Look iron{ M_METAL, { 0.035f, 0.034f, 0.033f }, 0.45f };
    std::array<Entity, kLodLevels> post, lantern, seat, frame;
    {
        MeshData iron[kLodLevels], glass[kLodLevels], slats[kLodLevels], ends[kLodLevels];
        for (int level = 0; level < kLodLevels; ++level)
        {
            MakeLamp(iron[level], glass[level], level);
            MakeBench(slats[level], ends[level], level);
        }
        post = Levels(b, iron);
        lantern = Levels(b, glass);
        seat = Levels(b, slats);
        frame = Levels(b, ends);
    }
    auto addLamp = [&](float x, float z) {
        const int level = StartLevel(x, z, 20.0f, 70.0f);
        Detailed(b, post, kBronze, { x, 0, z }, 0, 1, level, 20.0f, 70.0f);
        Detailed(b, lantern, globe, { x, 0, z }, 0, 1, level, 20.0f, 70.0f, false);
        b.Post(x, z, 0.28f, 0, 4);
        b.campus.lights.push_back({ { x, LAMP_Y, z }, { 1.0f, 0.66f, 0.34f }, 7.0f, 14.0f });
    };
    auto licensed = [&](size_t first) {
        for (size_t i = first; i < b.campus.entities.size(); ++i)
            b.campus.licence.push_back({ b.campus.entities[i], b.scene.reg.transforms.TryGet(b.campus.entities[i])->scale });
    };
    size_t first = b.campus.entities.size();
    for (int i = 0; i < (int)LAMP_COUNT; ++i)
    {
        addLamp(-LAMP_X, LAMP_Z0 + LAMP_DZ * (float)i);
        addLamp(LAMP_X, LAMP_Z0 + LAMP_DZ * (float)i);
    }
    licensed(first);
    for (int i = -2; i <= 2; ++i) // facade floods, matching the shader
        b.campus.lights.push_back({ { (float)i * 9.0f, TERRACE_Y + 0.25f, 64.6f }, { 1.0f, 0.72f, 0.42f }, 2.6f, 30.0f });

    // Surveyed street lamps outside the court (the court's own are artistic licence).
    for (const survey::Point& p : survey::lamps)
        if (std::fabs(p.x) < 180 && p.z > -185 && p.z < 230) addLamp(p.x, p.z);

    const Placed scanned = LoadPlaced(b, "bench");
    auto addBench = [&](float x, float z, float yaw) {
        if (scanned)
            Place(b, scanned, { x, 0, z }, yaw, 1, 18.0f, 55.0f);
        else
        {
            const int level = StartLevel(x, z, 18.0f, 55.0f);
            Detailed(b, seat, wood, { x, 0, z }, yaw, 1, level, 18.0f, 55.0f);
            Detailed(b, frame, iron, { x, 0, z }, yaw, 1, level, 18.0f, 55.0f);
        }
        const bool turned = std::fabs(std::sin(yaw)) > 0.7f;
        b.Solid(x - (turned ? 0.45f : 0.98f), z - (turned ? 0.98f : 0.45f), x + (turned ? 0.45f : 0.98f), z + (turned ? 0.98f : 0.45f), 0, 1.4f);
    };
    // Benches facing the pool (artistic licence), then the surveyed ones.
    first = b.campus.entities.size();
    for (int s = -1; s <= 1; s += 2)
        for (int i = 0; i < 4; ++i)
            addBench((float)s * 11.2f, -34.0f + 15.0f * (float)i, s < 0 ? -kPi * 0.5f : kPi * 0.5f);
    licensed(first);
    for (const survey::Point& p : survey::benches)
        if (std::fabs(p.x) < 180 && p.z > -185 && p.z < 230) addBench(p.x, p.z, 0.0f);

    // Railing along the river wall.
    for (float x = -180; x < 180; x += 24.0f)
        MakeRailing(b.Static(kBronze, x + 12.0f, kShore + 0.3f), { x, 0.0f, kShore + 0.3f }, { x + 24.0f, 0.0f, kShore + 0.3f });
}

// Boston as seen across the river. Bearings follow the map; distances are pulled in to
// three quarters to stay inside the sky, with heights reduced to match. Massing is approximate.
void Distance(Builder& b)
{
    Rng r{ 99u };
    auto box = [&](const Look& look, float x, float z, float w, float d, float h, float y = 0.0f) {
        b.Static(look, x, z).Box({ x - w * 0.5f, y, z - d * 0.5f }, { x + w * 0.5f, y + h, z + d * 0.5f }, 63 & ~8);
    };
    const Look sky1{ M_SKYLINE, { 0.11f, 0.14f, 0.18f }, 0.5f }, sky2{ M_SKYLINE, { 0.20f, 0.15f, 0.12f }, 0.5f }, sky3{ M_SKYLINE, { 0.24f, 0.23f, 0.22f }, 0.5f };
    const Look* sky[3] = { &sky1, &sky2, &sky3 };
    const Look glass{ M_GLASS, { 0.1f, 0.13f, 0.17f }, 0.08f }, slate{ M_ROOF, { 0.07f, 0.07f, 0.08f }, 0.8f };
    const Look bricks[3] = { { M_BRICK, { 0.30f, 0.11f, 0.07f }, 0.9f }, { M_BRICK, { 0.24f, 0.13f, 0.09f }, 0.9f }, { M_BRICK, { 0.36f, 0.19f, 0.12f }, 0.9f } };

    // Back Bay's row houses along the far bank.
    for (float x = -640; x < 640;)
    {
        const float w = r.R(7.0f, 11.0f), h = r.R(12.5f, 19.0f);
        const Look& wall = bricks[(int)(r.F() * 2.999f)];
        MakeRowHouse(b.Static(wall, x, -590), b.Static(kTrim, x, -590), b.Static(glass, x, -590), b.Static(slate, x, -590), x, x + w, -590.0f + r.R(-1.0f, 1.0f), h, r);
        x += w + (r.F() < 0.1f ? 9.0f : 0.0f);
    }
    // Blocks behind them, stepped and capped so no two read the same.
    auto block = [&](float x, float z, float w, float d, float h) {
        const Look& look = *sky[(int)(r.F() * 2.999f)];
        box(look, x, z, w, d, h);
        const float kind = r.F();
        if (kind < 0.35f)
            box(look, x, z, w * 0.6f, d * 0.6f, h * 0.22f, h);
        else if (kind < 0.55f)
            box(look, x + w * 0.2f, z, w * 0.3f, d * 0.5f, r.R(3, 6), h);
        else if (kind < 0.7f)
            b.Static(slate, x, z).Lathe({ x, h, z }, { { w * 0.4f, 0.0f }, { 0.0f, w * 0.45f } }, 4);
    };
    for (float x = -760; x < 760; x += r.R(13, 26)) block(x, -650 - r.R(0, 110), r.R(11, 22), r.R(12, 22), r.F() < 0.1f ? r.R(45, 80) : r.R(14, 34));
    for (int i = 0; i < 70; ++i) block(r.R(200, 620), -r.R(800, 1150), r.R(18, 34), r.R(18, 34), r.R(30, 100));
    for (int i = 0; i < 40; ++i) block(r.R(780, 1100), -r.R(380, 700), r.R(18, 32), r.R(18, 32), r.R(28, 105));

    // Prudential Tower: square shaft, close set piers, a plant storey and a mast.
    box(sky3, 112, -1130, 42, 42, 168);
    for (int i = 0; i <= 8; ++i)
    {
        const float t = -21.0f + 5.25f * (float)i;
        box(sky2, 112 + t, -1108.6f, 1.0f, 1.2f, 166);
        box(sky2, 90.6f, -1130 + t, 1.2f, 1.0f, 166);
        box(sky2, 133.4f, -1130 + t, 1.2f, 1.0f, 166);
    }
    box(sky1, 112, -1130, 45, 45, 7, 168);
    box(sky2, 112, -1130, 24, 24, 9, 175);
    b.Static(kFrame, 112, -1130).Tube({ { 112, 184, -1130 }, { 112, 214, -1130 } }, { 1.1f, 0.25f }, 8);
    // The glass slab at 200 Clarendon: a parallelogram in plan.
    {
        MeshData& g = b.Static(glass, 614, -1155);
        const V3 p[4] = { { 582, 0, -1150 }, { 634, 0, -1138 }, { 646, 0, -1162 }, { 594, 0, -1174 } };
        for (int i = 0; i < 4; ++i)
        {
            const V3 a = p[i], c2 = p[(i + 1) % 4], up(0, 182, 0);
            V3 n = normalize(cross(c2 - a, V3(0, 1, 0)));
            if (dot(n, (a + c2) * 0.5f - V3(614, 0, -1156)) < 0) n = n * -1.0f;
            g.Quad(a, c2, c2 + up, a + up, n);
        }
        g.Quad(p[0] + V3(0, 182, 0), p[1] + V3(0, 182, 0), p[2] + V3(0, 182, 0), p[3] + V3(0, 182, 0), { 0, 1, 0 });
    }
    // 111 Huntington, with its open crown.
    box(sky1, 40, -1070, 30, 30, 122);
    for (int i = 0; i < 8; ++i)
    {
        const float a = 6.2831853f * (float)i / 8.0f;
        b.Static(kFrame, 40, -1070).Tube({ { 40 + 15 * std::cos(a), 122, -1070 + 15 * std::sin(a) }, { 40 + 11 * std::cos(a), 136, -1070 + 11 * std::sin(a) }, { 40, 143, -1070 } }, { 0.8f, 0.6f, 0.4f }, 5);
    }
    // The State House and its gilded dome on Beacon Hill.
    {
        const Look gold{ M_METAL, { 0.85f, 0.62f, 0.18f }, 0.25f };
        box(bricks[0], 900, -590, 76, 26, 24);
        box(kStone, 900, -576, 26, 6, 30);
        MeshData& d = b.Static(kStone, 900, -590);
        d.Lathe({ 900, 24, -590 }, { { 13.0f, 0.0f }, { 13.0f, 10.0f }, { 14.0f, 11.0f } }, 24);
        std::vector<P2> cap;
        for (int i = 0; i <= 10; ++i)
        {
            const float a = 1.5708f * (float)i / 10.0f;
            cap.push_back({ 12.5f * std::cos(a), 11.0f + 12.0f * std::sin(a) });
        }
        b.Static(gold, 900, -590).SmoothLathe({ 900, 24, -590 }, cap, 32);
        b.Static(gold, 900, -590).Lathe({ 900, 47, -590 }, { { 2.2f, 0.0f }, { 2.2f, 4.0f }, { 0.0f, 8.0f } }, 8);
    }
    // The red triangle sign above Kenmore Square.
    {
        const Look white{ 22, { 0.75f, 0.74f, 0.72f }, 0.5f }, red{ 22, { 0.62f, 0.03f, 0.02f }, 0.5f };
        box(sky2, -610, -745, 40, 24, 30);
        box(white, -610, -733, 20, 1.0f, 20, 30);
        MeshData& m = b.Static(red, -610, -732);
        const uint32_t k = m.Vert({ -618, 34, -732.3f }, { 0, 0, 1 });
        m.Vert({ -602, 34, -732.3f }, { 0, 0, 1 });
        m.Vert({ -610, 48, -732.3f }, { 0, 0, 1 });
        m.Tri(k, k + 1, k + 2);
    }
    // The two bridges: Massachusetts Avenue and, upstream of Beacon Hill, the Longfellow.
    MakeBridge(b.Static(kPaver, -160, -380), b.Static(kGranite, -160, -380), b.Static(kBronze, -160, -380), -159.5f, -560.0f, -178.0f, 21.0f, false);
    MakeBridge(b.Static(kPaver, 780, -380), b.Static(kGranite, 780, -380), b.Static(kBronze, 780, -380), 780.0f, -560.0f, -178.0f, 18.0f, true);
}

void StataCentre(Builder& b, float cx, float cz)
{
    // Leaning drums and prisms where the survey puts the Stata Center; the forms are loose.
    Rng r{ 99u };
    const Look brick{ M_BRICK, { 0.30f, 0.11f, 0.07f }, 0.9f };
    const Look steel{ M_METAL, { 0.55f, 0.57f, 0.60f }, 0.3f }, copper{ M_METAL, { 0.55f, 0.38f, 0.22f }, 0.35f };
    // Volumes that lean and twist as they rise: a mix of rounded drums and skewed prisms,
    // with strip windows on the brick ones.
    const Look warmGlass{ M_SKYLINE, { 0.16f, 0.19f, 0.23f }, 0.3f };
    for (int i = 0; i < 17; ++i)
    {
        const bool tall = i < 7;
        const float x = cx + r.R(-30, 30), z = cz + (tall ? r.R(0, 24) : r.R(-24, 2));
        const float h = tall ? r.R(26, 46) : r.R(10, 22), w = r.R(4.5f, 8.5f);
        const Look& look = i % 3 == 0 ? brick : (i % 3 == 1 ? steel : copper);
        MeshData& m = b.Static(look, cx, cz);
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
                    MeshData& g = b.Static(warmGlass, cx, cz);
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
}

// Creates the moving things; Animate places them.
void Life(Builder& b)
{
    Campus& c = b.campus;
    Rng r{ 2024u };
    auto mesh = [&](const MeshData& m) { return b.UploadInstanced(m).front(); };
    auto add = [&](Campus::Mover& m, Entity geometry, const Look& look, bool shadows = true) {
        const Entity e = b.Instance(geometry, look, V3(0, 0, 0), 0, 1, 0, shadows);
        m.part[m.parts++] = e;
        return e;
    };

    Model models[2];
    LoadModel(c.modelDirectory + "/car_hybrid.kmesh", models[0]);
    LoadModel(c.modelDirectory + "/car_hatch.kmesh", models[1]);
    for (int style = 0; style < kCarStyles; ++style)
        for (int level = 0; level < 3; ++level)
        {
            CarMeshes car;
            MeshData* part[8] = { &car.paint, &car.glass, &car.dark, &car.head, &car.tail, &car.rim, &car.plate, &car.wheel };
            const Model& model = models[std::max(0, style - kCarStyles + 2)];
            if (style >= kCarStyles - 2 && model.levels.size() == 3)
            {
                for (const ModelPart& piece : model.levels[(size_t)level])
                {
                    MeshData& to = *part[std::clamp(piece.slot - 100, 0, 6)];
                    const uint32_t first = (uint32_t)to.v.size();
                    to.v.insert(to.v.end(), piece.mesh.v.begin(), piece.mesh.v.end());
                    for (uint32_t at : piece.mesh.idx) to.idx.push_back(first + at);
                }
                // A dark lining from the coarsest shape, so that a sight line under a sill
                // or past a wheel never looks through a panel.
                for (const ModelPart& piece : model.levels[2])
                    for (size_t k = 0; piece.slot <= 101 && k + 2 < piece.mesh.idx.size(); k += 3) // paint and glass
                    {
                        uint32_t tri[3];
                        for (int i = 0; i < 3; ++i)
                        {
                            const MeshData::Vtx& outer = piece.mesh.v[piece.mesh.idx[k + (size_t)i]];
                            tri[i] = car.dark.Vert(outer.p - outer.n * 0.045f, outer.n * -1.0f);
                        }
                        car.dark.Tri(tri[0], tri[1], tri[2]);
                    }
            }
            else
                MakeCar(car, style < kCarStyles - 2 ? style : style - kCarStyles + 2, level);
            MakeWheels(car, style, level);
            for (MeshData* p : part) // small parts are left out far away; keep a stand-in, out of sight inside the car
                if (p->idx.empty()) p->Box({ -0.01f, 0.6f, -0.01f }, { 0.01f, 0.62f, 0.01f }, 1);
            for (int i = 0; i < 8; ++i) c.carMeshes[style][level][i] = mesh(*part[i]);
        }
    // Body colours as most cars on the road are painted: greys and white, a few deep colours.
    const Look colours[8] = { { 22, { 0.62f, 0.63f, 0.62f }, 0.22f }, { 22, { 0.40f, 0.41f, 0.42f }, 0.22f }, { 22, { 0.30f, 0.31f, 0.33f }, 0.2f },
                              { 22, { 0.09f, 0.095f, 0.10f }, 0.2f }, { 22, { 0.018f, 0.019f, 0.022f }, 0.18f }, { 22, { 0.16f, 0.022f, 0.02f }, 0.2f },
                              { 22, { 0.022f, 0.055f, 0.13f }, 0.2f }, { 22, { 0.13f, 0.16f, 0.14f }, 0.25f } };
    const Look cabin{ 22, { 0.020f, 0.028f, 0.036f }, 0.04f }, rubber{ 22, { 0.011f, 0.011f, 0.012f }, 0.85f };
    const Look alloy{ 22, { 0.17f, 0.175f, 0.185f }, 0.32f }, number{ 22, { 0.55f, 0.55f, 0.52f }, 0.5f };
    // The shader's lamp material lights itself at dusk. Id 23 is reserved for coloured lamps.
    const Look white{ M_LAMP, { 0.75f, 0.74f, 0.70f }, 0.2f }, red{ 23, { 0.25f, 0.01f, 0.01f }, 0.2f };
    auto car = [&](Campus::Mover& m) {
        const float pick = r.F();
        m.style = pick < 0.52f ? 4 : 5;
        const Look* looks[7] = { &colours[(int)(r.F() * 7.999f)], &cabin, &rubber, &white, &red, &alloy, &number };
        for (int i = 0; i < 7; ++i) add(m, c.carMeshes[m.style][m.level][i], *looks[i], i < 3);
        for (int i = 0; i < 2; ++i) add(m, c.carMeshes[m.style][m.level][7], alloy, false);
    };
    c.routes = MakeRoutes();
    for (size_t k = 0; k < c.routes.size(); ++k)
    {
        const Campus::Route& route = c.routes[k];
        const float length = route.length.back(), speed = r.R(8.0f, 11.0f);
        const int directions = route.oneWay ? 1 : 2;
        const int count = std::min(12, std::max(1, (int)(length / (b.high ? 75.0f : 150.0f))));
        for (int way = 0; way < directions; ++way)
            for (int i = 0; i < count; ++i)
            {
                Campus::Mover m{ Campus::Mover::Car };
                m.route = (int)k;
                m.a = length * ((float)i + r.R(-0.25f, 0.25f)) / (float)count;
                m.b = speed;
                m.c = way ? -1.0f : 1.0f;
                // Keep right: one side of the centre line, or one of two lanes on a one way street.
                m.d = route.oneWay ? (i % 2 ? 0.22f : -0.22f) * route.width : 0.24f * route.width;
                car(m);
                c.movers.push_back(m);
            }
    }

    // Parked cars have their lamps off.
    const Look lensClear{ 22, { 0.20f, 0.215f, 0.23f }, 0.05f }, lensRed{ 22, { 0.14f, 0.008f, 0.006f }, 0.1f };
    for (const Builder::Spot& spot : b.parked)
    {
        const int style = r.F() < 0.52f ? 4 : 5;
        const Look* looks[7] = { &colours[(size_t)(c.parkedCars.size() * 3 + 2) % 8], &cabin, &rubber, &lensClear, &lensRed, &alloy, &number };
        const float x = spot.x + r.R(-0.12f, 0.12f), z = spot.z + r.R(-0.12f, 0.12f), yaw = std::atan2(spot.tx, spot.tz);
        for (int i = 0; i < 7; ++i)
            Detailed(b, { c.carMeshes[style][0][i], c.carMeshes[style][1][i], c.carMeshes[style][2][i] }, *looks[i], V3(x, kRoadY, z), yaw, 1.0f, 1,
                     16.0f, 45.0f, i == 0 || i == 2); // body and wheels cast; the glass is inside their outline
        const Axles axles = CarAxles(style);
        for (float at : { axles.front, axles.rear })
            Detailed(b, { c.carMeshes[style][0][7], c.carMeshes[style][1][7], c.carMeshes[style][2][7] }, alloy,
                     V3(x + spot.tx * at, kRoadY + axles.radius, z + spot.tz * at), yaw, 1.0f, 1, 16.0f, 45.0f, false);
        for (float at : { -1.45f, 0.0f, 1.45f }) b.Post(x + spot.tx * at, z + spot.tz * at, 0.95f, 0.0f, 1.7f);
        c.parkedCars.push_back({ x, z, spot.tx * CarHalfLength(style), spot.tz * CarHalfLength(style) });
    }

    MeshData hull, sail, rig;
    MakeBoat(hull, sail, rig);
    const Entity boatHull = mesh(hull), boatSail = mesh(sail), boatRig = mesh(rig);
    const Look gel{ 22, { 0.62f, 0.63f, 0.62f }, 0.3f }, cloth{ 22, { 0.78f, 0.77f, 0.72f }, 0.8f }, stripe{ 22, { 0.55f, 0.05f, 0.03f }, 0.8f };
    for (int i = 0; i < 30; ++i)
    {
        Campus::Mover m{ Campus::Mover::Boat };
        const bool close = i < 10; // off the Cambridge bank, where they can be seen
        m.c = r.R(14.0f, 30.0f);
        // Both groups stay clear of the Massachusetts Avenue bridge.
        m.a = close ? -105.0f + 24.0f * (float)i + r.R(-8, 8) : -90.0f + 36.0f * (float)(i - 10) + r.R(-12, 12);
        m.e = close ? r.R(-265.0f, -215.0f) : r.R(-460.0f, -290.0f);
        m.b = r.R(1.6f, 3.0f);
        m.d = r.R(0, 6.28f);
        add(m, boatHull, gel);
        add(m, boatSail, i % 5 == 2 ? stripe : cloth);
        add(m, boatRig, kFrame);
        c.movers.push_back(m);
    }

    const Look moth{ 22, { 0.55f, 0.42f, 0.22f }, 0.9f };
    MeshData swarmA, swarmB;
    MakeSwarm(swarmA, 1);
    MakeSwarm(swarmB, 2);
    const Entity swarms[2] = { mesh(swarmA), mesh(swarmB) };
    for (const LampInfo& lamp : c.lights)
    {
        if (std::fabs(lamp.position.y - LAMP_Y) > 0.01f || std::fabs(lamp.position.x) > 40.0f || std::fabs(lamp.position.z) > 90.0f) continue;
        for (int i = 0; i < 2; ++i)
        {
            Campus::Mover m{ Campus::Mover::Insects };
            m.a = lamp.position.x;
            m.b = lamp.position.y;
            m.e = lamp.position.z;
            m.c = i ? -3.4f : 2.3f;
            m.d = r.R(0, 6.28f);
            add(m, swarms[i], moth, false);
            c.movers.push_back(m);
        }
    }

    MeshData gull;
    MakeGull(gull);
    const Entity bird = mesh(gull);
    const Look feathers{ 22, { 0.30f, 0.31f, 0.33f }, 0.8f }; // seen against the sky, a gull is grey
    for (int i = 0; i < 24; ++i)
    {
        Campus::Mover m{ Campus::Mover::Bird };
        const bool court = i < 9;
        m.a = court ? r.R(-25, 25) : r.R(-220, 260);
        m.e = court ? r.R(-20, 40) : r.R(-420, -200);
        m.c = r.R(18.0f, 55.0f);
        m.b = r.R(6.0f, 9.0f) * (i % 3 == 0 ? -1.0f : 1.0f);
        m.d = r.R(0, 6.28f);
        m.f = court ? r.R(24.0f, 44.0f) : r.R(8.0f, 35.0f); // low enough over the court to show their shape
        add(m, bird, feathers, false);
        c.movers.push_back(m);
    }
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
    b.Instances(b.Upload(m), sky, { 0, 0, 0 }, 0, 1, 0, false);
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

    City(b);

    FarCity(b);
    BuildingTen(b);
    Ground(b);
    Planting(b);
    Furniture(b);
    Distance(b);
    Life(b);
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
    for (const LodItem& item : lods)
        scene.reg.renderers.TryGet(item.entity)->changes = true;
    for (const auto* list : { &poolParts, &turf, &pool.surfaces })
        for (Entity e : *list) scene.reg.renderers.TryGet(e)->changes = true;
    for (const Licence& l : licence) scene.reg.renderers.TryGet(l.entity)->changes = true;
    SetPool(scene, true);
    SetTimeOfDay(scene, 15.8f);
    Animate(*this, scene, 0.0);
    spawn = { 0.0f, 1.7f, -50.0f };

    flythrough = {
        { 0.0f, { 0.0f, 1.6f, -66.0f }, { 0.0f, 18.0f, 70.0f }, 55 },
        { 7.0f, { -1.0f, 1.7f, -34.0f }, { 0.0f, 19.0f, 75.0f }, 55 },
        { 14.0f, { -16.0f, 2.4f, -6.0f }, { 2.0f, 19.0f, 75.0f }, 55 },
        { 21.0f, { -17.0f, 6.0f, 24.0f }, { 2.0f, 17.0f, 70.0f }, 55 },
        { 28.0f, { -14.0f, 4.6f, 50.0f }, { -2.0f, 17.5f, 68.0f }, 60 },
        { 35.0f, { -2.2f, 4.2f, 62.6f }, { 8.0f, 13.0f, 70.0f }, 68 },
        { 42.0f, { 30.0f, 12.0f, 30.0f }, { -4.0f, 26.0f, 90.0f }, 58 },
        { 50.0f, { 24.0f, 52.0f, -50.0f }, { 0.0f, 30.0f, 90.0f }, 50 },
        { 58.0f, { 0.0f, 24.0f, -110.0f }, { 0.0f, 20.0f, 70.0f }, 48 },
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

void Campus::SetPool(Scene& scene, bool shown)
{
    hasPool = shown;
    auto show = [&](const std::vector<Entity>& list, bool on) {
        for (Entity e : list) scene.reg.transforms.TryGet(e)->scale = on ? Float3{ 1, 1, 1 } : Float3{ 0, 0, 0 };
    };
    show(poolParts, shown);
    show(pool.surfaces, shown);
    show(turf, !shown);
    for (const Licence& l : licence) scene.reg.transforms.TryGet(l.entity)->scale = shown ? l.scale : Float3{ 0, 0, 0 };
    for (const Staged& t : staged)
    {
        Transform& at = *scene.reg.transforms.TryGet(t.entity);
        const float size = shown ? 1.0f : t.size;
        at.position.x = shown ? t.position.x : t.x;
        at.scale = { t.scale.x * size, t.scale.y * size, t.scale.z * size };
    }
    boxes[poolBox].y1 = shown ? 1.4f : -1.0f;
    for (uint32_t k : poolCells)
    {
        grass.density[k] = shown ? 0 : 255;
        grass.height[k] = kLawnY + 0.05f;
    }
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

    // Moths come out and gulls go in.
    const bool dark = s.y < 0.05f;
    if (dark != night)
    {
        night = dark;
        Animate(*this, scene, clock);
    }
}

bool Campus::Move(Float3& position, Float3 velocity, float dt)
{
    const float eye = 1.7f, radius = 0.35f, stepUp = 0.45f;
    dt = min(max(dt, 0.0f), 0.1f);
    float feet = position.y - eye;

    // Only the obstacles near this move.
    const float reach = radius + 2.0f + (std::fabs(velocity.x) + std::fabs(velocity.z)) * dt;
    const float px = position.x, pz = position.z;
    static thread_local std::vector<const Box*> nearBoxes;
    static thread_local std::vector<const Segment*> nearWalls;
    static thread_local std::vector<const Post*> nearPosts;
    nearBoxes.clear();
    nearWalls.clear();
    nearPosts.clear();
    for (const Box& b : boxes)
        if (b.x0 < px + reach && b.x1 > px - reach && b.z0 < pz + reach && b.z1 > pz - reach) nearBoxes.push_back(&b);
    for (const Segment& w : walls)
        if (min(w.x0, w.x1) < px + reach && max(w.x0, w.x1) > px - reach && min(w.z0, w.z1) < pz + reach && max(w.z0, w.z1) > pz - reach) nearWalls.push_back(&w);
    for (const std::vector<Post>* set : { &posts, &traffic })
        for (const Post& p : *set)
            if (std::fabs(p.x - px) < reach + p.radius && std::fabs(p.z - pz) < reach + p.radius) nearPosts.push_back(&p);

    auto groundAt = [&](float x, float z, float from) {
        float g = 0.0f;
        for (const Box* b : nearBoxes)
            if (x > b->x0 - 0.1f && x < b->x1 + 0.1f && z > b->z0 - 0.1f && z < b->z1 + 0.1f && b->y1 <= from + stepUp) g = max(g, b->y1);
        return g;
    };
    const int steps = 1 + (int)(std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z) * dt / 0.15f);
    const float h = dt / (float)steps;
    bool grounded = false;
    if ((velocity.y > 0.0f || jumpRequested) && verticalSpeed <= 0.0f && feet <= groundAt(position.x, position.z, feet) + 0.02f)
        verticalSpeed = velocity.y > 0.0f ? velocity.y : jumpSpeed;
    jumpRequested = false;
    for (int s = 0; s < steps; ++s)
    {
        float x = position.x + velocity.x * h, z = position.z + velocity.z * h;
        // Pushes out of a circle of radius r around the closest point (cx, cz).
        auto push = [&](float cx, float cz, float r) {
            const float dx = x - cx, dz = z - cz, d2 = dx * dx + dz * dz;
            if (d2 >= r * r || d2 < 1e-8f) return;
            const float d = std::sqrt(d2);
            x = cx + dx / d * r;
            z = cz + dz / d * r;
        };
        for (int pass = 0; pass < 4; ++pass)
        {
            for (const Box* b : nearBoxes)
            {
                if (b->y1 <= feet + stepUp || b->y0 >= feet + eye) continue;
                if (x > b->x0 && x < b->x1 && z > b->z0 && z < b->z1) // inside: leave by the nearest side
                {
                    const float l = x - b->x0, r = b->x1 - x, n = z - b->z0, f = b->z1 - z, m = min(min(l, r), min(n, f));
                    if (m == l) x = b->x0 - radius;
                    else if (m == r) x = b->x1 + radius;
                    else if (m == n) z = b->z0 - radius;
                    else z = b->z1 + radius;
                }
                else
                    push(clamp(x, b->x0, b->x1), clamp(z, b->z0, b->z1), radius);
            }
            for (const Segment* w : nearWalls)
            {
                if (w->y1 <= feet + stepUp || w->y0 >= feet + eye) continue;
                const float dx = w->x1 - w->x0, dz = w->z1 - w->z0, l2 = dx * dx + dz * dz;
                const float t = l2 > 0 ? clamp(((x - w->x0) * dx + (z - w->z0) * dz) / l2, 0.0f, 1.0f) : 0.0f;
                push(w->x0 + dx * t, w->z0 + dz * t, w->radius);
            }
            for (const Post* p : nearPosts)
                if (p->y1 > feet + stepUp && p->y0 < feet + eye) push(p->x, p->z, radius + p->radius);
        }
        position.x = clamp(x, -100.0f, 100.0f);
        position.z = clamp(z, -172.0f, 135.0f);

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

void Campus::Update(Scene& scene, const Float3& camera, double seconds)
{
    clock = seconds >= 0.0 ? seconds : clock + 1.0 / 60.0;
    eye = camera;
    Animate(*this, scene, clock);
    for (LodItem& item : lods)
    {
        const float dx = item.x - camera.x, dz = item.z - camera.z;
        const float d = std::sqrt(dx * dx + dz * dz + camera.y * camera.y * 0.25f) / zoom;
        if (item.fade >= 0)
        {
            // The ranges hold those of CardKeep in campus.hlsl; the level that casts
            // the shadow is a coarser one: a shadow's edge hides the difference.
            const bool shown = item.fade == 0 ? d < 18.2f : item.fade == 1 ? d < 44.4f && (d > 12.8f || d < 10.0f) : d > 9.0f;
            if (MeshRenderer* r = scene.reg.renderers.TryGet(item.entity))
            {
                r->mesh = shown ? item.mesh[0] : kInvalidEntity;
                r->castsShadows = item.fade == (d < 9.5f ? 1 : 2);
            }
            continue;
        }
        // A margin either side of each boundary keeps an object from flickering between two meshes.
        int level = item.level;
        if (level == 0 && d > item.nearDistance * 1.1f) level = 1;
        if (level == 1 && d > item.farDistance * 1.1f) level = 2;
        if (level == 2 && d < item.farDistance * 0.9f) level = 1;
        if (level == 1 && d < item.nearDistance * 0.9f) level = 0;
        if (level == item.level) continue;
        item.level = (uint8_t)level;
        if (MeshRenderer* r = scene.reg.renderers.TryGet(item.entity)) r->mesh = item.mesh[level];
    }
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
