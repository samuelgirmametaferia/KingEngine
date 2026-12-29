#pragma once

#include "../ecs/components.h"

#include <cstdint>
#include <vector>

namespace king::render
{

// Coarser index lists for a mesh. Vertices that fall in the same cell of a grid, face
// the same way and belong to the same part are drawn as one of them, and triangles that
// collapse are dropped. Every level shares the mesh's vertices, so a level costs only
// its indices. A level is right wherever its cell is smaller than a pixel.
struct MeshLevel
{
    float cell = 0.0f; // metres, in the mesh's own space
    std::vector<uint32_t> indices;
};

// part: one number per vertex that must not be mixed, or empty.
std::vector<MeshLevel> BuildLevels(const std::vector<VertexPN>& vertices, const std::vector<uint32_t>& indices,
                                   const std::vector<uint32_t>& part);

} // namespace king::render
