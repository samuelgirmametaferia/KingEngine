#pragma once

#include "scene.h"

#include <vector>

namespace king::demo
{

// The engine's original demo: a shell of PBR spheres around one point light.
class SpheresScene final : public DemoScene
{
public:
    explicit SpheresScene(const SceneOptions& options) : mOptions(options), mSphereTarget(options.sphereCount) {}

    void Build(Scene& scene, float aspect) override;
    void Update(Scene& scene, double seconds) override;
    void Configure(RenderSettings& settings) const override;
    void OnKeyPressed(Scene& scene, uint32_t virtualKey) override;

    // Grows a flat grid of unlit spheres for the stress test.
    void GrowStressGrid(Scene& scene, uint32_t target);

private:
    void EnsureSphereCount(Scene& scene, uint32_t desired);
    Entity AddSphere(Scene& scene, Float3 position, Float3 scale, Float4 albedo, float roughness, float metallic, Float3 emissive);

    SceneOptions mOptions;
    Entity mSphereMesh = kInvalidEntity;
    std::vector<Entity> mSpheres;
    uint32_t mSphereTarget = 0;
};

} // namespace king::demo
