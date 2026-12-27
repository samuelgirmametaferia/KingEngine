// Alpha cutout surfaces: leaf cards drawn from a texture with holes in it. A mesh
// is a cutout mesh when it carries card coordinates (Mesh::card). The same texture
// cuts it out in the depth prepass, the shadow maps and the mirrored view, so the
// lighting pass shades each visible pixel once.
#pragma once

#include <d3d11.h>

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
    void BindShadow(ID3D11DeviceContext* context) const { Bind(context, mVSShadow, mPSShadow); }

    ID3D11VertexShader* Vertex() const { return mVS; }
    ID3D11PixelShader* Depth() const { return mPSDepth; }
    ID3D11PixelShader* Lit() const { return mPSMain; }
    ID3D11PixelShader* Mirrored() const { return mPSReflect; }
    // The lit pass shades only what the prepass kept: depth must be equal, not merely nearer.
    ID3D11DepthStencilState* SameDepth() const { return mSameDepth; }
    ID3D11RasterizerState* TwoSided() const { return mTwoSided; }
    ID3D11RasterizerState* TwoSidedScissored() const { return mTwoSidedScissored; }

private:
    ID3D11VertexShader* mVS = nullptr;
    ID3D11VertexShader* mVSShadow = nullptr;
    ID3D11PixelShader* mPSDepth = nullptr;
    ID3D11PixelShader* mPSShadow = nullptr;
    ID3D11PixelShader* mPSMain = nullptr;
    ID3D11PixelShader* mPSReflect = nullptr;
    ID3D11InputLayout* mLayout = nullptr;
    ID3D11RasterizerState* mTwoSided = nullptr;
    ID3D11RasterizerState* mTwoSidedScissored = nullptr;
    ID3D11SamplerState* mSampler = nullptr;
    ID3D11DepthStencilState* mSameDepth = nullptr;
    ID3D11ShaderResourceView* mAtlas = nullptr;
    std::string mAtlasPath;
};

} // namespace king::render::d3d11
