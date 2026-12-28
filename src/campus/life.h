// Things that move: cars, boats, insects round the lamps and birds. Every position is a
// function of time alone, so a recording repeats exactly.
#pragma once

#include "campus.h"
#include "geom.h"
#include "survey_data.h"

namespace king::campus
{

constexpr float kRoadY = 0.125f; // top of the carriageway, where tyres stand

// One car, split by material, in the order of Campus::carMeshes.
struct CarMeshes { MeshData paint, glass, dark, head, tail, rim, plate; };
void MakeCar(CarMeshes& car, int style, int detail); // style < kCarStyles; detail 0 near to 2 far
float CarHalfLength(int style);
void MakeBoat(MeshData& hull, MeshData& sail, MeshData& rig);
void MakeSwarm(MeshData& moths, uint32_t seed);
void MakeGull(MeshData& body);

// Lanes long enough to drive along, chained from the surveyed streets.
std::vector<Campus::Route> MakeRoutes();
// Places every mover for the given time. Also refreshes the obstacles the walker meets.
void Animate(Campus& campus, Scene& scene, double seconds);

} // namespace king::campus
