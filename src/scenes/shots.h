// Named scenes and camera set-ups, the same list for the panel, the number keys and
// the command line. All campus shots share one loaded world, so switching is instant.
#pragma once

#include <cstddef>

namespace king::demo
{

struct Shot
{
    const char* name;  // for --scene
    const char* label; // on screen
    const char* world; // which DemoScene it lives in
    float hour;        // time of day; negative keeps the current one
    bool place;        // put the camera at x, y, z
    float x, y, z;
    float yaw, pitch;  // degrees; positive pitch looks down
    bool fly;
    const char* description;
};

inline constexpr Shot kShots[] = {
    { "campus", "Campus day", "campus", 15.8f, true, 0.0f, 1.7f, -18.45f, 0.0f, -3.5f, false, "the court on a bright afternoon, from the pool" },
    { "golden", "Golden hour", "campus", 17.5f, true, 0.0f, 1.7f, -18.45f, 0.0f, -3.5f, false, "low warm sun on the south facade" },
    { "blue", "Blue hour", "campus", 18.85f, true, 0.0f, 1.7f, -18.45f, 0.0f, -3.5f, false, "just after sunset" },
    { "night", "Night", "campus", 21.5f, true, 0.0f, 1.7f, -18.45f, 0.0f, -3.5f, false, "lamps, lit windows and their reflections" },
    { "portico", "Portico", "campus", 16.4f, true, 9.0f, 1.9f, 22.0f, -10.0f, -14.0f, false, "close on the columns, inscription and dome" },
    { "river", "River", "campus", 17.6f, true, 14.0f, 7.0f, -235.0f, -4.0f, -2.0f, false, "across the water toward the dome" },
    { "aerial", "Aerial", "campus", 16.2f, true, 95.0f, 72.0f, -105.0f, -30.0f, 24.0f, false, "the whole court from above" },
    { "court", "Courtyard", "campus", 16.8f, true, -16.0f, 1.7f, -8.0f, 24.0f, -7.0f, false, "under the trees beside the west wing" },
    { "flythrough", "Fly-through", "campus", -1.0f, false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, true, "the recorded camera path" },
    { "spheres", "Spheres", "spheres", -1.0f, false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, "the engine's original lighting test" },
};
inline constexpr int kShotCount = (int)(sizeof(kShots) / sizeof(kShots[0]));

} // namespace king::demo
