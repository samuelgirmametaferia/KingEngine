#pragma once

#include "scene.h"

namespace king::demo
{

// A living room with baked soft light, a polished table and a television that shows
// one of the pictures in assets/room.
class RoomScene final : public DemoScene
{
public:
    explicit RoomScene(std::string picture) : mPicture(std::move(picture)) {}
    void Build(Scene& scene, float aspect) override;
    void Configure(RenderSettings& settings) const override;
    float MoveSpeed(bool fast) const override { return fast ? 3.0f : 1.0f; }

private:
    std::string mPicture;
};

} // namespace king::demo
