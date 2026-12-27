#pragma once

#include <d3d11.h>

#include "gl_api.h"
#include "shader_table.h"

#include <string>
#include <vector>

namespace king::gfx
{

// Bindings keep their objects alive, as in D3D.
template <class T>
class Ref
{
public:
    Ref() = default;
    Ref(T* p) : mPtr(p) { if (mPtr) mPtr->AddRef(); }
    Ref(const Ref& o) : Ref(o.mPtr) {}
    ~Ref() { if (mPtr) mPtr->Release(); }
    Ref& operator=(T* p)
    {
        if (p) p->AddRef();
        if (mPtr) mPtr->Release();
        mPtr = p;
        return *this;
    }
    Ref& operator=(const Ref& o) { return *this = o.mPtr; }
    static Ref Adopt(T* p)
    {
        Ref r;
        r.mPtr = p;
        return r;
    }
    T* get() const { return mPtr; }
    T* operator->() const { return mPtr; }
    T& operator*() const { return *mPtr; }
    explicit operator bool() const { return mPtr != nullptr; }

private:
    T* mPtr = nullptr;
};

struct FormatInfo
{
    GLint internal = 0;
    GLenum format = 0;
    GLenum type = 0;
    UINT bytes = 0;
    bool depth = false;
    bool stencil = false;
    bool float32 = false;
};

struct Buffer final : ID3D11Buffer
{
    ~Buffer() override;
    D3D11_BUFFER_DESC desc{};
    UINT allocated = 0;
    GLuint name = 0;
    GLenum target = 0;
    GLenum usage = 0;
    std::vector<uint8_t> cpu;
};

struct Texture final : ID3D11Texture2D
{
    ~Texture() override;
    D3D11_TEXTURE2D_DESC desc{};
    FormatInfo format;
    GLuint name = 0;
    GLenum target = 0;
    int levels = 1;
    std::vector<uint8_t> cpu; // staging textures only
};

struct RenderTargetView final : ID3D11RenderTargetView { Ref<Texture> texture; int level = 0; int layer = 0; };
struct DepthStencilView final : ID3D11DepthStencilView { Ref<Texture> texture; int level = 0; int layer = 0; };
struct ShaderResourceView final : ID3D11ShaderResourceView { Ref<Texture> texture; };

struct SamplerState final : ID3D11SamplerState
{
    ~SamplerState() override;
    D3D11_SAMPLER_DESC desc{};
    GLuint variants[2][2] = {};
};
struct BlendState final : ID3D11BlendState { D3D11_BLEND_DESC desc{}; };
struct RasterizerState final : ID3D11RasterizerState { D3D11_RASTERIZER_DESC desc{}; };
struct DepthStencilState final : ID3D11DepthStencilState { D3D11_DEPTH_STENCIL_DESC desc{}; };

struct InputElement
{
    std::string semantic;
    UINT semanticIndex = 0;
    UINT slot = 0;
    UINT offset = 0;
    GLint components = 0;
    GLenum type = 0;
    GLboolean normalized = GL_FALSE;
    bool integer = false;
    bool perInstance = false;
    UINT stepRate = 0;
};
struct InputLayout final : ID3D11InputLayout { std::vector<InputElement> elements; };
struct VertexShader final : ID3D11VertexShader { const ShaderEntry* entry = nullptr; };
struct PixelShader final : ID3D11PixelShader { const ShaderEntry* entry = nullptr; };
struct Query final : ID3D11Query {};

FormatInfo DescribeFormat(DXGI_FORMAT format, UINT bindFlags);
Texture* CreateTexture(const D3D11_TEXTURE2D_DESC& desc, const D3D11_SUBRESOURCE_DATA* init);
void AllocateStorage(Texture& texture, const D3D11_SUBRESOURCE_DATA* init);
void UploadTexels(const Texture& texture, int level, int layer, const void* data, UINT rowPitch);
const ShaderEntry* EntryFromBytecode(const void* code, SIZE_T size);

} // namespace king::gfx
