// Things that move: cars, boats, insects round the lamps and birds. Every position is a
// function of time alone, so a recording repeats exactly.
#pragma once

#include "campus.h"
#include "geom.h"
#include "survey_data.h"

namespace king::campus
{

void MakeCar(MeshData& paint, MeshData& glass, MeshData& dark, MeshData& head, MeshData& tail);
void MakeBoat(MeshData& hull, MeshData& sail, MeshData& rig);
void MakeSwarm(MeshData& moths, uint32_t seed);
void MakeGull(MeshData& body);

// Lanes long enough to drive along, chained from the surveyed streets.
std::vector<Campus::Route> MakeRoutes();
// Places every mover for the given time. Also refreshes the obstacles the walker meets.
void Animate(Campus& campus, Scene& scene, double seconds);

} // namespace king::campus
