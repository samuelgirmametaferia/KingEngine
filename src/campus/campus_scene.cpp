// Plugs the campus into the demo app (see src/scenes/scene.h).
// Keys: N advances the time of day by an hour, M cycles afternoon / golden hour / blue
// hour / night, F toggles the fly-through, Z cycles quality and 1-9 switch effects.
// Walking handles steps and collision itself.
#include "../scenes/scene.h"
#include "../king/ui/overlay.h"
#include "campus.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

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
    { "reflections", "1  Planar reflections", &CinematicSettings::reflections },
    { "ssao", "2  Ambient occlusion", &CinematicSettings::ambientOcclusion },
    { "volumetrics", "3  Volumetric light", &CinematicSettings::volumetrics },
    { "ibl", "4  Image based light", &CinematicSettings::imageBasedLight },
    { "bounce", "5  Ground bounce", &CinematicSettings::groundBounce },
    { "textures", "6  Detail textures", &CinematicSettings::detailTextures },
    { "bloom", "7  Bloom", &CinematicSettings::bloom },
    { "exposure", "8  Auto exposure", &CinematicSettings::autoExposure },
    { "taa", "9  Temporal AA", &CinematicSettings::antiAliasing },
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
        mCampus.textureDirectory = assets;
        mCampus.Build(scene, mSettings.quality == RenderQuality::Low ? campus::Quality::Low : campus::Quality::High);
        mBaker.day.Load((assets + "/day.hdr").c_str());
        mBaker.dusk.Load((assets + "/dusk.hdr").c_str());
        mSettings.sky = &mSky;

        const campus::ReflectionPlane* planes[2] = { &mCampus.pool, &mCampus.river };
        for (int i = 0; i < 2; ++i)
            mSettings.mirrors[i] = { planes[i]->point.y, planes[i]->boundsMin, planes[i]->boundsMax };
        mSettings.mirrorCount = 2;
        mSettings.mirrorSkipIds = (1u << 11) | (1u << 5); // water and grass blades
        
        // KING_CAMPUS_HOUR=21.5 makes captures reproducible.
        if (const char* hour = std::getenv("KING_CAMPUS_HOUR"))
            mHours = static_cast<float>(std::atof(hour));
        SetHours(scene, mHours, true);
        mFlying = mOptions.fly || std::getenv("KING_CAMPUS_FLY") != nullptr;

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
        if (mSkyStale && seconds - mBakedAt > 0.12)
            Bake();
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
        else if (!mOptions.fixedCamera)
        {
            // Settle onto steps and ground even while standing still.
            Float3 eye = cc->camera.Position();
            mCampus.Move(eye, { 0.0f, 0.0f, 0.0f }, dt);
            cc->camera.SetPosition(eye);
            t->position = eye;
            mWalker = eye;
        }
        else
            mWalker = cc->camera.Position();
    }

    void ConstrainCamera(Float3& next) const override
    {
        if (mFlying)
        {
            next = mWalker;
            return;
        }
        mOptions.fixedCamera = false;
        // The app proposes a free-fly position; walk toward it with collision.
        Float3 eye = mWalker;
        const float dt = 1.0f / 60.0f;
        mCampus.Move(eye, { (next.x - eye.x) / dt, 0.0f, (next.z - eye.z) / dt }, dt);
        next = eye;
        mWalker = eye;
    }

    void Configure(RenderSettings& settings) const override
    {
        settings.shadowMaxDistance = 240.0f;
        settings.shadowMapSize = mSettings.quality == RenderQuality::Low ? 1024u : mSettings.quality == RenderQuality::Medium ? 2048u : 3072u;
        settings.cinematic = &mSettings;
    }

    void OnKeyPressed(Scene& scene, uint32_t key) override
    {
        if (key == 'N')
            SetHours(scene, std::fmod(mHours + 1.0f, 24.0f), true);
        else if (key == 'M')
        {
            static const float presets[] = { 15.8f, 17.5f, 18.85f, 21.5f };
            mPreset = (mPreset + 1) % 4;
            SetHours(scene, presets[mPreset], true);
        }
        else if (key == 'F')
            ToggleFlight(scene);
        else if (key == 'Z')
            mSettings.quality = static_cast<RenderQuality>((static_cast<uint32_t>(mSettings.quality) + 1u) % 3u);
        else if (key >= '1' && key <= '9')
        {
            bool& flag = mSettings.*kEffects[key - '1'].flag;
            flag = !flag;
        }
    }

    void BuildUi(Scene& scene, ui::Overlay& ui) override
    {
        const int minutes = static_cast<int>(std::lround(mHours * 60.0f));
        char label[32];
        std::snprintf(label, sizeof(label), "Time of day  %02d:%02d", minutes / 60 % 24, minutes % 60);
        float hours = mHours;
        if (ui.Slider(label, hours, 5.5f, 23.0f))
            SetHours(scene, hours, false);
        static const char* const names[] = { "Day", "Golden", "Blue", "Night" };
        static const float presets[] = { 15.8f, 17.5f, 18.85f, 21.5f };
        const int preset = ui.Choice(names, 4, -1);
        if (preset >= 0)
            SetHours(scene, presets[preset], true);

        ui.Heading("Quality  (Z)");
        static const char* const levels[] = { "Low", "Medium", "High" };
        const int level = ui.Choice(levels, 3, static_cast<int>(mSettings.quality));
        if (level >= 0)
            mSettings.quality = static_cast<RenderQuality>(level);

        ui.Heading("Effects");
        for (const Effect& effect : kEffects)
            ui.Toggle(effect.label, mSettings.*effect.flag);
        if (ui.Button(mFlying ? "Stop fly-through  (F)" : "Fly-through  (F)"))
            ToggleFlight(scene);
    }

    // The engine has no model or scene file format; the one thing it loads at run
    // time is a Radiance picture, used here as the daytime sky and its light.
    const char* FileKind() const override { return "Radiance sky (.hdr)"; }
    const char* FileExtension() const override { return "hdr"; }

    bool OpenFile(Scene& scene, const std::string& path) override
    {
        campus::HdrImage image;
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
        s.exposure = day * 0.88f + golden * 0.95f + night * (1.55f + 0.20f * blue);
        s.targetLuminance = day * 0.22f + golden * 0.17f + night * (0.045f + 0.03f * blue);
        s.fogDensity = day * 0.00045f + golden * 0.0019f + night * 0.00008f;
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

    void Bake()
    {
        mBaker.Bake(mHours, mSky);
        mSkyStale = false;
        mBakedAt = mLastSeconds;
    }

    mutable SceneOptions mOptions;
    mutable campus::Campus mCampus; // walking state advances inside ConstrainCamera
    mutable Float3 mWalker{};
    campus::SkyBaker mBaker;
    render::SkyProbe mSky;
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
