// king::Window on a browser canvas.

#include "../king_window.h"
#include "surface.h"

#include <emscripten.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace king
{
namespace
{

constexpr const char* kCanvas = "#canvas";
// Keeps high-density displays from asking for more pixels than the demo needs.
constexpr double kMaxPixels = 1920.0 * 1080.0;
constexpr double kMinPixels = 1500.0 * 860.0;

struct State
{
    Window* window = nullptr;
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context = 0;
    std::vector<Window::Event> pending;
    bool captured = false;
    double lookX = 0.0;
    double lookY = 0.0;
    int width = 0;
    int height = 0;
    std::function<bool(int, int)> captureTest;
} gState;

// The browser may refuse (too soon after Esc, say), which is not an error here.
void RequestPointerLock()
{
    EM_ASM({
        const canvas = document.querySelector('#canvas');
        if (!canvas || !canvas.requestPointerLock) return;
        const request = canvas.requestPointerLock();
        if (request && request.catch) request.catch(() => {});
    });
}

void Push(Window::Event e)
{
    gState.pending.push_back(e);
}

uint32_t VirtualKey(const char* code)
{
    if (std::strncmp(code, "Key", 3) == 0)
        return static_cast<uint32_t>(code[3]);
    if (std::strncmp(code, "Digit", 5) == 0)
        return static_cast<uint32_t>(code[5]);
    struct Named { const char* code; uint32_t key; };
    static const Named kNamed[] = {
        { "ShiftLeft", VK_SHIFT }, { "ShiftRight", VK_SHIFT }, { "AltLeft", VK_MENU }, { "AltRight", VK_MENU },
        { "Escape", VK_ESCAPE }, { "Space", VK_SPACE }, { "ArrowLeft", VK_LEFT }, { "ArrowRight", VK_RIGHT },
        { "ArrowUp", VK_UP }, { "ArrowDown", VK_DOWN }, { "Minus", VK_OEM_MINUS }, { "Equal", VK_OEM_PLUS },
        { "Backslash", VK_OEM_5 }, { "BracketLeft", VK_OEM_4 }, { "BracketRight", VK_OEM_6 },
        { "Semicolon", VK_OEM_1 }, { "Quote", VK_OEM_7 }, { "Comma", VK_OEM_COMMA }, { "Period", VK_OEM_PERIOD },
    };
    for (const Named& n : kNamed)
        if (std::strcmp(code, n.code) == 0)
            return n.key;
    return 0;
}

EM_BOOL OnKey(int type, const EmscriptenKeyboardEvent* in, void*)
{
    // Leave browser shortcuts alone.
    if (in->ctrlKey || in->metaKey)
        return EM_FALSE;
    Window::Event e{};
    e.type = type == EMSCRIPTEN_EVENT_KEYDOWN ? Window::EventType::KeyDown : Window::EventType::KeyUp;
    e.key = VirtualKey(in->code);
    e.repeat = in->repeat;
    if (!e.key)
        return EM_FALSE;
    Push(e);
    return EM_TRUE;
}

EM_BOOL OnMouse(int type, const EmscriptenMouseEvent* in, void*)
{
    Window::Event e{};
    e.button = in->button == 2 ? Window::MouseButton::Right
               : in->button == 1 ? Window::MouseButton::Middle
                                 : Window::MouseButton::Left;
    if (type == EMSCRIPTEN_EVENT_MOUSEMOVE)
    {
        gState.lookX += in->movementX;
        gState.lookY += in->movementY;
        e.type = Window::EventType::MouseMove;
        e.mouseX = static_cast<int32_t>(gState.captured ? gState.lookX : in->targetX);
        e.mouseY = static_cast<int32_t>(gState.captured ? gState.lookY : in->targetY);
    }
    else
    {
        e.type = type == EMSCRIPTEN_EVENT_MOUSEDOWN ? Window::EventType::MouseButtonDown : Window::EventType::MouseButtonUp;
        e.mouseX = static_cast<int32_t>(in->targetX);
        e.mouseY = static_cast<int32_t>(in->targetY);
    }
    Push(e);
    // Pointer lock is only granted from inside the click itself.
    if (type == EMSCRIPTEN_EVENT_MOUSEDOWN && in->button == 0 && !gState.captured &&
        (!gState.captureTest || gState.captureTest(e.mouseX, e.mouseY)))
        RequestPointerLock();
    return EM_TRUE;
}

EM_BOOL OnPointerLock(int, const EmscriptenPointerlockChangeEvent* in, void*)
{
    gState.captured = in->isActive;
    return EM_TRUE;
}

EM_BOOL OnFocus(int type, const EmscriptenFocusEvent*, void*)
{
    Window::Event e{};
    e.type = type == EMSCRIPTEN_EVENT_BLUR ? Window::EventType::FocusLost : Window::EventType::FocusGained;
    Push(e);
    return EM_FALSE;
}

// Browsers differ widely in how fast they run the same frame. When one stays under about
// 55 frames per second, draw fewer pixels until it keeps up, unless that turns out not to help.
double PixelBudget()
{
    static double budget = kMaxPixels;
    static double last = 0.0, spent = 0.0;
    static double previous = 0.0, previousMean = 0.0; // before the last cut
    static bool done = false;
    static int frames = 0, settle = 90;
    if (done)
        return budget;
    const double now = emscripten_get_now();
    const double delta = now - last;
    last = now;
    if (delta > 100.0) // loading, a hidden tab or a scene change
    {
        settle = 45;
        frames = 0;
        spent = 0.0;
        return budget;
    }
    if (settle > 0)
    {
        --settle;
        return budget;
    }
    spent += delta;
    if (++frames < 60)
        return budget;
    const double mean = spent / frames;
    frames = 0;
    spent = 0.0;
    if (previous > 0.0 && mean > previousMean * 0.94)
    {
        budget = previous;
        done = true;
    }
    else if (mean > 18.2 && budget > kMinPixels)
    {
        previous = budget;
        previousMean = mean;
        budget = std::max(kMinPixels, budget * std::clamp(16.0 / mean, 0.7, 0.9));
        settle = 30;
    }
    return budget;
}

// Matches the canvas backing store to its on-screen size. True when it changed.
bool FitCanvas()
{
    const double budget = PixelBudget();
    double cssWidth = 0, cssHeight = 0;
    emscripten_get_element_css_size(kCanvas, &cssWidth, &cssHeight);
    if (cssWidth < 1 || cssHeight < 1)
        return false;
    double scale = emscripten_get_device_pixel_ratio();
    scale = std::min(scale, std::sqrt(budget / (cssWidth * cssHeight)));
    const int width = std::max(1, static_cast<int>(std::lround(cssWidth * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(cssHeight * scale)));
    if (width == gState.width && height == gState.height)
        return false;
    gState.width = width;
    gState.height = height;
    emscripten_set_canvas_element_size(kCanvas, width, height);
    return true;
}

} // namespace

Window::~Window() = default;

bool Window::Create(HINSTANCE, const Desc&)
{
    gState.window = this;
    mHwnd = reinterpret_cast<HWND>(this);
    FitCanvas();
    UpdateClientSize();

    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, OnKey);
    emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, OnKey);
    emscripten_set_mousedown_callback(kCanvas, nullptr, false, OnMouse);
    emscripten_set_mouseup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, OnMouse);
    emscripten_set_mousemove_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, false, OnMouse);
    emscripten_set_pointerlockchange_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, false, OnPointerLock);
    emscripten_set_blur_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, OnFocus);
    emscripten_set_focus_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, OnFocus);
    return true;
}

void Window::Show(int) {}

void Window::UpdateClientSize()
{
    mClientWidth = static_cast<uint32_t>(gState.width);
    mClientHeight = static_cast<uint32_t>(gState.height);
}

void Window::PushEvent(const Event& e)
{
    mEventQueue.push_back(e);
}

void Window::SetMouseCaptured(bool captured)
{
    if (captured)
        RequestPointerLock();
    else if (gState.captured)
        emscripten_exit_pointerlock();
}

bool Window::MouseCaptured() const
{
    return gState.captured;
}

bool Window::PumpMessages()
{
    if (FitCanvas())
    {
        UpdateClientSize();
        Event e{};
        e.type = EventType::Resize;
        e.width = mClientWidth;
        e.height = mClientHeight;
        PushEvent(e);
    }
    for (const Event& e : gState.pending)
        PushEvent(e);
    gState.pending.clear();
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

void Window::SetTitle(std::wstring_view) {}
void Window::SetIcon(HICON, HICON) {}

namespace platform
{

bool CreateGLContext(HWND)
{
    if (!gState.context)
    {
        EmscriptenWebGLContextAttributes attributes;
        emscripten_webgl_init_context_attributes(&attributes);
        attributes.majorVersion = 2;
        attributes.alpha = false;
        attributes.depth = false;
        attributes.stencil = false;
        attributes.antialias = false;
        attributes.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
        gState.context = emscripten_webgl_create_context(kCanvas, &attributes);
        if (gState.context <= 0)
        {
            std::printf("WebGL2 is not available in this browser.\n");
            gState.context = 0;
            return false;
        }
    }
    emscripten_webgl_make_context_current(gState.context);
    // HDR targets are float textures, which WebGL2 cannot render to without this.
    if (!emscripten_webgl_enable_extension(gState.context, "EXT_color_buffer_float"))
    {
        std::printf("EXT_color_buffer_float is not available on this GPU.\n");
        return false;
    }
    emscripten_webgl_enable_extension(gState.context, "OES_texture_float_linear");
    // Per triangle values here are the same at all three corners, so either rule for
    // choosing one will do. The WebGL default makes Chrome on macOS rewrite the index
    // list of every draw.
    EM_ASM({
        const gl = GL.currentContext ? GL.currentContext.GLctx : GL.getContext($0).GLctx;
        const rule = gl.getExtension('WEBGL_provoking_vertex');
        if (rule) rule.provokingVertexWEBGL(rule.FIRST_VERTEX_CONVENTION_WEBGL);
    }, gState.context);
    emscripten_webgl_enable_extension(gState.context, "EXT_texture_filter_anisotropic");
    return true;
}

// The browser presents when the frame callback returns.
void SwapGLBuffers(HWND, unsigned) {}

void DrawableSize(HWND, int* width, int* height)
{
    *width = gState.width;
    *height = gState.height;
}

} // namespace platform
} // namespace king

namespace king::platform
{
void SetCaptureTest(std::function<bool(int, int)> test)
{
    gState.captureTest = std::move(test);
}
}
