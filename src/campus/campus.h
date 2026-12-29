// Procedural first person scene: MIT Killian Court looking north to Building 10 and the Great Dome.
// Coordinates: metres, left handed, +X east, +Y up, +Z north. The court lawn is at y = 0.
//
// The reflecting pool on the central axis is artistic licence: the real court has no pool.
// Dimensions are proportioned by eye from public descriptions, not surveyed.
#pragma once

#include "../king/ecs/scene.h"
#include "../king/render/cinematic.h"

#include <cstdint>
#include <string>
#include <vector>

namespace king::campus
{

enum class Quality : uint8_t
{
    Low,  // browser
    High, // desktop
};

struct LampInfo
{
    Float3 position;
    Float3 color;
    float intensity;
    float range;
};

struct ReflectionPlane
{
    Float3 point;
    Float3 normal;
    Float3 boundsMin;
    Float3 boundsMax;
    std::vector<Entity> surfaces; // exclude these from the mirrored pass
};

struct CameraKey
{
    float time; // seconds
    Float3 position;
    Float3 target;
    float fovDegrees;
};

struct Stats
{
    uint64_t uniqueTriangles = 0;
    uint64_t instancedTriangles = 0; // total if nothing is culled
    uint32_t meshes = 0;
    uint32_t instances = 0;
    uint32_t batches = 0; // unique (mesh, material) pairs
    double buildMilliseconds = 0;
};

// Image based lighting baked from the sky model (or from a Radiance .hdr file).
struct Environment
{
    // Irradiance as 3 band spherical harmonics, already convolved with the cosine lobe
    // and divided by pi: diffuse = albedo * EvaluateIrradiance(env, normal).
    float sh[9][3] = {};
    // Prefiltered reflection chain, latitude-longitude RGB float. Level i is for
    // roughness i / (mips.size() - 1). Row 0 is +Y; column 0 is -Z, increasing toward +X.
    struct Level
    {
        int width = 0;
        int height = 0;
        std::vector<float> rgb;
    };
    std::vector<Level> mips;
};

// A Radiance .hdr picture as linear floats, row 0 at the top.
struct HdrImage
{
    int width = 0;
    int height = 0;
    std::vector<float> rgb;
    float sunU = 0.5f; // column of the brightest pixel, as a fraction of the width
    bool Load(const char* path);
};

// The sky for one time of day, made from two photographed skies (day.hdr and dusk.hdr,
// turned so their sun matches the scene's) and a gradient model for the hours they do
// not cover. Either photo may be missing.
struct SkyBaker
{
    HdrImage day, dusk;
    void Bake(float hours, king::render::SkyProbe& out) const;
};

Float3 SunDirection(float hours); // toward the sun; negative y at night
// Astronomy instead of the art directed path: where the sun stands over the real campus
// late in August, by clock time.
void UseRealSun(bool real);
Environment BakeEnvironment(float hours, int width = 128);
bool BakeEnvironmentFromHdr(const char* path, Environment& out, int width = 128);
Float3 EvaluateIrradiance(const Environment& env, Float3 normal);

constexpr int kCarStyles = 6; // the last two are converted models

struct Campus
{
    Quality quality = Quality::High;

    Float3 spawn{ 0.0f, 1.7f, -46.4f }; // eye position, at the near end of the pool
    float spawnYawRadians = 0.0f;       // 0 looks toward +Z (the dome)
    float spawnPitchRadians = 0.075f;   // positive looks up

    ReflectionPlane pool;  // primary planar reflection
    ReflectionPlane river; // secondary, only visible looking south
    std::vector<LampInfo> lights; // lit after dusk; for volumetric light
    std::vector<CameraKey> flythrough;
    std::vector<Entity> emissive; // window glass, lamp globes, distant windows
    std::vector<Entity> entities; // everything with a MeshRenderer
    Entity sunEntity = kInvalidEntity;     // directional key light (sun or moon)
    Entity skyInfoEntity = kInvalidEntity; // carries the sun direction to campus.hlsl
    Stats stats;

    // Optional: folder holding stone/paving/granite/grass/bark/bronze .jpg detail maps
    // (see tools/fetch_assets.sh). Set before Build. Empty means fully procedural.
    std::string textureDirectory;
    // Converted models (.kmesh). Anything missing falls back to the built-in shapes.
    std::string modelDirectory = "assets/campus/models";

    void Build(Scene& scene, Quality q);
    void SetTimeOfDay(Scene& scene, float hours);
    // The reflecting pool with its lamps and benches is artistic licence: the real court
    // is an open lawn. False shows it that way.
    void SetPool(Scene& scene, bool shown);
    bool hasPool = true;
    std::vector<Entity> poolParts, turf;
    struct Licence { Entity entity; Float3 scale; };
    std::vector<Licence> licence;   // lamps and benches that go with the pool
    // Court trees as they stood in the photograph, where fewer and larger ones frame the view.
    struct Staged { Entity entity; Float3 position, scale; float x, size; };
    std::vector<Staged> staged;
    std::vector<uint32_t> poolCells; // of the grass map
    size_t poolBox = 0;
    float zoom = 1.0f; // how much longer the lens is than usual: detail levels reach as much further

    // Walks an eye position. velocity.x/z are metres per second; a positive velocity.y
    // jumps when grounded. Returns true while standing on something.
    bool Move(Float3& position, Float3 velocity, float dt);

    float jumpSpeed = 3.3f; // rises about 0.55 m
    bool jumpRequested = false;
    void RequestJump() { jumpRequested = true; } // call on the jump key; used by the next Move

    // Call once a frame with the camera position, walking or flying: swaps levels of detail
    // and moves the cars, boats, insects and birds to where they are at `seconds`. Pass the
    // scene clock so that recordings repeat; left out, each call advances a sixtieth of a second.
    void Update(Scene& scene, const Float3& camera, double seconds = -1.0);

    struct Route // a street to drive along
    {
        std::vector<Float3> points;
        std::vector<float> length; // distance to each point
        float width = 0;
        bool oneWay = false;
    };
    struct Mover
    {
        enum Kind { Car, Boat, Insects, Bird } kind;
        Entity part[9];
        int parts = 0;
        int route = 0;
        int style = 0, level = 1; // cars: body shape and detail in use
        float a = 0, b = 0, c = 0, d = 0, e = 0, f = 0; // meaning depends on the kind
    };
    std::vector<Route> routes;
    std::vector<Mover> movers;
    Entity carMeshes[kCarStyles][3][8] = {}; // by body shape, detail and material
    // Position and half length along its heading of each car: the ground is shaded under them.
    std::vector<std::array<float, 4>> parkedCars, underCars;
    Float3 eye{};                            // where the camera was last seen
    double clock = 0;
    bool night = false;

    struct LodItem
    {
        Entity entity;
        Entity mesh[3];
        float x, z, nearDistance, farDistance;
        uint8_t level;
        // Leaf cards have an entity per level, shown only within its range while the
        // shader dithers one into the next. -1 for everything that swaps meshes.
        int8_t fade = -1;
    };
    std::vector<LodItem> lods;

    CameraKey SampleCamera(float seconds) const;
    float FlythroughSeconds() const { return flythrough.empty() ? 0.0f : flythrough.back().time; }

    // Collision data, filled by Build.
    struct Box
    {
        float x0, z0, x1, z1, y0, y1;
    };
    struct Post
    {
        float x, z, radius, y0, y1;
    };
    struct Segment // a wall seen from above, thickened by radius
    {
        float x0, z0, x1, z1, radius, y0, y1;
    };
    std::vector<Box> boxes;
    std::vector<Post> posts;
    std::vector<Segment> walls;
    std::vector<Post> traffic; // cars, refreshed by Update

    // For the grass renderer. Cell (i, j) is centred at
    // (originX + (i + 0.5) * cellSize, originZ + (j + 0.5) * cellSize) and stored at j * width + i.
    struct GrassMap
    {
        int width = 0, depth = 0;
        float originX = 0, originZ = 0, cellSize = 1;
        std::vector<uint8_t> density; // 0 bare, 255 full
        std::vector<float> height;    // blade height in metres
    };
    GrassMap grass;
    float verticalSpeed = 0.0f;
};

} // namespace king::campus
