// The Direct3D 11 subset the engine uses, over OpenGL 4.1 core / OpenGL ES 3.0.
//
// Translated shaders flip clip-space y, so every texture keeps D3D's memory layout
// (row 0 is the top). Only the final blit to the window flips the image back.

#include <d3d11.h>
#include <d3d11_1.h>

#include "d3d_objects.h"
#include "../gpu_kind.h"
#include "../surface.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace
{

using namespace king::gfx;

// Vertex and pixel stages have separate register spaces in D3D and one in GL.
constexpr GLuint kPixelBlockBase = 12;
constexpr UINT kConstantSlots = 12;
constexpr UINT kResourceSlots = 16;
constexpr UINT kSamplerSlots = 16;
constexpr UINT kVertexSlots = 4;
constexpr UINT kTargetSlots = 8;
constexpr UINT kAttribSlots = 16;

// ---------------------------------------------------------------------------
// Framebuffer cache
// ---------------------------------------------------------------------------

struct Attachment
{
    GLuint texture = 0;
    GLenum target = 0;
    int level = 0;
    int layer = 0;

    bool operator<(const Attachment& o) const
    {
        if (texture != o.texture) return texture < o.texture;
        if (level != o.level) return level < o.level;
        return layer < o.layer;
    }
};

struct FramebufferKey
{
    Attachment color[kTargetSlots];
    Attachment depth;
    bool stencil = false;

    bool operator<(const FramebufferKey& o) const
    {
        for (UINT i = 0; i < kTargetSlots; ++i)
        {
            if (color[i] < o.color[i]) return true;
            if (o.color[i] < color[i]) return false;
        }
        return depth < o.depth;
    }
};

std::map<FramebufferKey, GLuint> gFramebuffers;

void ForgetFramebuffers(GLuint texture)
{
    for (auto it = gFramebuffers.begin(); it != gFramebuffers.end();)
    {
        bool uses = it->first.depth.texture == texture;
        for (const Attachment& a : it->first.color)
            uses = uses || a.texture == texture;
        if (uses)
        {
            glDeleteFramebuffers(1, &it->second);
            it = gFramebuffers.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void Attach(GLenum point, const Attachment& a)
{
    if (a.target == GL_TEXTURE_2D_ARRAY)
        glFramebufferTextureLayer(GL_FRAMEBUFFER, point, a.texture, a.level, a.layer);
    else if (a.target == GL_TEXTURE_CUBE_MAP)
        glFramebufferTexture2D(GL_FRAMEBUFFER, point, GL_TEXTURE_CUBE_MAP_POSITIVE_X + a.layer, a.texture, a.level);
    else
        glFramebufferTexture2D(GL_FRAMEBUFFER, point, GL_TEXTURE_2D, a.texture, a.level);
}

// Set by everything that touches GL state other than vertex and index buffers. While it
// is clear, a draw only needs its vertices bound.
bool gStateDirty = true;

void BindFramebuffer(const FramebufferKey& key)
{
    gStateDirty = true;
    auto it = gFramebuffers.find(key);
    if (it != gFramebuffers.end())
    {
        glBindFramebuffer(GL_FRAMEBUFFER, it->second);
        return;
    }

    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    GLenum buffers[kTargetSlots];
    GLsizei bufferCount = 0;
    for (UINT i = 0; i < kTargetSlots; ++i)
    {
        buffers[i] = GL_NONE;
        if (!key.color[i].texture)
            continue;
        Attach(GL_COLOR_ATTACHMENT0 + i, key.color[i]);
        buffers[i] = GL_COLOR_ATTACHMENT0 + i;
        bufferCount = static_cast<GLsizei>(i + 1);
    }
    if (key.depth.texture)
        Attach(key.stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, key.depth);
    glDrawBuffers(std::max(bufferCount, 1), buffers);
    glReadBuffer(bufferCount ? GL_COLOR_ATTACHMENT0 : GL_NONE);

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        std::printf("gfx: incomplete framebuffer 0x%04X\n", status);
    gFramebuffers.emplace(key, fbo);
}

Attachment MakeAttachment(const Texture& t, int level, int layer)
{
    return { t.name, t.target, level, layer };
}

// ---------------------------------------------------------------------------
// Programs
// ---------------------------------------------------------------------------

struct ProgramTexture
{
    GLenum target;
    bool shadow;
    bool pixelStage;
    int textureSlot;
    int samplerSlot;
};

struct ProgramBlock
{
    GLuint binding;
    int slot;
    bool vertexStage;
    bool pixelStage;
    GLint size;
};

struct Program
{
    GLuint name = 0;
    std::vector<ProgramTexture> textures; // index is the texture unit
    std::vector<ProgramBlock> blocks;
};

std::map<std::pair<const ShaderEntry*, const ShaderEntry*>, Program> gPrograms;

GLuint CompileStage(GLenum type, const char* source, const char* label)
{
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::printf("gfx: %s failed to compile:\n%s\n", label, log);
    }
    return shader;
}

GLuint LinkProgram(GLuint vs, GLuint fs, const char* label)
{
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[4096];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        std::printf("gfx: %s failed to link:\n%s\n", label, log);
    }
    return program;
}

const Program& GetProgram(const ShaderEntry* vs, const ShaderEntry* ps)
{
    const auto key = std::make_pair(vs, ps);
    auto found = gPrograms.find(key);
    if (found != gPrograms.end())
        return found->second;

    static const char* kDepthOnly = KING_GLES
        ? "#version 300 es\nprecision mediump float;\nvoid main() {}\n"
        : "#version 410\nvoid main() {}\n";

    Program program;
    const std::string label = std::string(vs->entry) + " + " + (ps ? ps->entry : "depth only");
    program.name = LinkProgram(
        CompileStage(GL_VERTEX_SHADER, vs->glsl, vs->entry),
        CompileStage(GL_FRAGMENT_SHADER, ps ? ps->glsl : kDepthOnly, ps ? ps->entry : "depth only"),
        label.c_str());
    glUseProgram(program.name);
    gStateDirty = true;

    const ShaderEntry* stages[2] = { vs, ps };
    for (int stage = 0; stage < 2; ++stage)
    {
        const ShaderEntry* entry = stages[stage];
        if (!entry)
            continue;

        for (int i = 0; i < entry->textureCount; ++i)
        {
            const ShaderTexture& t = entry->textures[i];
            const GLint location = glGetUniformLocation(program.name, t.name);
            if (location < 0)
                continue;

            GLint count = 0;
            glGetProgramiv(program.name, GL_ACTIVE_UNIFORMS, &count);
            GLenum type = 0;
            for (GLint u = 0; u < count; ++u)
            {
                char name[256];
                GLint size = 0;
                GLenum uniformType = 0;
                glGetActiveUniform(program.name, u, sizeof(name), nullptr, &size, &uniformType, name);
                if (std::strcmp(name, t.name) == 0)
                    type = uniformType;
            }

            ProgramTexture out{ GL_TEXTURE_2D, false, stage == 1, t.textureSlot, t.samplerSlot };
            if (type == GL_SAMPLER_2D_ARRAY || type == GL_SAMPLER_2D_ARRAY_SHADOW)
                out.target = GL_TEXTURE_2D_ARRAY;
            else if (type == GL_SAMPLER_CUBE || type == GL_SAMPLER_CUBE_SHADOW)
                out.target = GL_TEXTURE_CUBE_MAP;
            out.shadow = type == GL_SAMPLER_2D_SHADOW || type == GL_SAMPLER_2D_ARRAY_SHADOW || type == GL_SAMPLER_CUBE_SHADOW;
            glUniform1i(location, static_cast<GLint>(program.textures.size()));
            program.textures.push_back(out);
        }

        for (int i = 0; i < entry->cbufferCount; ++i)
        {
            const ShaderCBuffer& cb = entry->cbuffers[i];
            const GLuint index = glGetUniformBlockIndex(program.name, cb.name);
            if (index == GL_INVALID_INDEX)
                continue;

            const GLuint binding = static_cast<GLuint>(cb.slot) + (stage == 1 ? kPixelBlockBase : 0);
            auto same = std::find_if(program.blocks.begin(), program.blocks.end(), [&](const ProgramBlock& b) {
                return b.slot == cb.slot && b.vertexStage && stage == 1;
            });
            if (same != program.blocks.end())
            {
                same->pixelStage = true; // one GL block shared by both stages
                continue;
            }
            glUniformBlockBinding(program.name, index, binding);
            GLint size = 0;
            glGetActiveUniformBlockiv(program.name, index, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
            program.blocks.push_back({ binding, cb.slot, stage == 0, stage == 1, size });
        }
    }

    return gPrograms.emplace(key, std::move(program)).first->second;
}

// ---------------------------------------------------------------------------
// Device-wide GL objects
// ---------------------------------------------------------------------------

struct Shared
{
    GLuint vao = 0;
    GLuint presentProgram = 0;
    GLuint presentSampler = 0;
    GLuint dummy[3][2] = {}; // [2D, array, cube][colour, depth]
    bool floatLinear = !KING_GLES;
    float maxAnisotropy = 1.0f;
    bool debug = false;
} gShared;

int DummyIndex(GLenum target)
{
    return target == GL_TEXTURE_2D_ARRAY ? 1 : (target == GL_TEXTURE_CUBE_MAP ? 2 : 0);
}

// Bound wherever D3D would read an empty slot; GL needs a texture of the right kind.
GLuint CreateDummy(GLenum target, bool depth)
{
    GLuint name = 0;
    glGenTextures(1, &name);
    glBindTexture(target, name);
    const float one = 1.0f;
    const uint32_t black = 0;
    const GLint internal = depth ? GL_DEPTH_COMPONENT32F : GL_RGBA8;
    const GLenum format = depth ? GL_DEPTH_COMPONENT : GL_RGBA;
    const GLenum type = depth ? GL_FLOAT : GL_UNSIGNED_BYTE;
    const void* texel = depth ? static_cast<const void*>(&one) : static_cast<const void*>(&black);
    if (target == GL_TEXTURE_2D_ARRAY)
        glTexImage3D(target, 0, internal, 1, 1, 1, 0, format, type, texel);
    else if (target == GL_TEXTURE_CUBE_MAP)
        for (int face = 0; face < 6; ++face)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, internal, 1, 1, 0, format, type, texel);
    else
        glTexImage2D(target, 0, internal, 1, 1, 0, format, type, texel);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, 0);
    if (depth)
    {
        glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(target, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    }
    return name;
}

void InitShared()
{
    GLint extensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
    for (GLint i = 0; i < extensions; ++i)
    {
        const char* name = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i));
        if (!name)
            continue;
        if (std::strstr(name, "texture_float_linear"))
            gShared.floatLinear = true;
        if (std::strstr(name, "texture_filter_anisotropic"))
            gShared.maxAnisotropy = 16.0f;
    }
    gShared.debug = std::getenv("KING_GL_DEBUG") != nullptr;

    glGenVertexArrays(1, &gShared.vao);
    glBindVertexArray(gShared.vao);

#if !KING_GLES
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glEnable(GL_FRAMEBUFFER_SRGB);
#endif

    const GLenum targets[3] = { GL_TEXTURE_2D, GL_TEXTURE_2D_ARRAY, GL_TEXTURE_CUBE_MAP };
    for (int i = 0; i < 3; ++i)
    {
        gShared.dummy[i][0] = CreateDummy(targets[i], false);
        gShared.dummy[i][1] = CreateDummy(targets[i], true);
    }

    const std::string version = KING_GLES ? "#version 300 es\nprecision highp float;\n" : "#version 410\n";
    const std::string vs = version +
        "out vec2 uv;\n"
        "void main() {\n"
        "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
        "  uv = vec2(p.x, 1.0 - p.y);\n"
        "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        "}\n";
    // Sampling an sRGB texture decodes it, so encode again to show the stored bytes.
    const std::string fs = version +
        "uniform sampler2D image;\n"
        "in vec2 uv;\n"
        "out vec4 color;\n"
        "void main() {\n"
        "  vec3 c = texture(image, uv).rgb;\n"
        "  color = vec4(mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c)), 1.0);\n"
        "}\n";
    gShared.presentProgram = LinkProgram(CompileStage(GL_VERTEX_SHADER, vs.c_str(), "present vs"),
                                         CompileStage(GL_FRAGMENT_SHADER, fs.c_str(), "present fs"), "present");
    glGenSamplers(1, &gShared.presentSampler);
    glSamplerParameteri(gShared.presentSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(gShared.presentSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(gShared.presentSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(gShared.presentSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

GLenum CompareFunc(D3D11_COMPARISON_FUNC f)
{
    switch (f)
    {
    case D3D11_COMPARISON_NEVER: return GL_NEVER;
    case D3D11_COMPARISON_LESS: return GL_LESS;
    case D3D11_COMPARISON_EQUAL: return GL_EQUAL;
    case D3D11_COMPARISON_LESS_EQUAL: return GL_LEQUAL;
    case D3D11_COMPARISON_GREATER: return GL_GREATER;
    case D3D11_COMPARISON_NOT_EQUAL: return GL_NOTEQUAL;
    case D3D11_COMPARISON_GREATER_EQUAL: return GL_GEQUAL;
    default: return GL_ALWAYS;
    }
}

GLenum BlendFactor(D3D11_BLEND b)
{
    switch (b)
    {
    case D3D11_BLEND_ZERO: return GL_ZERO;
    case D3D11_BLEND_SRC_COLOR: return GL_SRC_COLOR;
    case D3D11_BLEND_INV_SRC_COLOR: return GL_ONE_MINUS_SRC_COLOR;
    case D3D11_BLEND_SRC_ALPHA: return GL_SRC_ALPHA;
    case D3D11_BLEND_INV_SRC_ALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3D11_BLEND_DEST_ALPHA: return GL_DST_ALPHA;
    case D3D11_BLEND_INV_DEST_ALPHA: return GL_ONE_MINUS_DST_ALPHA;
    case D3D11_BLEND_DEST_COLOR: return GL_DST_COLOR;
    case D3D11_BLEND_INV_DEST_COLOR: return GL_ONE_MINUS_DST_COLOR;
    default: return GL_ONE;
    }
}

GLenum BlendEquation(D3D11_BLEND_OP op)
{
    switch (op)
    {
    case D3D11_BLEND_OP_SUBTRACT: return GL_FUNC_SUBTRACT;
    case D3D11_BLEND_OP_REV_SUBTRACT: return GL_FUNC_REVERSE_SUBTRACT;
    case D3D11_BLEND_OP_MIN: return GL_MIN;
    case D3D11_BLEND_OP_MAX: return GL_MAX;
    default: return GL_FUNC_ADD;
    }
}

// ---------------------------------------------------------------------------
// Context
// ---------------------------------------------------------------------------

class Context final : public ID3D11DeviceContext
{
public:
    HRESULT Map(ID3D11Resource* resource, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE* out) override
    {
        if (auto* buffer = dynamic_cast<Buffer*>(resource))
        {
            buffer->cpu.resize(buffer->desc.ByteWidth);
            *out = { buffer->cpu.data(), buffer->desc.ByteWidth, buffer->desc.ByteWidth };
            return S_OK;
        }
        auto* texture = dynamic_cast<Texture*>(resource);
        if (!texture || texture->cpu.empty())
            return E_INVALIDARG;
        const UINT pitch = texture->desc.Width * texture->format.bytes;
        *out = { texture->cpu.data(), pitch, pitch * texture->desc.Height };
        return S_OK;
    }

    void Unmap(ID3D11Resource* resource, UINT) override
    {
        if (auto* buffer = dynamic_cast<Buffer*>(resource))
            if (buffer->desc.Usage == D3D11_USAGE_DYNAMIC)
                Upload(*buffer, buffer->cpu.data());
    }

    void UpdateSubresource(ID3D11Resource* dst, UINT subresource, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT) override
    {
        if (auto* buffer = dynamic_cast<Buffer*>(dst))
        {
            const UINT start = box ? box->left : 0;
            const UINT size = box ? box->right - box->left : buffer->desc.ByteWidth;
            BindForUpload(*buffer);
            glBufferSubData(buffer->target, start, size, data);
            return;
        }
        if (auto* texture = dynamic_cast<Texture*>(dst))
        {
            const UINT levels = static_cast<UINT>(texture->levels);
            UploadTexels(*texture, subresource % levels, subresource / levels, data, rowPitch);
        }
    }

    void CopyResource(ID3D11Resource* dst, ID3D11Resource* src) override
    {
        CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, nullptr);
    }

    void CopySubresourceRegion(ID3D11Resource* dst, UINT dstSubresource, UINT x, UINT y, UINT, ID3D11Resource* src,
                               UINT srcSubresource, const D3D11_BOX* box) override
    {
        auto* to = dynamic_cast<Texture*>(dst);
        auto* from = dynamic_cast<Texture*>(src);
        if (!to || !from)
            return;
        const int level = static_cast<int>(srcSubresource % from->levels);
        const int layer = static_cast<int>(srcSubresource / from->levels);
        const int sx = box ? box->left : 0;
        const int sy = box ? box->top : 0;
        const int width = box ? box->right - box->left : std::max(1u, from->desc.Width >> level);
        const int height = box ? box->bottom - box->top : std::max(1u, from->desc.Height >> level);

        FramebufferKey key;
        if (from->format.depth)
            key.depth = MakeAttachment(*from, level, layer);
        else
            key.color[0] = MakeAttachment(*from, level, layer);
        BindFramebuffer(key);

        if (!to->cpu.empty())
        {
            // Read-back of depth is not available in ES 3.0; the buffer stays zeroed.
            if (from->format.depth && !KING_GLES)
                glReadPixels(sx, sy, width, height, GL_DEPTH_COMPONENT, GL_FLOAT, to->cpu.data());
            else if (!from->format.depth)
                glReadPixels(sx, sy, width, height, to->format.format, to->format.type, to->cpu.data());
            return;
        }
        const UINT dstLevel = dstSubresource % to->levels;
        gStateDirty = true;
        glBindTexture(GL_TEXTURE_2D, to->name);
        glCopyTexSubImage2D(GL_TEXTURE_2D, dstLevel, x, y, sx, sy, width, height);
    }

    void GenerateMips(ID3D11ShaderResourceView* view) override
    {
        if (auto* v = static_cast<ShaderResourceView*>(view))
        {
            gStateDirty = true;
            glBindTexture(v->texture->target, v->texture->name);
            glGenerateMipmap(v->texture->target);
        }
    }

    void ClearRenderTargetView(ID3D11RenderTargetView* view, const FLOAT color[4]) override
    {
        auto* v = static_cast<RenderTargetView*>(view);
        if (!v)
            return;
        FramebufferKey key;
        key.color[0] = MakeAttachment(*v->texture, v->level, v->layer);
        BindFramebuffer(key);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearBufferfv(GL_COLOR, 0, color);
    }

    void ClearDepthStencilView(ID3D11DepthStencilView* view, UINT flags, FLOAT depth, BYTE stencil) override
    {
        auto* v = static_cast<DepthStencilView*>(view);
        if (!v)
            return;
        FramebufferKey key;
        key.depth = MakeAttachment(*v->texture, v->level, v->layer);
        key.stencil = v->texture->format.stencil;
        BindFramebuffer(key);
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glStencilMask(0xFF);
        if (key.stencil && (flags & D3D11_CLEAR_STENCIL))
            glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, stencil);
        else if (flags & D3D11_CLEAR_DEPTH)
            glClearBufferfv(GL_DEPTH, 0, &depth);
    }

    void ClearState() override
    {
        gStateDirty = true;
        OMSetRenderTargets(0, nullptr, nullptr);
        mBlend = nullptr;
        mDepthState = nullptr;
        mRaster = nullptr;
        mLayout = nullptr;
        mVS = nullptr;
        mPS = nullptr;
        for (auto& buffer : mVertexBuffers)
            buffer = nullptr;
        mIndexBuffer = nullptr;
        mTopology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        mViewport = {};
        for (Stage& stage : mStage)
        {
            for (auto& slot : stage.constants)
                slot = nullptr;
            for (auto& slot : stage.resources)
                slot = nullptr;
            for (auto& slot : stage.samplers)
                slot = nullptr;
        }
    }
    void Flush() override
    {
        // KING_PASS_TIMES=1 waits for the GPU at every mark, to time each pass alone.
        static const bool wait = std::getenv("KING_PASS_TIMES") != nullptr;
        wait ? glFinish() : glFlush();
    }

    void OMSetRenderTargets(UINT count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv) override
    {
        gStateDirty = true;
        for (UINT i = 0; i < kTargetSlots; ++i)
            mTargets[i] = (i < count && rtvs) ? static_cast<RenderTargetView*>(rtvs[i]) : nullptr;
        mDepth = static_cast<DepthStencilView*>(dsv);
    }
    void OMSetBlendState(ID3D11BlendState* state, const FLOAT[4], UINT) override { Assign(mBlend, static_cast<BlendState*>(state)); }
    void OMSetDepthStencilState(ID3D11DepthStencilState* state, UINT) override { Assign(mDepthState, static_cast<DepthStencilState*>(state)); }
    void RSSetState(ID3D11RasterizerState* state) override { Assign(mRaster, static_cast<RasterizerState*>(state)); }
    void RSSetScissorRects(UINT count, const D3D11_RECT* rects) override
    {
        if (count && rects)
        {
            gStateDirty = true;
            mScissor = rects[0];
        }
    }
    void RSSetViewports(UINT count, const D3D11_VIEWPORT* viewports) override
    {
        if (count && viewports)
        {
            gStateDirty = true;
            mViewport = viewports[0];
        }
    }
    void IASetInputLayout(ID3D11InputLayout* layout) override { mLayout = static_cast<InputLayout*>(layout); }
    void IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY topology) override { mTopology = topology; }
    void IASetVertexBuffers(UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* strides, const UINT* offsets) override
    {
        for (UINT i = 0; i < count && start + i < kVertexSlots; ++i)
        {
            mVertexBuffers[start + i] = static_cast<Buffer*>(buffers[i]);
            mStrides[start + i] = strides[i];
            mOffsets[start + i] = offsets[i];
        }
    }
    void IASetIndexBuffer(ID3D11Buffer* buffer, DXGI_FORMAT format, UINT offset) override
    {
        mIndexBuffer = static_cast<Buffer*>(buffer);
        mIndexFormat = format;
        mIndexOffset = offset;
    }
    void VSSetShader(ID3D11VertexShader* shader, ID3D11ClassInstance* const*, UINT) override { Assign(mVS, static_cast<VertexShader*>(shader)); }
    void PSSetShader(ID3D11PixelShader* shader, ID3D11ClassInstance* const*, UINT) override { Assign(mPS, static_cast<PixelShader*>(shader)); }

    void VSSetConstantBuffers(UINT start, UINT count, ID3D11Buffer* const* b) override { Set<Buffer>(mStage[0].constants, start, count, b); }
    void PSSetConstantBuffers(UINT start, UINT count, ID3D11Buffer* const* b) override { Set<Buffer>(mStage[1].constants, start, count, b); }
    void VSSetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView* const* v) override { Set<ShaderResourceView>(mStage[0].resources, start, count, v); }
    void PSSetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView* const* v) override { Set<ShaderResourceView>(mStage[1].resources, start, count, v); }
    void VSSetSamplers(UINT start, UINT count, ID3D11SamplerState* const* s) override { Set<SamplerState>(mStage[0].samplers, start, count, s); }
    void PSSetSamplers(UINT start, UINT count, ID3D11SamplerState* const* s) override { Set<SamplerState>(mStage[1].samplers, start, count, s); }

    void Draw(UINT vertexCount, UINT startVertex) override
    {
        if (!Prepare(0, 0))
            return;
        glDrawArrays(Mode(), startVertex, vertexCount);
        Check("Draw");
    }
    void DrawInstanced(UINT vertexCount, UINT instanceCount, UINT startVertex, UINT startInstance) override
    {
        if (!Prepare(startInstance, 0))
            return;
        glDrawArraysInstanced(Mode(), startVertex, vertexCount, instanceCount);
        Check("DrawInstanced");
    }
    void DrawIndexed(UINT indexCount, UINT startIndex, INT baseVertex) override
    {
        DrawIndexedInstanced(indexCount, 1, startIndex, baseVertex, 0);
    }
    void DrawIndexedInstanced(UINT indexCount, UINT instanceCount, UINT startIndex, INT baseVertex, UINT startInstance) override
    {
        if (!mIndexBuffer || !Prepare(startInstance, baseVertex))
            return;
        const bool wide = mIndexFormat == DXGI_FORMAT_R32_UINT;
        const uintptr_t offset = mIndexOffset + static_cast<uintptr_t>(startIndex) * (wide ? 4 : 2);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mIndexBuffer->name);
        glDrawElementsInstanced(Mode(), indexCount, wide ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT,
                                reinterpret_cast<const void*>(offset), instanceCount);
        Check("DrawIndexedInstanced");
    }

    void Begin(ID3D11Query*) override {}
    void End(ID3D11Query*) override {}
    HRESULT GetData(ID3D11Query*, void*, UINT, UINT) override { return S_FALSE; }
    HRESULT FinishCommandList(BOOL, ID3D11CommandList** out) override
    {
        *out = nullptr;
        return E_NOTIMPL;
    }
    void ExecuteCommandList(ID3D11CommandList*, BOOL) override {}

    static void BindForUpload(const Buffer& buffer)
    {
        if (buffer.target == GL_ELEMENT_ARRAY_BUFFER)
            glBindVertexArray(gShared.vao);
        glBindBuffer(buffer.target, buffer.name);
    }
    static void Upload(const Buffer& buffer, const void* data)
    {
        BindForUpload(buffer);
        glBufferData(buffer.target, buffer.allocated, nullptr, buffer.usage);
        if (data)
            glBufferSubData(buffer.target, 0, buffer.desc.ByteWidth, data);
    }

private:
    struct Stage
    {
        Ref<Buffer> constants[kConstantSlots];
        Ref<ShaderResourceView> resources[kResourceSlots];
        Ref<SamplerState> samplers[kSamplerSlots];
    };

    template <class T>
    static void Assign(Ref<T>& slot, T* value)
    {
        if (slot.get() == value)
            return;
        slot = value;
        gStateDirty = true;
    }

    template <class T, class Interface, size_t N>
    static void Set(Ref<T> (&slots)[N], UINT start, UINT count, Interface* const* values)
    {
        for (UINT i = 0; i < count && start + i < N; ++i)
            Assign(slots[start + i], values ? static_cast<T*>(values[i]) : nullptr);
    }

    GLenum Mode() const
    {
        switch (mTopology)
        {
        case D3D11_PRIMITIVE_TOPOLOGY_POINTLIST: return GL_POINTS;
        case D3D11_PRIMITIVE_TOPOLOGY_LINELIST: return GL_LINES;
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP: return GL_LINE_STRIP;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return GL_TRIANGLE_STRIP;
        default: return GL_TRIANGLES;
        }
    }

    void Check(const char* what) const
    {
        if (!gShared.debug)
            return;
        static int reported = 0;
        const GLenum error = glGetError();
        if (error != GL_NO_ERROR && reported++ < 20)
            std::printf("gfx: GL error 0x%04X after %s (%s + %s)\n", error, what, mVS->entry->entry,
                        mPS ? mPS->entry->entry : "none");
    }

    static GLuint ZeroBlock(GLint size)
    {
        static GLuint name = 0;
        static GLint capacity = 0;
        if (size > capacity)
        {
            capacity = size;
            const std::vector<uint8_t> zeros(static_cast<size_t>(size), 0);
            if (!name)
                glGenBuffers(1, &name);
            glBindBuffer(GL_UNIFORM_BUFFER, name);
            glBufferData(GL_UNIFORM_BUFFER, size, zeros.data(), GL_STATIC_DRAW);
        }
        return name;
    }

    bool Prepare(UINT startInstance, INT baseVertex)
    {
        if (!mVS)
            return false;
        if (!gStateDirty)
        {
            BindVertices(startInstance, baseVertex);
            return true;
        }
        const Program& program = GetProgram(mVS->entry, mPS ? mPS->entry : nullptr);

        FramebufferKey key;
        for (UINT i = 0; i < kTargetSlots; ++i)
            if (mTargets[i])
                key.color[i] = MakeAttachment(*mTargets[i]->texture, mTargets[i]->level, mTargets[i]->layer);
        if (mDepth)
        {
            key.depth = MakeAttachment(*mDepth->texture, mDepth->level, mDepth->layer);
            key.stencil = mDepth->texture->format.stencil;
        }
        BindFramebuffer(key);

        glViewport(static_cast<GLint>(mViewport.TopLeftX), static_cast<GLint>(mViewport.TopLeftY),
                   static_cast<GLsizei>(mViewport.Width), static_cast<GLsizei>(mViewport.Height));
        ApplyRasterState();
        ApplyDepthState();
        ApplyBlendState();

        glUseProgram(program.name);
        for (const ProgramBlock& block : program.blocks)
        {
            Buffer* buffer = block.vertexStage ? mStage[0].constants[block.slot].get() : nullptr;
            if (!buffer && block.pixelStage)
                buffer = mStage[1].constants[block.slot].get();
            // D3D reads zeros from an empty slot; WebGL drops the whole draw instead.
            glBindBufferBase(GL_UNIFORM_BUFFER, block.binding, buffer ? buffer->name : ZeroBlock(block.size));
        }
        BindTextures(program);
        BindVertices(startInstance, baseVertex);
        gStateDirty = false;
        return true;
    }

    void ApplyRasterState() const
    {
        D3D11_RASTERIZER_DESC d{};
        d.CullMode = D3D11_CULL_BACK;
        if (mRaster)
            d = mRaster->desc;

        if (d.CullMode == D3D11_CULL_NONE)
        {
            glDisable(GL_CULL_FACE);
        }
        else
        {
            glEnable(GL_CULL_FACE);
            glCullFace(d.CullMode == D3D11_CULL_FRONT ? GL_FRONT : GL_BACK);
        }
        // Targets are stored top down like the viewport, so no flip here.
        if (d.ScissorEnable)
        {
            glEnable(GL_SCISSOR_TEST);
            glScissor(mScissor.left, mScissor.top, mScissor.right - mScissor.left, mScissor.bottom - mScissor.top);
        }
        else
            glDisable(GL_SCISSOR_TEST);
        // Winding is mirrored by the y flip.
        glFrontFace(d.FrontCounterClockwise ? GL_CW : GL_CCW);

        if (d.DepthBias != 0 || d.SlopeScaledDepthBias != 0.0f)
        {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(d.SlopeScaledDepthBias, static_cast<float>(d.DepthBias));
        }
        else
        {
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
    }

    void ApplyDepthState() const
    {
        D3D11_DEPTH_STENCIL_DESC d{};
        d.DepthEnable = TRUE;
        d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        d.DepthFunc = D3D11_COMPARISON_LESS;
        if (mDepthState)
            d = mDepthState->desc;

        if (d.DepthEnable)
            glEnable(GL_DEPTH_TEST);
        else
            glDisable(GL_DEPTH_TEST);
        glDepthMask(d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL ? GL_TRUE : GL_FALSE);
        glDepthFunc(CompareFunc(d.DepthFunc));
    }

    void ApplyBlendState() const
    {
        if (!mBlend || !mBlend->desc.RenderTarget[0].BlendEnable)
        {
            glDisable(GL_BLEND);
        }
        else
        {
            const D3D11_RENDER_TARGET_BLEND_DESC& d = mBlend->desc.RenderTarget[0];
            glEnable(GL_BLEND);
            glBlendFuncSeparate(BlendFactor(d.SrcBlend), BlendFactor(d.DestBlend), BlendFactor(d.SrcBlendAlpha), BlendFactor(d.DestBlendAlpha));
            glBlendEquationSeparate(BlendEquation(d.BlendOp), BlendEquation(d.BlendOpAlpha));
        }
        const BYTE mask = mBlend ? mBlend->desc.RenderTarget[0].RenderTargetWriteMask : D3D11_COLOR_WRITE_ENABLE_ALL;
        glColorMask((mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0, (mask & 8) != 0);
    }

    bool IsRenderTarget(const Texture* texture) const
    {
        for (const auto& target : mTargets)
            if (target && target->texture.get() == texture)
                return true;
        return mDepth && mDepth->texture.get() == texture;
    }

    void BindTextures(const Program& program)
    {
        for (size_t unit = 0; unit < program.textures.size(); ++unit)
        {
            const ProgramTexture& slot = program.textures[unit];
            const Stage& stage = mStage[slot.pixelStage ? 1 : 0];
            ShaderResourceView* view = stage.resources[slot.textureSlot].get();
            SamplerState* sampler = stage.samplers[slot.samplerSlot].get();

            // D3D drops a resource that is also bound for output; so do we.
            Texture* texture = view ? view->texture.get() : nullptr;
            if (texture && (texture->target != slot.target || (slot.shadow && !texture->format.depth) || IsRenderTarget(texture)))
                texture = nullptr;

            glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
            if (!texture)
            {
                glBindTexture(slot.target, gShared.dummy[DummyIndex(slot.target)][slot.shadow ? 1 : 0]);
                glBindSampler(static_cast<GLuint>(unit), 0);
                continue;
            }
            glBindTexture(slot.target, texture->name);
            glBindSampler(static_cast<GLuint>(unit), sampler ? Resolve(*sampler, *texture, slot.shadow) : 0);
        }
        glActiveTexture(GL_TEXTURE0);
    }

    // GL needs a different sampler object depending on what it will sample.
    static GLuint Resolve(SamplerState& sampler, const Texture& texture, bool shadow)
    {
        const bool mips = texture.levels > 1;
        bool nearestOnly = false;
        if (KING_GLES && !shadow)
            nearestOnly = texture.format.depth || (texture.format.float32 && !gShared.floatLinear);

        GLuint& name = sampler.variants[mips ? 1 : 0][nearestOnly ? 1 : 0];
        if (name)
            return name;

        const D3D11_SAMPLER_DESC& d = sampler.desc;
        const UINT bits = static_cast<UINT>(d.Filter);
        const bool anisotropic = (bits & 0x40) != 0;
        const bool minLinear = !nearestOnly && (anisotropic || (bits & 0x10));
        const bool magLinear = !nearestOnly && (anisotropic || (bits & 0x04));
        const bool mipLinear = !nearestOnly && (anisotropic || (bits & 0x01));

        glGenSamplers(1, &name);
        GLint minFilter = minLinear ? GL_LINEAR : GL_NEAREST;
        if (mips)
            minFilter = minLinear ? (mipLinear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST)
                                  : (mipLinear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
        glSamplerParameteri(name, GL_TEXTURE_MIN_FILTER, minFilter);
        glSamplerParameteri(name, GL_TEXTURE_MAG_FILTER, magLinear ? GL_LINEAR : GL_NEAREST);
        auto wrap = [](D3D11_TEXTURE_ADDRESS_MODE mode) -> GLint {
            if (mode == D3D11_TEXTURE_ADDRESS_WRAP) return GL_REPEAT;
            if (mode == D3D11_TEXTURE_ADDRESS_MIRROR) return GL_MIRRORED_REPEAT;
            return GL_CLAMP_TO_EDGE;
        };
        glSamplerParameteri(name, GL_TEXTURE_WRAP_S, wrap(d.AddressU));
        glSamplerParameteri(name, GL_TEXTURE_WRAP_T, wrap(d.AddressV));
        glSamplerParameteri(name, GL_TEXTURE_WRAP_R, wrap(d.AddressW));
        glSamplerParameterf(name, GL_TEXTURE_MIN_LOD, d.MinLOD);
        glSamplerParameterf(name, GL_TEXTURE_MAX_LOD, std::min(d.MaxLOD, 1000.0f));
        if (bits & 0x80)
        {
            glSamplerParameteri(name, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glSamplerParameteri(name, GL_TEXTURE_COMPARE_FUNC, CompareFunc(d.ComparisonFunc));
        }
        if (anisotropic && gShared.maxAnisotropy > 1.0f)
            glSamplerParameterf(name, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                                std::min(gShared.maxAnisotropy, static_cast<float>(std::max(d.MaxAnisotropy, 1u))));
        return name;
    }

    // There is no base instance or base vertex here, so both become pointer offsets.
    void BindVertices(UINT startInstance, INT baseVertex)
    {
        glBindVertexArray(gShared.vao);
        bool used[kAttribSlots] = {};
        const ShaderEntry& vs = *mVS->entry;
        for (int i = 0; mLayout && i < vs.attribCount; ++i)
        {
            const ShaderAttrib& attrib = vs.attribs[i];
            for (const InputElement& e : mLayout->elements)
            {
                if (e.semanticIndex != static_cast<UINT>(attrib.semanticIndex) || e.semantic != attrib.semantic)
                    continue;
                const Buffer* buffer = mVertexBuffers[e.slot].get();
                if (!buffer)
                    break;

                const GLsizei stride = static_cast<GLsizei>(mStrides[e.slot]);
                const intptr_t first = e.perInstance ? static_cast<intptr_t>(startInstance) : static_cast<intptr_t>(baseVertex);
                const intptr_t offset = mOffsets[e.slot] + e.offset + first * stride;
                const void* pointer = reinterpret_cast<const void*>(offset);
                const GLuint location = static_cast<GLuint>(attrib.location);

                glBindBuffer(GL_ARRAY_BUFFER, buffer->name);
                if (e.integer)
                    glVertexAttribIPointer(location, e.components, e.type, stride, pointer);
                else
                    glVertexAttribPointer(location, e.components, e.type, e.normalized, stride, pointer);
                glVertexAttribDivisor(location, e.perInstance ? std::max(e.stepRate, 1u) : 0);
                glEnableVertexAttribArray(location);
                used[location] = true;
                break;
            }
        }
        for (GLuint location = 0; location < kAttribSlots; ++location)
            if (!used[location])
                glDisableVertexAttribArray(location);
    }

    Ref<RenderTargetView> mTargets[kTargetSlots];
    Ref<DepthStencilView> mDepth;
    Ref<BlendState> mBlend;
    Ref<DepthStencilState> mDepthState;
    Ref<RasterizerState> mRaster;
    Ref<InputLayout> mLayout;
    Ref<VertexShader> mVS;
    Ref<PixelShader> mPS;
    Ref<Buffer> mVertexBuffers[kVertexSlots];
    UINT mStrides[kVertexSlots] = {};
    UINT mOffsets[kVertexSlots] = {};
    Ref<Buffer> mIndexBuffer;
    DXGI_FORMAT mIndexFormat = DXGI_FORMAT_R16_UINT;
    UINT mIndexOffset = 0;
    D3D11_PRIMITIVE_TOPOLOGY mTopology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    D3D11_VIEWPORT mViewport{};
    D3D11_RECT mScissor{};
    Stage mStage[2];
};

// ---------------------------------------------------------------------------
// Swap chain
// ---------------------------------------------------------------------------

class SwapChain;
SwapChain* gSwapChain = nullptr;

class SwapChain final : public IDXGISwapChain
{
public:
    SwapChain(HWND window, UINT width, UINT height) : mWindow(window)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        // Stored as sRGB so the engine's sRGB render target view converts on write.
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        mBackBuffer = Ref<Texture>::Adopt(CreateTexture(desc, nullptr));
        gSwapChain = this;
    }
    ~SwapChain() override
    {
        if (gSwapChain == this)
            gSwapChain = nullptr;
    }

    HRESULT Present(UINT syncInterval, UINT) override
    {
        int width = 0, height = 0;
        king::platform::DrawableSize(mWindow, &width, &height);

        gStateDirty = true;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
#if !KING_GLES
        glDisable(GL_FRAMEBUFFER_SRGB);
#endif
        glViewport(0, 0, width, height);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glUseProgram(gShared.presentProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, mBackBuffer->name);
        glBindSampler(0, gShared.presentSampler);
        glBindVertexArray(gShared.vao);
        for (GLuint location = 0; location < kAttribSlots; ++location)
            glDisableVertexAttribArray(location);
        glDrawArrays(GL_TRIANGLES, 0, 3);
#if !KING_GLES
        glEnable(GL_FRAMEBUFFER_SRGB);
#endif
        king::platform::SwapGLBuffers(mWindow, syncInterval);
        return S_OK;
    }

    HRESULT GetBuffer(UINT, REFIID, void** out) override
    {
        mBackBuffer->AddRef();
        *out = static_cast<ID3D11Texture2D*>(mBackBuffer.get());
        return S_OK;
    }

    HRESULT ResizeBuffers(UINT, UINT width, UINT height, DXGI_FORMAT, UINT) override
    {
        if (!width || !height)
            return E_INVALIDARG;
        D3D11_TEXTURE2D_DESC desc = mBackBuffer->desc;
        desc.Width = width;
        desc.Height = height;
        mBackBuffer->desc = desc;
        AllocateStorage(*mBackBuffer, nullptr);
        return S_OK;
    }

    const Texture& BackBuffer() const { return *mBackBuffer; }

private:
    HWND mWindow;
    Ref<Texture> mBackBuffer;
};

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

class Device final : public ID3D11Device
{
public:
    HRESULT CreateBuffer(const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** out) override
    {
        if (!desc || !out || !desc->ByteWidth)
            return E_INVALIDARG;
        auto* buffer = new Buffer;
        buffer->desc = *desc;
        buffer->allocated = (desc->ByteWidth + 15u) & ~15u;
        if (desc->BindFlags & D3D11_BIND_INDEX_BUFFER)
            buffer->target = GL_ELEMENT_ARRAY_BUFFER;
        else if (desc->BindFlags & D3D11_BIND_CONSTANT_BUFFER)
            buffer->target = GL_UNIFORM_BUFFER;
        else
            buffer->target = GL_ARRAY_BUFFER;
        buffer->usage = desc->Usage == D3D11_USAGE_DYNAMIC ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW;
        glGenBuffers(1, &buffer->name);
        Context::Upload(*buffer, init ? init->pSysMem : nullptr);
        *out = buffer;
        return S_OK;
    }

    HRESULT CreateTexture2D(const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out) override
    {
        if (!desc || !out || !desc->Width || !desc->Height)
            return E_INVALIDARG;
        Texture* texture = CreateTexture(*desc, init);
        if (!texture)
            return E_INVALIDARG;
        *out = texture;
        return S_OK;
    }

    HRESULT CreateShaderResourceView(ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) override
    {
        auto* texture = dynamic_cast<Texture*>(resource);
        if (!texture || !out)
            return E_INVALIDARG;
        // A one-slice array is only known to be an array once a view says so.
        if (desc && desc->ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY && texture->target == GL_TEXTURE_2D)
        {
            texture->target = GL_TEXTURE_2D_ARRAY;
            AllocateStorage(*texture, nullptr);
        }
        auto* view = new ShaderResourceView;
        view->texture = texture;
        *out = view;
        return S_OK;
    }

    HRESULT CreateRenderTargetView(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC* desc, ID3D11RenderTargetView** out) override
    {
        auto* texture = dynamic_cast<Texture*>(resource);
        if (!texture || !out)
            return E_INVALIDARG;
        auto* view = new RenderTargetView;
        view->texture = texture;
        if (desc && desc->ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY)
        {
            view->level = desc->Texture2DArray.MipSlice;
            view->layer = desc->Texture2DArray.FirstArraySlice;
        }
        else if (desc)
        {
            view->level = desc->Texture2D.MipSlice;
        }
        *out = view;
        return S_OK;
    }

    HRESULT CreateDepthStencilView(ID3D11Resource* resource, const D3D11_DEPTH_STENCIL_VIEW_DESC* desc, ID3D11DepthStencilView** out) override
    {
        auto* texture = dynamic_cast<Texture*>(resource);
        if (!texture || !out)
            return E_INVALIDARG;
        auto* view = new DepthStencilView;
        view->texture = texture;
        if (desc && desc->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY)
        {
            view->level = desc->Texture2DArray.MipSlice;
            view->layer = desc->Texture2DArray.FirstArraySlice;
        }
        else if (desc)
        {
            view->level = desc->Texture2D.MipSlice;
        }
        *out = view;
        return S_OK;
    }

    HRESULT CreateSamplerState(const D3D11_SAMPLER_DESC* desc, ID3D11SamplerState** out) override { return Make<SamplerState>(desc, out); }
    HRESULT CreateBlendState(const D3D11_BLEND_DESC* desc, ID3D11BlendState** out) override { return Make<BlendState>(desc, out); }
    HRESULT CreateRasterizerState(const D3D11_RASTERIZER_DESC* desc, ID3D11RasterizerState** out) override { return Make<RasterizerState>(desc, out); }
    HRESULT CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* desc, ID3D11DepthStencilState** out) override { return Make<DepthStencilState>(desc, out); }

    HRESULT CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* elements, UINT count, const void*, SIZE_T, ID3D11InputLayout** out) override
    {
        auto* layout = new InputLayout;
        UINT ends[kVertexSlots] = {};
        for (UINT i = 0; i < count; ++i)
        {
            const D3D11_INPUT_ELEMENT_DESC& d = elements[i];
            InputElement e;
            e.semantic = d.SemanticName;
            std::transform(e.semantic.begin(), e.semantic.end(), e.semantic.begin(), ::toupper);
            e.semanticIndex = d.SemanticIndex;
            e.slot = std::min(d.InputSlot, kVertexSlots - 1);
            e.perInstance = d.InputSlotClass == D3D11_INPUT_PER_INSTANCE_DATA;
            e.stepRate = d.InstanceDataStepRate;
            UINT bytes = 4;
            switch (d.Format)
            {
            case DXGI_FORMAT_R32G32B32A32_FLOAT: e.components = 4; e.type = GL_FLOAT; bytes = 16; break;
            case DXGI_FORMAT_R32G32B32_FLOAT: e.components = 3; e.type = GL_FLOAT; bytes = 12; break;
            case DXGI_FORMAT_R32G32_FLOAT: e.components = 2; e.type = GL_FLOAT; bytes = 8; break;
            case DXGI_FORMAT_R32_FLOAT: e.components = 1; e.type = GL_FLOAT; break;
            case DXGI_FORMAT_R32_UINT: e.components = 1; e.type = GL_UNSIGNED_INT; e.integer = true; break;
            case DXGI_FORMAT_R8G8B8A8_UNORM: e.components = 4; e.type = GL_UNSIGNED_BYTE; e.normalized = GL_TRUE; break;
            default:
                std::printf("gfx: unsupported vertex format %u\n", static_cast<unsigned>(d.Format));
                layout->Release();
                return E_INVALIDARG;
            }
            e.offset = d.AlignedByteOffset == 0xFFFFFFFFu ? ends[e.slot] : d.AlignedByteOffset;
            ends[e.slot] = e.offset + bytes;
            layout->elements.push_back(e);
        }
        *out = layout;
        return S_OK;
    }

    HRESULT CreateVertexShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11VertexShader** out) override
    {
        return MakeShader<VertexShader>(code, size, 'v', out);
    }
    HRESULT CreatePixelShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11PixelShader** out) override
    {
        return MakeShader<PixelShader>(code, size, 'f', out);
    }

    HRESULT CreateQuery(const D3D11_QUERY_DESC*, ID3D11Query** out) override
    {
        *out = new Query;
        return S_OK;
    }
    HRESULT CreateDeferredContext(UINT, ID3D11DeviceContext** out) override
    {
        *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT GetDeviceRemovedReason() override { return S_OK; }

private:
    template <class T, class Desc, class Interface>
    static HRESULT Make(const Desc* desc, Interface** out)
    {
        if (!desc || !out)
            return E_INVALIDARG;
        auto* state = new T;
        state->desc = *desc;
        *out = state;
        return S_OK;
    }

    template <class T, class Interface>
    static HRESULT MakeShader(const void* code, SIZE_T size, char stage, Interface** out)
    {
        const ShaderEntry* entry = EntryFromBytecode(code, size);
        if (!entry || entry->stage != stage || !out)
            return E_INVALIDARG;
        auto* shader = new T;
        shader->entry = entry;
        *out = shader;
        return S_OK;
    }
};

} // namespace

namespace king::gfx
{

FormatInfo DescribeFormat(DXGI_FORMAT format, UINT bindFlags)
{
    const bool depthBind = (bindFlags & D3D11_BIND_DEPTH_STENCIL) != 0;
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4 };
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 4 };
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return { GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8 };
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return { GL_RGBA32F, GL_RGBA, GL_FLOAT, 16, false, false, true };
    case DXGI_FORMAT_R11G11B10_FLOAT: return { GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV, 4 };
    case DXGI_FORMAT_R16G16_FLOAT: return { GL_RG16F, GL_RG, GL_HALF_FLOAT, 4 };
    case DXGI_FORMAT_R16_FLOAT: return { GL_R16F, GL_RED, GL_HALF_FLOAT, 2 };
    case DXGI_FORMAT_R8_UNORM: return { GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1 };
    case DXGI_FORMAT_R32_FLOAT:
        return { GL_R32F, GL_RED, GL_FLOAT, 4, false, false, true };
    case DXGI_FORMAT_D32_FLOAT: return { GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 4, true };
    case DXGI_FORMAT_R32_TYPELESS:
        if (depthBind)
            return { GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 4, true };
        return { GL_R32F, GL_RED, GL_FLOAT, 4, false, false, true };
    case DXGI_FORMAT_D24_UNORM_S8_UINT: return { GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 4, true, true };
    default: return {};
    }
}

void UploadTexels(const Texture& t, int level, int layer, const void* data, UINT rowPitch)
{
    const GLsizei width = std::max(1u, t.desc.Width >> level);
    const GLsizei height = std::max(1u, t.desc.Height >> level);
    gStateDirty = true;
    glBindTexture(t.target, t.name);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, rowPitch ? rowPitch / t.format.bytes : 0);
    if (t.target == GL_TEXTURE_2D_ARRAY)
        glTexSubImage3D(t.target, level, 0, 0, layer, width, height, 1, t.format.format, t.format.type, data);
    else if (t.target == GL_TEXTURE_CUBE_MAP)
        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer, level, 0, 0, width, height, t.format.format, t.format.type, data);
    else
        glTexSubImage2D(t.target, level, 0, 0, width, height, t.format.format, t.format.type, data);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

void AllocateStorage(Texture& t, const D3D11_SUBRESOURCE_DATA* init)
{
    if (t.name)
    {
        ForgetFramebuffers(t.name);
        glDeleteTextures(1, &t.name);
    }
    glGenTextures(1, &t.name);
    gStateDirty = true;
    glBindTexture(t.target, t.name);
    for (int level = 0; level < t.levels; ++level)
    {
        const GLsizei width = std::max(1u, t.desc.Width >> level);
        const GLsizei height = std::max(1u, t.desc.Height >> level);
        const FormatInfo& f = t.format;
        if (t.target == GL_TEXTURE_2D_ARRAY)
            glTexImage3D(t.target, level, f.internal, width, height, t.desc.ArraySize, 0, f.format, f.type, nullptr);
        else if (t.target == GL_TEXTURE_CUBE_MAP)
            for (int face = 0; face < 6; ++face)
                glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, level, f.internal, width, height, 0, f.format, f.type, nullptr);
        else
            glTexImage2D(t.target, level, f.internal, width, height, 0, f.format, f.type, nullptr);
    }
    glTexParameteri(t.target, GL_TEXTURE_MAX_LEVEL, t.levels - 1);
    glTexParameteri(t.target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(t.target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    if (init)
    {
        const int layers = t.target == GL_TEXTURE_2D ? 1 : static_cast<int>(t.desc.ArraySize);
        for (int layer = 0; layer < layers; ++layer)
            for (int level = 0; level < t.levels; ++level)
            {
                const D3D11_SUBRESOURCE_DATA& data = init[layer * t.levels + level];
                if (data.pSysMem)
                    UploadTexels(t, level, layer, data.pSysMem, data.SysMemPitch);
            }
    }
}

Texture* CreateTexture(const D3D11_TEXTURE2D_DESC& desc, const D3D11_SUBRESOURCE_DATA* init)
{
    const FormatInfo format = DescribeFormat(desc.Format, desc.BindFlags);
    if (!format.internal)
    {
        std::printf("gfx: unsupported texture format %u\n", static_cast<unsigned>(desc.Format));
        return nullptr;
    }

    auto* texture = new Texture;
    texture->desc = desc;
    texture->format = format;
    texture->levels = static_cast<int>(desc.MipLevels);
    if (texture->levels == 0)
        for (UINT size = std::max(desc.Width, desc.Height); size; size >>= 1)
            ++texture->levels;

    if (desc.Usage == D3D11_USAGE_STAGING)
    {
        texture->cpu.assign(static_cast<size_t>(desc.Width) * desc.Height * format.bytes, 0);
        return texture;
    }
    texture->target = (desc.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) ? GL_TEXTURE_CUBE_MAP
                      : desc.ArraySize > 1 ? GL_TEXTURE_2D_ARRAY
                                           : GL_TEXTURE_2D;
    AllocateStorage(*texture, init);
    return texture;
}

Texture::~Texture()
{
    if (name)
    {
        ForgetFramebuffers(name);
        gStateDirty = true;
        glDeleteTextures(1, &name);
    }
}

Buffer::~Buffer()
{
    gStateDirty = true;
    if (name)
        glDeleteBuffers(1, &name);
}

SamplerState::~SamplerState()
{
    for (auto& row : variants)
        for (GLuint name : row)
            if (name)
                glDeleteSamplers(1, &name);
}

bool NeedsDepthFirst()
{
    static const bool needs = []
    {
        const char* name = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
#if KING_GLES
        // Browsers name the real GPU under WEBGL_debug_renderer_info.
        if (const char* real = reinterpret_cast<const char*>(glGetString(0x9246)))
            name = real;
#endif
        const std::string gpu = name ? name : "";
        for (const char* tiled : { "Apple", "Adreno", "Mali", "PowerVR" })
            if (gpu.find(tiled) != std::string::npos)
                return false;
        return true;
    }();
    return needs;
}

} // namespace king::gfx

namespace king::platform
{

bool ReadBackBuffer(std::vector<uint8_t>& rgba, int& width, int& height)
{
    if (!gSwapChain)
        return false;
    const Texture& texture = gSwapChain->BackBuffer();
    width = static_cast<int>(texture.desc.Width);
    height = static_cast<int>(texture.desc.Height);
    rgba.resize(static_cast<size_t>(width) * height * 4);
    FramebufferKey key;
    key.color[0] = MakeAttachment(texture, 0, 0);
    BindFramebuffer(key);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    return true;
}

} // namespace king::platform

HRESULT D3D11CreateDeviceAndSwapChain(
    void*, D3D_DRIVER_TYPE driverType, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** outSwapChain,
    ID3D11Device** outDevice, D3D_FEATURE_LEVEL* outLevel, ID3D11DeviceContext** outContext)
{
    if (driverType != D3D_DRIVER_TYPE_HARDWARE || !desc)
        return E_FAIL;
    if (!king::platform::CreateGLContext(desc->OutputWindow))
        return E_FAIL;

    std::printf("Graphics: %s, %s\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
                reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    static bool initialized = false;
    if (!initialized)
    {
        initialized = true;
        InitShared();
    }

    *outDevice = new Device;
    *outContext = new Context;
    *outSwapChain = new SwapChain(desc->OutputWindow, desc->BufferDesc.Width, desc->BufferDesc.Height);
    if (outLevel)
        *outLevel = D3D_FEATURE_LEVEL_11_0;
    return S_OK;
}
