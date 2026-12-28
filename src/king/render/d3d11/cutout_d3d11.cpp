#include "cutout_d3d11.h"

#include "../shader.h"
#include "../../../platform/image_io.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace king::render::d3d11
{
namespace
{

template <typename T> void Release(T*& p)
{
    if (p) p->Release();
    p = nullptr;
}

// Share of texels that survive the shader's test (alpha of one half) after scaling.
float Coverage(const std::vector<float>& image, float scale)
{
    size_t kept = 0;
    for (size_t i = 3; i < image.size(); i += 4)
        kept += image[i] * scale >= 0.5f;
    return (float)kept / (float)(image.size() / 4);
}

// Mip levels of a cutout picture. Averaging thins out anything finer than a texel,
// which makes crowns fade and sparkle with distance, so each level's alpha is scaled
// until as much of it passes the test as did at full size.
std::vector<std::vector<uint8_t>> CutoutMips(std::vector<float> image, uint32_t width, uint32_t height)
{
    // Give the see-through texels their neighbours' colour, so filtering at a leaf's
    // edge does not pull in black.
    std::vector<uint8_t> filled(width * height);
    for (size_t i = 0; i < filled.size(); ++i)
        filled[i] = image[i * 4 + 3] > 0.2f;
    for (int pass = 0; pass < 12; ++pass)
    {
        std::vector<uint8_t> next = filled;
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
            {
                const size_t at = (size_t)y * width + x;
                if (filled[at]) continue;
                float sum[3] = {};
                int n = 0;
                for (int k = 0; k < 4; ++k)
                {
                    const uint32_t nx = (x + (k == 0 ? 1 : k == 1 ? width - 1 : 0)) % width;
                    const uint32_t ny = (y + (k == 2 ? 1 : k == 3 ? height - 1 : 0)) % height;
                    const size_t from = (size_t)ny * width + nx;
                    if (!filled[from]) continue;
                    for (int c = 0; c < 3; ++c) sum[c] += image[from * 4 + c];
                    ++n;
                }
                if (!n) continue;
                for (int c = 0; c < 3; ++c) image[at * 4 + c] = sum[c] / (float)n;
                next[at] = 1;
            }
        filled.swap(next);
    }

    const float target = Coverage(image, 1.0f);
    std::vector<std::vector<uint8_t>> levels;
    while (true)
    {
        float low = 0.25f, high = 6.0f;
        if (!levels.empty())
            for (int i = 0; i < 20; ++i)
            {
                const float mid = 0.5f * (low + high);
                (Coverage(image, mid) < target ? low : high) = mid;
            }
        const float scale = levels.empty() ? 1.0f : high;
        std::vector<uint8_t> bytes(image.size());
        for (size_t i = 0; i < image.size(); ++i)
            bytes[i] = (uint8_t)std::min((i % 4 == 3 ? image[i] * scale : image[i]) * 255.0f + 0.5f, 255.0f);
        levels.push_back(std::move(bytes));
        if (width == 1 && height == 1) return levels;

        const uint32_t w = std::max(width / 2, 1u), h = std::max(height / 2, 1u);
        std::vector<float> half((size_t)w * h * 4, 0.0f);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                float sum[4] = {}, weight = 0.0f;
                for (int k = 0; k < 4; ++k)
                {
                    const size_t from = ((size_t)std::min(y * 2 + k / 2, height - 1) * width + std::min(x * 2 + k % 2, width - 1)) * 4;
                    const float a = image[from + 3] + 0.001f;
                    for (int c = 0; c < 3; ++c) sum[c] += image[from + c] * a;
                    sum[3] += image[from + 3];
                    weight += a;
                }
                float* to = &half[((size_t)y * w + x) * 4];
                for (int c = 0; c < 3; ++c) to[c] = sum[c] / weight;
                to[3] = sum[3] * 0.25f;
            }
        image.swap(half);
        width = w;
        height = h;
    }
}

} // namespace

bool CutoutD3D11::Initialize(ID3D11Device* d, ShaderCache& cache, const std::wstring& surfacePath)
{
    std::string error;
    CompiledShader vs, vsShadow, vsMirrored;
    CompiledShader ps[4];
    const char* const pixels[4] = { "PSCardDepth", "PSCardShadow", "PSCardMain", "PSCardReflect" };
    ID3D11PixelShader** const made[4] = { &mPSDepth, &mPSShadow, &mPSMain, &mPSReflect };
    bool ok = cache.CompileVSFromFile(surfacePath.c_str(), "VSCardMain", {}, vs, &error) &&
              cache.CompileVSFromFile(surfacePath.c_str(), "VSCardShadow", {}, vsShadow, &error) &&
              cache.CompileVSFromFile(surfacePath.c_str(), "VSCardMirrored", {}, vsMirrored, &error);
    for (int i = 0; ok && i < 4; ++i)
        ok = cache.CompilePSFromFile(surfacePath.c_str(), pixels[i], {}, ps[i], &error) &&
             SUCCEEDED(d->CreatePixelShader(ps[i].bytecode->GetBufferPointer(), ps[i].bytecode->GetBufferSize(), nullptr, made[i]));
    if (!ok)
    {
        std::printf("Cutout shaders: %s\n", error.c_str());
        return false;
    }
    d->CreateVertexShader(vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize(), nullptr, &mVS);
    d->CreateVertexShader(vsShadow.bytecode->GetBufferPointer(), vsShadow.bytecode->GetBufferSize(), nullptr, &mVSShadow);
    d->CreateVertexShader(vsMirrored.bytecode->GetBufferPointer(), vsMirrored.bytecode->GetBufferSize(), nullptr, &mVSMirrored);

    // The engine's vertex and instance streams, and the card coordinates in a third.
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 5, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 6, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 7, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 11, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 12, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 80, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 13, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 96, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 14, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 112, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 128, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 8, DXGI_FORMAT_R32G32_FLOAT, 1, 144, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 9, DXGI_FORMAT_R32_UINT, 1, 152, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 10, DXGI_FORMAT_R32_UINT, 1, 156, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 2, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    d->CreateInputLayout(layout, (UINT)(sizeof(layout) / sizeof(layout[0])), vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize(), &mLayout);

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.FrontCounterClockwise = TRUE;
    rd.DepthClipEnable = TRUE;
    d->CreateRasterizerState(&rd, &mTwoSided);
    rd.ScissorEnable = TRUE;
    d->CreateRasterizerState(&rd, &mTwoSidedScissored);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxAnisotropy = 4;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    d->CreateSamplerState(&sd, &mSampler);

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d->CreateBuffer(&bd, nullptr, &mWind);
    d->CreateBuffer(&bd, nullptr, &mShadowWind);
    d->CreateBuffer(&bd, nullptr, &mStillWind);
    return mVS && mVSShadow && mVSMirrored && mLayout && mTwoSided && mTwoSidedScissored && mSampler && mWind && mShadowWind && mStillWind;
}

void CutoutD3D11::Shutdown()
{
    Release(mVS);
    Release(mVSShadow);
    Release(mVSMirrored);
    Release(mPSDepth);
    Release(mPSShadow);
    Release(mPSMain);
    Release(mPSReflect);
    Release(mLayout);
    Release(mTwoSided);
    Release(mTwoSidedScissored);
    Release(mSampler);
    Release(mWind);
    Release(mShadowWind);
    Release(mStillWind);
    Release(mAtlas);
    mAtlasPath.clear();
}

void CutoutD3D11::SetAtlas(ID3D11Device* d, const std::string& path)
{
    if (path == mAtlasPath) return;
    mAtlasPath = path;
    Release(mAtlas);
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
    if (path.empty() || !platform::DecodeImage(path, rgba, width, height))
    {
        if (!path.empty()) std::printf("Could not read the leaf atlas %s\n", path.c_str());
        return;
    }
    std::vector<float> image(rgba.size());
    for (size_t i = 0; i < rgba.size(); ++i)
        image[i] = (float)rgba[i] / 255.0f;
#if defined(__APPLE__)
    // ImageIO hands the colour back multiplied by alpha.
    for (size_t i = 0; i < image.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            image[i + c] = image[i + 3] > 0.0f ? std::min(image[i + c] / image[i + 3], 1.0f) : 0.0f;
#endif
    const std::vector<std::vector<uint8_t>> mips = CutoutMips(std::move(image), width, height);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.MipLevels = (UINT)mips.size();
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips.size());
    for (size_t i = 0; i < mips.size(); ++i)
    {
        init[i].pSysMem = mips[i].data();
        init[i].SysMemPitch = std::max(width >> i, 1u) * 4;
    }
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(d->CreateTexture2D(&td, init.data(), &texture))) return;
    d->CreateShaderResourceView(texture, nullptr, &mAtlas);
    texture->Release();
}

void CutoutD3D11::SetWind(ID3D11DeviceContext* ctx, float seconds, float strength)
{
    constexpr float kShadowRate = 12.0f;
    mWindStep = strength > 0.0f ? (uint32_t)(seconds * kShadowRate) : 0u;
    const float live[4] = { seconds, strength, mSeconds < 0.0f ? seconds : mSeconds, 0.0f };
    mSeconds = seconds;
    const float stepped[4] = { (float)mWindStep / kShadowRate, strength, 0.0f, 0.0f };
    const float still[4] = {};
    ctx->UpdateSubresource(mWind, 0, nullptr, live, 0, 0);
    ctx->UpdateSubresource(mShadowWind, 0, nullptr, stepped, 0, 0);
    ctx->UpdateSubresource(mStillWind, 0, nullptr, still, 0, 0);
    BindWind(ctx);
}

void CutoutD3D11::Bind(ID3D11DeviceContext* ctx, ID3D11VertexShader* vertex, ID3D11PixelShader* pixel) const
{
    ctx->IASetInputLayout(mLayout);
    ctx->VSSetShader(vertex, nullptr, 0);
    ctx->PSSetShader(pixel, nullptr, 0);
    ctx->PSSetShaderResources(3, 1, &mAtlas);
    ctx->PSSetSamplers(8, 1, &mSampler);
}

} // namespace king::render::d3d11
