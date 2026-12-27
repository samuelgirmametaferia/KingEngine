#pragma once

namespace king::gfx
{

struct ShaderAttrib
{
    const char* semantic;
    int semanticIndex;
    int location;
};

struct ShaderTexture
{
    const char* name; // combined sampler in the GLSL
    int textureSlot;  // HLSL t#
    int samplerSlot;  // HLSL s#
};

struct ShaderCBuffer
{
    const char* name;
    int slot; // HLSL b#
    int size;
};

struct ShaderEntry
{
    const char* file;
    const char* entry;
    const char* defines; // "NAME=VALUE;" sorted by name
    char stage;          // 'v' or 'f'
    const char* glsl;
    const ShaderAttrib* attribs;
    int attribCount;
    const ShaderTexture* textures;
    int textureCount;
    const ShaderCBuffer* cbuffers;
    int cbufferCount;
};

extern const ShaderEntry kShaderTable[];
extern const int kShaderTableSize;

} // namespace king::gfx
