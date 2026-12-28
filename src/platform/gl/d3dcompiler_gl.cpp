// "Compilation" against the shaders translated at build time.

#include <d3dcompiler.h>

#include "d3d_objects.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace
{

// A blob's bytes are this tag followed by an index into the shader table.
constexpr char kTag[4] = { 'K', 'S', 'H', 'D' };

class Blob final : public ID3DBlob
{
public:
    explicit Blob(SIZE_T size) : mData(size) {}
    void* GetBufferPointer() override { return mData.data(); }
    SIZE_T GetBufferSize() override { return mData.size(); }

private:
    std::vector<uint8_t> mData;
};

class Reflection final : public ID3D11ShaderReflection
{
public:
    explicit Reflection(const king::gfx::ShaderEntry& entry)
    {
        for (int i = 0; i < entry.cbufferCount; ++i)
        {
            const auto& cb = entry.cbuffers[i];
            mBuffers.push_back({ cb.name, static_cast<UINT>(cb.size) });
            mResources.push_back({ cb.name, D3D_SIT_CBUFFER, static_cast<UINT>(cb.slot), 1 });
        }
        for (int i = 0; i < entry.textureCount; ++i)
        {
            const auto& t = entry.textures[i];
            mResources.push_back({ t.name, D3D_SIT_TEXTURE, static_cast<UINT>(t.textureSlot), 1 });
        }
    }

    HRESULT GetDesc(D3D11_SHADER_DESC* out) override
    {
        *out = { static_cast<UINT>(mBuffers.size()), static_cast<UINT>(mResources.size()) };
        return S_OK;
    }
    HRESULT GetResourceBindingDesc(UINT index, D3D11_SHADER_INPUT_BIND_DESC* out) override
    {
        if (index >= mResources.size())
            return E_INVALIDARG;
        *out = mResources[index];
        return S_OK;
    }
    ID3D11ShaderReflectionConstantBuffer* GetConstantBufferByIndex(UINT index) override
    {
        return index < mBuffers.size() ? &mBuffers[index] : nullptr;
    }

private:
    struct ConstantBuffer final : ID3D11ShaderReflectionConstantBuffer
    {
        ConstantBuffer(const char* n, UINT s) : name(n), size(s) {}
        HRESULT GetDesc(D3D11_SHADER_BUFFER_DESC* out) override
        {
            *out = { name, size };
            return S_OK;
        }
        const char* name;
        UINT size;
    };

    std::vector<ConstantBuffer> mBuffers;
    std::vector<D3D11_SHADER_INPUT_BIND_DESC> mResources;
};

Blob* MakeText(const std::string& text)
{
    auto* blob = new Blob(text.size() + 1);
    std::memcpy(blob->GetBufferPointer(), text.c_str(), text.size() + 1);
    return blob;
}

} // namespace

namespace king::gfx
{

const ShaderEntry* EntryFromBytecode(const void* code, SIZE_T size)
{
    int32_t index = -1;
    if (!code || size != sizeof(kTag) + sizeof(index) || std::memcmp(code, kTag, sizeof(kTag)) != 0)
        return nullptr;
    std::memcpy(&index, static_cast<const char*>(code) + sizeof(kTag), sizeof(index));
    return (index >= 0 && index < kShaderTableSize) ? &kShaderTable[index] : nullptr;
}

} // namespace king::gfx

HRESULT D3DCreateBlob(SIZE_T size, ID3DBlob** out)
{
    *out = new Blob(size);
    return S_OK;
}

HRESULT D3DCompileFromFile(LPCWSTR path, const D3D_SHADER_MACRO* defines, ID3DInclude*, LPCSTR entry, LPCSTR target,
                           UINT, UINT, ID3DBlob** code, ID3DBlob** errors)
{
    using namespace king::gfx;
    *code = nullptr;
    if (errors)
        *errors = nullptr;

    // Only the file name matters: the sources are not needed at run time.
    std::string file;
    for (const wchar_t* p = path; *p; ++p)
    {
        if (*p == L'/' || *p == L'\\')
            file.clear();
        else
            file += static_cast<char>(*p);
    }

    std::vector<std::string> pairs;
    for (; defines && defines->Name; ++defines)
        pairs.push_back(std::string(defines->Name) + "=" + defines->Definition + ";");
    std::sort(pairs.begin(), pairs.end());
    std::string key;
    for (const std::string& pair : pairs)
        key += pair;

    for (int32_t i = 0; i < kShaderTableSize; ++i)
    {
        const ShaderEntry& s = kShaderTable[i];
        if (file != s.file || key != s.defines || std::strcmp(entry, s.entry) != 0 || s.stage != (target[0] == 'v' ? 'v' : 'f'))
            continue;
        auto* blob = new Blob(sizeof(kTag) + sizeof(i));
        std::memcpy(blob->GetBufferPointer(), kTag, sizeof(kTag));
        std::memcpy(static_cast<char*>(blob->GetBufferPointer()) + sizeof(kTag), &i, sizeof(i));
        *code = blob;
        return S_OK;
    }

    if (errors)
        *errors = MakeText("no prebuilt shader for " + file + " " + entry + " [" + key + "]");
    return E_FAIL;
}

HRESULT D3DReflect(const void* code, SIZE_T size, REFIID, void** out)
{
    const king::gfx::ShaderEntry* entry = king::gfx::EntryFromBytecode(code, size);
    if (!entry)
        return E_INVALIDARG;
    *out = static_cast<ID3D11ShaderReflection*>(new Reflection(*entry));
    return S_OK;
}
