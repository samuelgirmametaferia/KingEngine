#include "mesh_lod.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace king::render
{

std::vector<MeshLevel> BuildLevels(const std::vector<VertexPN>& vertices, const std::vector<uint32_t>& indices,
                                   const std::vector<uint32_t>& part)
{
    std::vector<MeshLevel> levels;
    size_t last = indices.size();
    if (last < 3 * 64)
        return levels;

    // The vertices this list uses, once each: it may be a small part of a large mesh.
    std::vector<uint32_t> used(indices);
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    std::vector<uint32_t> corner(indices.size()); // indices, counted within used
    for (size_t i = 0; i < indices.size(); ++i)
        corner[i] = (uint32_t)(std::lower_bound(used.begin(), used.end(), indices[i]) - used.begin());
    std::vector<uint32_t> stand(used.size()); // the vertex each one is drawn as
    for (const float cell : { 0.02f, 0.04f, 0.07f, 0.11f, 0.18f, 0.3f, 0.5f, 1.0f })
    {
        std::unordered_map<uint64_t, uint32_t> cells;
        cells.reserve(used.size() / 2);
        const auto grid = [&](float x) { return (uint64_t)(int64_t)std::floor(x / cell + 0.5f) & 0x1FFFFu; };
        const auto side = [](float n) { return (uint64_t)(n > 0.45f ? 2 : n < -0.45f ? 1 : 0); };
        for (size_t k = 0; k < used.size(); ++k)
        {
            const uint32_t i = used[k];
            const VertexPN& v = vertices[i];
            uint64_t key = grid(v.x) | (grid(v.y) << 17) | (grid(v.z) << 34) | (side(v.nx) << 51) | (side(v.ny) << 53) | (side(v.nz) << 55);
            if (!part.empty())
                key ^= (uint64_t)part[i] * 0x9E3779B97F4A7C15ull;
            stand[k] = cells.try_emplace(key, i).first->second;
        }
        MeshLevel level;
        level.cell = cell;
        for (size_t t = 0; t + 2 < indices.size(); t += 3)
        {
            const uint32_t a = stand[corner[t]], b = stand[corner[t + 1]], c = stand[corner[t + 2]];
            if (a != b && b != c && c != a)
                level.indices.insert(level.indices.end(), { a, b, c });
        }
        // Only worth keeping when it saves a fair part of the last one.
        if (level.indices.empty() || level.indices.size() * 4 > last * 3)
            continue;
        last = level.indices.size();
        levels.push_back(std::move(level));
        if (last < 3 * 32)
            break;
    }
    return levels;
}

} // namespace king::render
