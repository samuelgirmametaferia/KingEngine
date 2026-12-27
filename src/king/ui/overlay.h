// A small immediate mode control panel: text, buttons, toggles and a slider, drawn
// with a built-in anti-aliased font. Widgets are declared every frame between Begin and End.
#pragma once

#include "../render/shader.h"
#include "../render/d3d11/render_device_d3d11.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace king::ui
{

class Overlay
{
public:
    struct Pointer
    {
        float x = -1.0f; // render target pixels
        float y = -1.0f;
        bool down = false;
    };

    ~Overlay() { Shutdown(); }

    bool Initialize(render::d3d11::RenderDeviceD3D11& device, const std::wstring& shaderPath);
    void Shutdown();

    void Begin(const Pointer& pointer, uint32_t width, uint32_t height);
    void Heading(const char* text);
    void Text(const char* text);
    bool Button(const char* label);
    bool Toggle(const char* label, bool& value);
    bool Slider(const char* label, float& value, float lo, float hi);
    // A grid of buttons; returns the one clicked, or -1.
    int Choice(const char* const* names, int count, int selected, int columns = 0);
    // Lay the following buttons and toggles side by side; 1 ends it.
    void Columns(int columns);
    void End();
    // Covers the whole frame with black at the given opacity, under the panel.
    void Fade(float opacity) { mFade = opacity; }
    void Render(render::d3d11::RenderDeviceD3D11& device, bool panel);

    // Whether the point lies on the panel as last laid out.
    bool Contains(float x, float y) const { return x >= 0 && y >= 0 && x < mPanelRight && y < mPanelBottom; }
    void Hide() { mPanelRight = mPanelBottom = 0.0f; }

private:
    struct Vertex
    {
        float x, y, u, v;
        float color[4];
    };

    void Quad(float x, float y, float w, float h, uint32_t rgba, int glyph = -1);
    void Write(float x, float y, const char* text, uint32_t rgba);
    float TextWidth(const char* text) const;
    bool Hit(float x, float y, float w, float h) const;
    // Claims the next cell of the current row.
    void Cell(float height, float gap, float& x, float& y, float& width);

    ID3D11VertexShader* mVS = nullptr;
    ID3D11PixelShader* mPS = nullptr;
    ID3D11InputLayout* mLayout = nullptr;
    ID3D11Buffer* mVB = nullptr;
    ID3D11Buffer* mCB = nullptr;
    ID3D11Texture2D* mFont = nullptr;
    ID3D11ShaderResourceView* mFontSRV = nullptr;
    ID3D11SamplerState* mSampler = nullptr;
    ID3D11BlendState* mBlend = nullptr;
    ID3D11DepthStencilState* mNoDepth = nullptr;
    ID3D11RasterizerState* mRaster = nullptr;
    size_t mCapacity = 0;

    std::vector<Vertex> mVertices;
    Pointer mPointer;
    bool mWasDown = false;
    bool mClicked = false;
    float mScale = 2.0f;
    float mX = 0.0f;
    float mY = 0.0f;
    float mWidth = 0.0f;
    float mPanelRight = 0.0f;
    float mPanelBottom = 0.0f;
    float mScreenWidth = 1.0f;
    float mScreenHeight = 1.0f;
    float mFade = 0.0f;
    int mColumns = 1;
    int mColumn = 0;
    float mRowHeight = 0.0f;
    int mWidget = 0;
    int mDragging = -1;
};

} // namespace king::ui
