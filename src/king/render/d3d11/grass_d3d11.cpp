#include "grass_d3d11.h"

#include "../../scene/frustum.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace king::render::d3d11
{

namespace
{
template <class T>
void Release(T*& p)
{
    if (p)
        p->Release();
    p = nullptr;
}
} // namespace

bool GrassD3D11::Initialize(ID3D11Device* device, king::ShaderCache& cache, const std::wstring& shaderPath)
{
    king::CompiledShader vs;
    std::string error;
    if (!cache.CompileVSFromFile(shaderPath.c_str(), "VSGrass", {}, vs, &error) ||
        FAILED(device->CreateVertexShader(vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize(), nullptr, &mVS)))
    {
        std::printf("Grass: %s\n", error.c_str());
        return false;
    }

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(Constants);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE; // a blade is seen from both sides
    rs.DepthClipEnable = TRUE;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;

    return SUCCEEDED(device->CreateBuffer(&bd, nullptr, &mConstants)) && SUCCEEDED(device->CreateRasterizerState(&rs, &mTwoSided)) &&
           SUCCEEDED(device->CreateSamplerState(&sd, &mPoint));
}

void GrassD3D11::Shutdown()
{
    Release(mVS);
    Release(mConstants);
    Release(mTwoSided);
    Release(mPoint);
    Release(mMapSRV);
    Release(mMap);
    mVersion = 0;
}

bool GrassD3D11::Upload(ID3D11Device* device, const GrassField& field)
{
    Release(mMapSRV);
    Release(mMap);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)field.width;
    td.Height = (UINT)field.depth;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{ field.texels.data(), (UINT)field.width * 4u, 0 };
    if (FAILED(device->CreateTexture2D(&td, &init, &mMap)) || FAILED(device->CreateShaderResourceView(mMap, nullptr, &mMapSRV)))
        return false;

    mTilesX = (int)std::ceil((float)field.width * field.cellSize / kTile);
    mTilesZ = (int)std::ceil((float)field.depth * field.cellSize / kTile);
    mOccupied.assign((size_t)mTilesX * mTilesZ, 0);
    for (int j = 0; j < field.depth; ++j)
        for (int i = 0; i < field.width; ++i)
            if (field.texels[((size_t)j * field.width + i) * 4])
                mOccupied[(size_t)((float)j * field.cellSize / kTile) * mTilesX + (size_t)((float)i * field.cellSize / kTile)] = 1;
    mVersion = field.version;
    return true;
}

void GrassD3D11::Draw(ID3D11DeviceContext* ctx, ID3D11Device* device, const GrassField& field, const Mat4x4& viewProj,
                      const Float3& eye, float seconds, RenderQuality quality)
{
    if (!mVS || field.texels.empty() || (field.version != mVersion && !Upload(device, field)))
        return;

    // Blades in a tile at full density, and how far blades reach before only the
    // ground texture is left.
    const uint32_t full = quality == RenderQuality::High ? 10000u : quality == RenderQuality::Medium ? 8000u : 3000u;
    const float reach = quality == RenderQuality::High ? 50.0f : quality == RenderQuality::Medium ? 40.0f : 30.0f;

    const Frustum frustum = Frustum::FromViewProjection(viewProj);
    std::vector<std::pair<float, float>> levels[kLevels];
    const int first = std::max((int)std::floor((eye.x - reach - field.originX) / kTile), 0);
    const int last = std::min((int)std::floor((eye.x + reach - field.originX) / kTile), mTilesX - 1);
    const int near = std::max((int)std::floor((eye.z - reach - field.originZ) / kTile), 0);
    const int far = std::min((int)std::floor((eye.z + reach - field.originZ) / kTile), mTilesZ - 1);
    for (int j = near; j <= far; ++j)
        for (int i = first; i <= last; ++i)
        {
            if (!mOccupied[(size_t)j * mTilesX + i])
                continue;
            const float x = field.originX + (float)i * kTile, z = field.originZ + (float)j * kTile;
            const float dx = std::max({ x - eye.x, eye.x - x - kTile, 0.0f });
            const float dz = std::max({ z - eye.z, eye.z - z - kTile, 0.0f });
            const float d = std::sqrt(dx * dx + eye.y * eye.y + dz * dz);
            if (d > reach || !frustum.Intersects(AABB{ { x - 0.3f, 0.0f, z - 0.3f }, { x + kTile + 0.3f, 0.6f, z + kTile + 0.3f } }))
                continue;
            // The same curve as the shader, evaluated at the nearest point.
            const float keep = std::min(std::pow(10.0f / std::max(d, 0.1f), 1.4f), 1.0f);
            int level = 0;
            while (level + 1 < kLevels && keep * (float)full <= (float)(full >> (level + 1)))
                ++level;
            levels[level].push_back({ x, z });
        }

    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(mVS, nullptr, 0);
    ctx->VSSetShaderResources(1, 1, &mMapSRV);
    ctx->VSSetSamplers(0, 1, &mPoint);
    ctx->RSSetState(mTwoSided);

    // Near tiles first, so they hide the rest before it is shaded.
    auto nearer = [&](const std::pair<float, float>& a, const std::pair<float, float>& b) {
        auto from = [&](const std::pair<float, float>& t) {
            return std::hypot(t.first + 0.5f * kTile - eye.x, t.second + 0.5f * kTile - eye.z);
        };
        return from(a) < from(b);
    };
    for (auto& tiles : levels)
        std::sort(tiles.begin(), tiles.end(), nearer);

    for (int level = 0; level < kLevels; ++level)
        for (size_t start = 0; start < levels[level].size(); start += kTilesPerDraw)
        {
            const size_t count = std::min(levels[level].size() - start, (size_t)kTilesPerDraw);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(mConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            Constants& c = *static_cast<Constants*>(mapped.pData);
            c.map[0] = field.originX;
            c.map[1] = field.originZ;
            c.map[2] = 1.0f / ((float)field.width * field.cellSize);
            c.map[3] = 1.0f / ((float)field.depth * field.cellSize);
            c.params[0] = seconds;
            c.params[1] = kTile;
            c.params[2] = (float)full;
            c.params[3] = reach;
            for (size_t k = 0; k < count; ++k)
            {
                const auto [x, z] = levels[level][start + k];
                // A fixed offset per tile keeps neighbours from repeating.
                const float a = std::sin(x * 12.9898f + z * 78.233f) * 43758.5453f;
                const float b = std::sin(x * 39.3468f + z * 11.135f) * 24634.6345f;
                c.tiles[k][0] = x;
                c.tiles[k][1] = z;
                c.tiles[k][2] = a - std::floor(a);
                c.tiles[k][3] = b - std::floor(b);
            }
            ctx->Unmap(mConstants, 0);
            ctx->VSSetConstantBuffers(7, 1, &mConstants);
            ctx->DrawInstanced((full >> level) * 6u, (UINT)count, 0, 0);
        }
}

} // namespace king::render::d3d11
