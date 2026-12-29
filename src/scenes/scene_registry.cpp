#include "room_scene.h"
#include "spheres_scene.h"

namespace king::demo
{

std::unique_ptr<DemoScene> CreateScene(const std::string& name, const SceneOptions& options)
{
    if (name == "spheres")
        return std::make_unique<SpheresScene>(options);
    if (name == "room-mit" || name == "room-bye")
        return std::make_unique<RoomScene>(name.substr(5));
#ifdef KING_HAS_CAMPUS
    if (name == "campus")
        return CreateCampusScene(options);
#endif
    return nullptr;
}

} // namespace king::demo
