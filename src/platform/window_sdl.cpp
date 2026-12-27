// king::Window on SDL3 (macOS).

#include "../king_window.h"
#include "surface.h"

#include <SDL3/SDL.h>

#include <cstdio>
#include <deque>
#include <mutex>
#include <string>

namespace king
{
namespace
{

SDL_Window* Native(HWND window) { return reinterpret_cast<SDL_Window*>(window); }

// The window is a singleton in practice; this keeps SDL types out of the header.
struct State
{
    SDL_GLContext context = nullptr;
    bool captured = false;
    float lookX = 0.0f; // virtual cursor while the mouse is captured
    float lookY = 0.0f;
    unsigned swapInterval = ~0u;
} gState;

uint32_t VirtualKey(SDL_Scancode code)
{
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z)
        return 'A' + (code - SDL_SCANCODE_A);
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9)
        return '1' + (code - SDL_SCANCODE_1);
    switch (code)
    {
    case SDL_SCANCODE_0: return '0';
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return VK_SHIFT;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return VK_CONTROL;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return VK_MENU;
    case SDL_SCANCODE_ESCAPE: return VK_ESCAPE;
    case SDL_SCANCODE_SPACE: return VK_SPACE;
    case SDL_SCANCODE_RETURN: return VK_RETURN;
    case SDL_SCANCODE_TAB: return VK_TAB;
    case SDL_SCANCODE_BACKSPACE: return VK_BACK;
    case SDL_SCANCODE_LEFT: return VK_LEFT;
    case SDL_SCANCODE_RIGHT: return VK_RIGHT;
    case SDL_SCANCODE_UP: return VK_UP;
    case SDL_SCANCODE_DOWN: return VK_DOWN;
    case SDL_SCANCODE_MINUS: return VK_OEM_MINUS;
    case SDL_SCANCODE_EQUALS: return VK_OEM_PLUS;
    case SDL_SCANCODE_BACKSLASH: return VK_OEM_5;
    case SDL_SCANCODE_LEFTBRACKET: return VK_OEM_4;
    case SDL_SCANCODE_RIGHTBRACKET: return VK_OEM_6;
    case SDL_SCANCODE_SEMICOLON: return VK_OEM_1;
    case SDL_SCANCODE_APOSTROPHE: return VK_OEM_7;
    case SDL_SCANCODE_COMMA: return VK_OEM_COMMA;
    case SDL_SCANCODE_PERIOD: return VK_OEM_PERIOD;
    default: return 0;
    }
}

} // namespace

Window::~Window()
{
    if (gState.context)
    {
        SDL_GL_DestroyContext(gState.context);
        gState.context = nullptr;
    }
    if (mHwnd)
    {
        SDL_DestroyWindow(Native(mHwnd));
        mHwnd = nullptr;
        SDL_Quit();
    }
}

bool Window::Create(HINSTANCE, const Desc& desc)
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // All depth testing happens in offscreen targets.
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (desc.resizable)
        flags |= SDL_WINDOW_RESIZABLE;

    std::string title;
    for (wchar_t c : desc.title)
        title += static_cast<char>(c);

    SDL_Window* window = SDL_CreateWindow(title.c_str(), static_cast<int>(desc.width), static_cast<int>(desc.height), flags);
    if (!window)
    {
        std::printf("SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }
    mHwnd = reinterpret_cast<HWND>(window);
    UpdateClientSize();
    return true;
}

void Window::Show(int)
{
    SDL_ShowWindow(Native(mHwnd));
    SDL_RaiseWindow(Native(mHwnd));
}

void Window::UpdateClientSize()
{
    int width = 0, height = 0;
    platform::DrawableSize(mHwnd, &width, &height);
    mClientWidth = static_cast<uint32_t>(width);
    mClientHeight = static_cast<uint32_t>(height);
}

void Window::PushEvent(const Event& e)
{
    mEventQueue.push_back(e);
}

void Window::SetMouseCaptured(bool captured)
{
    if (captured == gState.captured)
        return;
    gState.captured = captured;
    SDL_SetWindowRelativeMouseMode(Native(mHwnd), captured);
}

bool Window::MouseCaptured() const
{
    return gState.captured;
}

bool Window::PumpMessages()
{
    if (mShouldQuit || !mHwnd)
        return false;

    SDL_Event in;
    while (SDL_PollEvent(&in))
    {
        Event e{};
        switch (in.type)
        {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            e.type = EventType::CloseRequested;
            PushEvent(e);
            mShouldQuit = true;
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            UpdateClientSize();
            e.type = EventType::Resize;
            e.width = mClientWidth;
            e.height = mClientHeight;
            PushEvent(e);
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            e.type = EventType::FocusGained;
            PushEvent(e);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            SetMouseCaptured(false);
            e.type = EventType::FocusLost;
            PushEvent(e);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            e.type = in.type == SDL_EVENT_KEY_DOWN ? EventType::KeyDown : EventType::KeyUp;
            e.key = VirtualKey(in.key.scancode);
            e.repeat = in.key.repeat;
            if (e.key == VK_ESCAPE)
                SetMouseCaptured(false);
            if (e.key)
                PushEvent(e);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            gState.lookX += in.motion.xrel;
            gState.lookY += in.motion.yrel;
            e.type = EventType::MouseMove;
            e.mouseX = static_cast<int32_t>(gState.captured ? gState.lookX : in.motion.x);
            e.mouseY = static_cast<int32_t>(gState.captured ? gState.lookY : in.motion.y);
            PushEvent(e);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            e.type = in.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? EventType::MouseButtonDown : EventType::MouseButtonUp;
            e.button = in.button.button == SDL_BUTTON_RIGHT ? MouseButton::Right
                       : in.button.button == SDL_BUTTON_MIDDLE ? MouseButton::Middle
                                                               : MouseButton::Left;
            e.mouseX = static_cast<int32_t>(in.button.x);
            e.mouseY = static_cast<int32_t>(in.button.y);
            PushEvent(e);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            e.type = EventType::MouseWheel;
            e.wheelDelta = static_cast<int32_t>(in.wheel.y * 120.0f);
            PushEvent(e);
            break;
        default:
            break;
        }
    }
    return !mShouldQuit;
}

bool Window::PollEvent(Event& outEvent)
{
    if (mEventQueue.empty())
        return false;
    outEvent = mEventQueue.front();
    mEventQueue.erase(mEventQueue.begin());
    return true;
}

void Window::RequestQuit(int)
{
    mShouldQuit = true;
}

void Window::SetTitle(std::wstring_view title)
{
    std::string narrow;
    for (wchar_t c : title)
        narrow += static_cast<char>(c);
    SDL_SetWindowTitle(Native(mHwnd), narrow.c_str());
}

void Window::SetIcon(HICON, HICON) {}

namespace platform
{

bool CreateGLContext(HWND window)
{
    if (!gState.context)
        gState.context = SDL_GL_CreateContext(Native(window));
    if (!gState.context)
    {
        std::printf("SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return false;
    }
    return SDL_GL_MakeCurrent(Native(window), gState.context);
}

void SwapGLBuffers(HWND window, unsigned syncInterval)
{
    if (syncInterval != gState.swapInterval)
    {
        SDL_GL_SetSwapInterval(static_cast<int>(syncInterval));
        gState.swapInterval = syncInterval;
    }
    SDL_GL_SwapWindow(Native(window));
}

void DrawableSize(HWND window, int* width, int* height)
{
    SDL_GetWindowSizeInPixels(Native(window), width, height);
}

float PixelDensity(HWND window)
{
    const float density = SDL_GetWindowPixelDensity(Native(window));
    return density > 0.0f ? density : 1.0f;
}

namespace
{
std::mutex gChosenMutex;
std::string gChosen; // the dialog may answer on another thread

void SDLCALL OnChosen(void*, const char* const* files, int)
{
    if (files && files[0])
    {
        std::lock_guard<std::mutex> lock(gChosenMutex);
        gChosen = files[0];
    }
}
} // namespace

void ShowOpenFile(HWND window, const char* description, const char* extension)
{
    // SDL keeps the pointer until the dialog answers.
    static std::string name, pattern;
    static SDL_DialogFileFilter filter;
    name = description;
    pattern = extension;
    filter = { name.c_str(), pattern.c_str() };
    SDL_ShowOpenFileDialog(OnChosen, nullptr, Native(window), &filter, 1, nullptr, false);
}

bool TakeChosenFile(std::string& path)
{
    std::lock_guard<std::mutex> lock(gChosenMutex);
    if (gChosen.empty())
        return false;
    path = gChosen;
    gChosen.clear();
    return true;
}

} // namespace platform
} // namespace king
