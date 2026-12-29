// What a scene asks of the cinematic pipeline (planar reflections, ambient occlusion,
// volumetric light, image based light, temporal antialiasing, bloom and exposure).
// Plain data, so scenes and tools can fill it without any graphics API.
#pragma once

#include "../math/types.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace king::render
{

// A baked sky: latitude-longitude radiance with blurrier copies in the mip chain for
// rough reflections, and its irradiance as 3 band spherical harmonics.
struct SkyProbe
{
#ifdef __EMSCRIPTEN__
    static constexpr int kWidth = 1024; // baked on the main thread there
#else
    static constexpr int kWidth = 2048; // clouds hold up at full screen size
#endif
    static constexpr int kHeight = kWidth / 2;
    static constexpr int kLevels = kWidth > 1024 ? 7 : 6; // the roughest is 32 x 16

    std::vector<uint16_t> levels[kLevels]; // RGBA half float, row 0 is straight up
    float sh[9][4] = {};                   // irradiance / pi; the ground is left black
    uint32_t version = 0;                  // bump after changing the pixels
};

// Light arriving at a grid of points, four layers of the array per height: the average
// over all directions, then how it leans along x, y and z. Irradiance / pi for a normal n
// is a + dot(n, xyz).
struct ProbeVolume
{
    static constexpr int kWidth = 39, kDepth = 58, kLayers = 8;
    static constexpr float kCell = 4.0f, kOriginX = -76.0f, kOriginZ = -100.0f;
    // Heights spread out upwards: 1, 4, 8, 14, 21, 29, 38 and 49 metres.
    static float Height(int layer) { return 1.0f + 2.3f * (float)layer + 0.65f * (float)(layer * layer); }
    static float Layer(float y) { return y <= 1.0f ? 0.0f : (-2.3f + std::sqrt(5.29f + 2.6f * (y - 1.0f))) / 1.3f; }
    std::vector<uint16_t> texels; // RGBA half float
    uint32_t version = 0;
};

enum class RenderQuality : uint32_t
{
    Low,    // browsers: no occlusion or sun shafts, quarter resolution mirror
    Medium,
    High,
};

// Where grass grows: a grid of cells over the ground plane at y = 0, red holding
// density (0 bare) and green blade height in units of 0.4 m.
struct GrassField
{
    int width = 0, depth = 0;
    float originX = 0.0f, originZ = 0.0f, cellSize = 1.0f;
    std::vector<uint8_t> texels; // four bytes a cell, row by row along +z
    uint32_t version = 0;        // bump after changing the texels
};

struct CinematicSettings
{
    RenderQuality quality = RenderQuality::High;

    bool reflections = true;
    bool ambientOcclusion = true;
    bool volumetrics = true;
    bool imageBasedLight = true;
    bool groundBounce = true;
    bool detailTextures = true;
    bool bloom = true;
    bool autoExposure = true;
    bool antiAliasing = true;
    bool grass = true;
    bool lensFlare = true;
    // Size the scene is drawn at against the finished picture; temporal filtering brings
    // back the difference. Zero picks one from the quality and the size of the window.
    float renderScale = 0.0f;
    float detailZoom = 1.0f; // detail levels reach this much further
    float zoom = 1.0f; // how much longer the lens is than a 60 degree one
    const GrassField* grassField = nullptr;

    // Cars near the camera, each as x, z and half its length along its heading, so
    // that the ground can be darkened under them.
    static constexpr uint32_t kMaxCars = 32;
    float cars[kMaxCars][4] = {};
    uint32_t carCount = 0;

    const SkyProbe* sky = nullptr;
    const ProbeVolume* probes = nullptr;

    // Physically based material sets, <folder>/<name>/{color,normal,arm}.jpg with
    // ambient occlusion, roughness and metalness packed in arm. The position in the
    // list is the layer the surface shader samples.
    std::string materialFolder;
    std::vector<std::string> materials;
    float sunDirection[3] = { 0.3f, 0.6f, -0.7f }; // toward the sun; negative y at night
    float keyDirection[3] = { 0.3f, 0.6f, -0.7f }; // toward whatever casts shadows
    float keyColor[3] = { 3.0f, 3.0f, 3.0f };
    float starBrightness = 0.0f;
    float siderealTime = 0.0f; // radians, turns the star map
    std::string starMap;       // grey, square root of brightness
    std::string cutoutAtlas;
    float wind = 1.0f; // strength of the sway in trees; 0 holds them still   // leaf cards, alpha tested (see CutoutD3D11)
    float seconds = 0.0f;

    // Horizontal mirrors in priority order; only one is rendered per frame.
    struct Mirror
    {
        float height = 0.0f;
        Float3 boundsMin;
        Float3 boundsMax;
    };
    Mirror mirrors[2];
    uint32_t mirrorCount = 0;
    uint32_t mirrorSkipIds = 0; // bit per material id (albedo.a) left out of the mirror
    uint32_t separateIds = 0;   // bit per material id whose shader needs the object's own place

    static constexpr uint32_t kMaxLamps = 24;
    struct Lamp
    {
        float position[3];
        float range;
        float color[3];
        float unused;
    };
    Lamp lamps[kMaxLamps] = {};
    uint32_t lampCount = 0;

    float fogDensity = 0.002f;
    float exposure = 1.0f;
    float targetLuminance = 0.3f; // average the automatic exposure steers toward
    float bloomStrength = 0.06f;
    float bloomThreshold = 1.4f;
};

} // namespace king::render
