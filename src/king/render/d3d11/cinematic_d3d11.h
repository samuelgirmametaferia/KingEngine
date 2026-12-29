#pragma once

#include "cutout_d3d11.h"
#include "../cinematic.h"
#include "fullscreen_pass_d3d11.h"
#include "grass_d3d11.h"
#include "render_device_d3d11.h"

#include "../../math/types.h"
#include "../shader.h"

#include <d3d11.h>

#include <functional>
#include <string>

namespace king::render::d3d11
{

// Frame graph for CinematicSettings. The render system owns the geometry and hands
// over callbacks that draw it; this owns the targets and every screen space pass.
//
//   mirrored view -> depth prepass -> ambient occlusion -> lighting -> volumetrics
//   -> temporal antialiasing -> bloom -> exposure -> tone map
class CinematicD3D11
{
public:
    struct View
    {
        Mat4x4 viewProj;
        Float3 position;
    };

    struct Frame
    {
        View view;
        ID3D11Buffer* lightCB = nullptr;
        ID3D11ShaderResourceView* shadowMap = nullptr;
        ID3D11SamplerState* shadowSampler = nullptr;
        float cascadeInfo[4] = {};
        bool drawMirror = true; // false to keep last frame's
        bool debugView = false; // show the lighting pass untouched
        ID3D11VertexShader* surfaceVS = nullptr;
        ID3D11InputLayout* surfaceLayout = nullptr;
        // Writes the camera constants (b0) for a view.
        std::function<void(const View&)> setCamera;
        // Draws the scene as seen by the camera, or its mirrored counterpart.
        std::function<void()> drawScene;
        std::function<void()> drawMirrored;
        // Meshes that moved since the last frame; empty when nothing did.
        std::function<void()> drawMoved;
        const CutoutD3D11* cutout = nullptr; // alpha tested meshes, drawn after the solid ones
        std::function<void()> drawCutouts;
        std::function<void()> drawCutoutsMirrored;
    };

    CinematicD3D11() = default;
    ~CinematicD3D11() { Shutdown(); }
    CinematicD3D11(const CinematicD3D11&) = delete;
    CinematicD3D11& operator=(const CinematicD3D11&) = delete;

    bool Initialize(RenderDeviceD3D11& device, king::ShaderCache& cache, const std::wstring& shaderDir);
    void Shutdown();

    // Which mirror the camera can see, or -1. Call before building the mirrored draw list.
    static int VisibleMirror(const CinematicSettings& settings, const View& view);
    // Whether the mirror has to be drawn this frame. It is kept for a second frame unless
    // the camera turned or jumped far enough to see past what it holds.
    bool MirrorDue(int mirror, const View& view) const;
    static View Mirrored(const View& view, float height);

    void Render(RenderDeviceD3D11& device, const CinematicSettings& settings, const Frame& frame);

    // Forget history after a cut so the first frame is not smeared.
    void ResetHistory() { mHistoryValid = false; }

private:
    struct Target
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        void Release();
    };

    static constexpr int kBloomLevels = 6;

    bool EnsureTargets(RenderDeviceD3D11& device, const CinematicSettings& settings);
    bool Create(ID3D11Device* device, Target& t, uint32_t w, uint32_t h, DXGI_FORMAT format, bool mips = false);
    bool CreateDepth(ID3D11Device* device, Target& t, uint32_t w, uint32_t h);
    void UploadSky(ID3D11DeviceContext* ctx, const SkyProbe& sky);
    void UploadProbes(ID3D11DeviceContext* ctx, const ProbeVolume& probes);
    void LoadMaterials(const CinematicSettings& settings);
    void Pass(ID3D11DeviceContext* ctx, const char* entry, const Target& out, float z = 0.0f, float w = 0.0f,
              const Target* source = nullptr, bool additive = false);
    void SetPass(ID3D11DeviceContext* ctx, float x, float y, float z, float w);

    RenderDeviceD3D11* mDevice = nullptr;
    king::ShaderCache* mCache = nullptr;
    std::wstring mSurfacePath;
    std::wstring mPostPath;
    FullscreenPassCacheD3D11 mFullscreen;
    GrassD3D11 mGrass;

    ID3D11Buffer* mFrameCB = nullptr;
    ID3D11Buffer* mPassCB = nullptr;
    ID3D11SamplerState* mPoint = nullptr;
    ID3D11SamplerState* mLinear = nullptr;
    ID3D11SamplerState* mWrap = nullptr;
    ID3D11DepthStencilState* mDepthEqual = nullptr;
    ID3D11RasterizerState* mMirrorRaster = nullptr;
    ID3D11VertexShader* mMovedVS = nullptr;
    ID3D11Buffer* mMovedCB = nullptr;
    ID3D11RasterizerState* mMovedRaster = nullptr;
    ID3D11BlendState* mOpaque = nullptr;
    ID3D11BlendState* mAdditive = nullptr;

    Target mScene, mDepth, mMirror, mMirrorDepth, mAo, mAoBlur, mVolume, mComposite;
    Target mVelocity; // screen motion of wind-blown leaves
    Target mHistory[2], mBloom[kBloomLevels], mLuminance, mAdapted[2];
    Target mSkyMap, mSunSeen;
    uint32_t mSkyVersion = 0;
    Target mProbes;
    uint32_t mProbeVersion = 0;
    ID3D11Texture2D* mMaterialTex[3] = {}; // colour, normal, packed AO/rough/metal
    ID3D11ShaderResourceView* mMaterialSRV[3] = {};
    std::string mMaterialsLoaded;
    ID3D11ShaderResourceView* mStarSRV = nullptr;
    std::string mStarsLoaded;
    void LoadStars(const std::string& path);
    uint32_t mQuality = ~0u;

    Mat4x4 mPreviousViewProj;
    bool mHistoryValid = false;
    int mMirrorShown = -1;     // which mirror the texture holds
    uint32_t mMirrorFrame = 0; // and the frame it was drawn in
    Mat4x4 mMirrorViewProj{};
    View mMirrorView{};
    uint32_t mFrameIndex = 0;
};

} // namespace king::render::d3d11
