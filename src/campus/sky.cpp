// The visible sky and the light it casts, baked on the CPU whenever the time changes.
#include "campus.h"
#include "hlsl_cpu.h"

#include <algorithm>
#include <cstring>

namespace king::campus
{
namespace
{
using shading::float3;
using render::SkyProbe;

constexpr float kPi = 3.14159265f;

float3 Sample(const HdrImage& image, float u, float v)
{
    const float x = (u - std::floor(u)) * image.width - 0.5f, y = std::min(std::max(v * image.height - 0.5f, 0.0f), image.height - 1.001f);
    const int x0 = (int)std::floor(x), y0 = (int)y;
    const float fx = x - x0, fy = y - y0;
    auto at = [&](int i, int j) {
        const float* p = &image.rgb[((size_t)j * image.width + (i + image.width) % image.width) * 3];
        return float3(p[0], p[1], p[2]);
    };
    return shading::lerp(shading::lerp(at(x0, y0), at(x0 + 1, y0), fx), shading::lerp(at(x0, y0 + 1), at(x0 + 1, y0 + 1), fx), fy);
}

float3 Capped(float3 c, float peak)
{
    const float m = std::max(c.x, std::max(c.y, c.z));
    return m > peak ? c * (peak / m) : c;
}

uint16_t Half(float v)
{
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = (int)((bits >> 23) & 0xFFu) - 112;
    if (exponent <= 0) return (uint16_t)sign;
    if (exponent >= 31) return (uint16_t)(sign | 0x7BFFu);
    return (uint16_t)(sign | ((uint32_t)exponent << 10) | ((bits >> 13) & 0x3FFu));
}

struct Weights
{
    float day, golden, blue, night;
};

Weights At(float sunElevation)
{
    using shading::smoothstep;
    Weights w;
    w.day = smoothstep(9.0f, 26.0f, sunElevation);
    w.golden = (1.0f - w.day) * smoothstep(-3.0f, 4.0f, sunElevation);
    w.blue = (1.0f - w.day - w.golden) * smoothstep(-17.0f, -8.0f, sunElevation);
    w.night = std::max(0.0f, 1.0f - w.day - w.golden - w.blue);
    return w;
}
} // namespace

void SkyBaker::Bake(float hours, SkyProbe& out) const
{
    using namespace shading;
    const Float3 s = SunDirection(hours);
    const float3 sun(s.x, s.y, s.z);
    const Weights w = At(std::asin(s.y) * 180.0f / kPi);
    const float sunU = std::atan2(sun.x, -sun.z) / (2.0f * kPi) + 0.5f;
    const float3 sunFlat = normalize(float3(sun.x, 0.0f, sun.z));
    const bool haveDay = day.width > 0, haveDusk = dusk.width > 0;

    const int width = SkyProbe::kWidth, height = SkyProbe::kHeight;
    std::vector<float3> pixels((size_t)width * height);
    for (int j = 0; j < height; ++j)
    {
        // Rays below the horizon repeat its colour; the photographs are mirrored there.
        const float v = (j + 0.5f) / height;
        const float theta = v * kPi;
        const float vSky = std::min(v, 0.496f);
        for (int i = 0; i < width; ++i)
        {
            const float u = (i + 0.5f) / width;
            const float phi = (u - 0.5f) * 2.0f * kPi;
            const float3 d(std::sin(theta) * std::sin(phi), std::cos(theta), -std::sin(theta) * std::cos(phi));
            const float up = saturate(d.y);
            const float3 flat = normalize(float3(d.x, 0.0f, d.z));
            const float toward = pow(saturate(dot(flat, sunFlat) * 0.5f + 0.5f), 3.0f);
            const float mu = saturate(dot(d, sun));

            float3 photo(0, 0, 0);
            float cloud = 0.0f, cloudLight = 0.0f;
            if (haveDay && w.day + w.golden + w.blue > 0.0f)
            {
                photo = Capped(Sample(day, u - sunU + day.sunU, vSky), 5.0f);
                // Cloud is the part of the photograph that is grey rather than blue.
                cloud = smoothstep(0.66f, 0.93f, photo.x / std::max(photo.z, 0.001f)) * smoothstep(0.015f, 0.10f, d.y);
                cloudLight = saturate(dot(photo, float3(0.2f, 0.6f, 0.2f)) * 0.9f);
            }

            float3 c(0, 0, 0);
            if (w.day > 0.0f)
            {
                float3 clear = shading::SkyBase(d, sun);
                if (haveDay)
                {
                    // The blue as the eye sees it, deepening upwards from a milky
                    // horizon; the photograph supplies the clouds, lit white.
                    clear = lerp(float3(0.42f, 0.74f, 1.42f), float3(0.88f, 1.11f, 1.44f), std::exp(-up * 3.2f));
                    clear = lerp(clear, float3(1.22f, 1.30f, 1.38f), std::exp(-up * 14.0f));
                    clear = clear + float3(0.35f, 0.30f, 0.22f) * pow(mu, 12.0f);
                    const float3 lit = float3(0.80f, 0.83f, 0.88f) + float3(0.55f, 0.53f, 0.50f) * smoothstep(0.35f, 1.0f, cloudLight);
                    clear = lerp(clear, lit, cloud * 0.9f);
                }
                c = c + clear * w.day;
            }
            if (w.golden > 0.0f)
            {
                // Warm all round the horizon, amber towards the sun, cooling through a
                // dusty rose to blue overhead.
                const float3 horizon = lerp(float3(1.08f, 0.62f, 0.38f), float3(2.35f, 1.08f, 0.32f), toward);
                float3 gold = lerp(float3(0.17f, 0.24f, 0.45f), float3(1.15f, 0.70f, 0.40f), std::exp(-up * 1.6f));
                gold = lerp(gold, horizon, std::exp(-up * 2.8f));
                gold = gold + float3(1.5f, 0.75f, 0.28f) * pow(mu, 14.0f);
                const float3 lit = lerp(float3(0.78f, 0.40f, 0.42f), float3(2.5f, 1.20f, 0.46f), toward) * (0.35f + 0.85f * cloudLight);
                gold = lerp(gold, lit, cloud * 0.88f);
                c = c + gold * w.golden;
            }
            if (w.blue > 0.0f)
            {
                float3 blue = haveDusk ? Capped(Sample(dusk, u - sunU + dusk.sunU, vSky), 6.0f) * float3(0.11f, 0.16f, 0.36f)
                                       : lerp(float3(0.14f, 0.15f, 0.28f), float3(0.015f, 0.035f, 0.12f), smoothstep(0.0f, 0.5f, up));
                blue = lerp(blue, float3(0.022f, 0.050f, 0.165f), smoothstep(0.10f, 0.75f, up) * 0.6f);
                blue = blue + float3(0.62f, 0.23f, 0.14f) * (toward * std::exp(-up * 8.0f));
                blue = blue + float3(0.10f, 0.04f, 0.09f) * std::exp(-up * 5.0f);
                const float3 lit = lerp(float3(0.070f, 0.060f, 0.135f), float3(0.46f, 0.17f, 0.17f), toward * std::exp(-up * 2.0f));
                blue = lerp(blue, lit, cloud * 0.75f);
                c = c + blue * w.blue;
            }
            if (w.night > 0.0f)
            {
                // Over a city: grey blue, warm towards the horizon, with thin cloud lit from below.
                float3 night = lerp(float3(0.046f, 0.045f, 0.062f), float3(0.007f, 0.011f, 0.027f), smoothstep(0.0f, 0.55f, up));
                night = night + float3(0.105f, 0.064f, 0.040f) * std::exp(-up * 7.0f);
                const float k = 1.0f / (up + 0.13f);
                const float3 q(d.x * k * 1.1f, 5.1f, d.z * k * 1.9f);
                const float n = Fbm4(q) * 0.68f + Fbm4(q * 3.6f + float3(5.2f, 1.3f, 9.1f)) * 0.32f;
                const float cover = smoothstep(0.47f, 0.76f, n) * smoothstep(0.02f, 0.20f, up);
                night = lerp(night, lerp(float3(0.036f, 0.033f, 0.040f), float3(0.130f, 0.088f, 0.062f), std::exp(-up * 2.6f)), cover * 0.75f);
                c = c + night * w.night;
            }
            pixels[(size_t)j * width + i] = c;
        }
    }

    // Sharp level, then box filtered copies for rougher surfaces.
    std::vector<float3> level = pixels, coarse;
    int lw = width, lh = height;
    for (int l = 0; l < SkyProbe::kLevels; ++l)
    {
        if (l == SkyProbe::kLevels - 1)
        {
            // The roughest level is a wide lobe over the sky, not just a small copy.
            std::vector<float3> dirs(level.size());
            for (int j = 0; j < lh; ++j)
                for (int i = 0; i < lw; ++i)
                {
                    const float theta = (j + 0.5f) / lh * kPi, phi = ((i + 0.5f) / lw - 0.5f) * 2.0f * kPi;
                    dirs[(size_t)j * lw + i] = float3(std::sin(theta) * std::sin(phi), std::cos(theta), -std::sin(theta) * std::cos(phi));
                }
            std::vector<float3> blurred((size_t)lw * lh);
            for (int j = 0; j < lh; ++j)
                for (int i = 0; i < lw; ++i)
                {
                    const float3 d = dirs[(size_t)j * lw + i];
                    float3 sum(0, 0, 0);
                    float total = 0.0f;
                    for (size_t k = 0; k < level.size(); ++k)
                    {
                        const float c = dot(d, dirs[k]);
                        if (c <= 0.5f) continue;
                        const float c2 = c * c, weight = c2 * c2 * c2 * std::sqrt(std::max(0.0f, 1.0f - dirs[k].y * dirs[k].y));
                        sum = sum + level[k] * weight;
                        total += weight;
                    }
                    blurred[(size_t)j * lw + i] = sum * (1.0f / std::max(total, 1e-6f));
                }
            level.swap(blurred);
        }

        std::vector<uint16_t>& half = out.levels[l];
        half.resize((size_t)lw * lh * 4);
        for (size_t i = 0; i < (size_t)lw * lh; ++i)
        {
            half[i * 4 + 0] = Half(level[i].x);
            half[i * 4 + 1] = Half(level[i].y);
            half[i * 4 + 2] = Half(level[i].z);
            half[i * 4 + 3] = Half(1.0f);
        }
        if (l == 2) coarse = level; // 256 x 128, for the irradiance below

        if (l + 1 < SkyProbe::kLevels)
        {
            lw /= 2;
            lh /= 2;
            std::vector<float3> next((size_t)lw * lh);
            for (int j = 0; j < lh; ++j)
                for (int i = 0; i < lw; ++i)
                {
                    const size_t a = (size_t)(j * 2) * lw * 2 + i * 2, b = a + (size_t)lw * 2;
                    next[(size_t)j * lw + i] = (level[a] + level[a + 1] + level[b] + level[b + 1]) * 0.25f;
                }
            level.swap(next);
        }
    }

    // Irradiance of the upper hemisphere; light off the ground is added in the shader.
    float sh[9][3] = {};
    const int cw = width / 4, ch = height / 4; // level 2
    for (int j = 0; j < ch / 2; ++j)
    {
        const float theta = (j + 0.5f) / ch * kPi;
        const float solid = std::sin(theta) * (kPi / ch) * (2.0f * kPi / cw);
        for (int i = 0; i < cw; ++i)
        {
            const float phi = ((i + 0.5f) / cw - 0.5f) * 2.0f * kPi;
            const float3 d(std::sin(theta) * std::sin(phi), std::cos(theta), -std::sin(theta) * std::cos(phi));
            const float basis[9] = { 0.282095f, 0.488603f * d.y, 0.488603f * d.z, 0.488603f * d.x, 1.092548f * d.x * d.y,
                                     1.092548f * d.y * d.z, 0.315392f * (3.0f * d.z * d.z - 1.0f), 1.092548f * d.x * d.z, 0.546274f * (d.x * d.x - d.y * d.y) };
            const float3 c = coarse[(size_t)j * cw + i];
            for (int k = 0; k < 9; ++k)
            {
                sh[k][0] += c.x * basis[k] * solid;
                sh[k][1] += c.y * basis[k] * solid;
                sh[k][2] += c.z * basis[k] * solid;
            }
        }
    }
    const float band[9] = { 1.0f, 2.0f / 3, 2.0f / 3, 2.0f / 3, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
    for (int k = 0; k < 9; ++k)
    {
        // Slightly desaturated: the surrounding city returns a neutral share of the sky.
        const float grey = 0.3f * sh[k][0] + 0.6f * sh[k][1] + 0.1f * sh[k][2];
        for (int c = 0; c < 3; ++c) out.sh[k][c] = lerp(sh[k][c], grey, 0.25f) * band[k] * 1.15f;
        out.sh[k][3] = 0.0f;
    }
    ++out.version;
}

} // namespace king::campus
