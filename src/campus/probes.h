// Light probes: a grid of points through the court, each holding the light that arrives
// there from every side, skylight past the buildings and trees as well as what the lawn,
// the paving and the stone hand on. Rays are traced on the CPU through a one metre voxel
// copy of the scene; where they land is kept, so a new hour only has to be relit.
#pragma once
#include "campus.h"

#include <array>

namespace king::campus
{
class LightProbes
{
public:
    void Trace(Scene& scene, const Campus& campus);
    void Relight(const render::SkyProbe& sky, const float toSun[3], const float sunColor[3], render::ProbeVolume& out) const;
    bool Ready() const { return !mHits.empty(); }
    void ShowPoints(Scene& scene, int layers, float radius) const; // a white ball at each point, lit by it

private:
    struct Voxel
    {
        uint8_t opacity = 0; // of 255
        uint8_t albedo[3] = {};
        int8_t normal[3] = {};
        uint8_t leaf = 0;
    };
    static constexpr int kX = 170, kY = 50, kZ = 246;
    static constexpr float kX0 = -85.0f, kY0 = -0.9f, kZ0 = -112.0f;
    static constexpr int kRays = 64;
    static constexpr int kMiss = -1;

    int Walk(Float3 from, Float3 dir, float start, uint32_t seed) const;

    std::vector<Voxel> mVoxels;
    std::vector<int32_t> mHits;  // the voxel each ray ends in
    std::vector<uint8_t> mValid; // probes that are not inside something
    std::vector<int32_t> mLit;   // voxels some ray ends in
};
} // namespace king::campus
