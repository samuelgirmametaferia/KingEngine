#include "probes.h"
#include "hlsl_cpu.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace king::campus
{
namespace
{
using render::ProbeVolume;
using shading::float3;
using namespace shading; // surface numbers

uint16_t Half(float v)
{
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = (int)((bits >> 23) & 0xFFu) - 112;
    if (exponent <= 0) return (uint16_t)sign;
    if (exponent >= 31) return (uint16_t)(sign | 0x7BFFu);
    return (uint16_t)(sign | ((uint32_t)exponent << 10) | ((bits >> 13) & 0x3FFu));
}

float Unhalf(uint16_t h)
{
    const int e = (h >> 10) & 31;
    if (!e) return 0.0f;
    return std::ldexp(1.0f + (float)(h & 1023) / 1024.0f, e - 15) * (h & 0x8000 ? -1.0f : 1.0f);
}

// Directions spread evenly over the sphere.
float3 Ray(int i, int count)
{
    const float y = 1.0f - 2.0f * ((float)i + 0.5f) / (float)count, r = std::sqrt(1.0f - y * y), a = 2.39996323f * (float)i;
    return float3(r * std::cos(a), y, r * std::sin(a));
}

float Chance(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu;
    h = (h ^ (h >> 15)) * 0xC2B2AE35u;
    return (float)((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.0f;
}

// What a surface looks like from afar. Leaves let part of the light by.
struct Kind
{
    float3 albedo;
    float cover; // opacity of a square metre; 0 leaves it out
};

Kind Looks(const PbrMaterial& m)
{
    const int id = (int)m.albedo.w % M_TEXTURED;
    const float3 tint(m.albedo.x, m.albedo.y, m.albedo.z);
    switch (id)
    {
    case M_SKY: case M_WATER: case M_SKYLINE: case M_LAMP: case M_PAINT: case M_TAIL_LAMP: case M_LETTER: return { float3(0, 0, 0), 0 };
    case M_LAWN: case M_BLADE: return { float3(0.070f, 0.110f, 0.035f), 1 };
    case M_LEAF: case M_CARD: case M_HEDGE: return { float3(0.060f, 0.095f, 0.030f), 0.10f };
    case M_GLASS: return { float3(0.03f, 0.03f, 0.035f), 1 };
    case M_BARK: case M_LIMB: return { float3(0.10f, 0.08f, 0.06f), 0.6f };
    case M_FRAME: case M_BRONZE: case M_METAL: return { float3(0.05f, 0.05f, 0.05f), 0.3f };
    case M_ROAD: case M_ROOF: return { float3(0.09f, 0.09f, 0.09f), 1 };
    default: return { float3(std::min(tint.x, 0.7f), std::min(tint.y, 0.7f), std::min(tint.z, 0.7f)), 1 };
    }
}
} // namespace

void LightProbes::Trace(Scene& scene, const Campus& campus)
{
    const auto t0 = std::chrono::steady_clock::now();
    mVoxels.assign((size_t)kX * kY * kZ, {});
    std::vector<Entity> skip;
    for (const auto& m : campus.movers) skip.insert(skip.end(), m.part, m.part + m.parts);
    for (const auto* list : { &campus.poolParts, &campus.pool.surfaces }) skip.insert(skip.end(), list->begin(), list->end());
    std::sort(skip.begin(), skip.end());
    std::map<Entity, Entity> coarse; // tree and lamp parts stand in with their simplest mesh
    std::vector<Entity> faded;
    for (const auto& l : campus.lods)
    {
        coarse[l.entity] = l.mesh[2];
        if (l.fade >= 0 && l.fade < 2) faded.push_back(l.entity);
    }
    std::sort(faded.begin(), faded.end());

    for (Entity e : campus.entities)
    {
        if (std::binary_search(skip.begin(), skip.end(), e) || std::binary_search(faded.begin(), faded.end(), e)) continue;
        const MeshRenderer& r = *scene.reg.renderers.TryGet(e);
        const Transform& at = *scene.reg.transforms.TryGet(e);
        const auto swap = coarse.find(e);
        const Mesh* mesh = scene.reg.meshes.TryGet(swap != coarse.end() ? swap->second : r.mesh);
        const Kind kind = Looks(r.material);
        if (!mesh || kind.cover <= 0 || at.scale.x == 0) continue;
        // Only the turn about the upright matters at this size.
        const float yaw = 2.0f * std::atan2(at.rotation.y, at.rotation.w), c = std::cos(yaw), s = std::sin(yaw);
        const float reach = mesh->boundsRadius * std::max(at.scale.x, at.scale.y);
        const float bx = at.position.x + (mesh->boundsCenter.x * c + mesh->boundsCenter.z * s) * at.scale.x;
        const float bz = at.position.z + (mesh->boundsCenter.z * c - mesh->boundsCenter.x * s) * at.scale.z;
        if (bx + reach < kX0 || bx - reach > kX0 + kX || bz + reach < kZ0 || bz - reach > kZ0 + kZ) continue;
        std::vector<float3> p(mesh->vertices.size());
        for (size_t i = 0; i < p.size(); ++i)
        {
            const auto& v = mesh->vertices[i]; // position
            const float x = v.x * at.scale.x, z = v.z * at.scale.z;
            p[i] = float3(at.position.x + x * c + z * s - kX0, at.position.y + v.y * at.scale.y - kY0, at.position.z + z * c - x * s - kZ0);
        }
        const bool leaf = kind.cover < 0.25f;
        constexpr float kLeafCover = 0.08f; // per square metre of card in a cell
        for (size_t t = 0; t + 2 < mesh->indices.size(); t += 3)
        {
            float3 a = p[mesh->indices[t]], b = p[mesh->indices[t + 1]], d = p[mesh->indices[t + 2]];
            const float3 cross = shading::cross(b - a, d - a);
            const float twice = shading::length(cross);
            if (twice < 1e-7f) continue;
            const VertexPN& vn = mesh->vertices[mesh->indices[t]];
            float3 n(vn.nx * c + vn.nz * s, vn.ny, vn.nz * c - vn.nx * s);
            // Clip long triangles of the ground to the grid before walking over them.
            const float loX = std::min(a.x, std::min(b.x, d.x)), hiX = std::max(a.x, std::max(b.x, d.x));
            const float loZ = std::min(a.z, std::min(b.z, d.z)), hiZ = std::max(a.z, std::max(b.z, d.z));
            if (hiX < 0 || loX > kX || hiZ < 0 || loZ > kZ) continue;
            auto put = [&](float3 q, float cover) {
                const int x = (int)std::floor(q.x), y = (int)std::floor(q.y), z = (int)std::floor(q.z);
                if (x < 0 || y < 0 || z < 0 || x >= kX || y >= kY || z >= kZ) return;
                Voxel& v = mVoxels[((size_t)z * kY + y) * kX + x];
                const int add = std::max((int)(cover * 255.0f + 0.5f), 1);
                if (v.leaf && !leaf) v.leaf = 0;
                else if (v.opacity && !v.leaf && leaf) return;
                const float keep = v.opacity ? 0.5f : 0.0f;
                v.leaf = leaf;
                v.opacity = (uint8_t)std::min(v.opacity + add, 255);
                const float rgb[3] = { kind.albedo.x, kind.albedo.y, kind.albedo.z }, nn[3] = { n.x, n.y, n.z };
                for (int k = 0; k < 3; ++k)
                {
                    v.albedo[k] = (uint8_t)(v.albedo[k] * keep + rgb[k] * 255.0f * (1 - keep));
                    v.normal[k] = (int8_t)(v.normal[k] * keep + nn[k] * 127.0f * (1 - keep));
                }
            };
            if (twice < 1.0f)
            {
                put((a + b + d) * (1.0f / 3.0f), leaf ? twice * 0.5f * kLeafCover : std::min(twice * 0.5f * kind.cover * 2.5f, 1.0f));
                continue;
            }
            if (std::fabs(cross.y) > 0.98f * twice && twice > 400.0f)
            {
                // Big flat ground: fill by columns.
                for (int z = std::max((int)loZ, 0); z < std::min(hiZ + 1, (float)kZ); ++z)
                    for (int x = std::max((int)loX, 0); x < std::min(hiX + 1, (float)kX); ++x)
                    {
                        const float px = x + 0.5f, pz = z + 0.5f, inv = 1.0f / ((b.x - a.x) * (d.z - a.z) - (d.x - a.x) * (b.z - a.z));
                        const float u = ((px - a.x) * (d.z - a.z) - (d.x - a.x) * (pz - a.z)) * inv, w = ((b.x - a.x) * (pz - a.z) - (px - a.x) * (b.z - a.z)) * inv;
                        if (u >= 0 && w >= 0 && u + w <= 1) put(a + (b - a) * u + (d - a) * w, kind.cover);
                    }
                continue;
            }
            const float longest = std::max(shading::length(b - a), std::max(shading::length(d - a), shading::length(d - b)));
            const int steps = std::min((int)(longest / 0.6f) + 1, 400);
            // Leaves stop light by how much leaf there is, however it is cut into triangles.
            const float cover = leaf ? twice * 0.5f * kLeafCover * 2.0f / (float)(steps * (steps + 1)) : kind.cover;
            for (int i = 0; i < steps; ++i)
                for (int j = 0; j < steps - i; ++j)
                    put(a + (b - a) * (((float)i + 0.33f) / (float)steps) + (d - a) * (((float)j + 0.33f) / (float)steps), cover);
        }
    }

    const size_t probes = (size_t)ProbeVolume::kWidth * ProbeVolume::kDepth * ProbeVolume::kLayers;
    mHits.assign(probes * kRays, kMiss);
    mValid.assign(probes, 1);
    size_t k = 0;
    for (int l = 0; l < ProbeVolume::kLayers; ++l)
        for (int j = 0; j < ProbeVolume::kDepth; ++j)
            for (int i = 0; i < ProbeVolume::kWidth; ++i, ++k)
            {
                const Float3 at{ ProbeVolume::kOriginX + ProbeVolume::kCell * (float)i, ProbeVolume::Height(l), ProbeVolume::kOriginZ + ProbeVolume::kCell * (float)j };
                int inside = 0;
                for (int n = 0; n < kRays; ++n)
                {
                    const float3 d = Ray(n, kRays);
                    const int hit = Walk(at, { d.x, d.y, d.z }, 0.0f, (uint32_t)(k * kRays + n));
                    mHits[k * kRays + n] = hit;
                    if (hit < 0 || mVoxels[(size_t)hit].leaf) continue;
                    const Voxel& v = mVoxels[(size_t)hit];
                    if (v.normal[0] * d.x + v.normal[1] * d.y + v.normal[2] * d.z > 25.0f) ++inside;
                }
                if (inside > kRays / 4) mValid[k] = 0;
            }
    mLit.clear();
    for (int32_t h : mHits)
        if (h >= 0) mLit.push_back(h);
    std::sort(mLit.begin(), mLit.end());
    mLit.erase(std::unique(mLit.begin(), mLit.end()), mLit.end());
    std::printf("Light probes: %zu points, %zu lit cells, traced in %.0f ms\n", probes, mLit.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

int LightProbes::Walk(Float3 from, Float3 dir, float start, uint32_t seed) const
{
    const float o[3] = { from.x - kX0 + dir.x * start, from.y - kY0 + dir.y * start, from.z - kZ0 + dir.z * start }, d[3] = { dir.x, dir.y, dir.z };
    const int size[3] = { kX, kY, kZ };
    int cell[3], step[3];
    float next[3], delta[3];
    for (int k = 0; k < 3; ++k)
    {
        cell[k] = (int)std::floor(o[k]);
        if (cell[k] < 0 || cell[k] >= size[k]) return kMiss;
        step[k] = d[k] >= 0 ? 1 : -1;
        delta[k] = std::fabs(d[k]) > 1e-6f ? 1.0f / std::fabs(d[k]) : 1e9f;
        next[k] = ((d[k] >= 0 ? (float)(cell[k] + 1) - o[k] : o[k] - (float)cell[k])) * delta[k];
    }
    for (int n = 0; n < 500; ++n)
    {
        const size_t index = ((size_t)cell[2] * kY + cell[1]) * kX + cell[0];
        const Voxel& v = mVoxels[index];
        if (v.opacity && (v.opacity > 200 || Chance(seed, (uint32_t)index) * 255.0f < v.opacity)) return (int)index;
        const int k = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2);
        cell[k] += step[k];
        next[k] += delta[k];
        if (cell[k] < 0 || cell[k] >= size[k]) return kMiss;
    }
    return kMiss;
}

void LightProbes::Relight(const render::SkyProbe& sky, const float toSun[3], const float sunColor[3], ProbeVolume& out) const
{
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int W = ProbeVolume::kWidth, D = ProbeVolume::kDepth, L = ProbeVolume::kLayers;
    const size_t probes = (size_t)W * D * L;
    float3 rays[kRays], above[kRays];
    const int level = render::SkyProbe::kLevels - 2;
    const int sw = render::SkyProbe::kWidth >> level, sh = render::SkyProbe::kHeight >> level;
    for (int n = 0; n < kRays; ++n)
    {
        const float3 d = rays[n] = Ray(n, kRays);
        const int x = std::min((int)((std::atan2(d.x, -d.z) / 6.2831853f + 0.5f) * sw), sw - 1);
        const int y = std::min((int)(std::acos(d.y) / 3.14159265f * sh), sh - 1);
        const uint16_t* p = &sky.levels[level][((size_t)y * sw + x) * 4];
        above[n] = float3(Unhalf(p[0]), Unhalf(p[1]), Unhalf(p[2]));
        if (d.y < 0) above[n] = above[n] * 0.25f; // hazy ground out past the grid
    }

    // Sunlight on every voxel that some ray reaches.
    const Float3 sun{ toSun[0], toSun[1], toSun[2] };
    const float3 key(sunColor[0], sunColor[1], sunColor[2]);
    std::vector<float3> glow(mLit.size()), direct(mLit.size());
    std::vector<std::array<float, 3>> place(mLit.size());
    for (size_t i = 0; i < mLit.size(); ++i)
    {
        const int index = mLit[i], x = index % kX, y = index / kX % kY, z = index / (kX * kY);
        const Voxel& v = mVoxels[(size_t)index];
        const float3 n = float3(v.normal[0], v.normal[1], v.normal[2]) * (1.0f / 127.0f);
        const Float3 at{ kX0 + x + 0.5f + n.x * 1.3f, kY0 + y + 0.5f + n.y * 1.3f, kZ0 + z + 0.5f + n.z * 1.3f };
        place[i] = { at.x, at.y, at.z };
        const float facing = v.leaf ? 0.35f : std::max(n.x * sun.x + n.y * sun.y + n.z * sun.z, 0.0f);
        float seen = 0.0f;
        if (facing > 0.0f)
            for (uint32_t k = 0; k < 4; ++k) seen += Walk(at, sun, v.leaf ? 1.8f : 0.2f, (uint32_t)i * 4 + k) == kMiss ? 0.25f : 0.0f;
        direct[i] = key * (facing * seen);
        glow[i] = direct[i] * float3(v.albedo[0] / 255.0f, v.albedo[1] / 255.0f, v.albedo[2] / 255.0f);
    }
    std::vector<int32_t> slot(mHits.size());
    for (size_t i = 0; i < mHits.size(); ++i)
        slot[i] = mHits[i] < 0 ? -1 : (int32_t)(std::lower_bound(mLit.begin(), mLit.end(), mHits[i]) - mLit.begin());

    std::vector<std::array<float3, 4>> field(probes);
    for (int bounce = 0; bounce < 3; ++bounce)
    {
        for (size_t p = 0; p < probes; ++p)
        {
            std::array<float3, 4> sum{ float3(0, 0, 0), float3(0, 0, 0), float3(0, 0, 0), float3(0, 0, 0) };
            if (mValid[p])
                for (int n = 0; n < kRays; ++n)
                {
                    const int s = slot[p * kRays + n];
                    const float3 c = s < 0 ? above[n] : glow[(size_t)s];
                    sum[0] = sum[0] + c;
                    sum[1] = sum[1] + c * rays[n].x;
                    sum[2] = sum[2] + c * rays[n].y;
                    sum[3] = sum[3] + c * rays[n].z;
                }
            field[p] = { sum[0] * (1.0f / kRays), sum[1] * (2.0f / kRays), sum[2] * (2.0f / kRays), sum[3] * (2.0f / kRays) };
        }
        // Points inside walls take the average of the neighbours that are not.
        std::vector<uint8_t> good = mValid;
        for (int pass = 0; pass < 3; ++pass)
        {
            const std::vector<uint8_t> was = good;
            for (int l = 0; l < L; ++l)
                for (int j = 0; j < D; ++j)
                    for (int i = 0; i < W; ++i)
                    {
                        const size_t p = ((size_t)l * D + j) * W + i;
                        if (was[p]) continue;
                        std::array<float3, 4> sum{ float3(0, 0, 0), float3(0, 0, 0), float3(0, 0, 0), float3(0, 0, 0) };
                        float weight = 0;
                        for (int dl = -1; dl <= 1; ++dl)
                            for (int dj = -1; dj <= 1; ++dj)
                                for (int di = -1; di <= 1; ++di)
                                {
                                    const int a = i + di, b = j + dj, c = l + dl;
                                    if (a < 0 || b < 0 || c < 0 || a >= W || b >= D || c >= L) continue;
                                    const size_t q = ((size_t)c * D + b) * W + a;
                                    if (!was[q]) continue;
                                    const float w = 1.0f / (float)(di * di + dj * dj + dl * dl);
                                    for (int k = 0; k < 4; ++k) sum[k] = sum[k] + field[q][k] * w;
                                    weight += w;
                                }
                        if (weight <= 0) continue;
                        for (int k = 0; k < 4; ++k) field[p][k] = sum[k] * (1.0f / weight);
                        good[p] = 1;
                    }
        }
        if (bounce == 2) break;
        for (size_t i = 0; i < mLit.size(); ++i)
        {
            const Voxel& v = mVoxels[(size_t)mLit[i]];
            const int a = std::clamp((int)std::lround((place[i][0] - ProbeVolume::kOriginX) / ProbeVolume::kCell), 0, W - 1);
            const int b = std::clamp((int)std::lround((place[i][2] - ProbeVolume::kOriginZ) / ProbeVolume::kCell), 0, D - 1);
            const int c = std::clamp((int)std::lround(ProbeVolume::Layer(place[i][1])), 0, L - 1);
            const auto& f = field[((size_t)c * D + b) * W + a];
            const float3 n = float3(v.normal[0], v.normal[1], v.normal[2]) * (1.0f / 127.0f);
            float3 light = v.leaf ? f[0] : f[0] + f[1] * n.x + f[2] * n.y + f[3] * n.z;
            light = float3(std::max(light.x, 0.0f), std::max(light.y, 0.0f), std::max(light.z, 0.0f));
            glow[i] = (direct[i] + light) * float3(v.albedo[0] / 255.0f, v.albedo[1] / 255.0f, v.albedo[2] / 255.0f);
        }
    }

    if (std::getenv("KING_PERF"))
        std::printf("Light probes: relit in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    out.texels.resize(probes * 4 * 4);
    for (int l = 0; l < L; ++l)
        for (int k = 0; k < 4; ++k)
            for (size_t i = 0; i < (size_t)W * D; ++i)
            {
                const float3 c = field[(size_t)l * W * D + i][k];
                uint16_t* t = &out.texels[(((size_t)l * 4 + k) * W * D + i) * 4];
                t[0] = Half(c.x);
                t[1] = Half(c.y);
                t[2] = Half(c.z);
                t[3] = Half(1.0f);
            }
    ++out.version;
}
void LightProbes::ShowPoints(Scene& scene, int layers, float radius) const
{
    const Entity ball = scene.reg.CreateEntity();
    auto& m = scene.reg.meshes.Emplace(ball);
    constexpr int kAround = 24, kDown = 14;
    for (int y = 0; y <= kDown; ++y)
        for (int x = 0; x <= kAround; ++x)
        {
            const float a = 3.14159265f * (float)y / kDown, b = 6.2831853f * (float)x / kAround;
            const Float3 n{ std::sin(a) * std::cos(b), std::cos(a), std::sin(a) * std::sin(b) };
            VertexPN v;
            v.x = n.x * radius; v.y = n.y * radius; v.z = n.z * radius;
            v.nx = n.x; v.ny = n.y; v.nz = n.z;
            m.vertices.push_back(v);
        }
    for (int y = 0; y < kDown; ++y)
        for (int x = 0; x < kAround; ++x)
        {
            const uint16_t i = (uint16_t)(y * (kAround + 1) + x), j = (uint16_t)(i + kAround + 1);
            for (int k : { (int)i, (int)j, i + 1, i + 1, (int)j, j + 1 }) m.indices.push_back((uint16_t)k);
        }
    m.boundsCenter = { 0, 0, 0 };
    m.boundsRadius = radius;
    size_t k = 0;
    for (int l = 0; l < ProbeVolume::kLayers; ++l)
        for (int j = 0; j < ProbeVolume::kDepth; ++j)
            for (int i = 0; i < ProbeVolume::kWidth; ++i, ++k)
            {
                if (l >= layers || !mValid[k]) continue;
                const Entity e = scene.reg.CreateEntity();
                scene.reg.transforms.Emplace(e).position = { ProbeVolume::kOriginX + ProbeVolume::kCell * (float)i, ProbeVolume::Height(l), ProbeVolume::kOriginZ + ProbeVolume::kCell * (float)j };
                MeshRenderer& r = scene.reg.renderers.Emplace(e);
                r.mesh = ball;
                r.material.albedo = { 0.85f, 0.85f, 0.85f, 26.0f }; // M_PROBE: stored light only
                r.material.roughness = 1.0f;
                r.material.metallic = 0.0f;
                r.material.shader = "campus.hlsl";
                r.castsShadows = false;
            }
}
} // namespace king::campus
