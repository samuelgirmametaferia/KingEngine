#include <windows.h>

#include "surface.h"

#include <chrono>
#include <string>
#include <thread>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace
{

std::string Utf8(const wchar_t* text, int length = -1)
{
    std::string out;
    for (int i = 0; length < 0 ? text[i] != 0 : i < length; ++i)
    {
        const uint32_t c = static_cast<uint32_t>(text[i]);
        if (c < 0x80)
        {
            out += static_cast<char>(c);
        }
        else if (c < 0x800)
        {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
        else if (c < 0x10000)
        {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
        else
        {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

// wchar_t is 32 bits here, so one wide character per code point.
std::wstring Wide(const char* text, size_t length)
{
    std::wstring out;
    for (size_t i = 0; i < length;)
    {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        uint32_t c = extra ? lead & (0x3F >> extra) : lead;
        for (int k = 1; k <= extra && i + k < length; ++k)
            c = (c << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        out += static_cast<wchar_t>(c);
        i += extra + 1;
    }
    return out;
}

// Win32 convention: the copied length, or the size needed including the terminator.
DWORD Copy(const std::wstring& value, LPWSTR buffer, DWORD size)
{
    if (value.size() + 1 > size)
        return static_cast<DWORD>(value.size() + 1);
    std::wmemcpy(buffer, value.c_str(), value.size() + 1);
    return static_cast<DWORD>(value.size());
}

} // namespace

BOOL QueryPerformanceCounter(LARGE_INTEGER* out)
{
    out->QuadPart = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER* out)
{
    out->QuadPart = 1000000000;
    return TRUE;
}

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buffer, DWORD size)
{
    const char* value = std::getenv(Utf8(name).c_str());
    return value ? Copy(Wide(value, std::strlen(value)), buffer, size) : 0;
}

DWORD GetModuleFileNameW(HMODULE, LPWSTR buffer, DWORD size)
{
    char path[MAX_PATH * 4] = "./king";
#ifdef __APPLE__
    uint32_t capacity = sizeof(path);
    if (_NSGetExecutablePath(path, &capacity) != 0)
        return 0;
#endif
    return Copy(Wide(path, std::strlen(path)), buffer, size);
}

int MultiByteToWideChar(UINT, DWORD, LPCSTR src, int srcLen, LPWSTR dst, int dstLen)
{
    const std::wstring out = Wide(src, srcLen < 0 ? std::strlen(src) + 1 : static_cast<size_t>(srcLen));
    if (dstLen == 0)
        return static_cast<int>(out.size());
    if (out.size() > static_cast<size_t>(dstLen))
        return 0;
    std::wmemcpy(dst, out.data(), out.size());
    return static_cast<int>(out.size());
}

int WideCharToMultiByte(UINT, DWORD, LPCWSTR src, int srcLen, LPSTR dst, int dstLen, LPCSTR, BOOL*)
{
    std::string out = Utf8(src, srcLen);
    if (srcLen < 0)
        out += '\0';
    if (dstLen == 0)
        return static_cast<int>(out.size());
    if (out.size() > static_cast<size_t>(dstLen))
        return 0;
    std::memcpy(dst, out.data(), out.size());
    return static_cast<int>(out.size());
}

// There is no debugger channel; everything logged this way is also printed.
void OutputDebugStringA(LPCSTR) {}
void OutputDebugStringW(LPCWSTR) {}

void Sleep(DWORD milliseconds)
{
#ifndef __EMSCRIPTEN__
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
#else
    (void)milliseconds;
#endif
}

BOOL GetClientRect(HWND window, RECT* out)
{
    int width = 0, height = 0;
    king::platform::DrawableSize(window, &width, &height);
    *out = { 0, 0, width, height };
    return TRUE;
}

int _wfopen_s(FILE** out, LPCWSTR path, LPCWSTR mode)
{
    *out = std::fopen(Utf8(path).c_str(), Utf8(mode).c_str());
    return *out ? 0 : errno;
}
