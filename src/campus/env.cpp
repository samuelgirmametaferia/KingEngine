// Sun position and image based lighting.
#include "campus.h"
#include "hlsl_cpu.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace king::campus
{
using shading::float3;

static bool gRealSun = false;
void UseRealSun(bool real) { gRealSun = real; }

Float3 SunDirection(float hours)
{
    if (gRealSun)
    {
        // 42.36 N, 71.09 W on 30 August, daylight saving time. The front looks 157 degrees
        // from north, which is -Z here, and +X runs to its left as seen from the building.
        const float d2r = 3.14159265f / 180.0f;
        const float solar = (hours - 0.75f - 12.0f) * 15.0f * d2r, lat = 42.36f * d2r, decl = 9.0f * d2r;
        const float up = std::sin(lat) * std::sin(decl) + std::cos(lat) * std::cos(decl) * std::cos(solar);
        const float south = std::sin(lat) * std::cos(decl) * std::cos(solar) - std::cos(lat) * std::sin(decl);
        const float west = std::cos(decl) * std::sin(solar);
        const float turn = 23.0f * d2r; // the front is that far east of south
        const float ahead = south * std::cos(turn) - west * std::sin(turn), left = south * std::sin(turn) + west * std::cos(turn);
        return { -left, up, -ahead };
    }
    // An art directed path rather than astronomy. The real equinox sun sets due west and
    // would leave the whole court in the west wing's shadow; here the low sun swings to
    // the south so golden hour lights the facade and throws long shadows up the lawn.
    struct Key
    {
        float hour, azimuth, elevation; // degrees; azimuth from south toward west
    };
    static const Key keys[] = {
        { 0.0f, 180.0f, -40.0f }, { 5.0f, -95.0f, -10.0f }, { 6.5f, -70.0f, 4.0f }, { 9.0f, -45.0f, 28.0f }, { 12.0f, -8.0f, 49.0f },
        { 15.8f, 34.0f, 34.0f },  { 17.5f, 13.0f, 14.0f },  { 18.3f, 34.0f, 4.0f },  { 18.9f, 52.0f, -4.5f }, { 19.8f, 75.0f, -11.0f },
        { 21.0f, 100.0f, -24.0f }, { 24.0f, 180.0f, -40.0f },
    };
    hours -= 24.0f * std::floor(hours / 24.0f);
    size_t i = 0;
    while (keys[i + 1].hour < hours) ++i;
    const float t = (hours - keys[i].hour) / (keys[i + 1].hour - keys[i].hour);
    const float d2r = 3.14159265f / 180.0f;
    float a0 = keys[i].azimuth, a1 = keys[i + 1].azimuth;
    if (a1 - a0 > 180.0f) a1 -= 360.0f;
    if (a0 - a1 > 180.0f) a1 += 360.0f;
    const float az = (a0 + (a1 - a0) * t) * d2r, el = (keys[i].elevation + (keys[i + 1].elevation - keys[i].elevation) * t) * d2r;
    return { -std::sin(az) * std::cos(el), std::sin(el), -std::cos(az) * std::cos(el) };
}

namespace
{
using Radiance = std::function<float3(float3)>;

float3 Direction(float u, float v)
{
    const float theta = v * 3.14159265f, phi = (u - 0.5f) * 6.2831853f;
    return float3(std::sin(theta) * std::sin(phi), std::cos(theta), std::sin(theta) * std::cos(phi) * (-1.0f));
}

void Basis(float3 d, float* y)
{
    y[0] = 0.282095f;
    y[1] = 0.488603f * d.y;
    y[2] = 0.488603f * d.z;
    y[3] = 0.488603f * d.x;
    y[4] = 1.092548f * d.x * d.y;
    y[5] = 1.092548f * d.y * d.z;
    y[6] = 0.315392f * (3.0f * d.z * d.z - 1.0f);
    y[7] = 1.092548f * d.x * d.z;
    y[8] = 0.546274f * (d.x * d.x - d.y * d.y);
}

Environment Bake(const Radiance& sky, int width)
{
    Environment env;
    const int w = std::max(width, 16), h = w / 2;
    Environment::Level top{ w, h, std::vector<float>((size_t)w * h * 3) };
    float solid = 0;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
        {
            const float3 d = Direction((i + 0.5f) / w, (j + 0.5f) / h);
            const float3 c = sky(d);
            float* out = &top.rgb[(size_t)(j * w + i) * 3];
            out[0] = c.x;
            out[1] = c.y;
            out[2] = c.z;
            const float dw = std::sin((j + 0.5f) / h * 3.14159265f);
            float y[9];
            Basis(d, y);
            for (int k = 0; k < 9; ++k)
            {
                env.sh[k][0] += c.x * y[k] * dw;
                env.sh[k][1] += c.y * y[k] * dw;
                env.sh[k][2] += c.z * y[k] * dw;
            }
            solid += dw;
        }
    const float band[9] = { 1.0f, 2.0f / 3, 2.0f / 3, 2.0f / 3, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
    for (int k = 0; k < 9; ++k)
        for (int c = 0; c < 3; ++c) env.sh[k][c] *= 4.0f * 3.14159265f / solid * band[k];
    env.mips.push_back(std::move(top));

    // Blurrier levels: each gathers from a small copy of the sky with a Phong lobe.
    const Environment::Level& src = env.mips[0];
    const int sw = 64, sh = 32;
    std::vector<float3> small((size_t)sw * sh), dirs((size_t)sw * sh);
    for (int j = 0; j < sh; ++j)
        for (int i = 0; i < sw; ++i)
        {
            float3 sum(0, 0, 0);
            int n = 0;
            for (int y = j * src.height / sh; y <= std::max(j * src.height / sh, (j + 1) * src.height / sh - 1); ++y)
                for (int x = i * src.width / sw; x <= std::max(i * src.width / sw, (i + 1) * src.width / sw - 1); ++x, ++n)
                {
                    const float* p = &src.rgb[(size_t)(y * src.width + x) * 3];
                    sum = sum + float3(p[0], p[1], p[2]);
                }
            small[(size_t)j * sw + i] = sum * (1.0f / (float)n);
            dirs[(size_t)j * sw + i] = Direction((i + 0.5f) / sw, (j + 0.5f) / sh);
        }
    const float powers[4] = { 200.0f, 48.0f, 12.0f, 3.0f };
    for (int level = 0; level < 4; ++level)
    {
        const int lw = std::max(w >> (level / 2 + 1), 16), lh = lw / 2;
        Environment::Level out{ lw, lh, std::vector<float>((size_t)lw * lh * 3) };
        for (int j = 0; j < lh; ++j)
            for (int i = 0; i < lw; ++i)
            {
                const float3 d = Direction((i + 0.5f) / lw, (j + 0.5f) / lh);
                float3 sum(0, 0, 0);
                float weight = 0;
                for (size_t s = 0; s < small.size(); ++s)
                {
                    const float c = shading::dot(d, dirs[s]);
                    if (c <= 0) continue;
                    const float k = std::pow(c, powers[level]) * std::sqrt(std::max(0.0f, 1.0f - dirs[s].y * dirs[s].y));
                    sum = sum + small[s] * k;
                    weight += k;
                }
                sum = sum * (1.0f / std::max(weight, 1e-20f));
                float* p = &out.rgb[(size_t)(j * lw + i) * 3];
                p[0] = sum.x;
                p[1] = sum.y;
                p[2] = sum.z;
            }
        env.mips.push_back(std::move(out));
    }
    return env;
}
} // namespace

Environment BakeEnvironment(float hours, int width)
{
    const Float3 s = SunDirection(hours);
    const float3 sun(s.x, s.y, s.z);
    return Bake([&](float3 d) {
        if (d.y < 0.0f) return shading::SkyAmbient(float3(0, -1, 0), sun);
        float3 c = shading::SkyFull(d, sun);
        // The sun disc is lit analytically; keep it out of the environment.
        return float3(std::min(c.x, 8.0f), std::min(c.y, 8.0f), std::min(c.z, 8.0f));
    }, width);
}

bool HdrImage::Load(const char* path)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char line[256];
    int w = 0, h = 0;
    while (std::fgets(line, sizeof(line), f))
        if (std::sscanf(line, "-Y %d +X %d", &h, &w) == 2) break;
    if (w < 8 || h < 4 || w > 16384 || h > 8192) { std::fclose(f); return false; }
    std::vector<unsigned char> rgbe((size_t)w * h * 4);
    bool ok = true;
    for (int y = 0; y < h && ok; ++y)
    {
        unsigned char head[4];
        ok = std::fread(head, 1, 4, f) == 4 && head[0] == 2 && head[1] == 2 && ((head[2] << 8) | head[3]) == w; // new style RLE only
        for (int c = 0; c < 4 && ok; ++c)
            for (int x = 0; x < w && ok;)
            {
                int n = std::fgetc(f);
                const bool run = n > 128;
                if (run) n -= 128;
                ok = n > 0 && x + n <= w;
                int v = 0;
                if (ok && run) v = std::fgetc(f);
                for (int i = 0; i < n && ok; ++i, ++x)
                {
                    if (!run) v = std::fgetc(f);
                    ok = v >= 0;
                    rgbe[((size_t)y * w + x) * 4 + c] = (unsigned char)v;
                }
            }
    }
    std::fclose(f);
    if (!ok) return false;
    width = w;
    height = h;
    rgb.resize((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; ++i)
    {
        const unsigned char* p = &rgbe[i * 4];
        const float s = p[3] ? std::ldexp(1.0f, (int)p[3] - 136) : 0.0f;
        for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = std::min(p[c] * s, 64.0f);
    }
    float brightest = -1.0f;
    for (size_t i = 0; i < (size_t)w * h / 2; ++i)
    {
        const unsigned char* p = &rgbe[i * 4];
        const float l = p[3] ? std::ldexp((float)p[0] + p[1] + p[2], (int)p[3] - 136) : 0.0f;
        if (l > brightest)
        {
            brightest = l;
            sunU = ((float)(i % w) + 0.5f) / (float)w;
        }
    }
    return true;
}

bool BakeEnvironmentFromHdr(const char* path, Environment& out, int width)
{
    HdrImage image;
    if (!image.Load(path)) return false;
    out = Bake([&](float3 d) {
        float u = std::atan2(d.x, -d.z) / 6.2831853f + 0.5f;
        float v = std::acos(std::max(-1.0f, std::min(1.0f, d.y))) / 3.14159265f;
        const int x = std::min(image.width - 1, std::max(0, (int)(u * image.width))), y = std::min(image.height - 1, std::max(0, (int)(v * image.height)));
        const float* p = &image.rgb[((size_t)y * image.width + x) * 3];
        return float3(p[0], p[1], p[2]);
    }, width);
    return true;
}

Float3 EvaluateIrradiance(const Environment& env, Float3 n)
{
    float y[9];
    Basis(float3(n.x, n.y, n.z), y);
    Float3 c{ 0, 0, 0 };
    for (int k = 0; k < 9; ++k)
    {
        c.x += env.sh[k][0] * y[k];
        c.y += env.sh[k][1] * y[k];
        c.z += env.sh[k][2] * y[k];
    }
    return { std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f) };
}

} // namespace king::campus
