#include "model.h"

#include <type_traits>
#include <cstdint>
#include <cstdio>
#include <cstring>


namespace king::campus
{

bool LoadModel(const std::string& path, Model& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    auto read = [&](void* to, size_t size) { return std::fread(to, 1, size, f) == size; };
    // Each column is stored as steps from the value before, low bytes ahead of high
    // bytes (see packed() in tools/convert_model.py).
    std::vector<uint8_t> raw;
    auto unpack = [&](auto& to, size_t columns) {
        const size_t size = sizeof(to[0]), total = to.size(), rows = columns ? total / columns : 0;
        raw.resize(total * size);
        if (!read(raw.data(), raw.size())) return false;
        size_t i = 0;
        for (size_t c = 0; c < columns; ++c)
        {
            uint32_t value = 0;
            for (size_t r = 0; r < rows; ++r, ++i)
            {
                value += raw[i] + (size == 2 ? (uint32_t)raw[total + i] << 8 : 0u);
                to[r * columns + c] = (std::remove_reference_t<decltype(to[0])>)value;
            }
        }
        return true;
    };
    char magic[4];
    uint32_t levels = 0;
    bool ok = read(magic, 4) && std::memcmp(magic, "KMD2", 4) == 0 && read(&levels, 4) && levels > 0 && levels <= 8;
    out.levels.clear();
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
            std::vector<uint16_t> pos((size_t)head.vertices * 3), idx(head.indices);
            std::vector<int8_t> nrm((size_t)head.vertices * 3);
            // Limbs of the oaks carry bark coordinates the same way leaf cards carry theirs.
            std::vector<uint16_t> card(head.slot == kModelCard || head.slot == kModelTrunk ? (size_t)head.vertices * 4 : 0);
            ok = unpack(pos, 3) && unpack(nrm, 3) && (card.empty() || unpack(card, 4)) && unpack(idx, 1);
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
            for (uint16_t value : card) part.mesh.card.push_back((float)value / 65535.0f);
            // Solids are wound from their normals, as everywhere else. Foliage is stored with
            // both windings already, which that rule would fold into one.
            const bool foliage = head.slot == kModelLeaf || head.slot == kModelBark || head.slot == kModelCard;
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
