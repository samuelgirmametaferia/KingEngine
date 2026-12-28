#pragma once

#include "d3d11.h"

// Shaders are translated at build time, so "compiling" looks the entry point up
// in the embedded table and returns a blob that names it.

struct ID3DBlob : IUnknown
{
    virtual void* GetBufferPointer() = 0;
    virtual SIZE_T GetBufferSize() = 0;
};
struct ID3DInclude;
struct D3D_SHADER_MACRO { LPCSTR Name; LPCSTR Definition; };

#define D3D_COMPILE_STANDARD_FILE_INCLUDE ((ID3DInclude*)(uintptr_t)1)
#define D3DCOMPILE_DEBUG (1 << 0)
#define D3DCOMPILE_SKIP_OPTIMIZATION (1 << 2)
#define D3DCOMPILE_ENABLE_STRICTNESS (1 << 11)

enum D3D_SHADER_INPUT_TYPE { D3D_SIT_CBUFFER = 0, D3D_SIT_TEXTURE = 2, D3D_SIT_SAMPLER = 3 };

struct D3D11_SHADER_DESC { UINT ConstantBuffers, BoundResources; };
struct D3D11_SHADER_INPUT_BIND_DESC { LPCSTR Name; D3D_SHADER_INPUT_TYPE Type; UINT BindPoint, BindCount; };
struct D3D11_SHADER_BUFFER_DESC { LPCSTR Name; UINT Size; };

struct ID3D11ShaderReflectionConstantBuffer
{
    virtual HRESULT GetDesc(D3D11_SHADER_BUFFER_DESC* out) = 0;
};
struct ID3D11ShaderReflection : IUnknown
{
    virtual HRESULT GetDesc(D3D11_SHADER_DESC* out) = 0;
    virtual HRESULT GetResourceBindingDesc(UINT index, D3D11_SHADER_INPUT_BIND_DESC* out) = 0;
    virtual ID3D11ShaderReflectionConstantBuffer* GetConstantBufferByIndex(UINT index) = 0;
};
inline constexpr GUID IID_ID3D11ShaderReflection{};

HRESULT D3DCompileFromFile(LPCWSTR path, const D3D_SHADER_MACRO* defines, ID3DInclude* include,
    LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors);
HRESULT D3DCreateBlob(SIZE_T size, ID3DBlob** out);
HRESULT D3DReflect(const void* code, SIZE_T size, REFIID iid, void** out);
