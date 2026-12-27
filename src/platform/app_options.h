#pragma once

#include "../king/math/types.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace king::demo
{

struct AppOptions
{
    std::string scene = "spheres";
    uint32_t width = 0; // 0: follow the window
    uint32_t height = 0;
    std::string screenshot; // write a PNG after `frames` frames, then exit
    uint32_t frames = 60;
    uint32_t bench = 0; // time this many frames without v-sync, then exit
    bool hasCamera = false;
    Float3 cameraPosition{};
    float cameraYaw = 0.0f; // radians
    float cameraPitch = 0.0f; // radians, positive looks down
};

inline bool ParseOptions(const std::vector<std::string>& args, AppOptions& out)
{
    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string& name = args[i];
        const char* value = i + 1 < args.size() ? args[i + 1].c_str() : nullptr;
        if (value && name == "--scene")
            out.scene = value;
        else if (value && name == "--size" && std::sscanf(value, "%ux%u", &out.width, &out.height) == 2)
            ;
        else if (value && name == "--screenshot")
            out.screenshot = value;
        else if (value && name == "--frames")
            out.frames = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        else if (value && name == "--bench")
            out.bench = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        else if (value && name == "--camera")
        {
            float x, y, z, yaw, pitch;
            if (std::sscanf(value, "%f,%f,%f,%f,%f", &x, &y, &z, &yaw, &pitch) != 5)
                return false;
            const float toRadians = 3.14159265f / 180.0f;
            out.hasCamera = true;
            out.cameraPosition = { x, y, z };
            out.cameraYaw = yaw * toRadians;
            out.cameraPitch = pitch * toRadians;
        }
        else
        {
            std::printf("usage: King [--scene spheres|campus] [--size WxH] [--camera x,y,z,yaw,pitch]\n"
                        "            [--screenshot out.png [--frames N]] [--bench N]\n");
            return false;
        }
        ++i;
    }
    return true;
}

} // namespace king::demo
