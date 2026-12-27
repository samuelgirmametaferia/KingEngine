#include "model.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <algorithm>

namespace king::campus
{

bool LoadModel(const std::string& path, Model& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    auto read = [&](void* to, size_t size) { return std::fread(to, 1, size, f) == size; };
    char magic[4];
    uint32_t levels = 0;
    bool ok = read(magic, 4) && std::memcmp(magic, "KMD1", 4) == 0 && read(&levels, 4) && levels > 0 && levels <= 8;
    out.levels.clear();
    // Loose leaves are stored once, at the first level; further levels use the first few of them,
    // enlarged so that the crown covers as much as before.
    struct Leaf { V3 centre, along, across, normal; };
    std::vector<std::vector<Leaf>> leaves;
    auto build = [](MeshData& mesh, const std::vector<Leaf>& list, size_t count) {
        const float grow = std::sqrt((float)list.size() / (float)count);
        for (size_t i = 0; i < count; ++i)
        {
            const Leaf& f = list[i];
            const V3 u = f.along * grow, v = f.across * grow;
            const V3 lift = shading::normalize(shading::cross(v, u)) * (shading::length(v) * 0.45f);
            const uint32_t k = mesh.Vert(f.centre - u, f.normal);
            mesh.Vert(f.centre - v + lift, f.normal);
            mesh.Vert(f.centre + u, f.normal);
            mesh.Vert(f.centre + v + lift, f.normal);
            for (uint32_t q : { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u }) mesh.idx.push_back(k + q);
        }
    };
    for (uint32_t l = 0; ok && l < levels; ++l)
    {
        uint32_t count = 0;
        ok = read(&count, 4) && count <= 64;
        out.levels.emplace_back();
        for (uint32_t k = 0; ok && k < count; ++k)
        {
            struct
            {
                uint32_t slot;
                float colour[3];
                uint32_t vertices, indices;
                float lo[3], size[3];
            } head;
            ok = read(&head, sizeof(head)) && head.vertices <= 65535 && head.indices <= 600000;
            if (!ok) break;
            if (head.slot == kModelLeaf && head.indices == 0)
            {
                if (leaves.size() <= k) leaves.resize((size_t)k + 1);
                for (uint32_t i = 0; l == 0 && ok && i < head.vertices; ++i)
                {
                    uint16_t p[3];
                    int8_t rest[9];
                    ok = read(p, 6) && read(rest, 9);
                    float c[3];
                    for (int a = 0; a < 3; ++a) c[a] = head.lo[a] + head.size[a] * (float)p[a] / 65535.0f;
                    auto axis = [&](int at, float unit) { return V3((float)rest[at], (float)rest[at + 1], (float)rest[at + 2]) * unit; };
                    leaves[k].push_back({ V3(c[0], c[1], c[2]), axis(0, 1.0f / 254.0f), axis(3, 1.0f / 254.0f), shading::normalize(axis(6, 1.0f)) });
                }
                if (!ok || leaves[k].empty()) { ok = false; break; }
                ModelPart part;
                part.slot = kModelLeaf;
                part.colour = V3(head.colour[0], head.colour[1], head.colour[2]);
                build(part.mesh, leaves[k], std::max<size_t>(1, std::min<size_t>(head.vertices, leaves[k].size())));
                out.levels.back().push_back(std::move(part));
                continue;
            }
            std::vector<uint16_t> pos((size_t)head.vertices * 3), idx(head.indices);
            std::vector<int8_t> nrm((size_t)head.vertices * 3);
            ok = read(pos.data(), pos.size() * 2) && read(nrm.data(), nrm.size()) && read(idx.data(), idx.size() * 2);
            if (!ok) break;
            ModelPart part;
            part.slot = (int)head.slot;
            part.colour = V3(head.colour[0], head.colour[1], head.colour[2]);
            for (uint32_t i = 0; i < head.vertices; ++i)
            {
                float p[3], n[3];
                for (int a = 0; a < 3; ++a)
                {
                    p[a] = head.lo[a] + head.size[a] * (float)pos[(size_t)i * 3 + a] / 65535.0f;
                    n[a] = (float)nrm[(size_t)i * 3 + a] / 127.0f;
                }
                part.mesh.Vert(V3(p[0], p[1], p[2]), shading::normalize(V3(n[0], n[1], n[2])));
            }
            // Solids are wound from their normals, as everywhere else. Foliage is stored with
            // both windings already, which that rule would fold into one.
            const bool foliage = head.slot == kModelLeaf || head.slot == kModelBark;
            for (uint32_t i = 0; i + 2 < head.indices; i += 3)
            {
                if (idx[i] >= head.vertices || idx[i + 1] >= head.vertices || idx[i + 2] >= head.vertices) { ok = false; break; }
                if (foliage)
                    part.mesh.idx.insert(part.mesh.idx.end(), { idx[i], idx[i + 1], idx[i + 2] });
                else
                    part.mesh.Tri(idx[i], idx[i + 1], idx[i + 2]);
            }
            out.levels.back().push_back(std::move(part));
        }
    }
    std::fclose(f);
    return ok;
}

} // namespace king::campus
