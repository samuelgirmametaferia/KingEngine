#pragma once

// A scene owns its content and per-scene look; the app owns the window, input,
// camera controls and the render loop. This is the only seam between them.
//
// To add a scene, derive from DemoScene and list it in scene_registry.cpp.

#include "../king/ecs/components.h"
#include "../king/ecs/scene.h"
#include "../king/render/d3d11/render_system_d3d11.h"

#include <cstdint>
#include <memory>
#include <string>

namespace king::ui
{
class Overlay;
}

namespace king::demo
{

struct SceneOptions
{
    bool stressTest = false;
    uint32_t sphereCount = 260;
    bool animate = true;

    // From the command line.
    std::string quality;    // low, medium or high; empty picks the platform default
    std::string off;        // comma separated effect names to start switched off
};

class DemoScene
{
public:
    using RenderSettings = render::d3d11::RenderSystemD3D11::RenderSettings;

    virtual ~DemoScene() = default;

    // Creates the primary camera, lights and geometry. Mesh indices are 16-bit.
    virtual void Build(Scene& scene, float aspect) = 0;

    virtual void Update(Scene&, double /*seconds*/) {}

    // Called every frame on top of the app's defaults (shadows, post hotkeys).
    virtual void Configure(RenderSettings&) const {}

    // Once per key press, for scene-specific hotkeys.
    virtual void OnKeyPressed(Scene&, uint32_t /*virtualKey*/) {}

    // Applied after camera movement, e.g. to keep a walker on the ground.
    virtual void ConstrainCamera(Float3&) const {}

    virtual float MoveSpeed(bool fast) const { return fast ? 10.0f : 4.0f; }

    // Switches to a shot's time of day and camera behaviour. The app has already
    // moved the camera if the shot places it; `hold` keeps it where it was put.
    virtual void ApplyShot(Scene&, float /*hour*/, bool /*fly*/, bool /*hold*/, bool /*real*/) {}

    // Adds this scene's controls to the overlay.
    virtual void BuildUi(Scene&, ui::Overlay&) {}

    // Files the scene can open at run time: a description such as "Radiance sky" and
    // extension ("hdr"). Null when there are none.
    virtual const char* FileKind() const { return nullptr; }
    virtual const char* FileExtension() const { return nullptr; }
    virtual bool OpenFile(Scene&, const std::string& /*path*/) { return false; }

    // Length of the fly-through in seconds, zero when the scene has none.
    virtual float FlythroughSeconds() const { return 0.0f; }
};

// Returns null when the name is unknown or the scene is not part of this build.
std::unique_ptr<DemoScene> CreateScene(const std::string& name, const SceneOptions& options);

// Implemented in src/campus/campus_scene.cpp, which is compiled when present.
std::unique_ptr<DemoScene> CreateCampusScene(const SceneOptions& options);

} // namespace king::demo
