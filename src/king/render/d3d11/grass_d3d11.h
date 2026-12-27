#pragma once

#include "../cinematic.h"
#include "render_device_d3d11.h"

#include "../../math/types.h"
#include "../shader.h"

#include <d3d11.h>

#include <string>
#include <vector>

namespace king::render::d3d11
{

// Grass blades generated in the vertex shader. The CPU only picks which tiles around
// the viewer to draw and how many blades each needs; blade positions, height, wind
// and thinning with distance are all worked out per vertex from the field's map.
class GrassD3D11
{
public:
    GrassD3D11() = default;
    ~GrassD3D11() { Shutdown(); }
    GrassD3D11(const GrassD3D11&) = delete;
    GrassD3D11& operator=(const GrassD3D11&) = delete;

    bool Initialize(ID3D11Device* device, king::ShaderCache& cache, const std::wstring& shaderPath);
    void Shutdown();

    // Draws with the caller's pixel shader, targets and lighting state bound.
    void Draw(ID3D11DeviceContext* ctx, ID3D11Device* device, const GrassField& field, const Mat4x4& viewProj,
              const Float3& eye, float seconds, RenderQuality quality);

private:
    static constexpr int kTilesPerDraw = 256;
    static constexpr int kLevels = 6; // each draws half as many blades as the one before
    static constexpr float kTile = 4.0f;

    struct Constants
    {
        float map[4];    // origin x, z, one over size x, z
        float params[4]; // seconds, tile size, blades in a full tile, far limit
        float tiles[kTilesPerDraw][4];
    };

    bool Upload(ID3D11Device* device, const GrassField& field);

    ID3D11VertexShader* mVS = nullptr;
    ID3D11Buffer* mConstants = nullptr;
    ID3D11RasterizerState* mTwoSided = nullptr;
    ID3D11SamplerState* mPoint = nullptr;
    ID3D11Texture2D* mMap = nullptr;
    ID3D11ShaderResourceView* mMapSRV = nullptr;
    uint32_t mVersion = 0;
    int mTilesX = 0, mTilesZ = 0;
    std::vector<uint8_t> mOccupied;
};

} // namespace king::render::d3d11
