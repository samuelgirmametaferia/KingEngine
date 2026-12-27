// Plugs the campus into the demo app (see src/scenes/scene.h).
// Keys: N advances the time of day by an hour, M cycles afternoon / golden hour / dusk /
// night, F toggles the fly-through. Walking handles steps and collision itself.
#include "../scenes/scene.h"
#include "campus.h"

#include <cmath>
#include <cstdlib>

namespace king::demo
{
namespace
{

class CampusScene final : public DemoScene
{
public:
    void Build(Scene& scene, float aspect) override
    {
        // The campus materials live in their own shader, which the renderer only
        // loads for materials when custom shaders are allowed.
#if defined(_WIN32)
        _putenv_s("KING_ALLOW_CUSTOM_SHADERS", "1");
        const campus::Quality quality = campus::Quality::High;
#elif defined(__EMSCRIPTEN__)
        setenv("KING_ALLOW_CUSTOM_SHADERS", "1", 1);
        const campus::Quality quality = campus::Quality::Low;
#else
        setenv("KING_ALLOW_CUSTOM_SHADERS", "1", 1);
        const campus::Quality quality = campus::Quality::High;
#endif
        mCampus.Build(scene, quality);
        // KING_CAMPUS_HOUR=21.5 and KING_CAMPUS_FLY=1 make captures reproducible.
        if (const char* hour = std::getenv("KING_CAMPUS_HOUR"))
        {
            mHours = static_cast<float>(std::atof(hour));
            mCampus.SetTimeOfDay(scene, mHours);
        }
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
        CameraComponent* cc = scene.reg.cameras.TryGet(mCamera);
        Transform* t = scene.reg.transforms.TryGet(mCamera);
        if (!cc || !t)
            return;

        if (mFlying)
        {
            const float length = mCampus.FlythroughSeconds();
            const campus::CameraKey k = mCampus.SampleCamera(std::fmod(static_cast<float>(seconds - mFlyStart), length));
            const float dx = k.target.x - k.position.x, dy = k.target.y - k.position.y, dz = k.target.z - k.position.z;
            const float yaw = std::atan2(dx, dz), pitch = -std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f), cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
            cc->camera.SetOrientation({ cy * sp, sy * cp, -sy * sp, cy * cp });
            cc->camera.SetPosition(k.position);
            t->position = k.position;
        }
        else
        {
            // Settle onto steps and ground even while standing still.
            Float3 eye = cc->camera.Position();
            mCampus.Move(eye, { 0.0f, 0.0f, 0.0f }, dt);
            cc->camera.SetPosition(eye);
            t->position = eye;
            mWalker = eye;
        }
    }

    void ConstrainCamera(Float3& next) const override
    {
        if (mFlying)
        {
            next = mWalker;
            return;
        }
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
        settings.bloomThreshold = 1.6f;
        settings.bloomIntensity = 0.55f;
    }

    void OnKeyPressed(Scene& scene, uint32_t key) override
    {
        if (key == 'N')
        {
            mHours = std::fmod(mHours + 1.0f, 24.0f);
            mCampus.SetTimeOfDay(scene, mHours);
        }
        else if (key == 'M')
        {
            static const float presets[] = { 14.8f, 16.4f, 18.3f, 21.5f };
            mPreset = (mPreset + 1) % 4;
            mHours = presets[mPreset];
            mCampus.SetTimeOfDay(scene, mHours);
        }
        else if (key == 'F')
        {
            mFlying = !mFlying;
            mFlyStart = mLastSeconds;
        }
    }

    float MoveSpeed(bool fast) const override { return fast ? 7.0f : 3.0f; }

private:
    mutable campus::Campus mCampus; // walking state advances inside ConstrainCamera
    mutable Float3 mWalker{};
    Entity mCamera = kInvalidEntity;
    double mLastSeconds = 0.0;
    double mFlyStart = 0.0;
    float mHours = 15.8f;
    int mPreset = 0;
    bool mFlying = false;
};

} // namespace

std::unique_ptr<DemoScene> CreateCampusScene(const SceneOptions&)
{
    return std::make_unique<CampusScene>();
}

} // namespace king::demo
