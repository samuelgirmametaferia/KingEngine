#pragma once

#include "../king/math/types.h"
#include "../scenes/shots.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace king::demo
{

struct AppOptions
{
    std::string scene = "spheres"; // a shot name from scenes/shots.h
    uint32_t width = 0; // 0: follow the window
    uint32_t height = 0;
    std::string screenshot; // write a PNG after `frames` frames, then exit
    std::string record;     // folder for numbered frames at a fixed 60 fps step
    std::string open;       // a file for the scene to open
    std::string quality;    // low, medium, high
    std::string off;        // effects to start switched off
    uint32_t frames = 0;    // 0: the default for the mode
    uint32_t bench = 0;     // time this many frames without v-sync, then exit
    bool ui = false;        // include the panel in captures
    bool done = false;      // the request was only for information
    bool hasCamera = false;
    Float3 cameraPosition{};
    float cameraYaw = 0.0f; // radians
    float cameraPitch = 0.0f; // radians, positive looks down
    bool drift = false;       // recording: move the --camera steadily each frame
    std::string path;         // recording: one line per frame, x y z yaw pitch fov hour
    float driftX = 0.0f, driftZ = 0.0f, driftYaw = 0.0f; // metres and radians
};

inline void PrintScenes()
{
    std::printf("scenes (--scene NAME, or the number keys and buttons while running):\n");
    for (int i = 0; i < kShotCount; ++i)
        std::printf("  %d  %-11s %s\n", (i + 1) % 10, kShots[i].name, kShots[i].description);
}

inline void PrintHelp()
{
    std::printf("usage: King [options]\n\n"
                "  --scene NAME          start in a scene (see below)\n"
                "  --list-scenes         print the scenes and exit\n"
                "  --size WxH            render size\n"
                "  --quality LEVEL       low, medium or high\n"
                "  --off LIST            start with effects off: reflections,ssao,volumetrics,ibl,\n"
                "                        bounce,textures,bloom,exposure,taa,grass,flare\n"
                "  --camera x,y,z,yaw,pitch   degrees, positive pitch looks down\n"
                "  --open FILE           open a file in the scene (campus: a .hdr sky)\n"
                "  --screenshot FILE     write one PNG and exit\n"
                "  --record DIR          write the fly-through as numbered PNGs at 60 fps\n"
                "  --drift x,z,yaw       with --record and --camera: move this far per frame\n"
                "  --path FILE           with --record: one line per frame, x y z yaw pitch fov hour\n"
                "  --frames N            frames before the screenshot, or to record\n"
                "  --ui                  include the panel in captures\n"
                "  --bench N             time N frames without v-sync and exit\n"
                "  --help                this text\n\n"
                "keys: WASD move, click to look (Esc releases), arrows turn, Shift faster,\n"
                "      1-9 and 0 scenes, F fly-through, N next hour, Z quality, H hide panel\n\n"
                "environment: KING_CAMPUS_HOUR=21.5 sets the time of day, KING_VSYNC=1\n\n");
    PrintScenes();
}

inline bool ParseOptions(const std::vector<std::string>& args, AppOptions& out)
{
    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string& name = args[i];
        const char* value = i + 1 < args.size() ? args[i + 1].c_str() : nullptr;
        if (name == "--help" || name == "-h" || name == "--list-scenes")
        {
            name == "--list-scenes" ? PrintScenes() : PrintHelp();
            out.done = true;
            return true;
        }
        if (name == "--ui")
        {
            out.ui = true;
            continue;
        }
        if (value && name == "--scene")
            out.scene = value;
        else if (value && name == "--size" && std::sscanf(value, "%ux%u", &out.width, &out.height) == 2)
            ;
        else if (value && name == "--screenshot")
            out.screenshot = value;
        else if (value && name == "--record")
            out.record = value;
        else if (value && name == "--path")
            out.path = value;
        else if (value && name == "--open")
            out.open = value;
        else if (value && name == "--quality")
            out.quality = value;
        else if (value && name == "--off")
            out.off = value;
        else if (value && name == "--frames")
            out.frames = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        else if (value && name == "--bench")
            out.bench = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        else if (value && name == "--drift")
        {
            float x, z, yaw;
            if (std::sscanf(value, "%f,%f,%f", &x, &z, &yaw) != 3)
            {
                std::printf("--drift wants x,z,yaw\n");
                return false;
            }
            out.drift = true;
            out.driftX = x;
            out.driftZ = z;
            out.driftYaw = yaw * (3.14159265f / 180.0f);
        }
        else if (value && name == "--camera")
        {
            float x, y, z, yaw, pitch;
            if (std::sscanf(value, "%f,%f,%f,%f,%f", &x, &y, &z, &yaw, &pitch) != 5)
            {
                std::printf("--camera wants x,y,z,yaw,pitch\n");
                return false;
            }
            const float toRadians = 3.14159265f / 180.0f;
            out.hasCamera = true;
            out.cameraPosition = { x, y, z };
            out.cameraYaw = yaw * toRadians;
            out.cameraPitch = pitch * toRadians;
        }
        else
        {
            std::printf("unknown or incomplete option '%s'; see --help\n", name.c_str());
            return false;
        }
        ++i;
    }
    return true;
}

} // namespace king::demo
