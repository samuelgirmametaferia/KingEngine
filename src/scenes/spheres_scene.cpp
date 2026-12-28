#include "spheres_scene.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace king::demo
{
namespace
{

// Demo sphere "big sphere" layout params (also used for lighting + motion).
const Float3 kBigCenter{ 0.0f, 3.25f, 10.0f };
const float kBigRadius = 4.0f;

const float kSmallScale = 0.55f; // sphere mesh radius is 0.5 -> ~0.275 world radius
const float kPi = 3.14159265358979323846f;
const float kGolden = 1.61803398874989484820f;

float Clamp01(float v) { return (v < 0.0f) ? 0.0f : (v > 1.0f ? 1.0f : v); }

static Entity MakeSphereMesh(Scene& scene, float radius, int slices, int stacks)
{
    // UV sphere (lat/long). Indices are uint16 in this demo mesh container.
    slices = std::max(3, std::min(slices, 128));
    stacks = std::max(2, std::min(stacks, 128));

    king::Entity me = scene.reg.CreateEntity();
    auto& m = scene.reg.meshes.Emplace(me);

    const int vertsPerRing = slices + 1;
    const int rings = stacks + 1;
    const int vertCount = vertsPerRing * rings;
    if (vertCount > 65000)
    {
        // Clamp to stay under uint16 indexing.
        stacks = std::min(stacks, 60);
        slices = std::min(slices, 60);
    }

    const float pi = 3.14159265358979323846f;
    const float twoPi = 6.28318530717958647692f;

    m.vertices.reserve((size_t)(slices + 1) * (size_t)(stacks + 1));
    for (int y = 0; y <= stacks; ++y)
    {
        const float v = (float)y / (float)stacks;
        const float phi = v * pi; // 0..pi
        const float sp = std::sin(phi);
        const float cp = std::cos(phi);

        for (int x = 0; x <= slices; ++x)
        {
            const float u = (float)x / (float)slices;
            const float theta = u * twoPi; // 0..2pi
            const float st = std::sin(theta);
            const float ct = std::cos(theta);

            const float nx = sp * ct;
            const float ny = cp;
            const float nz = sp * st;

            king::VertexPN vtx;
            vtx.x = nx * radius;
            vtx.y = ny * radius;
            vtx.z = nz * radius;
            vtx.nx = nx;
            vtx.ny = ny;
            vtx.nz = nz;
            m.vertices.push_back(vtx);
        }
    }

    m.indices.reserve((size_t)slices * (size_t)stacks * 6u);
    for (int y = 0; y < stacks; ++y)
    {
        for (int x = 0; x < slices; ++x)
        {
            const uint16_t i0 = (uint16_t)(y * (slices + 1) + x);
            const uint16_t i1 = (uint16_t)(y * (slices + 1) + x + 1);
            const uint16_t i2 = (uint16_t)((y + 1) * (slices + 1) + x);
            const uint16_t i3 = (uint16_t)((y + 1) * (slices + 1) + x + 1);

            // CCW winding when viewed from outside.
            m.indices.push_back(i0);
            m.indices.push_back(i2);
            m.indices.push_back(i1);

            m.indices.push_back(i1);
            m.indices.push_back(i2);
            m.indices.push_back(i3);
        }
    }

    m.boundsCenter = { 0, 0, 0 };
    m.boundsRadius = radius;
    return me;
}

} // namespace

void SpheresScene::Build(Scene& scene, float aspect)
{
    // Camera entity
    king::Entity camEnt = scene.reg.CreateEntity();
    {
        auto& t = scene.reg.transforms.Emplace(camEnt);
        // Pull back a bit so the material grid is visible immediately.
        t.position = { 0.0f, 5.0f, -18.0f };

        auto& cc = scene.reg.cameras.Emplace(camEnt);
        cc.primary = true;

        king::PerspectiveParams persp;
        persp.aspect = aspect;
        cc.camera.SetPerspective(persp);
        cc.camera.SetPosition(t.position);
    }

    // Lights: disabled in stress test (colors only).
    // Normal mode: exactly one point light at the center of the big sphere.
    if (!mOptions.stressTest)
    {
        king::Entity e = scene.reg.CreateEntity();
        auto& t = scene.reg.transforms.Emplace(e);
        t.position = kBigCenter;

        auto& l = scene.reg.lights.Emplace(e);
        l.type = king::LightType::Point;
        l.color = { 1.0f, 0.95f, 0.85f };
        // Night scene: keep range tight so the ground isn't lit too strongly.
        l.intensity = 8.0f;
        l.range = 14.0f;
        l.castsShadows = false;
        l.groupMask = 0xFFFFFFFFu;
    }

    // Shared sphere mesh for the material grid.
    mSphereMesh = MakeSphereMesh(scene, 0.5f, 32, 16);

    mSphereTarget = std::min(mSphereTarget, 2000u);
    if (!mOptions.stressTest)
        EnsureSphereCount(scene, mSphereTarget);
}

Entity SpheresScene::AddSphere(Scene& scene, Float3 pos, Float3 scale, Float4 albedo, float roughness, float metallic, Float3 emissive)
{
    const bool stressTest = mOptions.stressTest;

    king::Entity e = scene.reg.CreateEntity();
    auto& t = scene.reg.transforms.Emplace(e);
    t.position = pos;
    t.scale = scale;

    auto& r = scene.reg.renderers.Emplace(e);
    r.mesh = mSphereMesh;
    r.material.shader = stressTest ? "unlit" : "pbr";
    r.material.shadingModel = stressTest ? king::MaterialShadingModel::Unlit : king::MaterialShadingModel::Pbr;
    r.material.blendMode = king::MaterialBlendMode::Opaque;
    r.material.albedo = albedo;
    r.material.roughness = roughness;
    r.material.metallic = metallic;
    r.material.emissive = emissive;
    r.receivesShadows = !stressTest;
    r.castsShadows = !stressTest;
    r.lightMask = 0xFFFFFFFFu;

    return e;
}

void SpheresScene::EnsureSphereCount(Scene& scene, uint32_t desired)
{
    desired = std::min(desired, 2000u);
    while (mSpheres.size() > desired)
    {
        scene.reg.DestroyEntity(mSpheres.back());
        mSpheres.pop_back();
    }

    mSpheres.reserve(desired);
    for (uint32_t i = (uint32_t)mSpheres.size(); i < desired; ++i)
    {
        // Fibonacci sphere distribution (uniform-ish over surface).
        const float t = (desired > 1) ? ((float)i / (float)(desired - 1)) : 0.0f;
        const float y = 1.0f - 2.0f * t;
        const float rr = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float theta = 2.0f * kPi * ((float)i / kGolden);
        const float x = std::cos(theta) * rr;
        const float z = std::sin(theta) * rr;

        const float roughness = Clamp01(0.05f + 0.95f * std::abs(y));
        const float metallic = Clamp01(0.5f + 0.5f * x);

        Float4 albedo;
        albedo.x = 0.65f + 0.25f * Clamp01(0.5f + 0.5f * z);
        albedo.y = 0.65f + 0.20f * Clamp01(0.5f + 0.5f * y);
        albedo.z = 0.65f + 0.25f * Clamp01(0.5f + 0.5f * x);
        albedo.w = 1.0f;

        Float3 emissive{ 0.0f, 0.0f, 0.0f };
        if (std::abs(y) < 0.07f)
            emissive = { 0.15f, 0.55f, 1.25f };

        const Float3 pos{ kBigCenter.x + x * kBigRadius, kBigCenter.y + y * kBigRadius, kBigCenter.z + z * kBigRadius };
        mSpheres.push_back(AddSphere(scene, pos, { kSmallScale, kSmallScale, kSmallScale }, albedo, roughness, metallic, emissive));
    }
}

void SpheresScene::Update(Scene& scene, double seconds)
{
    if (mOptions.stressTest || !mOptions.animate)
        return;

    const float tsec = (float)seconds;

    // Recompute the base Fibonacci directions and apply a gentle orbit + bob.
    const int sphereCount = (int)mSpheres.size();
    const float orbitSpeed = 0.25f;
    const float bobSpeed = 1.35f;
    const float bobAmp = 0.25f;

    for (int i = 0; i < sphereCount; ++i)
    {
        const float tt = (sphereCount > 1) ? ((float)i / (float)(sphereCount - 1)) : 0.0f;
        const float y = 1.0f - 2.0f * tt;
        const float rr = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float theta0 = 2.0f * kPi * ((float)i / kGolden);
        const float x0 = std::cos(theta0) * rr;
        const float z0 = std::sin(theta0) * rr;

        // Rotate around Y.
        const float a = tsec * orbitSpeed;
        const float ca = std::cos(a);
        const float sa = std::sin(a);
        const float x = x0 * ca - z0 * sa;
        const float z = x0 * sa + z0 * ca;

        const float bob = bobAmp * std::sin(tsec * bobSpeed + (float)i * 0.13f);
        const Float3 pos{ kBigCenter.x + x * kBigRadius,
                          kBigCenter.y + y * kBigRadius + bob,
                          kBigCenter.z + z * kBigRadius };

        if (auto* tr = scene.reg.transforms.TryGet(mSpheres[(size_t)i]))
            tr->position = pos;
    }
}

void SpheresScene::Configure(RenderSettings& settings) const
{
    // Night exposure: darker overall.
    settings.exposure = mOptions.stressTest ? 0.65f : 0.5f;
}

// - and = remove or add 20 spheres.
void SpheresScene::OnKeyPressed(Scene& scene, uint32_t virtualKey)
{
    if (mOptions.stressTest)
        return;

    if (virtualKey == VK_OEM_MINUS)
        mSphereTarget = (mSphereTarget >= 20u) ? (mSphereTarget - 20u) : 0u;
    else if (virtualKey == VK_OEM_PLUS || virtualKey == VK_OEM_5) // VK_OEM_5 is a fallback on some layouts
        mSphereTarget = std::min(2000u, mSphereTarget + 20u);
    else
        return;

    EnsureSphereCount(scene, mSphereTarget);
    std::printf("[Spheres] count=%u\n", mSphereTarget);
}

void SpheresScene::GrowStressGrid(Scene& scene, uint32_t target)
{
    // Layout: simple grid in front of camera.
    const float spacing = 1.25f;
    const uint32_t currentCount = (uint32_t)scene.reg.renderers.Entities().size();
    for (uint32_t idx = currentCount; idx < target; ++idx)
    {
        const uint32_t cols = 100;
        const uint32_t x = idx % cols;
        const uint32_t z = idx / cols;

        const Float4 albedo{ (float)((idx * 97u) % 255u) / 255.0f,
                             (float)((idx * 57u) % 255u) / 255.0f,
                             (float)((idx * 17u) % 255u) / 255.0f,
                             1.0f };
        const Float3 pos{ -((float)cols * 0.5f) * spacing + (float)x * spacing,
                          0.75f,
                          6.0f + (float)z * spacing };
        AddSphere(scene, pos, { kSmallScale, kSmallScale, kSmallScale }, albedo, 1.0f, 0.0f, { 0, 0, 0 });
    }
}

} // namespace king::demo
