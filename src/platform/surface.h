#pragma once

#include <windows.h>

#include <cstdint>
#include <vector>

// What the graphics layer and the portable app need from a window backend,
// beyond the king::Window class itself.
namespace king::platform
{

bool CreateGLContext(HWND window);
void SwapGLBuffers(HWND window, unsigned syncInterval);
void DrawableSize(HWND window, int* width, int* height);

// Top-down RGBA8 copy of the back buffer as it will be shown.
bool ReadBackBuffer(std::vector<uint8_t>& rgba, int& width, int& height);

} // namespace king::platform
