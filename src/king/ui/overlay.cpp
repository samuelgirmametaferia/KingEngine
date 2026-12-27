#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace king::ui
{
namespace
{

// The classic 5x7 font for ASCII 32..126: five columns per glyph, bit 0 on top.
const uint8_t kFont[95][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},
    {0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},
    {0x08,0x2A,0x1C,0x2A,0x08},{0x08,0x08,0x3E,0x08,0x08},{0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},{0x00,0x08,0x14,0x22,0x41},{0x14,0x14,0x14,0x14,0x14},
    {0x41,0x22,0x14,0x08,0x00},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22},{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x01,0x01},{0x3E,0x41,0x41,0x51,0x32},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x04,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},
    {0x7F,0x20,0x18,0x20,0x7F},{0x63,0x14,0x08,0x14,0x63},{0x03,0x04,0x78,0x04,0x03},{0x61,0x51,0x49,0x45,0x43},{0x00,0x00,0x7F,0x41,0x41},
    {0x02,0x04,0x08,0x10,0x20},{0x41,0x41,0x7F,0x00,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},
    {0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},
    {0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},{0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
    {0x00,0x7F,0x10,0x28,0x44},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},{0x04,0x3F,0x44,0x40,0x20},
    {0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x08,0x04,0x08,0x10,0x08},
};
constexpr int kAtlasWidth = 95 * 6;
constexpr int kAtlasHeight = 8;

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

    std::vector<uint8_t> atlas(kAtlasWidth * kAtlasHeight * 4, 0);
    for (int g = 0; g < 95; ++g)
        for (int x = 0; x < 5; ++x)
            for (int y = 0; y < 7; ++y)
                if (kFont[g][x] & (1 << y))
                    std::memset(&atlas[((size_t)y * kAtlasWidth + g * 6 + x) * 4], 255, 4);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = kAtlasWidth;
    td.Height = kAtlasHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = atlas.data();
    init.SysMemPitch = kAtlasWidth * 4;
    if (FAILED(d->CreateTexture2D(&td, &init, &mFont)) || FAILED(d->CreateShaderResourceView(mFont, nullptr, &mFontSRV)))
        return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d->CreateBuffer(&bd, nullptr, &mCB);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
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
    const float u0 = glyph < 0 ? -1.0f : (float)(glyph * 6) / kAtlasWidth;
    const float u1 = glyph < 0 ? -1.0f : (float)(glyph * 6 + 5) / kAtlasWidth;
    const float v0 = 0.0f, v1 = glyph < 0 ? 0.0f : 7.0f / kAtlasHeight;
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

void Overlay::Write(float x, float y, const char* text, uint32_t rgba)
{
    for (; *text; ++text, x += 6.0f * mScale)
        if (*text > 32 && *text < 127)
            Quad(x, y, 5.0f * mScale, 7.0f * mScale, rgba, *text - 32);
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
    mWidth = 176.0f * mScale;
    mColumns = 1;
    mColumn = 0;
    mWidget = 0;
    mVertices.clear();
    Quad(0, 0, 0, 0, 0);      // full screen fade, sized in Render
    Quad(0, 0, 0, 0, kPanel); // sized in End
}

void Overlay::Heading(const char* text)
{
    mY += 3.0f * mScale;
    Write(mX, mY, text, kDim);
    mY += 10.0f * mScale;
}

void Overlay::Text(const char* text)
{
    Write(mX, mY, text, kInk);
    mY += 9.5f * mScale;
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
    const float between = 2.0f * mScale;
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
    const float h = 12.0f * mScale;
    Cell(h, 2.0f * mScale, x, y, w);
    const bool over = Hit(x, y, w, h);
    Quad(x, y, w, h, over ? kHover : kControl);
    Write(x + 4.0f * mScale, y + 2.5f * mScale, label, kInk);
    return over && mClicked;
}

bool Overlay::Toggle(const char* label, bool& value)
{
    float x, y, w;
    const float h = 10.0f * mScale;
    Cell(h, 0.0f, x, y, w);
    const bool over = Hit(x, y, w, h);
    if (over)
        Quad(x, y, w, h, kHover);
    Quad(x + 2.0f * mScale, y + 1.5f * mScale, 7.0f * mScale, 7.0f * mScale, kControl);
    if (value)
        Quad(x + 3.5f * mScale, y + 3.0f * mScale, 4.0f * mScale, 4.0f * mScale, kAccent);
    Write(x + 12.0f * mScale, y + 1.5f * mScale, label, value ? kInk : kDim);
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
        mY += 10.0f * mScale;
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
        const float h = 12.0f * mScale;
        Cell(h, 2.0f * mScale, x, y, w);
        const bool over = Hit(x, y, w, h);
        Quad(x, y, w, h, i == selected ? kAccent : over ? kHover : kControl);
        Write(x + (w - (float)std::strlen(names[i]) * 6.0f * mScale + mScale) * 0.5f, y + 2.5f * mScale, names[i], kInk);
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
