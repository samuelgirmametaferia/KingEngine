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
    float fov = 60.0f;                   // upright field of view, degrees
    float shiftX = 0.0f, shiftY = 0.0f;  // see PerspectiveParams
    bool real = false;                   // the court without its pool, under the real sun
};

inline constexpr Shot kShots[] = {
    { "campus", "Campus day", "campus", 15.8f, true, 0.0f, 1.7f, -18.9f, 0.0f, -3.5f, false, "afternoon, from the pool" },
    { "golden", "Golden hour", "campus", 17.5f, true, 0.0f, 1.7f, -18.9f, 0.0f, -3.5f, false, "sunset light" },
    { "blue", "Blue hour", "campus", 18.85f, true, 0.0f, 1.7f, -18.9f, 0.0f, -3.5f, false, "after sunset" },
    { "night", "Night", "campus", 21.5f, true, 0.0f, 1.7f, -18.9f, 0.0f, -3.5f, false, "night" },
    { "portico", "Portico", "campus", 16.4f, true, 9.0f, 1.9f, 22.0f, -10.0f, -14.0f, false, "columns and dome" },
    { "river", "River", "campus", 17.6f, true, 14.0f, 7.0f, -235.0f, -4.0f, -2.0f, false, "view from the river" },
    { "aerial", "Aerial", "campus", 16.2f, true, 95.0f, 72.0f, -105.0f, -30.0f, 24.0f, false, "view from above" },
    { "court", "Courtyard", "campus", 16.8f, true, -16.0f, 1.7f, -8.0f, 24.0f, -7.0f, false, "west side of the court" },
    { "photo", "Killian Court", "campus", 16.03f, true, 1.4f, 1.5f, -80.0f, 0.0f, 0.0f, false, "matched to a photograph of the real court", 26.8f, 0.025f, -0.6416f, true },
    { "flythrough", "Fly-through", "campus", -1.0f, false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, true, "camera path" },
    { "room-mit", "Room", "room-mit", -1.0f, true, 1.0154f, 0.0506f, -2.6216f, -31.45f, 6.572f, false, "living room, MIT on the television", 36.761f },
    { "room-bye", "Room, BYE", "room-bye", -1.0f, true, 0.8327f, 0.8823f, -3.474f, -29.097f, 8.48f, false, "living room, BYE on the television", 38.111f },
    { "spheres", "Spheres", "spheres", -1.0f, false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, "sphere lighting test" },
};
inline constexpr int kShotCount = (int)(sizeof(kShots) / sizeof(kShots[0]));

} // namespace king::demo
