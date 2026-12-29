// Plugs the campus into the demo app (see src/scenes/scene.h).
// Keys: N advances the time of day by an hour, F toggles the fly-through and Z cycles
// quality. Scenes and camera set-ups are listed in src/scenes/shots.h.
// Walking handles steps and collision itself.
#include "../campus/probes.h"
#include "../scenes/scene.h"
#include "../king/ui/overlay.h"
#include "campus.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <chrono>
#ifndef __EMSCRIPTEN__
#include <future>
#endif

namespace king::demo
{
namespace
{

using render::CinematicSettings;
using render::RenderQuality;

constexpr float kPi = 3.14159265f;

float Smooth(float a, float b, float x)
{
    const float t = std::min(std::max((x - a) / (b - a), 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The asset folder, wherever the program was started from.
std::string AssetDirectory()
{
#ifdef __EMSCRIPTEN__
    return "/assets/campus";
#else
    wchar_t module[MAX_PATH * 4]{};
    GetModuleFileNameW(nullptr, module, MAX_PATH * 4);
    const std::filesystem::path exe = std::filesystem::path(module).parent_path();
    std::error_code error;
    for (const std::filesystem::path& root : { exe / "..", exe / ".." / "..", std::filesystem::current_path(error), exe })
    {
        const std::filesystem::path folder = root / "assets" / "campus";
        if (std::filesystem::exists(folder, error))
            return std::filesystem::weakly_canonical(folder, error).string();
    }
    return {};
#endif
}

struct Effect
{
    const char* name; // for --off
    const char* label;
    bool CinematicSettings::*flag;
};

const Effect kEffects[] = {
    { "reflections", "Reflections", &CinematicSettings::reflections },
    { "ssao", "Ambient occlusion", &CinematicSettings::ambientOcclusion },
    { "volumetrics", "Volumetrics", &CinematicSettings::volumetrics },
    { "ibl", "Sky lighting", &CinematicSettings::imageBasedLight },
    { "bounce", "Bounce light", &CinematicSettings::groundBounce },
    { "textures", "Textures", &CinematicSettings::detailTextures },
    { "bloom", "Bloom", &CinematicSettings::bloom },
    { "exposure", "Auto exposure", &CinematicSettings::autoExposure },
    { "taa", "Anti-aliasing", &CinematicSettings::antiAliasing },
    { "grass", "Grass", &CinematicSettings::grass },
    { "flare", "Lens flare", &CinematicSettings::lensFlare },
};

class CampusScene final : public DemoScene
{
public:
    explicit CampusScene(const SceneOptions& options) : mOptions(options) {}

    void Build(Scene& scene, float aspect) override
    {
        // The campus materials live in their own shader, which the renderer only
        // loads for materials when custom shaders are allowed.
#if defined(_WIN32)
        _putenv_s("KING_ALLOW_CUSTOM_SHADERS", "1");
#else
        setenv("KING_ALLOW_CUSTOM_SHADERS", "1", 1);
#endif
#if defined(__EMSCRIPTEN__)
        mSettings.quality = RenderQuality::Low;
#endif
        if (mOptions.quality == "low") mSettings.quality = RenderQuality::Low;
        if (mOptions.quality == "medium") mSettings.quality = RenderQuality::Medium;
        if (mOptions.quality == "high") mSettings.quality = RenderQuality::High;
        for (const Effect& effect : kEffects)
            if (("," + mOptions.off + ",").find("," + std::string(effect.name) + ",") != std::string::npos)
                mSettings.*effect.flag = false;

        const std::string assets = AssetDirectory();
        mCampus.modelDirectory = assets + "/models";
        mCampus.Build(scene, mSettings.quality == RenderQuality::Low ? campus::Quality::Low : campus::Quality::High);
        mTracer.Trace(scene, mCampus);
        if (const char* points = std::getenv("KING_CAMPUS_PROBES")) // show the first few layers of light probes
            mTracer.ShowPoints(scene, std::atoi(points), 0.16f);
        mBaker.day.Load((assets + "/day.hdr").c_str());
        mBaker.dusk.Load((assets + "/dusk.hdr").c_str());
        mSettings.sky = &mSky[0];
        BuildGrassField();
        mSettings.grassField = &mGrass;
        // Order matches PbrLayerOf in campus.hlsl.
        mSettings.materialFolder = assets + "/pbr";
        mSettings.starMap = assets + "/stars.png";
        mSettings.cutoutAtlas = mCampus.modelDirectory + "/oak_leaves.png";
        mSettings.materials = { "limestone", "lawn", "paving", "granite", "asphalt", "bark", "wood", "bronze", "roof" };

        SetMirrors();
        mSettings.mirrorSkipIds = (1u << 11) | (1u << 5); // water and grass blades
        mSettings.separateIds = (1u << 8) | (1u << 25);   // bark and limbs sway about their own foot
        
        // KING_CAMPUS_HOUR=21.5 makes captures reproducible.
        if (const char* wind = std::getenv("KING_CAMPUS_WIND"))
            mSettings.wind = static_cast<float>(std::atof(wind));
        if (const char* hour = std::getenv("KING_CAMPUS_HOUR"))
            mHours = static_cast<float>(std::atof(hour));
        SetHours(scene, mHours, true);
        mFlying = std::getenv("KING_CAMPUS_FLY") != nullptr;

        const Entity cameraEntity = scene.reg.CreateEntity();
        Transform& t = scene.reg.transforms.Emplace(cameraEntity);
        t.position = mCampus.spawn;
        CameraComponent& cc = scene.reg.cameras.Emplace(cameraEntity);
        cc.primary = true;
        PerspectiveParams p;
        p.aspect = aspect;
        cc.camera.SetPerspective(p);
        cc.camera.SetPosition(mCampus.spawn);
        const float half = -0.5f * mCampus.spawnPitchRadians; // negative pitch looks up
        cc.camera.SetOrientation({ std::sin(half), 0.0f, 0.0f, std::cos(half) });
        mCamera = cameraEntity;
        mWalker = mCampus.spawn;
    }

    void Update(Scene& scene, double seconds) override
    {
        const float dt = static_cast<float>(seconds - mLastSeconds);
        mLastSeconds = seconds;
        mSettings.seconds = static_cast<float>(seconds);
        if (mPlaying && dt > 0.0f && dt < 0.5f)
        {
            float hours = mHours + dt * 0.6f;
            if (hours > 23.0f) hours = 5.5f;
            SetHours(scene, hours, false);
        }
        FinishBake();
        if (mSkyStale && seconds - mBakedAt > 0.12)
            StartBake();
        CameraComponent* cc = scene.reg.cameras.TryGet(mCamera);
        Transform* t = scene.reg.transforms.TryGet(mCamera);
        if (!cc || !t)
            return;

        if (mFlying)
        {
            const float length = mCampus.FlythroughSeconds();
            const float at = static_cast<float>(seconds - mFlyStart);
            const campus::CameraKey k = mCampus.SampleCamera(std::fmod(at, length));
            const float dx = k.target.x - k.position.x, dy = k.target.y - k.position.y, dz = k.target.z - k.position.z;
            const float yaw = std::atan2(dx, dz), pitch = -std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f), cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
            cc->camera.SetOrientation({ cy * sp, sy * cp, -sy * sp, cy * cp });
            cc->camera.SetPosition(k.position);
            t->position = k.position;
        }
        else if (!mHold && dt > 0.0f)
        {
            // The one place gravity and collision run: walk the steps asked for
            // since the last frame, or just settle while standing still.
            Float3 eye = cc->camera.Position();
            mCampus.Move(eye, { mWish.x / dt, 0.0f, mWish.z / dt }, dt);
            mWish = {};
            cc->camera.SetPosition(eye);
            t->position = eye;
            mWalker = eye;
        }
        else
            mWalker = cc->camera.Position();
        // High above the ground nothing is near, and a further near plane keeps the
        // thin layers of the lawns and paths apart.
        PerspectiveParams lens = cc->camera.Perspective();
        const float nearZ = std::clamp((cc->camera.Position().y - 12.0f) * 0.05f, 0.1f, 8.0f);
        if (std::fabs(nearZ - lens.nearZ) > 0.02f * lens.nearZ)
        {
            lens.nearZ = nearZ;
            cc->camera.SetPerspective(lens);
        }
        // A long lens on a still view: keep the finer trees a little further out.
        mCampus.zoom = (mCampus.hasPool ? 1.0f : 1.4f) * std::tan(30.0f * kPi / 180.0f) / std::tan(cc->camera.Perspective().verticalFovRadians * 0.5f);
        mSettings.zoom = mCampus.zoom;
        // Weaker machines swap to simpler trees and props sooner.
        mCampus.zoom *= mSettings.quality == RenderQuality::Low ? 0.5f : mSettings.quality == RenderQuality::Medium ? 0.75f : 1.0f;
        mSettings.detailZoom = mCampus.zoom;
        mCampus.Update(scene, cc->camera.Position(), seconds); // detail levels and traffic
        // The nearest cars get contact shadows.
        auto& cars = mCampus.underCars;
        auto away = [&](const std::array<float, 4>& car) { const float dx = car[0] - mCampus.eye.x, dz = car[1] - mCampus.eye.z; return dx * dx + dz * dz; };
        mSettings.carCount = static_cast<uint32_t>(std::min<size_t>(cars.size(), render::CinematicSettings::kMaxCars));
        std::partial_sort(cars.begin(), cars.begin() + mSettings.carCount, cars.end(), [&](const auto& a, const auto& b) { return away(a) < away(b); });
        for (uint32_t i = 0; i < mSettings.carCount; ++i)
            std::copy(cars[i].begin(), cars[i].end(), mSettings.cars[i]);
    }

    void ConstrainCamera(Float3& next) const override
    {
        if (mFlying)
        {
            next = mWalker;
            return;
        }
        mHold = false;
        // The app proposes a free-fly position; remember the step for Update and
        // leave the camera where it is until then.
        mWish.x += next.x - mWalker.x;
        mWish.z += next.z - mWalker.z;
        next = mWalker;
    }

    void Configure(RenderSettings& settings) const override
    {
        settings.shadowMaxDistance = 240.0f;
        settings.shadowMapSize = mSettings.quality == RenderQuality::Low ? 1024u : mSettings.quality == RenderQuality::Medium ? 2048u : 3072u;
        settings.cinematic = &mSettings;
    }

    void OnKeyPressed(Scene& scene, uint32_t key) override
    {
        if (key == VK_SPACE)
        {
            mCampus.RequestJump();
            mHold = false;
        }
        else if (key == 'N')
            SetHours(scene, std::fmod(mHours + 1.0f, 24.0f), true);
        else if (key == 'F')
            ToggleFlight(scene);
        else if (key == 'Z')
            mSettings.quality = static_cast<RenderQuality>((static_cast<uint32_t>(mSettings.quality) + 1u) % 3u);
    }

    void ApplyShot(Scene& scene, float hour, bool fly, bool hold, bool real) override
    {
        const bool sunMoved = real == mCampus.hasPool;
        if (sunMoved)
        {
            campus::UseRealSun(real);
            mCampus.SetPool(scene, !real);
            SetMirrors();
            BuildGrassField();
        }
        mPlaying = false;
        mFlying = fly;
        mFlyStart = mLastSeconds;
        mHold = hold;
        if (const CameraComponent* cc = scene.reg.cameras.TryGet(mCamera))
            mWalker = cc->camera.Position();
        if (hour >= 0.0f && std::fabs(hour - mHours) > 0.001f)
            SetHours(scene, hour, true);
        else if (sunMoved)
            SetHours(scene, mHours, true);
    }

    void BuildUi(Scene& scene, ui::Overlay& ui) override
    {
        const int minutes = static_cast<int>(std::lround(mHours * 60.0f));
        char label[32];
        std::snprintf(label, sizeof(label), "Time of day  %02d:%02d", minutes / 60 % 24, minutes % 60);
        ui.Heading(label);
        float hours = mHours;
        if (ui.Slider("", hours, 5.5f, 23.0f))
        {
            mPlaying = false;
            SetHours(scene, hours, false);
        }
        ui.Columns(2);
        if (ui.Button(mPlaying ? "Pause" : "Play"))
            mPlaying = !mPlaying;
        if (ui.Button(mFlying ? "Stop" : "Fly-through"))
            ToggleFlight(scene);
        ui.Columns(1);

        ui.Heading("Quality");
        static const char* const levels[] = { "Low", "Medium", "High" };
        const int level = ui.Choice(levels, 3, static_cast<int>(mSettings.quality));
        if (level >= 0)
            mSettings.quality = static_cast<RenderQuality>(level);

        ui.Heading("Effects");
        ui.Columns(2);
        for (const Effect& effect : kEffects)
            ui.Toggle(effect.label, mSettings.*effect.flag);
        ui.Columns(1);
    }

    // The engine has no model or scene file format; the one thing it loads at run
    // time is a Radiance picture, used here as the daytime sky and its light.
    const char* FileKind() const override { return "Sky (.hdr)"; }
    const char* FileExtension() const override { return "hdr"; }

    bool OpenFile(Scene& scene, const std::string& path) override
    {
        campus::HdrImage image;
#ifndef __EMSCRIPTEN__
        if (mBaking.valid())
            mBaking.wait(); // the bake reads the picture being replaced
#endif
        if (!image.Load(path.c_str()))
        {
            std::printf("Could not read %s as a Radiance .hdr image.\n", path.c_str());
            return false;
        }
        mBaker.day = std::move(image);
        SetHours(scene, mHours, true);
        return true;
    }

    float FlythroughSeconds() const override { return mCampus.FlythroughSeconds(); }
    float MoveSpeed(bool fast) const override { return fast ? 7.0f : 3.0f; }

private:
    void ToggleFlight(Scene& scene)
    {
        mFlying = !mFlying;
        mFlyStart = mLastSeconds;
        mHold = false;
        if (!mFlying)
            if (CameraComponent* cc = scene.reg.cameras.TryGet(mCamera))
                cc->camera.SetPosition(mWalker);
    }

    // Everything that follows the sun. The sky bake is costly, so while the slider
    // is being dragged it is refreshed at a lower rate.
    void SetHours(Scene& scene, float hours, bool now)
    {
        mHours = hours;
        mCampus.SetTimeOfDay(scene, hours);

        const Float3 sun = campus::SunDirection(hours);
        const float elevation = std::asin(sun.y) * 180.0f / kPi;
        CinematicSettings& s = mSettings;
        s.sunDirection[0] = sun.x;
        s.sunDirection[1] = sun.y;
        s.sunDirection[2] = sun.z;
        if (const Light* key = scene.reg.lights.TryGet(mCampus.sunEntity))
        {
            s.keyDirection[0] = -key->direction.x;
            s.keyDirection[1] = -key->direction.y;
            s.keyDirection[2] = -key->direction.z;
            s.keyColor[0] = key->color.x * key->intensity;
            s.keyColor[1] = key->color.y * key->intensity;
            s.keyColor[2] = key->color.z * key->intensity;
        }

        const float day = Smooth(10.0f, 24.0f, elevation);
        const float night = Smooth(2.0f, -9.0f, elevation);
        const float golden = (1.0f - day) * (1.0f - night);
        const float blue = Smooth(1.0f, -4.0f, elevation) * Smooth(-18.0f, -7.0f, elevation);
        const float lamps = Smooth(5.0f, -1.0f, elevation);
        s.starBrightness = Smooth(-7.0f, -16.0f, elevation);
        s.siderealTime = (mHours + 0.5f) * (6.2831853f / 24.0f); // an evening in early autumn
        // The photograph was exposed for the shaded front, a walk about the court is not.
        const float shade = mCampus.hasPool ? 1.0f : 1.38f;
        s.exposure = day * 1.02f * shade + golden * 0.95f + night * (1.55f + 0.20f * blue);
        s.targetLuminance = day * (mCampus.hasPool ? 0.23f : 0.30f) + golden * 0.17f + night * (0.045f + 0.03f * blue);
        s.fogDensity = day * 0.00014f + golden * 0.0022f + night * 0.00012f;
        s.bloomStrength = 0.045f + 0.035f * night;
        s.bloomThreshold = 1.25f;

        s.lampCount = 0;
        for (const campus::LampInfo& lamp : mCampus.lights)
        {
            if (lamp.range > 20.0f || s.lampCount >= CinematicSettings::kMaxLamps || lamps <= 0.0f)
                continue; // the facade floods are washes, not points of glare
            CinematicSettings::Lamp& out = s.lamps[s.lampCount++];
            const float scale = 0.0042f * lamp.intensity * lamps;
            out = { { lamp.position.x, lamp.position.y, lamp.position.z }, 7.0f,
                    { lamp.color.x * scale, lamp.color.y * scale, lamp.color.z * scale }, 0.0f };
        }

        mSkyStale = true;
        if (now)
            Bake();
    }

    // Baking the sky takes tens of milliseconds, so while time is moving it runs on
    // another thread and the new sky is swapped in when ready.
    void Bake()
    {
#ifndef __EMSCRIPTEN__
        if (mBaking.valid())
            mBaking.get();
#endif
        const int next = mShown ^ 1;
        mSky[next].version = mSky[mShown].version;
        mBaker.Bake(mHours, mSky[next]);
        Relight(next);
        Show(next);
        mSkyStale = false;
        mBakedAt = mLastSeconds;
    }

    void StartBake()
    {
#ifdef __EMSCRIPTEN__
        Bake();
#else
        if (mBaking.valid())
            return;
        const int next = mShown ^ 1;
        mSky[next].version = mSky[mShown].version;
        const float hours = mHours;
        mBaking = std::async(std::launch::async, [this, next, hours] {
            mBaker.Bake(hours, mSky[next]);
            Relight(next);
        });
        mSkyStale = false;
        mBakedAt = mLastSeconds;
#endif
    }

    void FinishBake()
    {
#ifndef __EMSCRIPTEN__
        if (mBaking.valid() && mBaking.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            mBaking.get();
            Show(mShown ^ 1);
        }
#endif
    }

    void Show(int which)
    {
        mShown = which;
        mSettings.sky = &mSky[which];
        mSettings.probes = &mProbes[which];
    }

    void Relight(int next)
    {
        if (!mTracer.Ready()) return;
        mProbes[next].version = mProbes[next ^ 1].version;
        mTracer.Relight(mSky[next], mSettings.keyDirection, mSettings.keyColor, mProbes[next]);
    }

    void SetMirrors()
    {
        mSettings.mirrorCount = 0;
        for (const campus::ReflectionPlane* p : { &mCampus.pool, &mCampus.river })
            if (p != &mCampus.pool || mCampus.hasPool)
                mSettings.mirrors[mSettings.mirrorCount++] = { p->point.y, p->boundsMin, p->boundsMax };
    }

    void BuildGrassField()
    {
        const campus::Campus::GrassMap& map = mCampus.grass;
        mGrass.width = map.width;
        mGrass.depth = map.depth;
        mGrass.originX = map.originX;
        mGrass.originZ = map.originZ;
        mGrass.cellSize = map.cellSize;
        mGrass.texels.assign(map.density.size() * 4, 0);
        for (size_t i = 0; i < map.density.size(); ++i)
        {
            mGrass.texels[i * 4] = map.density[i];
            mGrass.texels[i * 4 + 1] = (uint8_t)std::min(map.height[i] / 0.4f * 255.0f + 0.5f, 255.0f);
        }
        ++mGrass.version;
    }

    SceneOptions mOptions;
    render::GrassField mGrass;
    mutable campus::Campus mCampus; // walking state advances inside ConstrainCamera
    mutable Float3 mWalker{};
    mutable Float3 mWish{}; // walking asked for but not yet taken
    campus::SkyBaker mBaker;
    render::SkyProbe mSky[2];
    campus::LightProbes mTracer;
    render::ProbeVolume mProbes[2];
    int mShown = 0;
#ifndef __EMSCRIPTEN__
    std::future<void> mBaking;
#endif
    mutable bool mHold = false;
    bool mPlaying = false;
    CinematicSettings mSettings;
    Entity mCamera = kInvalidEntity;
    double mLastSeconds = 0.0;
    double mFlyStart = 0.0;
    double mBakedAt = 0.0;
    float mHours = 15.8f;
    int mPreset = 0;
    bool mSkyStale = false;
    bool mFlying = false;
};

} // namespace

std::unique_ptr<DemoScene> CreateCampusScene(const SceneOptions& options)
{
    return std::make_unique<CampusScene>(options);
}

} // namespace king::demo
