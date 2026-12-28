// Picture files off Windows, using what the platform already has.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace king::platform
{

// Top-down RGBA8. ImageIO on macOS; on the web, files preloaded with Emscripten's
// image plugin, which leaves decoding to the browser.
bool DecodeImage(const std::string& path, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height);

// Writes a PNG, compressed where the platform offers it.
bool SavePng(const std::string& path, const uint8_t* rgba, int width, int height);

} // namespace king::platform
