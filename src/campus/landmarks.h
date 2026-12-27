// The neighbours and the city: shapes that are one of a kind.
#pragma once

#include "geom.h"

namespace king::campus
{

// Kresge Auditorium: an eighth of a sphere standing on three points.
void MakeKresge(MeshData& shell, MeshData& glass, MeshData& frame, V3 centre, float reach, float height);
// The Chapel: a brick drum on arches with an open metal spire.
void MakeChapel(MeshData& brick, MeshData& metal, V3 centre);
// The Green Building: a slab tower on tall legs with a radome on the roof.
void MakeGreenBuilding(MeshData& concrete, MeshData& glass, MeshData& white, MeshData& metal, V3 lo, V3 hi);
// A shallow dome on a drum, as over Lobby 7.
void MakeSmallDome(MeshData& stone, MeshData& glass, V3 base, float radius);
// A row house facing +Z, with bays, sills, a pitched roof and chimneys.
void MakeRowHouse(MeshData& brick, MeshData& trim, MeshData& glass, MeshData& roof, float x0, float x1, float z, float height, Rng& r);
// A river bridge running along Z, with piers and, optionally, stone towers.
void MakeBridge(MeshData& deck, MeshData& stone, MeshData& iron, float x, float z0, float z1, float width, bool towers);

} // namespace king::campus
