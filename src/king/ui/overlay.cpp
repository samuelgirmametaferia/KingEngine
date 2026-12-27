#include "overlay.h"
#include "font_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace king::ui
{
namespace
{

// The atlas holds the font at twice the size used at 1080p, and one smaller copy.
constexpr int kAtlasWidth = atlas::kColumns * atlas::kCellWidth;
constexpr int kAtlasHeight = atlas::kRows * atlas::kCellHeight;
constexpr float kTextSize = 9.5f; // font size in layout units

constexpr uint32_t kInk = 0xE8ECF2FF;
constexpr uint32_t kDim = 0x98A2B0FF;
constexpr uint32_t kPanel = 0x10141AD8;
constexpr uint32_t kControl = 0x2A3342FF;
constexpr uint32_t kHover = 0x3A475CFF;
constexpr uint32_t kAccent = 0x4C86C6FF;

template <class T>
void Release(T*& p)
{
    if (p)
    {
        p->Release();
        p = nullptr;
    }
}

} // namespace

bool Overlay::Initialize(render::d3d11::RenderDeviceD3D11& device, const std::wstring& shaderPath)
{
    Shutdown();
    ID3D11Device* d = device.Device();
    king::ShaderCache shaders(d);
    king::CompiledShader vs, ps;
    std::string error;
    if (!shaders.CompileVSFromFile(shaderPath.c_str(), "VSMain", {}, vs, &error) ||
        !shaders.CompilePSFromFile(shaderPath.c_str(), "PSMain", {}, ps, &error))
    {
        std::printf("Overlay: %s\n", error.c_str());
        return false;
    }
    d->CreateVertexShader(vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize(), nullptr, &mVS);
    d->CreatePixelShader(ps.bytecode->GetBufferPointer(), ps.bytecode->GetBufferSize(), nullptr, &mPS);

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    d->CreateInputLayout(layout, 3, vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize(), &mLayout);

    // Unpack the coverage into white texels, then box filter the half size level.
    std::vector<uint8_t> big((size_t)kAtlasWidth * kAtlasHeight * 4, 255);
    size_t at = 0;
    for (size_t i = 0; i + 1 < sizeof(atlas::kRuns); i += 2)
        for (int n = 0; n < atlas::kRuns[i] && at < (size_t)kAtlasWidth * kAtlasHeight; ++n)
            big[at++ * 4] = atlas::kRuns[i + 1];
    std::vector<uint8_t> half((size_t)(kAtlasWidth / 2) * (kAtlasHeight / 2) * 4, 255);
    for (int y = 0; y < kAtlasHeight / 2; ++y)
        for (int x = 0; x < kAtlasWidth / 2; ++x)
        {
            const size_t a = ((size_t)y * 2 * kAtlasWidth + x * 2) * 4, below = a + (size_t)kAtlasWidth * 4;
            half[((size_t)y * (kAtlasWidth / 2) + x) * 4] = (uint8_t)((big[a] + big[a + 4] + big[below] + big[below + 4] + 2) / 4);
        }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = kAtlasWidth;
    td.Height = kAtlasHeight;
    td.MipLevels = 2;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init[2] = { { big.data(), kAtlasWidth * 4, 0 }, { half.data(), kAtlasWidth * 2, 0 } };
    if (FAILED(d->CreateTexture2D(&td, init, &mFont)) || FAILED(d->CreateShaderResourceView(mFont, nullptr, &mFontSRV)))
        return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d->CreateBuffer(&bd, nullptr, &mCB);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    d->CreateSamplerState(&sd, &mSampler);

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    d->CreateBlendState(&blend, &mBlend);

    D3D11_DEPTH_STENCIL_DESC dd{};
    d->CreateDepthStencilState(&dd, &mNoDepth);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    d->CreateRasterizerState(&rd, &mRaster);
    return mVS && mPS && mLayout && mCB;
}

void Overlay::Shutdown()
{
    Release(mVS);
    Release(mPS);
    Release(mLayout);
    Release(mVB);
    Release(mCB);
    Release(mFontSRV);
    Release(mFont);
    Release(mSampler);
    Release(mBlend);
    Release(mNoDepth);
    Release(mRaster);
    mCapacity = 0;
}

void Overlay::Quad(float x, float y, float w, float h, uint32_t rgba, int glyph)
{
    Vertex v{};
    for (int i = 0; i < 4; ++i)
        v.color[i] = (float)((rgba >> (24 - i * 8)) & 0xFF) / 255.0f;
    float u0 = -1.0f, u1 = -1.0f, v0 = 0.0f, v1 = 0.0f;
    if (glyph >= 0)
    {
        u0 = (float)(glyph % atlas::kColumns * atlas::kCellWidth) / kAtlasWidth;
        u1 = u0 + (float)atlas::kCellWidth / kAtlasWidth;
        v0 = (float)(glyph / atlas::kColumns * atlas::kCellHeight) / kAtlasHeight;
        v1 = v0 + (float)atlas::kCellHeight / kAtlasHeight;
    }
    const float corners[6][4] = { { x, y, u0, v0 }, { x + w, y, u1, v0 }, { x, y + h, u0, v1 },
                                  { x, y + h, u0, v1 }, { x + w, y, u1, v0 }, { x + w, y + h, u1, v1 } };
    for (const auto& c : corners)
    {
        v.x = c[0];
        v.y = c[1];
        v.u = c[2];
        v.v = c[3];
        mVertices.push_back(v);
    }
}

float Overlay::TextWidth(const char* text) const
{
    const float k = kTextSize * mScale / (float)atlas::kEm;
    float width = 0.0f;
    for (; *text; ++text)
        if (*text >= 32 && *text < 127)
            width += atlas::kAdvance[*text - 32] * k;
    return width;
}

// y is the top of the capitals, which sit 7 units tall.
void Overlay::Write(float x, float y, const char* text, uint32_t rgba)
{
    const float k = kTextSize * mScale / (float)atlas::kEm;
    const float top = std::round(y + 7.0f * mScale - (float)atlas::kBaseline * k);
    for (; *text; ++text)
    {
        if (*text < 32 || *text >= 127)
            continue;
        if (*text > 32)
            Quad(std::round(x - (float)atlas::kOriginX * k), top, (float)atlas::kCellWidth * k, (float)atlas::kCellHeight * k, rgba, *text - 32);
        x += atlas::kAdvance[*text - 32] * k;
    }
}

bool Overlay::Hit(float x, float y, float w, float h) const
{
    return mPointer.x >= x && mPointer.x < x + w && mPointer.y >= y && mPointer.y < y + h;
}

void Overlay::Begin(const Pointer& pointer, uint32_t width, uint32_t height)
{
    mPointer = pointer;
    mClicked = pointer.down && !mWasDown;
    mWasDown = pointer.down;
    if (!pointer.down)
        mDragging = -1;
    mScale = std::max(2.0f, std::floor((float)height / 540.0f + 0.5f));
    mScreenWidth = (float)std::max(width, 1u);
    mScreenHeight = (float)std::max(height, 1u);
    mX = 8.0f * mScale;
    mY = 8.0f * mScale;
    mWidth = 190.0f * mScale;
    mColumns = 1;
    mColumn = 0;
    mWidget = 0;
    mVertices.clear();
    Quad(0, 0, 0, 0, 0);      // full screen fade, sized in Render
    Quad(0, 0, 0, 0, kPanel); // sized in End
}

void Overlay::Heading(const char* text)
{
    mY += 5.0f * mScale;
    Write(mX, mY, text, kDim);
    mY += 12.0f * mScale;
}

void Overlay::Text(const char* text)
{
    Write(mX, mY, text, kInk);
    mY += 11.5f * mScale;
}

void Overlay::Columns(int columns)
{
    if (mColumn > 0)
        mY += mRowHeight;
    mColumns = std::max(columns, 1);
    mColumn = 0;
}

void Overlay::Cell(float height, float gap, float& x, float& y, float& width)
{
    const float between = 3.0f * mScale;
    width = (mWidth - between * (float)(mColumns - 1)) / (float)mColumns;
    x = mX + (width + between) * (float)mColumn;
    y = mY;
    mRowHeight = height + gap;
    if (++mColumn >= mColumns)
    {
        mColumn = 0;
        mY += mRowHeight;
    }
}

bool Overlay::Button(const char* label)
{
    float x, y, w;
    const float h = 14.0f * mScale;
    Cell(h, 3.0f * mScale, x, y, w);
    const bool over = Hit(x, y, w, h);
    Quad(x, y, w, h, over ? kHover : kControl);
    Write(x + (w - TextWidth(label)) * 0.5f, y + 3.5f * mScale, label, kInk);
    return over && mClicked;
}

bool Overlay::Toggle(const char* label, bool& value)
{
    float x, y, w;
    const float h = 12.0f * mScale;
    Cell(h, 0.0f, x, y, w);
    const bool over = Hit(x, y, w, h);
    if (over)
        Quad(x, y, w, h, kHover);
    Quad(x + 2.0f * mScale, y + 2.5f * mScale, 7.0f * mScale, 7.0f * mScale, kControl);
    if (value)
        Quad(x + 3.5f * mScale, y + 4.0f * mScale, 4.0f * mScale, 4.0f * mScale, kAccent);
    Write(x + 13.0f * mScale, y + 2.5f * mScale, label, value ? kInk : kDim);
    if (!(over && mClicked))
        return false;
    value = !value;
    return true;
}

bool Overlay::Slider(const char* label, float& value, float lo, float hi)
{
    if (*label)
    {
        Write(mX, mY, label, kInk);
        mY += 13.0f * mScale;
    }
    const int id = mWidget++;
    const float h = 9.0f * mScale;
    if (mClicked && Hit(mX, mY, mWidth, h))
        mDragging = id;
    bool changed = false;
    if (mDragging == id)
    {
        const float next = lo + (hi - lo) * std::min(std::max((mPointer.x - mX) / mWidth, 0.0f), 1.0f);
        changed = std::fabs(next - value) > 1e-4f;
        value = next;
    }
    const float t = std::min(std::max((value - lo) / (hi - lo), 0.0f), 1.0f);
    Quad(mX, mY + 3.0f * mScale, mWidth, 3.0f * mScale, kControl);
    Quad(mX, mY + 3.0f * mScale, mWidth * t, 3.0f * mScale, kAccent);
    Quad(mX + mWidth * t - 2.0f * mScale, mY, 4.0f * mScale, h, kInk);
    mY += h + 3.0f * mScale;
    return changed;
}

int Overlay::Choice(const char* const* names, int count, int selected, int columns)
{
    Columns(columns > 0 ? columns : count);
    int clicked = -1;
    for (int i = 0; i < count; ++i)
    {
        float x, y, w;
        const float h = 14.0f * mScale;
        Cell(h, 3.0f * mScale, x, y, w);
        const bool over = Hit(x, y, w, h);
        Quad(x, y, w, h, i == selected ? kAccent : over ? kHover : kControl);
        Write(x + (w - TextWidth(names[i])) * 0.5f, y + 3.5f * mScale, names[i], kInk);
        if (over && mClicked)
            clicked = i;
    }
    Columns(1);
    return clicked;
}

void Overlay::End()
{
    mPanelRight = mX + mWidth + 8.0f * mScale;
    mPanelBottom = mY + 5.0f * mScale;
    const float corners[6][2] = { { 0, 0 }, { mPanelRight, 0 }, { 0, mPanelBottom }, { 0, mPanelBottom }, { mPanelRight, 0 }, { mPanelRight, mPanelBottom } };
    for (size_t i = 0; i < 6 && i + 6 < mVertices.size(); ++i)
    {
        mVertices[i + 6].x = corners[i][0];
        mVertices[i + 6].y = corners[i][1];
    }
}

void Overlay::Render(render::d3d11::RenderDeviceD3D11& device, bool panel)
{
    ID3D11DeviceContext* ctx = device.Context();
    if (!mVS || mVertices.size() < 12 || !device.RTV() || (!panel && mFade <= 0.0f))
        return;

    const float corners[6][2] = { { 0, 0 }, { mScreenWidth, 0 }, { 0, mScreenHeight }, { 0, mScreenHeight }, { mScreenWidth, 0 }, { mScreenWidth, mScreenHeight } };
    for (int i = 0; i < 6; ++i)
    {
        mVertices[i].x = corners[i][0];
        mVertices[i].y = corners[i][1];
        mVertices[i].color[3] = std::min(std::max(mFade, 0.0f), 1.0f);
    }
    const size_t count = panel ? mVertices.size() : 6;

    if (mVertices.size() > mCapacity)
    {
        Release(mVB);
        mCapacity = mVertices.size() * 2;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = (UINT)(mCapacity * sizeof(Vertex));
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device.Device()->CreateBuffer(&bd, nullptr, &mVB)))
        {
            mCapacity = 0;
            return;
        }
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(mVB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        return;
    std::memcpy(mapped.pData, mVertices.data(), mVertices.size() * sizeof(Vertex));
    ctx->Unmap(mVB, 0);
    if (SUCCEEDED(ctx->Map(mCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        const float screen[4] = { 1.0f / mScreenWidth, 1.0f / mScreenHeight, 0.0f, 0.0f };
        std::memcpy(mapped.pData, screen, sizeof(screen));
        ctx->Unmap(mCB, 0);
    }

    ID3D11RenderTargetView* rtv = device.RTV();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->RSSetViewports(1, &device.Viewport());
    ctx->RSSetState(mRaster);
    ctx->OMSetDepthStencilState(mNoDepth, 0);
    const float factor[4] = {};
    ctx->OMSetBlendState(mBlend, factor, 0xFFFFFFFFu);
    ctx->IASetInputLayout(mLayout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT stride = sizeof(Vertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, &mVB, &stride, &offset);
    ctx->VSSetShader(mVS, nullptr, 0);
    ctx->PSSetShader(mPS, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &mCB);
    ctx->PSSetShaderResources(0, 1, &mFontSRV);
    ctx->PSSetSamplers(0, 1, &mSampler);
    ctx->Draw((UINT)count, 0);
    ID3D11ShaderResourceView* none = nullptr;
    ctx->PSSetShaderResources(0, 1, &none);
    ctx->OMSetBlendState(nullptr, factor, 0xFFFFFFFFu);
}

} // namespace king::ui
