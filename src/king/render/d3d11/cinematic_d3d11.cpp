#include "cinematic_d3d11.h"

#include "../../math/dxmath.h"
#include "../../scene/frustum.h"
#include "texture_manager_d3d11.h"
#include "../../../platform/gpu_kind.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace king::render::d3d11
{
namespace
{

template <class T>
void Release(T*& p)
{
    if (p)
    {
        p->Release();
        p = nullptr;
    }
}

// Mirrors the constant buffer FrameCB in campus.hlsl and campus_post.hlsl.
struct FrameData
{
    Mat4x4 invViewProj, curViewProj, prevViewProj, frameViewProj;
    float eye[4], screen[4], sun[4], key[4], keyRgb[4], toggles[4], toggles2[4], post[4], cascadeInfo[4];
    float sh[9][4];
    float lampPos[CinematicSettings::kMaxLamps][4];
    float lampRgb[CinematicSettings::kMaxLamps][4];
    float stars[4];
    float cars[CinematicSettings::kMaxCars][4];
    float carCount[4];
    float output[4], jitter[4];
    Mat4x4 mirrorViewProj;
};
static_assert(sizeof(FrameData) % 16 == 0, "FrameData must be 16-byte aligned");

// The part of the screen the water plane covers, padded for the ripple offsets
// that sample just outside it.
D3D11_RECT WaterRect(const CinematicSettings::Mirror& m, const Mat4x4& viewProj, uint32_t width, uint32_t height)
{
    struct Clip { float x, y, w; };
    const float corners[4][2] = { { m.boundsMin.x, m.boundsMin.z }, { m.boundsMax.x, m.boundsMin.z },
                                  { m.boundsMax.x, m.boundsMax.z }, { m.boundsMin.x, m.boundsMax.z } };
    Clip clip[4];
    for (int i = 0; i < 4; ++i)
    {
        const float x = corners[i][0], y = m.height, z = corners[i][1];
        const float* e = viewProj.m;
        clip[i] = { x * e[0] + y * e[4] + z * e[8] + e[12], x * e[1] + y * e[5] + z * e[9] + e[13], x * e[3] + y * e[7] + z * e[11] + e[15] };
    }
    float x0 = 1.0f, y0 = 1.0f, x1 = -1.0f, y1 = -1.0f;
    auto take = [&](const Clip& c) {
        x0 = std::min(x0, c.x / c.w);
        x1 = std::max(x1, c.x / c.w);
        y0 = std::min(y0, c.y / c.w);
        y1 = std::max(y1, c.y / c.w);
    };
    const float nearW = 0.05f;
    for (int i = 0; i < 4; ++i)
    {
        // Keep the part of each edge in front of the eye.
        const Clip& a = clip[i];
        const Clip& b = clip[(i + 1) % 4];
        if (a.w >= nearW)
            take(a);
        if ((a.w >= nearW) != (b.w >= nearW))
        {
            const float t = (nearW - a.w) / (b.w - a.w);
            take({ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, nearW });
        }
    }
    const float pad = (float)height * 0.12f;
    auto px = [&](float ndc) { return std::clamp((ndc * 0.5f + 0.5f) * (float)width, -pad, (float)width + pad); };
    auto py = [&](float ndc) { return std::clamp((0.5f - ndc * 0.5f) * (float)height, -pad, (float)height + pad); };
    D3D11_RECT r{};
    r.left = (LONG)std::max(px(x0) - pad, 0.0f);
    r.right = (LONG)std::min(px(x1) + pad, (float)width);
    r.top = (LONG)std::max(py(y1) - pad, 0.0f);
    r.bottom = (LONG)std::min(py(y0) + pad, (float)height);
    r.right = std::max(r.right, r.left);
    r.bottom = std::max(r.bottom, r.top);
    return r;
}

void Set4(float (&v)[4], float x, float y, float z, float w)
{
    v[0] = x;
    v[1] = y;
    v[2] = z;
    v[3] = w;
}

float Halton(uint32_t index, uint32_t base)
{
    float f = 1.0f, r = 0.0f;
    for (; index; index /= base)
    {
        f /= (float)base;
        r += f * (float)(index % base);
    }
    return r;
}

template <class T>
void Update(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const T& data)
{
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        std::memcpy(mapped.pData, &data, sizeof(T));
        ctx->Unmap(buffer, 0);
    }
}

// KING_PASS_TIMES=1 prints how long each pass takes on the GPU. Waiting for every pass
// slows the frame, so the total is higher than a normal frame.
class PassTimes
{
public:
    void Begin(ID3D11DeviceContext* ctx)
    {
        if (!mOn)
            return;
        ctx->Flush();
        mLast = Clock::now();
    }
    void Mark(ID3D11DeviceContext* ctx, const char* name)
    {
        if (!mOn)
            return;
        ctx->Flush();
        const Clock::time_point now = Clock::now();
        auto row = std::find_if(mRows.begin(), mRows.end(), [&](const auto& r) { return r.first == name; });
        if (row == mRows.end())
            row = mRows.insert(mRows.end(), { name, 0.0 });
        if (mFrames >= kWarmup)
            row->second += std::chrono::duration<double, std::milli>(now - mLast).count();
        mLast = now;
    }
    void End()
    {
        if (!mOn || ++mFrames != kWarmup + kFrames)
            return;
        double total = 0.0;
        for (const auto& [name, ms] : mRows)
        {
            std::printf("Pass: %-10s %6.2f ms\n", name.c_str(), ms / kFrames);
            total += ms / kFrames;
        }
        std::printf("Pass: %-10s %6.2f ms\n", "total", total);
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr int kWarmup = 40, kFrames = 60;
    const bool mOn = std::getenv("KING_PASS_TIMES") != nullptr;
    std::vector<std::pair<std::string, double>> mRows;
    Clock::time_point mLast;
    int mFrames = 0;
};
PassTimes gPassTimes;

void UnbindPixelResources(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* none[8] = {};
    ctx->PSSetShaderResources(9, 7, none);
}

} // namespace

void CinematicD3D11::Target::Release()
{
    d3d11::Release(srv);
    d3d11::Release(rtv);
    d3d11::Release(dsv);
    d3d11::Release(texture);
    width = height = 0;
}

bool CinematicD3D11::Initialize(RenderDeviceD3D11& device, king::ShaderCache& cache, const std::wstring& shaderDir)
{
    Shutdown();
    mDevice = &device;
    mCache = &cache;
    mSurfacePath = shaderDir + L"\\campus.hlsl";
    mPostPath = shaderDir + L"\\campus_post.hlsl";
    if (!mFullscreen.Initialize(device, cache, mPostPath, "VSFullscreenMain"))
        return false;

    ID3D11Device* d = device.Device();
    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.ByteWidth = sizeof(FrameData);
    if (FAILED(d->CreateBuffer(&bd, nullptr, &mFrameCB)))
        return false;
    bd.ByteWidth = 16;
    if (FAILED(d->CreateBuffer(&bd, nullptr, &mPassCB)))
        return false;

    D3D11_SAMPLER_DESC sd{};
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    d->CreateSamplerState(&sd, &mPoint);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    d->CreateSamplerState(&sd, &mLinear);
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    d->CreateSamplerState(&sd, &mWrap);

    // Lighting runs against the finished prepass depth.
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    d->CreateDepthStencilState(&dd, &mDepthEqual);

    // A mirror reverses the winding of everything it shows.
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_BACK;
    rd.FrontCounterClockwise = FALSE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE; // only what the water can show is drawn
    d->CreateRasterizerState(&rd, &mMirrorRaster);

    // Redrawn over their own depth, so pulled a touch towards the eye.
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = FALSE;
    rd.DepthBias = -4;
    rd.SlopeScaledDepthBias = -1.0f;
    d->CreateRasterizerState(&rd, &mMovedRaster);

    CompiledShader moved;
    std::string error;
    if (!cache.CompileVSFromFile(mSurfacePath.c_str(), "VSMoved", {}, moved, &error) ||
        FAILED(d->CreateVertexShader(moved.bytecode->GetBufferPointer(), moved.bytecode->GetBufferSize(), nullptr, &mMovedVS)))
    {
        std::printf("Motion vector shader: %s\n", error.c_str());
        return false;
    }
    D3D11_BUFFER_DESC movedDesc{};
    movedDesc.ByteWidth = sizeof(Mat4x4);
    movedDesc.Usage = D3D11_USAGE_DYNAMIC;
    movedDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    movedDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d->CreateBuffer(&movedDesc, nullptr, &mMovedCB);

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    d->CreateBlendState(&blend, &mOpaque);
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    d->CreateBlendState(&blend, &mAdditive);
    return mPoint && mLinear && mWrap && mDepthEqual && mMirrorRaster && mOpaque && mAdditive &&
           mGrass.Initialize(d, cache, mSurfacePath);
}

void CinematicD3D11::Shutdown()
{
    for (Target* t : { &mScene, &mVelocity, &mDepth, &mMirror, &mMirrorDepth, &mAo, &mAoBlur, &mVolume, &mComposite, &mHistory[0], &mHistory[1],
                       &mLuminance, &mAdapted[0], &mAdapted[1], &mSkyMap, &mSunSeen, &mProbes })
        t->Release();
    for (Target& t : mBloom)
        t.Release();
    Release(mFrameCB);
    Release(mPassCB);
    Release(mPoint);
    Release(mLinear);
    Release(mWrap);
    Release(mDepthEqual);
    Release(mMirrorRaster);
    Release(mMovedVS);
    Release(mMovedCB);
    Release(mMovedRaster);
    Release(mOpaque);
    Release(mAdditive);
    mFullscreen.Shutdown();
    mGrass.Shutdown();
    for (int i = 0; i < 3; ++i)
    {
        Release(mMaterialSRV[i]);
        Release(mMaterialTex[i]);
    }
    mMaterialsLoaded.clear();
    Release(mStarSRV);
    mStarsLoaded.clear();
    mSkyVersion = 0;
    mProbeVersion = 0;
    mQuality = ~0u;
    mHistoryValid = false;
    mDevice = nullptr;
}

bool CinematicD3D11::Create(ID3D11Device* device, Target& t, uint32_t w, uint32_t h, DXGI_FORMAT format, bool mips)
{
    w = std::max(w, 1u);
    h = std::max(h, 1u);
    if (t.texture && t.width == w && t.height == h)
        return true;
    t.Release();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips ? 0 : 1;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &t.texture)) || FAILED(device->CreateRenderTargetView(t.texture, nullptr, &t.rtv)) ||
        FAILED(device->CreateShaderResourceView(t.texture, nullptr, &t.srv)))
        return false;
    t.width = w;
    t.height = h;
    return true;
}

bool CinematicD3D11::CreateDepth(ID3D11Device* device, Target& t, uint32_t w, uint32_t h)
{
    if (t.texture && t.width == w && t.height == h)
        return true;
    t.Release();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
    dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_FLOAT;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &t.texture)) || FAILED(device->CreateDepthStencilView(t.texture, &dv, &t.dsv)) ||
        FAILED(device->CreateShaderResourceView(t.texture, &sv, &t.srv)))
        return false;
    t.width = w;
    t.height = h;
    return true;
}

bool CinematicD3D11::EnsureTargets(RenderDeviceD3D11& device, const CinematicSettings& s)
{
    ID3D11Device* d = device.Device();
    const uint32_t outW = device.BackBufferWidth(), outH = device.BackBufferHeight();
    // Shading costs by the pixel, so past a certain size more pixels buy little: the
    // temporal filter finds the detail between them over a few frames.
    float scale = s.renderScale;
    if (const char* full = std::getenv("KING_RENDER_SCALE")) scale = (float)std::atof(full); // recordings draw every pixel
    if (scale <= 0.0f)
    {
        const float budget = s.quality == RenderQuality::High ? 0.8e6f : s.quality == RenderQuality::Medium ? 0.6e6f : 0.4e6f;
        scale = std::max(std::sqrt(budget / std::max((float)outW * (float)outH, 1.0f)), 0.4f);
    }
    scale = s.antiAliasing ? std::clamp(scale, 0.25f, 1.0f) : 1.0f;
    const uint32_t w = std::max((uint32_t)std::lround((float)outW * scale), 1u), h = std::max((uint32_t)std::lround((float)outH * scale), 1u);
    const bool low = s.quality == RenderQuality::Low;
    const uint32_t part = low ? 4u : 2u; // volumetric resolution divisor
    // A half size mirror crawls as the camera moves, so it is full size except on Low.
    const uint32_t mirrorPart = low ? 2u : 1u;
    if (mScene.width != w || mScene.height != h || mHistory[0].width != outW || mHistory[0].height != outH || mQuality != (uint32_t)s.quality)
    {
        mHistoryValid = false;
        mMirrorShown = -1;
    }
    mQuality = (uint32_t)s.quality;

    const DXGI_FORMAT hdr = DXGI_FORMAT_R16G16B16A16_FLOAT;
    bool ok = Create(d, mScene, w, h, hdr) && Create(d, mVelocity, w, h, DXGI_FORMAT_R16G16_FLOAT) && CreateDepth(d, mDepth, w, h) && Create(d, mMirror, w / mirrorPart, h / mirrorPart, hdr, true) &&
              CreateDepth(d, mMirrorDepth, std::max(w / mirrorPart, 1u), std::max(h / mirrorPart, 1u)) && Create(d, mAo, w / 2, h / 2, DXGI_FORMAT_R16G16_FLOAT) &&
              Create(d, mAoBlur, w / 2, h / 2, DXGI_FORMAT_R16G16_FLOAT) && Create(d, mVolume, w / part, h / part, hdr) &&
              Create(d, mComposite, w, h, hdr) && Create(d, mHistory[0], outW, outH, hdr) && Create(d, mHistory[1], outW, outH, hdr) &&
              Create(d, mLuminance, 64, 36, DXGI_FORMAT_R16_FLOAT) && Create(d, mAdapted[0], 1, 1, DXGI_FORMAT_R16_FLOAT) &&
              Create(d, mAdapted[1], 1, 1, DXGI_FORMAT_R16_FLOAT) &&
              Create(d, mSunSeen, 1, 1, DXGI_FORMAT_R16_FLOAT);
    for (int i = 0; i < kBloomLevels && ok; ++i)
        ok = Create(d, mBloom[i], outW >> (i + 1), outH >> (i + 1), hdr);
    return ok;
}

void CinematicD3D11::UploadSky(ID3D11DeviceContext* ctx, const SkyProbe& sky)
{
    if (!mSkyMap.texture)
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = SkyProbe::kWidth;
        td.Height = SkyProbe::kHeight;
        td.MipLevels = SkyProbe::kLevels;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(mDevice->Device()->CreateTexture2D(&td, nullptr, &mSkyMap.texture)) ||
            FAILED(mDevice->Device()->CreateShaderResourceView(mSkyMap.texture, nullptr, &mSkyMap.srv)))
            return;
    }
    for (int level = 0; level < SkyProbe::kLevels; ++level)
    {
        const uint32_t w = SkyProbe::kWidth >> level, h = SkyProbe::kHeight >> level;
        if (sky.levels[level].size() == (size_t)w * h * 4)
            ctx->UpdateSubresource(mSkyMap.texture, (UINT)level, nullptr, sky.levels[level].data(), w * 8, 0);
    }
    mSkyVersion = sky.version;
}

void CinematicD3D11::UploadProbes(ID3D11DeviceContext* ctx, const ProbeVolume& probes)
{
    constexpr UINT w = ProbeVolume::kWidth, h = ProbeVolume::kDepth, slices = ProbeVolume::kLayers * 4;
    if (probes.texels.size() != (size_t)w * h * slices * 4)
        return;
    if (!mProbes.texture)
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = slices;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(mDevice->Device()->CreateTexture2D(&td, nullptr, &mProbes.texture)) ||
            FAILED(mDevice->Device()->CreateShaderResourceView(mProbes.texture, nullptr, &mProbes.srv)))
            return;
    }
    for (UINT i = 0; i < slices; ++i)
        ctx->UpdateSubresource(mProbes.texture, i, nullptr, &probes.texels[(size_t)i * w * h * 4], w * 8, 0);
    mProbeVersion = probes.version;
}

// One texture array per map kind, so every material is bound at once and draws do
// not have to be split by texture. All layers are brought to one size and mipmapped
// here: colour is averaged as stored, which is close enough for these surfaces.
void CinematicD3D11::LoadStars(const std::string& path)
{
    mStarsLoaded = path;
    Release(mStarSRV);
    TextureManagerD3D11 decoder;
    decoder.Initialize(mDevice->Device());
    std::vector<uint8_t> image;
    uint32_t w = 0, h = 0;
    if (!decoder.LoadWicRgba8(std::wstring(path.begin(), path.end()), image, w, h) || !w || !h)
    {
        std::printf("Star map missing: %s\n", path.c_str());
        return;
    }
    std::vector<uint8_t> grey((size_t)w * h);
    for (size_t i = 0; i < grey.size(); ++i)
        grey[i] = image[i * 4];
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{ grey.data(), w, 0 };
    ID3D11Texture2D* texture = nullptr;
    if (SUCCEEDED(mDevice->Device()->CreateTexture2D(&td, &init, &texture)))
        mDevice->Device()->CreateShaderResourceView(texture, nullptr, &mStarSRV);
    Release(texture);
}

void CinematicD3D11::LoadMaterials(const CinematicSettings& s)
{
    mMaterialsLoaded = s.materialFolder;
    const uint32_t size = s.quality == RenderQuality::Low ? 512u : 1024u;
    uint32_t levels = 1;
    while ((size >> levels) > 0)
        ++levels;

    ID3D11Device* d = mDevice->Device();
    TextureManagerD3D11 decoder;
    decoder.Initialize(d);
    static const char* const kinds[3] = { "color", "normal", "arm" };
    const uint32_t layers = (uint32_t)s.materials.size();

    for (int kind = 0; kind < 3; ++kind)
    {
        Release(mMaterialSRV[kind]);
        Release(mMaterialTex[kind]);
        std::vector<std::vector<uint8_t>> pixels((size_t)layers * levels);
        std::vector<D3D11_SUBRESOURCE_DATA> init((size_t)layers * levels);
        for (uint32_t layer = 0; layer < layers; ++layer)
        {
            const std::string path = s.materialFolder + "/" + s.materials[layer] + "/" + kinds[kind] + ".jpg";
            std::vector<uint8_t> image;
            uint32_t w = 0, h = 0;
            if (!decoder.LoadWicRgba8(std::wstring(path.begin(), path.end()), image, w, h) || !w || !h)
            {
                std::printf("Material map missing: %s\n", path.c_str());
                return;
            }
            std::vector<uint8_t>& top = pixels[(size_t)layer * levels];
            top.resize((size_t)size * size * 4);
            const uint32_t step = std::max(w / size, 1u); // box filter for larger sources
            for (uint32_t y = 0; y < size; ++y)
                for (uint32_t x = 0; x < size; ++x)
                {
                    const uint32_t sx = x * w / size, sy = y * h / size;
                    uint32_t sum[4] = {};
                    for (uint32_t j = 0; j < step; ++j)
                        for (uint32_t i = 0; i < step; ++i)
                            for (int c = 0; c < 4; ++c)
                                sum[c] += image[((size_t)std::min(sy + j, h - 1) * w + std::min(sx + i, w - 1)) * 4 + c];
                    for (int c = 0; c < 4; ++c)
                        top[((size_t)y * size + x) * 4 + c] = (uint8_t)(sum[c] / (step * step));
                }
            for (uint32_t level = 1; level < levels; ++level)
            {
                const uint32_t n = size >> level;
                const std::vector<uint8_t>& from = pixels[(size_t)layer * levels + level - 1];
                std::vector<uint8_t>& to = pixels[(size_t)layer * levels + level];
                to.resize((size_t)n * n * 4);
                for (uint32_t y = 0; y < n; ++y)
                    for (uint32_t x = 0; x < n; ++x)
                        for (int c = 0; c < 4; ++c)
                        {
                            const size_t a = ((size_t)(y * 2) * n * 2 + x * 2) * 4 + c, b = a + (size_t)n * 8;
                            to[((size_t)y * n + x) * 4 + c] = (uint8_t)((from[a] + from[a + 4] + from[b] + from[b + 4] + 2) / 4);
                        }
            }
        }
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            init[i].pSysMem = pixels[i].data();
            init[i].SysMemPitch = (size >> (i % levels)) * 4;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = size;
        td.MipLevels = levels;
        td.ArraySize = layers;
        td.Format = kind == 0 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(d->CreateTexture2D(&td, init.data(), &mMaterialTex[kind])) ||
            FAILED(d->CreateShaderResourceView(mMaterialTex[kind], nullptr, &mMaterialSRV[kind])))
            return;
    }
}

// Only one plane is mirrored a frame: the nearest water in view.
int CinematicD3D11::VisibleMirror(const CinematicSettings& s, const View& view)
{
    if (!s.reflections)
        return -1;
    const Frustum frustum = Frustum::FromViewProjection(view.viewProj);
    int best = -1;
    float nearest = 0.0f;
    for (uint32_t i = 0; i < s.mirrorCount; ++i)
    {
        const auto& m = s.mirrors[i];
        if (!frustum.Intersects(AABB{ m.boundsMin, m.boundsMax }))
            continue;
        auto outside = [](float p, float lo, float hi) { return p < lo ? lo - p : p > hi ? p - hi : 0.0f; };
        const float dx = outside(view.position.x, m.boundsMin.x, m.boundsMax.x);
        const float dy = view.position.y - m.height;
        const float dz = outside(view.position.z, m.boundsMin.z, m.boundsMax.z);
        const float d = dx * dx + dy * dy + dz * dz;
        if (best < 0 || d < nearest)
        {
            best = (int)i;
            nearest = d;
        }
    }
    return best;
}

bool CinematicD3D11::MirrorDue(int mirror, const View& view) const
{
    if (!mHistoryValid || mirror != mMirrorShown || mFrameIndex != mMirrorFrame)
        return true;
    const Float3 &a = view.position, &b = mMirrorView.position;
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    if (dx * dx + dy * dy + dz * dz > 0.25f)
        return true;
    // The w column of a view projection is the direction looked in.
    const float *v = view.viewProj.m, *w = mMirrorView.viewProj.m;
    return v[3] * w[3] + v[7] * w[7] + v[11] * w[11] < 0.9998f; // about a degree
}

CinematicD3D11::View CinematicD3D11::Mirrored(const View& view, float height)
{
    // Row vectors: reflect about y = height, then apply the camera.
    Mat4x4 mirror;
    mirror.m[5] = -1.0f;
    mirror.m[13] = 2.0f * height;
    View out;
    out.viewProj = dx::StoreMat4x4(dx::LoadMat4x4(mirror) * dx::LoadMat4x4(view.viewProj));
    out.position = { view.position.x, 2.0f * height - view.position.y, view.position.z };
    return out;
}

void CinematicD3D11::SetPass(ID3D11DeviceContext* ctx, float x, float y, float z, float w)
{
    const float data[4] = { x, y, z, w };
    Update(ctx, mPassCB, data);
    ctx->PSSetConstantBuffers(6, 1, &mPassCB);
}

void CinematicD3D11::Pass(ID3D11DeviceContext* ctx, const char* entry, const Target& out, float z, float w, const Target* source, bool additive)
{
    std::string error;
    ID3D11PixelShader* ps = mFullscreen.GetOrCreatePS(*mDevice, *mCache, mPostPath, entry, {}, &error);
    if (!ps)
    {
        std::printf("Cinematic: %s\n", error.c_str());
        return;
    }
    D3D11_VIEWPORT vp{ 0.0f, 0.0f, (float)out.width, (float)out.height, 0.0f, 1.0f };
    mFullscreen.Begin(ctx, out.rtv, vp);
    if (additive)
    {
        const float factor[4] = {};
        ctx->OMSetBlendState(mAdditive, factor, 0xFFFFFFFFu);
    }
    SetPass(ctx, source ? 1.0f / (float)source->width : 1.0f / (float)out.width, source ? 1.0f / (float)source->height : 1.0f / (float)out.height, z, w);
    if (source)
        ctx->PSSetShaderResources(14, 1, &source->srv);
    ctx->PSSetShader(ps, nullptr, 0);
    mFullscreen.Draw(ctx);
    UnbindPixelResources(ctx);
}

void CinematicD3D11::Render(RenderDeviceD3D11& device, const CinematicSettings& s, const Frame& frame)
{
    ID3D11DeviceContext* ctx = device.Context();
    if (!mFrameCB || !EnsureTargets(device, s))
        return;
    gPassTimes.Begin(ctx);
    if (s.sky && (s.sky->version != mSkyVersion || !mSkyMap.srv))
        UploadSky(ctx, *s.sky);
    if (s.probes && (s.probes->version != mProbeVersion || !mProbes.srv))
        UploadProbes(ctx, *s.probes);

    if (s.materialFolder != mMaterialsLoaded && !s.materials.empty())
        LoadMaterials(s);
    if (s.starMap != mStarsLoaded)
        LoadStars(s.starMap);

    std::string error;
    ID3D11PixelShader* psSurface = mFullscreen.GetOrCreatePS(device, *mCache, mSurfacePath, "PSMain", {}, &error);
    ID3D11PixelShader* psMirror = mFullscreen.GetOrCreatePS(device, *mCache, mSurfacePath, "PSReflect", {}, &error);
    ID3D11PixelShader* psGrass = mFullscreen.GetOrCreatePS(device, *mCache, mSurfacePath, "PSGrass", {}, &error);
    if (!psSurface || !psMirror || !psGrass)
    {
        std::printf("Cinematic: %s\n", error.c_str());
        return;
    }

    const bool low = s.quality == RenderQuality::Low;
    const float w = (float)mScene.width, h = (float)mScene.height;
    const bool ao = s.ambientOcclusion && !low;
    const int mirror = VisibleMirror(s, frame.view);
    ++mFrameIndex;

    // Sub-pixel camera offset from a short low discrepancy sequence.
    View view = frame.view;
    const float outW = (float)device.BackBufferWidth(), outH = (float)device.BackBufferHeight();
    float jitterX = 0.0f, jitterY = 0.0f;
    if (s.antiAliasing && !frame.debugView)
    {
        Mat4x4 jitter;
        // The smaller the scene is drawn, the more places it takes to cover every pixel.
        const uint32_t places = std::clamp((uint32_t)(8.0f * outW * outH / (w * h)), 8u, 48u);
        const uint32_t i = mFrameIndex % places + 1u;
        jitterX = Halton(i, 2) - 0.5f;
        jitterY = Halton(i, 3) - 0.5f;
        jitter.m[12] = jitterX * 2.0f / w;
        jitter.m[13] = jitterY * 2.0f / h;
        view.viewProj = dx::StoreMat4x4(dx::LoadMat4x4(view.viewProj) * dx::LoadMat4x4(jitter));
    }

    FrameData f{};
    f.invViewProj = dx::StoreMat4x4(DirectX::XMMatrixInverse(nullptr, dx::LoadMat4x4(view.viewProj)));
    f.curViewProj = frame.view.viewProj;
    f.prevViewProj = mHistoryValid ? mPreviousViewProj : frame.view.viewProj;
    f.frameViewProj = view.viewProj;
    Set4(f.eye, view.position.x, view.position.y, view.position.z, s.seconds);
    Set4(f.screen, w, h, 1.0f / w, 1.0f / h);
    Set4(f.sun, s.sunDirection[0], s.sunDirection[1], s.sunDirection[2], s.starBrightness);
    Set4(f.key, s.keyDirection[0], s.keyDirection[1], s.keyDirection[2], mirror >= 0 ? s.mirrors[mirror].height : -1000.0f);
    Set4(f.keyRgb, s.keyColor[0], s.keyColor[1], s.keyColor[2], s.volumetrics && !low ? s.fogDensity : 0.0f);
    Set4(f.toggles, s.imageBasedLight && mSkyMap.srv ? 1.0f : 0.0f, s.groundBounce ? 1.0f : 0.0f, ao && mHistoryValid ? 1.0f : 0.0f, mirror >= 0 ? 1.0f : 0.0f);
    Set4(f.toggles2, s.detailTextures && mMaterialSRV[2] ? 1.0f : 0.0f, (float)s.quality, s.exposure, s.bloom ? s.bloomStrength : 0.0f);
    Set4(f.post, s.autoExposure ? 1.0f : 0.0f, s.antiAliasing ? 1.0f : 0.0f, mHistoryValid ? 1.0f : 0.0f, (float)std::min(s.lampCount, CinematicSettings::kMaxLamps));
    std::memcpy(f.cascadeInfo, frame.cascadeInfo, sizeof(f.cascadeInfo));
    if (s.sky)
        std::memcpy(f.sh, s.sky->sh, sizeof(f.sh));
    for (uint32_t i = 0; i < s.lampCount && i < CinematicSettings::kMaxLamps; ++i)
    {
        const CinematicSettings::Lamp& l = s.lamps[i];
        Set4(f.lampPos[i], l.position[0], l.position[1], l.position[2], l.range);
        Set4(f.lampRgb[i], l.color[0], l.color[1], l.color[2], 0.0f);
    }
    Set4(f.stars, s.siderealTime, 0.0f, 0.0f, 0.0f);
    std::memcpy(f.cars, s.cars, sizeof(f.cars));
    if (mirror >= 0 && frame.drawMirror)
    {
        mMirrorViewProj = view.viewProj;
        mMirrorView = frame.view;
        mMirrorShown = mirror;
        mMirrorFrame = mFrameIndex;
    }
    f.mirrorViewProj = mMirrorViewProj;
    Set4(f.output, outW, outH, 1.0f / outW, 1.0f / outH);
    Set4(f.jitter, jitterX, -jitterY, std::log2(w / outW), w / outW);
    Set4(f.carCount, static_cast<float>(s.carCount), s.zoom, s.groundBounce && mProbes.srv ? 1.0f : 0.0f, s.detailZoom);
    Update(ctx, mFrameCB, f);

    ctx->PSSetConstantBuffers(5, 1, &mFrameCB);
    if (frame.cutout)
        frame.cutout->BindWind(ctx); // the shadow pass leaves its own clock bound
    ID3D11SamplerState* samplers[2] = { mWrap, mLinear };
    ctx->PSSetSamplers(6, 2, samplers);
    ctx->PSSetSamplers(2, 1, &mPoint);
    ctx->PSSetSamplers(3, 1, &mPoint); // raw shadow depths

    const float blendFactor[4] = {};
    auto bindSurface = [&](const D3D11_VIEWPORT& vp, ID3D11RasterizerState* rs, ID3D11DepthStencilState* dss, ID3D11PixelShader* ps) {
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(rs);
        ctx->OMSetDepthStencilState(dss, 0);
        ctx->OMSetBlendState(mOpaque, blendFactor, 0xFFFFFFFFu);
        ctx->IASetInputLayout(frame.surfaceLayout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(frame.surfaceVS, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(1, 1, &frame.lightCB);
        ctx->PSSetShaderResources(0, 1, &frame.shadowMap);
        ctx->PSSetSamplers(1, 1, &frame.shadowSampler);
    };

    // Mirrored view.
    if (mirror >= 0 && frame.drawMirror)
    {
        const View mirrored = Mirrored(view, s.mirrors[mirror].height);
        frame.setCamera(mirrored);
        const float black[4] = {};
        ctx->ClearRenderTargetView(mMirror.rtv, black);
        ctx->ClearDepthStencilView(mMirrorDepth.dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->OMSetRenderTargets(1, &mMirror.rtv, mMirrorDepth.dsv);
        const D3D11_VIEWPORT vp{ 0.0f, 0.0f, (float)mMirror.width, (float)mMirror.height, 0.0f, 1.0f };
        bindSurface(vp, mMirrorRaster, device.DSS(), psMirror);
        const D3D11_RECT rect = WaterRect(s.mirrors[mirror], view.viewProj, mMirror.width, mMirror.height);
        ctx->RSSetScissorRects(1, &rect);
        ctx->PSSetShaderResources(12, 1, &mSkyMap.srv);
        ctx->PSSetShaderResources(4, 1, &mStarSRV);
        ctx->PSSetShaderResources(9, 1, &mProbes.srv);
        ctx->PSSetShaderResources(6, 3, mMaterialSRV);
        frame.drawMirrored();
        if (frame.cutout)
        {
            frame.cutout->Bind(ctx, frame.cutout->MirroredVertex(), frame.cutout->Mirrored());
            ctx->RSSetState(frame.cutout->TwoSidedScissored());
            frame.drawCutoutsMirrored();
        }
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        UnbindPixelResources(ctx);
        // The water reads blurrier levels the further and rougher it is.
        ctx->GenerateMips(mMirror.srv);
    }

    gPassTimes.Mark(ctx, "mirror");
    // Lighting. A tile based GPU works out what is hidden before it shades, so it needs
    // no depth pass of its own; others get one, which means every pixel is shaded once.
    frame.setCamera(view);
    const D3D11_VIEWPORT full{ 0.0f, 0.0f, w, h, 0.0f, 1.0f };
    ctx->ClearDepthStencilView(mDepth.dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    const bool depthFirst = king::gfx::NeedsDepthFirst();
    if (depthFirst)
    {
        ctx->OMSetRenderTargets(0, nullptr, mDepth.dsv);
        bindSurface(full, device.RS(), device.DSS(), nullptr);
        frame.drawScene();
        if (frame.cutout)
        {
            frame.cutout->Bind(ctx, frame.cutout->Vertex(), frame.cutout->Depth());
            ctx->RSSetState(frame.cutout->TwoSided());
            frame.drawCutouts();
        }
        gPassTimes.Mark(ctx, "depth");
    }
    const float black[4] = {};
    ctx->ClearRenderTargetView(mScene.rtv, black);
    ctx->ClearRenderTargetView(mVelocity.rtv, black);
    ctx->OMSetRenderTargets(1, &mScene.rtv, mDepth.dsv);
    bindSurface(full, device.RS(), depthFirst ? mDepthEqual : device.DSS(), psSurface);
    ID3D11ShaderResourceView* maps[3] = { mMirror.srv, mAo.srv, mSkyMap.srv };
    ctx->PSSetShaderResources(10, 3, maps);
    ctx->PSSetShaderResources(4, 1, &mStarSRV);
        ctx->PSSetShaderResources(9, 1, &mProbes.srv);
    ctx->PSSetShaderResources(6, 3, mMaterialSRV);
    frame.drawScene();
    gPassTimes.Mark(ctx, "surfaces");
    if (frame.cutout)
    {
        frame.cutout->Bind(ctx, frame.cutout->Vertex(), frame.cutout->Lit());
        ctx->RSSetState(frame.cutout->TwoSided());
        ID3D11RenderTargetView* targets[2] = { mScene.rtv, mVelocity.rtv };
        ctx->OMSetRenderTargets(2, targets, mDepth.dsv);
        frame.drawCutouts();
        ctx->OMSetRenderTargets(1, targets, mDepth.dsv);
        ctx->RSSetState(device.RS());
    }
    gPassTimes.Mark(ctx, "leaves");
    // Measured here for the next frame to use, before there is grass: occlusion then
    // comes from the ground under it, which is steady.
    if (ao)
    {
        UnbindPixelResources(ctx);
        ctx->PSSetShaderResources(13, 1, &mDepth.srv);
        Pass(ctx, "PSAo", mAo);
        Pass(ctx, "PSAoBlurX", mAoBlur, 0.0f, 0.0f, &mAo);
        Pass(ctx, "PSAoBlurY", mAo, 0.0f, 0.0f, &mAoBlur);
        ctx->OMSetRenderTargets(1, &mScene.rtv, mDepth.dsv);
        bindSurface(full, device.RS(), device.DSS(), psGrass);
        ctx->PSSetShaderResources(10, 3, maps);
        ctx->PSSetShaderResources(6, 3, mMaterialSRV);
        ctx->PSSetShaderResources(9, 1, &mProbes.srv);
    }
    gPassTimes.Mark(ctx, "ao");
    if (s.grass && s.grassField && !frame.debugView)
    {
        ctx->OMSetDepthStencilState(device.DSS(), 0);
        ctx->PSSetShader(psGrass, nullptr, 0);
        mGrass.Draw(ctx, device.Device(), *s.grassField, view.viewProj, view.position, s.seconds, s.quality);
    }
    gPassTimes.Mark(ctx, "grass");
    // Last, so that whatever stands in front of a moving thing hides its motion too.
    ID3D11PixelShader* psMoved = mFullscreen.GetOrCreatePS(device, *mCache, mSurfacePath, "PSMoved", {}, &error);
    if (psMoved && frame.drawMoved && s.antiAliasing)
    {
        ctx->OMSetRenderTargets(1, &mVelocity.rtv, mDepth.dsv);
        bindSurface(full, mMovedRaster, mDepthEqual, psMoved);
        ctx->VSSetShader(mMovedVS, nullptr, 0);
        ctx->VSSetConstantBuffers(8, 1, &mMovedCB);
        Update(ctx, mMovedCB, mHistoryValid ? mPreviousViewProj : frame.view.viewProj);
        frame.drawMoved();
    }
    UnbindPixelResources(ctx);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);

    gPassTimes.Mark(ctx, "moved");
    const Target* image = &mScene;
    if (s.volumetrics && !frame.debugView)
    {
        const float steps = low ? 0.0f : s.quality == RenderQuality::High ? 22.0f : 12.0f;
        ctx->PSSetConstantBuffers(1, 1, &frame.lightCB);
        ctx->PSSetShaderResources(0, 1, &frame.shadowMap);
        ctx->PSSetSamplers(1, 1, &frame.shadowSampler);
        ctx->PSSetShaderResources(13, 1, &mDepth.srv);
        Pass(ctx, "PSVolume", mVolume, steps);
        ctx->PSSetShaderResources(13, 1, &mDepth.srv);
        ctx->PSSetShaderResources(15, 1, &mVolume.srv);
        Pass(ctx, "PSComposite", mComposite, low ? 0.25f : 0.5f, 0.0f, &mScene);
        image = &mComposite;
    }

    gPassTimes.Mark(ctx, "volume");
    const uint32_t now = mFrameIndex & 1u, before = now ^ 1u;
    if (s.antiAliasing && !frame.debugView)
    {
        ctx->PSSetShaderResources(13, 1, &mDepth.srv);
        ctx->PSSetShaderResources(9, 1, &mHistory[before].srv);
        ctx->PSSetShaderResources(12, 1, &mVelocity.srv);
        Pass(ctx, "PSTaa", mHistory[now], 0.0f, 0.0f, image);
        image = &mHistory[now];
    }

    gPassTimes.Mark(ctx, "taa");
    const bool flare = s.lensFlare && !low && !frame.debugView;
    if (flare)
    {
        ctx->PSSetShaderResources(13, 1, &mDepth.srv);
        Pass(ctx, "PSSunVisibility", mSunSeen);
    }

    if (s.bloom)
    {
        const int levels = low ? 4 : kBloomLevels;
        Pass(ctx, "PSBloomFirst", mBloom[0], s.bloomThreshold, 0.0f, image);
        for (int i = 1; i < levels; ++i)
            Pass(ctx, "PSBloomDown", mBloom[i], 0.0f, 0.0f, &mBloom[i - 1]);
        for (int i = levels - 2; i >= 0; --i)
            Pass(ctx, "PSBloomUp", mBloom[i], 0.0f, 0.0f, &mBloom[i + 1], true);
    }

    gPassTimes.Mark(ctx, "bloom");
    if (s.autoExposure)
    {
        Pass(ctx, "PSLuminance", mLuminance, 0.0f, 0.0f, image);
        ctx->PSSetShaderResources(9, 1, &mAdapted[before].srv);
        Pass(ctx, "PSAdapt", mAdapted[now], 0.05f, 0.0f, &mLuminance);
    }

    ID3D11PixelShader* final = mFullscreen.GetOrCreatePS(device, *mCache, mPostPath, "PSFinal", {}, &error);
    if (final && device.RTV())
    {
        mFullscreen.Begin(ctx, device.RTV(), device.Viewport());
        SetPass(ctx, flare ? 1.0f : 0.0f, 0.0f, s.targetLuminance, frame.debugView ? 1.0f : 0.0f);
        ctx->PSSetShaderResources(11, 1, &mSunSeen.srv);
        ctx->PSSetShaderResources(14, 1, &image->srv);
        ctx->PSSetShaderResources(15, 1, &mBloom[0].srv);
        ctx->PSSetShaderResources(9, 1, &mAdapted[now].srv);
        ctx->PSSetShader(final, nullptr, 0);
        mFullscreen.Draw(ctx);
        UnbindPixelResources(ctx);
    }

    gPassTimes.Mark(ctx, "final");
    mPreviousViewProj = frame.view.viewProj;
    mHistoryValid = true;
    gPassTimes.End();
}

} // namespace king::render::d3d11
