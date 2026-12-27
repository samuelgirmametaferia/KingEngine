#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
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

// Pixels per point of the window, for turning mouse positions into pixels.
float PixelDensity(HWND window);

// Asks for a file without blocking; TakeChosenFile returns it once picked.
void ShowOpenFile(HWND window, const char* description, const char* extension);
bool TakeChosenFile(std::string& path);

} // namespace king::platform
