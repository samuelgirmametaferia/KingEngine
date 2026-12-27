#include "king_window.h"
#include "king/ecs/scene.h"
#include "king/ecs/components.h"
#include "king/systems/camera_system.h"
#include "king/systems/lighting_system.h"
#include "king/render/d3d11/render_device_d3d11.h"
#include "king/render/d3d11/render_system_d3d11.h"
#include "king/time/time.h"
#include "king/math/dxmath.h"
#include "scenes/spheres_scene.h"
#include "platform/app_options.h"
#ifndef _WIN32
#include "platform/surface.h"
#include "platform/png_write.h"
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <array>
#include <functional>
#include <cmath>
#include <string>
#include <cstring>
#include <vector>

struct InputState
{
    bool keys[256]{};
    bool hasFocus = true;

    bool rmbDown = false;
    bool haveMousePos = false;
    int32_t lastMouseX = 0;
    int32_t lastMouseY = 0;
    float mouseDeltaX = 0.0f;
    float mouseDeltaY = 0.0f;
};

#ifdef _WIN32
static void SetupDebugConsole()
{
    // Prefer attaching to an existing terminal (e.g., VS Code integrated terminal)
    // so we don't spawn a separate console window.
    // If launched from Explorer (no parent console), we'll log via OutputDebugString.
    bool haveConsole = false;
    if (AttachConsole(ATTACH_PARENT_PROCESS))
    {
        haveConsole = true;
    }
    else
    {
        // Optional: set KING_ALLOC_CONSOLE=1 to force a dedicated console window.
        wchar_t buf[8]{};
        DWORD n = GetEnvironmentVariableW(L"KING_ALLOC_CONSOLE", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
        if (n > 0 && (buf[0] == L'1' || buf[0] == L't' || buf[0] == L'T' || buf[0] == L'y' || buf[0] == L'Y'))
        {
            haveConsole = AllocConsole() != 0;
            if (haveConsole)
                SetConsoleTitleW(L"King Debug Console");
        }
    }

    if (!haveConsole)
        return;

    FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    freopen_s(&f, "CONIN$", "r", stdin);

    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    // Clear once so the CLI starts clean (avoids leaving build logs in view).
    // Do NOT clear repeatedly (that would flicker).
    {
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        if (h && h != INVALID_HANDLE_VALUE)
        {
            CONSOLE_SCREEN_BUFFER_INFO csbi{};
            if (GetConsoleScreenBufferInfo(h, &csbi))
            {
                const DWORD cellCount = (DWORD)csbi.dwSize.X * (DWORD)csbi.dwSize.Y;
                DWORD written = 0;
                COORD home{ 0, 0 };
                FillConsoleOutputCharacterA(h, ' ', cellCount, home, &written);
                FillConsoleOutputAttribute(h, csbi.wAttributes, cellCount, home, &written);
                SetConsoleCursorPosition(h, home);
            }
        }
    }
}

static std::wstring HResultMessage(HRESULT hr)
{
    wchar_t* buf = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD len = FormatMessageW(flags, nullptr, (DWORD)hr, 0, (LPWSTR)&buf, 0, nullptr);
    std::wstring msg;
    if (len && buf)
    {
        msg.assign(buf, buf + len);
        LocalFree(buf);
    }
    else
    {
        msg = L"(no system message)";
    }
    return msg;
}

#endif // _WIN32

static std::wstring GetExeDirectory()
{
    wchar_t path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return L".";

    // Strip filename
    for (DWORD i = n; i > 0; --i)
    {
        if (path[i - 1] == L'\\' || path[i - 1] == L'/')
        {
            path[i - 1] = 0;
            break;
        }
    }
    return path;
}

static std::wstring JoinPath(const std::wstring& a, const std::wstring& b)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

static void LogHResult(const char* what, HRESULT hr)
{
    char tmp[512];
    std::snprintf(tmp, sizeof(tmp), "%s failed: hr=0x%08X\n", what, (unsigned)hr);
    OutputDebugStringA(tmp);
    std::printf("%s", tmp);
#ifdef _WIN32
    std::wstring w = L"  " + HResultMessage(hr) + L"\n";
    OutputDebugStringW(w.c_str());
    std::printf("%ls", w.c_str());
#endif
}

#ifdef _WIN32
static void EnableDpiAwareness()
{
    // Avoid extra SDK/lib dependencies: dynamically call user32!SetProcessDpiAwarenessContext if present.
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32)
        return;

    using Fn = BOOL(WINAPI*)(HANDLE);
    auto fn = (Fn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (!fn)
        return;

    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
    fn((HANDLE)-4);
}
#endif

static bool EnvFlag(const wchar_t* name)
{
    wchar_t buf[8]{};
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0)
        return false;
    return (buf[0] == L'1' || buf[0] == L't' || buf[0] == L'T' || buf[0] == L'y' || buf[0] == L'Y');
}

static uint32_t EnvUInt(const wchar_t* name, uint32_t defaultValue = 0)
{
    wchar_t buf[32]{};
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0)
        return defaultValue;
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(buf, &end, 10);
    (void)end;
    return (uint32_t)v;
}

static std::wstring EnvWString(const wchar_t* name)
{
    std::wstring out;
    wchar_t buf[1024]{};
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= (DWORD)(sizeof(buf) / sizeof(buf[0])))
        return out;
    out.assign(buf, buf + n);
    return out;
}

static double FindPerfMs(const std::vector<king::perf::PerfAnalyzer::Sample>& samples, const char* name, bool gpu)
{
    for (const auto& s : samples)
    {
        if (!s.name || !name)
            continue;
        if (s.name == name || std::strcmp(s.name, name) == 0)
            return gpu ? s.gpuMs : s.cpuMs;
    }
    return gpu ? -1.0 : 0.0;
}

static void SetYawPitch(king::Camera& camera, float yaw, float pitch)
{
    using namespace DirectX;
    const XMVECTOR qPitch = XMQuaternionRotationAxis(XMVectorSet(1, 0, 0, 0), pitch);
    const XMVECTOR qYaw = XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), yaw);
    camera.SetOrientation(king::dx::StoreFloat4(XMQuaternionMultiply(qPitch, qYaw)));
}

static bool MouseCaptured(const king::Window& window)
{
#ifdef _WIN32
    (void)window;
    return false;
#else
    return window.MouseCaptured();
#endif
}

static void ShowError(HWND window, const wchar_t* message)
{
#ifdef _WIN32
    MessageBoxW(window, message, L"Error", MB_ICONERROR);
#else
    (void)window;
    std::printf("%ls\n", message);
#endif
}

#ifdef _WIN32
static constexpr uint32_t kDefaultVsync = 0u;
#else
static constexpr uint32_t kDefaultVsync = 1u;
static constexpr uint32_t kBenchWarmupFrames = 30u;

static double NowSeconds()
{
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return (double)now.QuadPart / (double)frequency.QuadPart;
}
#endif

static int RunApp(const king::demo::AppOptions& options, HINSTANCE hInstance, int nCmdShow)
{
    std::printf("King starting...\n");

#ifdef _WIN32
    const bool offscreen = false; // screenshots are only implemented off Windows
#else
    const bool offscreen = !options.screenshot.empty();
#endif

    king::Window window;
    king::Window::Desc winDesc;
    winDesc.width = 1280;
    winDesc.height = 720;
    winDesc.title = L"King - Sandbox (D3D11)";
    winDesc.resizable = true;

#ifdef _WIN32
    // Exercise: change the icon. This uses a built-in system icon (no .ico file needed).
    // If you later add a real .ico resource, you can pass those handles here instead.
    winDesc.iconBig = LoadIconW(nullptr, IDI_APPLICATION);
    winDesc.iconSmall = LoadIconW(nullptr, IDI_APPLICATION);
#endif

    if (!window.Create(hInstance, winDesc))
        return 1;

    if (!offscreen)
        window.Show(nCmdShow);

    // A fixed render size is scaled to the window when it is presented.
    const bool fixedSize = options.width > 0 && options.height > 0;
    UINT width = fixedSize ? options.width : window.ClientWidth();
    UINT height = fixedSize ? options.height : window.ClientHeight();

    float cameraNearZ = 0.1f;
    float cameraFarZ = 2000.0f;

    const bool stressTest = EnvFlag(L"KING_STRESS_TEST");

    // --- ECS sample scene ---
    king::Scene scene;

    king::demo::SceneOptions sceneOptions;
    sceneOptions.stressTest = stressTest;
    sceneOptions.sphereCount = EnvUInt(L"KING_SPHERE_COUNT", 260u);
    sceneOptions.animate = !EnvFlag(L"KING_DISABLE_SPHERE_MOTION");

    const std::string sceneName = stressTest ? "spheres" : options.scene;
    std::unique_ptr<king::demo::DemoScene> demo = king::demo::CreateScene(sceneName, sceneOptions);
    if (!demo)
    {
        std::printf("Unknown scene '%s', or it is not part of this build.\n", sceneName.c_str());
        return 1;
    }
    demo->Build(scene, (height > 0) ? ((float)width / (float)height) : (16.0f / 9.0f));

    // Mouse look keeps its own yaw and pitch so the horizon never rolls.
    float camYaw = 0.0f;
    float camPitch = 0.0f;
    for (auto e : scene.reg.cameras.Entities())
    {
        auto* cc = scene.reg.cameras.TryGet(e);
        auto* t = scene.reg.transforms.TryGet(e);
        if (!cc || !t || !cc->primary)
            continue;

        cameraNearZ = king::PerspectiveParams{}.nearZ;
        cameraFarZ = king::PerspectiveParams{}.farZ;
        if (options.hasCamera)
        {
            t->position = options.cameraPosition;
            cc->camera.SetPosition(t->position);
            SetYawPitch(cc->camera, options.cameraYaw, options.cameraPitch);
        }
        const king::Float3 f = cc->camera.Forward();
        camYaw = std::atan2(f.x, f.z);
        camPitch = -std::asin(std::max(-1.0f, std::min(1.0f, f.y)));
        break;
    }

    auto rotateCamera = [&](king::Camera& camera, float yaw, float pitch)
    {
        camYaw += yaw;
        camPitch = std::max(-1.55f, std::min(1.55f, camPitch + pitch));
        SetYawPitch(camera, camYaw, camPitch);
    };

    king::render::d3d11::RenderDeviceD3D11 device;
    HRESULT initHr = device.Initialize(window.Handle(), width, height);
    if (FAILED(initHr))
    {
        LogHResult("RenderDeviceD3D11::Initialize", initHr);
        std::printf("Failed to initialize D3D11 device.\n");
        ShowError(window.Handle(), L"Failed to initialize D3D11. Check the debug output for details.");
        return 1;
    }

    // Render system (D3D11)
    const std::wstring shaderPath = JoinPath(GetExeDirectory(), L"..\\..\\assets\\shaders\\pbr_test.hlsl");
    king::render::d3d11::RenderSystemD3D11 renderSystem;
    if (!renderSystem.Initialize(device, shaderPath))
    {
        std::printf("Failed to initialize render system.\n");
        ShowError(window.Handle(), L"Failed to initialize render system.");
        return 1;
    }

    device.QueueResize(width, height);

    king::Frustum frustum{};
    king::Mat4x4 viewProj{};
    king::Mat4x4 view{};
    king::Mat4x4 proj{};

    InputState input;
    king::Time time;
    time.SetFixedDeltaSeconds(1.0 / 60.0);
    time.SetMaxDeltaSeconds(0.10);
    time.Reset();

    // Console FPS (computed from time delta; printed once per ~1s).
    double fpsWindowSeconds = 0.0;
    uint32_t fpsWindowFrames = 0;

    // Runtime-tunable post settings (hotkeys below).
    bool postEnableTonemap = true;
    bool postEnableVignette = true;
    float postVignetteStrength = 0.35f;
    float postVignettePower = 2.2f;
    bool postEnableBloom = true;
    float postBloomIntensity = 0.70f;
    float postBloomThreshold = 1.15f;

    bool prevKeys[256]{};

    // Stress test config (colors only).
    const uint32_t stressMaxSpheres = EnvUInt(L"KING_STRESS_MAX_SPHERES", 5000u);
    const uint32_t stressStep = EnvUInt(L"KING_STRESS_STEP", 20u);
    const uint32_t stressWarmupFrames = EnvUInt(L"KING_STRESS_WARMUP_FRAMES", 60u);
    const uint32_t stressSampleFrames = EnvUInt(L"KING_STRESS_SAMPLE_FRAMES", 240u);

    uint32_t stressCurrentTarget = 0;
    bool stressPrintedHeader = false;
    uint32_t stressWarmupLeft = stressWarmupFrames;
    uint32_t stressSampleLeft = stressSampleFrames;
    double stressSumFps = 0.0;
    uint32_t stressFpsSamples = 0;
    double stressSumCpuMs = 0.0;
    double stressSumGpuMs = 0.0;
    uint32_t stressMsSamples = 0;

    if (stressTest)
    {
        // Enable perf tooling only for the stress test.
        renderSystem.SetPerfEnabled(true);
        renderSystem.SetGpuPerfEnabled(true);

        // Disable default overlay spam; we will print our own per-step summary.
        renderSystem.SetPerfPrintToStdout(false);
    }

    FILE* stressCsv = nullptr;
    std::wstring stressCsvPath;
    if (stressTest)
    {
        stressCsvPath = EnvWString(L"KING_STRESS_CSV");
        if (stressCsvPath.empty())
            stressCsvPath = JoinPath(GetExeDirectory(), L"stress_results.csv");

        _wfopen_s(&stressCsv, stressCsvPath.c_str(), L"wb");
        if (stressCsv)
        {
            std::fprintf(stressCsv, "spheres,avg_fps,avg_cpu_ms,avg_gpu_ms\n");
            std::fflush(stressCsv);
        }
    }

    auto* spheres = dynamic_cast<king::demo::SpheresScene*>(demo.get());

    uint32_t frameIndex = 0;
    double benchStart = 0.0;
    int exitCode = 0;

    king::Window::Event ev{};
    // One frame; returns false when the app should exit.
    std::function<bool()> frame = [&]() -> bool
    {
        if (!window.PumpMessages())
            return false;
        time.Tick();
        if (time.FpsUpdated())
            renderSystem.SetFps(time.Fps());

        // FPS via time delta (stable average over ~1 second).
        {
            const double dt = time.DeltaSeconds();
            if (dt > 0.0)
            {
                fpsWindowSeconds += dt;
                fpsWindowFrames += 1;
                if (fpsWindowSeconds >= 1.0)
                {
                    const double fps = (fpsWindowSeconds > 0.0) ? ((double)fpsWindowFrames / fpsWindowSeconds) : 0.0;
                    std::printf("FPS: %.1f\n", fps);
                    fpsWindowSeconds = 0.0;
                    fpsWindowFrames = 0;
                }
            }
        }

        // Screenshots animate on a fixed clock so they are reproducible.
        const double sceneSeconds = offscreen ? (double)frameIndex / 60.0 : time.TotalSeconds();
        demo->Update(scene, sceneSeconds);

        if (stressTest && spheres)
            spheres->GrowStressGrid(scene, stressCurrentTarget);

        input.mouseDeltaX = 0.0f;
        input.mouseDeltaY = 0.0f;

        while (window.PollEvent(ev))
        {
            if (ev.type == king::Window::EventType::Resize)
            {
                if (!fixedSize && ev.width > 0 && ev.height > 0)
                    device.QueueResize((uint32_t)ev.width, (uint32_t)ev.height);
            }
            else if (ev.type == king::Window::EventType::CloseRequested)
            {
                std::printf("Close requested.\n");
            }
            else if (ev.type == king::Window::EventType::FocusGained)
            {
                input.hasFocus = true;
                input.haveMousePos = false;
            }
            else if (ev.type == king::Window::EventType::FocusLost)
            {
                input.hasFocus = false;
                input.rmbDown = false;
                input.haveMousePos = false;
                std::memset(input.keys, 0, sizeof(input.keys));
            }
            else if (ev.type == king::Window::EventType::KeyDown)
            {
                if (ev.key < 256)
                    input.keys[ev.key] = true;
            }
            else if (ev.type == king::Window::EventType::KeyUp)
            {
                if (ev.key < 256)
                    input.keys[ev.key] = false;
            }
            else if (ev.type == king::Window::EventType::MouseButtonDown)
            {
                if (ev.button == king::Window::MouseButton::Right)
                {
                    input.rmbDown = true;
                    input.haveMousePos = false;
#ifdef _WIN32
                    SetCapture(window.Handle());
#endif
                }
#ifndef _WIN32
                // Click to look around; Esc releases the mouse.
                if (ev.button == king::Window::MouseButton::Left && !window.MouseCaptured())
                {
                    window.SetMouseCaptured(true);
                    input.haveMousePos = false;
                }
#endif
            }
            else if (ev.type == king::Window::EventType::MouseButtonUp)
            {
                if (ev.button == king::Window::MouseButton::Right)
                {
                    input.rmbDown = false;
                    input.haveMousePos = false;
#ifdef _WIN32
                    ReleaseCapture();
#endif
                }
            }
            else if (ev.type == king::Window::EventType::MouseMove)
            {
                if (!input.haveMousePos)
                {
                    input.lastMouseX = ev.mouseX;
                    input.lastMouseY = ev.mouseY;
                    input.haveMousePos = true;
                }
                else
                {
                    const int32_t dx = ev.mouseX - input.lastMouseX;
                    const int32_t dy = ev.mouseY - input.lastMouseY;
                    input.lastMouseX = ev.mouseX;
                    input.lastMouseY = ev.mouseY;

                    // Mouse-look is enabled when holding RMB, or when holding Alt.
                    if (input.rmbDown || input.keys[VK_MENU] || MouseCaptured(window))
                    {
                        input.mouseDeltaX += (float)dx;
                        input.mouseDeltaY += (float)dy;
                    }
                }
            }
        }

        for (int vk = 0; vk < 256; ++vk)
            if (input.keys[vk] && !prevKeys[vk])
                demo->OnKeyPressed(scene, (uint32_t)vk);

        // Skip rendering while minimized.
#ifdef _WIN32
        if (IsIconic(window.Handle()))
        {
            Sleep(16);
            return true;
        }
#endif

        // Pass 0: apply renderer-owned resize and notify systems.
        uint32_t newW = 0, newH = 0;
        if (device.ApplyQueuedResize(&newW, &newH))
        {
            const float aspect = (newH > 0) ? ((float)newW / (float)newH) : (16.0f / 9.0f);
            king::systems::CameraSystem::OnResize(scene, aspect);
        }

        // Pass 1: update simulation systems.
        // Mouse look is per-frame (uses latest input), movement/animations are fixed-step.
        for (auto e : scene.reg.cameras.Entities())
        {
            auto* cc = scene.reg.cameras.TryGet(e);
            auto* t = scene.reg.transforms.TryGet(e);
            if (!cc || !t || !cc->primary)
                continue;

            if (input.hasFocus && (input.rmbDown || input.keys[VK_MENU] || MouseCaptured(window)))
            {
                const float sens = 0.0025f;
                rotateCamera(cc->camera, input.mouseDeltaX * sens, input.mouseDeltaY * sens);
            }
            break;
        }

        int fixedSteps = 0;
        constexpr int kMaxFixedStepsPerFrame = 6;
        while (time.ConsumeFixedStep() && fixedSteps++ < kMaxFixedStepsPerFrame)
        {
            const float stepDt = (float)time.FixedDeltaSeconds();
            const float tNow = (float)time.FixedTimeSeconds();

            (void)tNow;

            // Fixed-step camera movement (locomotion uses camera forward/right).
            for (auto e : scene.reg.cameras.Entities())
            {
                auto* cc = scene.reg.cameras.TryGet(e);
                auto* tr = scene.reg.transforms.TryGet(e);
                if (!cc || !tr || !cc->primary)
                    continue;

                // Keyboard camera rotation (works even without RMB/mouse).
                if (input.hasFocus)
                {
                    float yawAxis = 0.0f;
                    float pitchAxis = 0.0f;

                    if (input.keys[VK_LEFT] || input.keys['J']) yawAxis -= 1.0f;
                    if (input.keys[VK_RIGHT] || input.keys['L']) yawAxis += 1.0f;
                    if (input.keys[VK_UP] || input.keys['I']) pitchAxis -= 1.0f;
                    if (input.keys[VK_DOWN] || input.keys['K']) pitchAxis += 1.0f;

                    if (yawAxis != 0.0f || pitchAxis != 0.0f)
                    {
                        const float rotSpeed = input.keys[VK_SHIFT] ? 2.0f : 1.2f; // rad/sec
                        rotateCamera(cc->camera, yawAxis * rotSpeed * stepDt, pitchAxis * rotSpeed * stepDt);
                    }
                }

                const float speed = demo->MoveSpeed(input.keys[VK_SHIFT]);

                const king::Float3 f0 = cc->camera.Forward();
                const king::Float3 r0 = cc->camera.Right();
                king::Float3 f = { f0.x, 0.0f, f0.z };
                king::Float3 r = { r0.x, 0.0f, r0.z };
                const float fl = std::sqrt(f.x * f.x + f.z * f.z);
                const float rl = std::sqrt(r.x * r.x + r.z * r.z);
                if (fl > 1e-5f) { f.x /= fl; f.z /= fl; }
                if (rl > 1e-5f) { r.x /= rl; r.z /= rl; }

                float forwardAxis = 0.0f;
                float rightAxis = 0.0f;
                if (input.keys['W']) forwardAxis += 1.0f;
                if (input.keys['S']) forwardAxis -= 1.0f;
                if (input.keys['D']) rightAxis += 1.0f;
                if (input.keys['A']) rightAxis -= 1.0f;

                king::Float3 worldDelta{
                    (f.x * forwardAxis + r.x * rightAxis) * speed * stepDt,
                    0.0f,
                    (f.z * forwardAxis + r.z * rightAxis) * speed * stepDt,
                };
                if (input.keys['E']) worldDelta.y += speed * stepDt;
                if (input.keys['Q']) worldDelta.y -= speed * stepDt;

                if (worldDelta.x != 0.0f || worldDelta.y != 0.0f || worldDelta.z != 0.0f)
                {
                    const king::Float3 p = cc->camera.Position();
                    king::Float3 next{ p.x + worldDelta.x, p.y + worldDelta.y, p.z + worldDelta.z };
                    demo->ConstrainCamera(next);
                    cc->camera.SetPosition(next);
                }

                tr->position = cc->camera.Position();
                break;
            }
        }

        king::Float3 primaryCamPos{ 0, 0, 0 };
        for (auto e : scene.reg.cameras.Entities())
        {
            auto* cc = scene.reg.cameras.TryGet(e);
            auto* tr = scene.reg.transforms.TryGet(e);
            if (cc && tr && cc->primary)
            {
                primaryCamPos = tr->position;
                view = cc->camera.ViewMatrix();
                proj = cc->camera.ProjectionMatrix();
                break;
            }
        }

        (void)king::systems::CameraSystem::UpdatePrimaryCamera(scene, frustum, viewProj);

        // Post hotkeys (tap):
        // - B: toggle bloom
        // - V: toggle vignette
        // - T: toggle tonemap
        // - R: reset post defaults
        // - [ / ]: vignette strength -/+
        // - ; / ': vignette power -/+
        // - , / .: bloom intensity -/+
        // - O / P: bloom threshold -/+
        auto KeyPressed = [&](int vk) -> bool
        {
            if (vk < 0 || vk >= 256)
                return false;
            return input.keys[vk] && !prevKeys[vk];
        };

        auto Clamp = [](float v, float lo, float hi) -> float
        {
            return (v < lo) ? lo : (v > hi) ? hi : v;
        };

        const float stepSmall = input.keys[VK_SHIFT] ? 0.10f : 0.02f;
        const float stepPower = input.keys[VK_SHIFT] ? 0.50f : 0.10f;
        const float stepBloom = input.keys[VK_SHIFT] ? 0.20f : 0.05f;

        bool postChanged = false;
        if (KeyPressed('B')) { postEnableBloom = !postEnableBloom; postChanged = true; }
        if (KeyPressed('V')) { postEnableVignette = !postEnableVignette; postChanged = true; }
        if (KeyPressed('T')) { postEnableTonemap = !postEnableTonemap; postChanged = true; }

        if (KeyPressed('R'))
        {
            postEnableTonemap = true;
            postEnableVignette = true;
            postVignetteStrength = 0.35f;
            postVignettePower = 2.2f;
            postEnableBloom = true;
            postBloomIntensity = 0.70f;
            postBloomThreshold = 1.15f;
            postChanged = true;
        }

        if (KeyPressed(VK_OEM_4)) { postVignetteStrength = Clamp(postVignetteStrength - stepSmall, 0.0f, 1.0f); postChanged = true; } // [
        if (KeyPressed(VK_OEM_6)) { postVignetteStrength = Clamp(postVignetteStrength + stepSmall, 0.0f, 1.0f); postChanged = true; } // ]
        if (KeyPressed(VK_OEM_1)) { postVignettePower = Clamp(postVignettePower - stepPower, 0.25f, 8.0f); postChanged = true; }      // ;
        if (KeyPressed(VK_OEM_7)) { postVignettePower = Clamp(postVignettePower + stepPower, 0.25f, 8.0f); postChanged = true; }      // '

        if (KeyPressed(VK_OEM_COMMA))  { postBloomIntensity = Clamp(postBloomIntensity - stepBloom, 0.0f, 5.0f); postChanged = true; } // ,
        if (KeyPressed(VK_OEM_PERIOD)) { postBloomIntensity = Clamp(postBloomIntensity + stepBloom, 0.0f, 5.0f); postChanged = true; } // .
        if (KeyPressed('O')) { postBloomThreshold = Clamp(postBloomThreshold - stepBloom, 0.0f, 10.0f); postChanged = true; }
        if (KeyPressed('P')) { postBloomThreshold = Clamp(postBloomThreshold + stepBloom, 0.0f, 10.0f); postChanged = true; }

        if (postChanged)
        {
            std::printf(
                "[Post] Tonemap=%d | Vignette=%d (strength=%.2f power=%.2f) | Bloom=%d (intensity=%.2f threshold=%.2f)\n",
                postEnableTonemap ? 1 : 0,
                postEnableVignette ? 1 : 0,
                postVignetteStrength,
                postVignettePower,
                postEnableBloom ? 1 : 0,
                postBloomIntensity,
                postBloomThreshold);
        }

        // Pass 2: render passes.
        const float clearColor[4] = { 0.06f, 0.06f, 0.08f, 1.0f };
        device.BeginFrame(clearColor);
        // Renderer preferences (runtime-adjustable later via UI/console/config).
        king::render::d3d11::RenderSystemD3D11::RenderSettings renderSettings{};
        renderSettings.enableHdr = !stressTest;
        renderSettings.enableTonemap = (!stressTest) && postEnableTonemap;
        renderSettings.enableShadows = !stressTest;
        renderSettings.enableSsao = false;
        renderSettings.shadowMapSize = 2048;
        renderSettings.cascadeCount = 3;
        renderSettings.shadowStrength = 1.0f;
        renderSettings.shadowBias = 0.00035f;
        // Keep shadows from going pitch black.
        renderSettings.shadowMinVisibility = 0.25f;
        // Clamp shadow distance to keep texel density high (improves perceived resolution).
        // Set to 0.0f to use the full camera far plane.
        renderSettings.shadowMaxDistance = 300.0f;
        // Controls remaining "zig-zag" aliasing on shadow edges.
        // 0 = hard, 1 = default, >1 = softer.
        renderSettings.shadowSoftness = 1.35f;
        // 1=PCF 3x3 (default), 2=PCF 5x5, 3=Poisson 9-tap
        renderSettings.shadowFilterQuality = 1;
        renderSettings.enableShadowPoissonPcf = false;
        renderSettings.enableShadowNormalOffsetBias = true;
        renderSettings.enableShadowReceiverPlaneBias = true;

        // Post processing (runtime-tunable via hotkeys)
        renderSettings.enableVignette = (!stressTest) && postEnableVignette;
        renderSettings.vignetteStrength = postVignetteStrength;
        renderSettings.vignettePower = postVignettePower;

        renderSettings.enableBloom = (!stressTest) && postEnableBloom;
        renderSettings.bloomIntensity = postBloomIntensity;
        renderSettings.bloomThreshold = postBloomThreshold;
        // Debug toggles (off by default):
        // - KING_SHADOW_READBACK=1: prints min/max depth and written pixel count from cascade 0.
        // - KING_SHADOW_DEBUG=1: raw shadow factor (white=lit, black=shadow)
        // - KING_SHADOW_DEBUG=2: receivesShadows flag
        // - KING_SHADOW_DEBUG=3: castsShadows flag
        renderSettings.debugShadowReadbackOnce = EnvFlag(L"KING_SHADOW_READBACK");
        renderSettings.shadowDebugView = EnvUInt(L"KING_SHADOW_DEBUG", 0u);
        demo->Configure(renderSettings);
        renderSystem.RenderGeometryPass(device, scene, frustum, viewProj, view, proj, primaryCamPos, cameraNearZ, cameraFarZ, renderSettings);

#ifndef _WIN32
        ++frameIndex;
        if (options.bench > 0 && frameIndex == kBenchWarmupFrames)
            benchStart = NowSeconds();
        if (options.bench > 0 && frameIndex == kBenchWarmupFrames + options.bench)
        {
            const double ms = (NowSeconds() - benchStart) * 1000.0 / options.bench;
            std::printf("Bench: %ux%u, %u frames, %.2f ms per frame (%.1f fps)\n",
                        device.BackBufferWidth(), device.BackBufferHeight(), options.bench, ms, 1000.0 / ms);
            return false;
        }
        if (offscreen && frameIndex >= std::max(1u, options.frames))
        {
            std::vector<uint8_t> rgba;
            int shotW = 0, shotH = 0;
            if (!king::platform::ReadBackBuffer(rgba, shotW, shotH) || !king::platform::WritePng(options.screenshot, rgba.data(), shotW, shotH))
            {
                std::printf("Could not write %s\n", options.screenshot.c_str());
                exitCode = 1;
            }
            else
            {
                std::printf("Wrote %s (%dx%d)\n", options.screenshot.c_str(), shotW, shotH);
            }
            return false;
        }
#endif

        // VSync: set KING_VSYNC=1 to enable waiting for v-sync.
        const uint32_t vsync = EnvUInt(L"KING_VSYNC", (options.bench > 0 || offscreen) ? 0u : kDefaultVsync);
        HRESULT phr = device.Present(vsync ? 1u : 0u);
        if (FAILED(phr))
        {
            if (device.IsDeviceLost(phr))
            {
                LogHResult("Present(device lost)", phr);
                LogHResult("DeviceRemovedReason", device.GetDeviceRemovedReason());

                king::render::d3d11::RenderSystemD3D11::ReleaseSceneMeshBuffers(scene);
                if (!device.RecoverFromDeviceLost(window.Handle()) || !renderSystem.OnDeviceReset(device))
                {
                    std::printf("Failed to recover from device lost. Exiting.\n");
                    return false;
                }

                // Re-seed resize after device reset.
                RECT r{};
                GetClientRect(window.Handle(), &r);
                device.QueueResize((uint32_t)(r.right - r.left), (uint32_t)(r.bottom - r.top));
            }
            else
            {
                LogHResult("Present", phr);
            }
        }

        // Update previous key state after processing.
        std::memcpy(prevKeys, input.keys, sizeof(prevKeys));

        if (stressTest)
        {
            // Sample per-frame performance for the current step.
            const auto& samples = renderSystem.PerfSamples();
            const double frameCpuMs = FindPerfMs(samples, "Frame", false);
            const double frameGpuMs = FindPerfMs(samples, "Frame", true);

            if (stressWarmupLeft > 0)
            {
                stressWarmupLeft--;
            }
            else
            {
                // FPS samples arrive once per ~1 second.
                if (time.FpsUpdated())
                {
                    stressSumFps += time.Fps();
                    stressFpsSamples++;
                }
                stressSumCpuMs += frameCpuMs;
                if (frameGpuMs >= 0.0)
                    stressSumGpuMs += frameGpuMs;
                stressMsSamples++;

                if (stressSampleLeft > 0)
                    stressSampleLeft--;

                if (stressSampleLeft == 0)
                {
                    if (!stressPrintedHeader)
                    {
                        std::printf("[StressTest] max=%u step=%u warmup=%u sample=%u\n", stressMaxSpheres, stressStep, stressWarmupFrames, stressSampleFrames);
                        std::printf("[StressTest] spheres, avgFPS, avgCPUms, avgGPUms\n");
                        stressPrintedHeader = true;
                    }

                    const uint32_t sphereCountNow = (uint32_t)scene.reg.renderers.Entities().size();
                    const double avgFps = (stressFpsSamples > 0) ? (stressSumFps / (double)stressFpsSamples) : 0.0;
                    const double avgCpu = (stressMsSamples > 0) ? (stressSumCpuMs / (double)stressMsSamples) : 0.0;
                    const double avgGpu = (stressMsSamples > 0) ? (stressSumGpuMs / (double)stressMsSamples) : -1.0;

                    std::printf("[StressTest] %u, %.1f, %.3f, %.3f\n", sphereCountNow, avgFps, avgCpu, avgGpu);
                    if (stressCsv)
                    {
                        std::fprintf(stressCsv, "%u,%.3f,%.6f,%.6f\n", sphereCountNow, avgFps, avgCpu, avgGpu);
                        std::fflush(stressCsv);
                    }

                    // Next step.
                    if (stressCurrentTarget >= stressMaxSpheres)
                    {
                        std::printf("[StressTest] done\n");
                        return false;
                    }

                    stressCurrentTarget = std::min(stressMaxSpheres, stressCurrentTarget + stressStep);
                    stressWarmupLeft = stressWarmupFrames;
                    stressSampleLeft = stressSampleFrames;
                    stressSumFps = 0.0;
                    stressFpsSamples = 0;
                    stressSumCpuMs = 0.0;
                    stressSumGpuMs = 0.0;
                    stressMsSamples = 0;
                }
            }
        }
        return true;
    };

#ifdef __EMSCRIPTEN__
    // Does not return; the locals above stay alive for the callback.
    emscripten_set_main_loop_arg(
        [](void* arg)
        {
            if (!(*static_cast<std::function<bool()>*>(arg))())
                emscripten_cancel_main_loop();
        },
        &frame, 0, true);
#else
    while (frame())
    {
    }
#endif

    if (stressCsv)
    {
        std::fclose(stressCsv);
        stressCsv = nullptr;
        std::printf("[StressTest] CSV written: %ls\n", stressCsvPath.c_str());
    }

    king::render::d3d11::RenderSystemD3D11::ReleaseSceneMeshBuffers(scene);
    renderSystem.Shutdown();
    device.Shutdown();
    return exitCode;
}

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR commandLine, int nCmdShow)
{
    EnableDpiAwareness();
    SetupDebugConsole();

    std::vector<std::string> args;
    std::string current;
    for (const wchar_t* p = commandLine; p && *p; ++p)
    {
        if (*p == L' ' || *p == L'\t')
        {
            if (!current.empty())
                args.push_back(current);
            current.clear();
        }
        else
        {
            current += (char)*p;
        }
    }
    if (!current.empty())
        args.push_back(current);

    king::demo::AppOptions options;
    if (!king::demo::ParseOptions(args, options))
        return 2;
    return RunApp(options, hInstance, nCmdShow);
}
#else
int main(int argc, char** argv)
{
    king::demo::AppOptions options;
    if (!king::demo::ParseOptions(std::vector<std::string>(argv + 1, argv + argc), options))
        return 2;
    return RunApp(options, nullptr, 0);
}
#endif
