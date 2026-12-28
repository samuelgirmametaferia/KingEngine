// Alpha cutout surfaces: leaf cards drawn from a texture with holes in it. A mesh
// is a cutout mesh when it carries card coordinates (Mesh::card). The same texture
// cuts it out in the depth prepass, the shadow maps and the mirrored view, so the
// lighting pass shades each visible pixel once.
#pragma once

#include <d3d11.h>

#include <cstdint>
#include <string>

namespace king
{
class ShaderCache;
}

namespace king::render::d3d11
{

class CutoutD3D11
{
public:
    CutoutD3D11() = default;
    ~CutoutD3D11() { Shutdown(); }
    CutoutD3D11(const CutoutD3D11&) = delete;
    CutoutD3D11& operator=(const CutoutD3D11&) = delete;

    bool Initialize(ID3D11Device* device, ShaderCache& cache, const std::wstring& surfacePath);
    void Shutdown();
    // Loads the atlas once per path, building mip levels that keep its coverage.
    void SetAtlas(ID3D11Device* device, const std::string& path);
    bool Ready() const { return mAtlas && mLayout; }

    // Binds what every pass needs; `pixel` is one of the shaders below.
    void Bind(ID3D11DeviceContext* context, ID3D11VertexShader* vertex, ID3D11PixelShader* pixel) const;
    // Moves the wind clock on; call once a frame, before anything is drawn.
    void SetWind(ID3D11DeviceContext* context, float seconds, float strength);
    // The clock the vertex shaders read in the camera and mirror passes.
    void BindWind(ID3D11DeviceContext* context) const { context->VSSetConstantBuffers(3, 1, &mWind); }
    // Only the nearest cascade follows the wind, in steps; the wider ones are too
    // coarse to show it and can then be kept from frame to frame.
    void BindShadow(ID3D11DeviceContext* context, uint32_t cascade) const
    {
        context->VSSetConstantBuffers(3, 1, cascade == 0 ? &mShadowWind : &mStillWind);
        Bind(context, mVSShadow, mPSShadow);
    }
    // Changes when the shadows' wind has moved on.
    uint32_t WindStep() const { return mWindStep; }

    ID3D11VertexShader* Vertex() const { return mVS; }
    ID3D11VertexShader* MirroredVertex() const { return mVSMirrored; }
    ID3D11PixelShader* Depth() const { return mPSDepth; }
    ID3D11PixelShader* Lit() const { return mPSMain; }
    ID3D11PixelShader* Mirrored() const { return mPSReflect; }
    ID3D11RasterizerState* TwoSided() const { return mTwoSided; }
    ID3D11RasterizerState* TwoSidedScissored() const { return mTwoSidedScissored; }

private:
    ID3D11VertexShader* mVS = nullptr;
    ID3D11VertexShader* mVSShadow = nullptr;
    ID3D11VertexShader* mVSMirrored = nullptr;
    ID3D11PixelShader* mPSDepth = nullptr;
    ID3D11PixelShader* mPSShadow = nullptr;
    ID3D11PixelShader* mPSMain = nullptr;
    ID3D11PixelShader* mPSReflect = nullptr;
    ID3D11InputLayout* mLayout = nullptr;
    ID3D11RasterizerState* mTwoSided = nullptr;
    ID3D11RasterizerState* mTwoSidedScissored = nullptr;
    ID3D11SamplerState* mSampler = nullptr;
    ID3D11ShaderResourceView* mAtlas = nullptr;
    std::string mAtlasPath;
    ID3D11Buffer* mWind = nullptr;
    ID3D11Buffer* mShadowWind = nullptr;
    ID3D11Buffer* mStillWind = nullptr;
    uint32_t mWindStep = 0;
    float mSeconds = -1.0f;
};

} // namespace king::render::d3d11
