// Trees and street furniture as plain mesh data. Level 0 is for close up; higher
// levels keep the same silhouette with fewer triangles.
#pragma once

#include "geom.h"

namespace king::campus
{

constexpr int kLodLevels = 3;
constexpr int kTreeKinds = 4; // plane, oak, linden, birch

struct TreeMesh
{
    MeshData wood, leaves, tips; // tips: the lighter outer growth
};

TreeMesh MakeTree(int kind, uint32_t seed, int level, bool low);
void MakeLamp(MeshData& iron, MeshData& glass, int level);
void MakeBench(MeshData& wood, MeshData& iron, int level);
void MakeUrn(MeshData& stone, V3 base);
void MakeRailing(MeshData& iron, V3 from, V3 to);

} // namespace king::campus
