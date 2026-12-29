// Campus scene shader: procedural materials, analytic sky and local lights.
// The section above the HLSL-only guard is also compiled as C++ (see src/campus/hlsl_cpu.h),
// so the preview tool and the environment baker evaluate exactly the same functions.
// Material id travels in instance albedo.a (surfaces are opaque).

#ifndef CAMPUS_SHARED_ONCE
#define CAMPUS_SHARED_ONCE

// ---- material ids ------------------------------------------------------------
#define M_SKY 0
#define M_STONE 1
#define M_TRIM 2
#define M_GLASS 3
#define M_FRAME 4
#define M_BLADE 5
#define M_LAWN 6
#define M_PAVER 7
#define M_BARK 8
#define M_LEAF 9
#define M_CARD 24 // leaf cards cut out of an atlas; the atlas colour arrives as the tint
#define M_LIMB 25 // oak wood, textured by its own coordinates
#define M_PROBE 26 // a marker for a light probe
#define M_HEDGE 10
#define M_WATER 11
#define M_BRONZE 12
#define M_LAMP 13
#define M_ROAD 14
#define M_GRANITE 15
#define M_ROOF 16
#define M_SKYLINE 17
#define M_METAL 18
#define M_WOOD 19
#define M_LETTER 20
#define M_BRICK 21
#define M_COUNT 22
#define M_PAINT 22     // cars, boats and other plain coloured things
#define M_TAIL_LAMP 23
#define M_TEXTURED 32 // added to the id when a detail texture is bound

// ---- layout shared by geometry and shading -----------------------------------
static const float LAMP_X = 17.6f;      // lamp rows at x = +-LAMP_X
static const float LAMP_Z0 = -58.8f;
static const float LAMP_DZ = 16.8f;
static const float LAMP_COUNT = 7.0f;
static const float LAMP_Y = 3.75f;
static const float TREE_X0 = 24.0f;     // two tree rows each side
static const float TREE_X1 = 30.5f;
static const float TREE_Z0 = -56.0f;
static const float TREE_DZ = 10.5f;
static const float TREE_COUNT = 10.0f;
static const float WATER_Y = 0.12f;
static const float RIVER_Y = -1.6f;
static const float TERRACE_Y = 2.1f;
static const float PIXEL_ANGLE = 0.0011f;
static float gPixelAngle = 0.0011f; // the same for the lens in use

// ---- noise -------------------------------------------------------------------
static float Hash13(float3 p)
{
    float3 q = float3(frac(p.x * 0.1031f), frac(p.y * 0.1030f), frac(p.z * 0.0973f));
    float d = dot(q, float3(q.y + 33.33f, q.z + 33.33f, q.x + 33.33f));
    q = q + float3(d, d, d);
    return frac((q.x + q.y) * q.z);
}

static float Noise3(float3 p)
{
    float3 i = floor(p);
    float3 f = p - i;
    f = float3(f.x * f.x * (3.0f - 2.0f * f.x), f.y * f.y * (3.0f - 2.0f * f.y), f.z * f.z * (3.0f - 2.0f * f.z));
    float a = Hash13(i);
    float b = Hash13(i + float3(1.0f, 0.0f, 0.0f));
    float c = Hash13(i + float3(0.0f, 1.0f, 0.0f));
    float d = Hash13(i + float3(1.0f, 1.0f, 0.0f));
    float e = Hash13(i + float3(0.0f, 0.0f, 1.0f));
    float g = Hash13(i + float3(1.0f, 0.0f, 1.0f));
    float h = Hash13(i + float3(0.0f, 1.0f, 1.0f));
    float k = Hash13(i + float3(1.0f, 1.0f, 1.0f));
    return lerp(lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y), lerp(lerp(e, g, f.x), lerp(h, k, f.x), f.y), f.z);
}

// Noise that fades to its mean once its features drop below the pixel size.
static float NoiseAA(float3 p, float freq, float fw)
{
    float keep = saturate(1.5f - fw * freq * 2.5f);
    if (keep <= 0.0f) return 0.5f;
    return lerp(0.5f, Noise3(p * freq), keep);
}

static float Fbm4(float3 p)
{
    return Noise3(p) * 0.533f + Noise3(p * 2.03f) * 0.267f + Noise3(p * 4.01f) * 0.133f + Noise3(p * 8.05f) * 0.067f;
}

// Coverage of a thin line of half width w at distance d, filtered by footprint fw.
static float LineAA(float d, float w, float fw)
{
    float e = max(fw, 0.001f);
    return saturate((w + e * 0.5f - d) / e) * saturate(3.0f * w / e);
}

static float GridDist(float x, float period)
{
    return (0.5f - abs(frac(x / period) - 0.5f)) * period;
}

// ---- sky ---------------------------------------------------------------------
static float3 MoonDir() { return normalize(float3(-0.45f, 0.55f, -0.70f)); }

static float NightFactor(float3 sunDir) { return 1.0f - smoothstep(-0.14f, 0.05f, sunDir.y); }
static float LampsOn(float3 sunDir) { return 1.0f - smoothstep(0.0f, 0.12f, sunDir.y); }

static float3 SunTransmittance(float elevation)
{
    float airMass = 1.0f / (max(elevation, 0.0f) + 0.09f);
    return float3(exp(-0.030f * airMass), exp(-0.115f * airMass), exp(-0.28f * airMass));
}

// Direction and radiance of the shadow casting light (sun by day, moon by night).
static float3 KeyDir(float3 sunDir)
{
    if (sunDir.y > -0.04f) return normalize(float3(sunDir.x, max(sunDir.y, 0.03f), sunDir.z));
    return MoonDir();
}

static float3 KeyColor(float3 sunDir)
{
    // A low sun is pushed further toward amber than physics alone: golden hour should look it.
    float3 warm = lerp(float3(1.08f, 0.86f, 0.62f), float3(1.0f, 0.99f, 0.96f), smoothstep(0.18f, 0.52f, sunDir.y));
    if (sunDir.y > -0.04f) return SunTransmittance(sunDir.y) * warm * (3.45f * smoothstep(-0.04f, 0.09f, sunDir.y));
    return float3(0.17f, 0.25f, 0.45f) * smoothstep(0.04f, 0.2f, -sunDir.y);
}

// Smooth sky radiance without sun disc, clouds or stars.
static float3 SkyBase(float3 dir, float3 sunDir)
{
    float se = sunDir.y;
    float day = smoothstep(-0.16f, 0.22f, se);
    float up = saturate(dir.y);
    float mu = dot(dir, sunDir);
    float od = 0.36f / (up + 0.13f);
    float3 scatter = float3(1.0f - exp(-0.13f * od), 1.0f - exp(-0.30f * od), 1.0f - exp(-0.72f * od));
    float3 lightT = lerp(SunTransmittance(se), float3(1.0f, 1.0f, 1.0f), 0.45f);
    float3 sky = scatter * lightT * (day * 1.25f * (0.8f + 0.25f * mu * mu));
    float haze = exp(-up * 7.0f);
    sky = lerp(sky, float3(0.62f, 0.70f, 0.82f) * lightT * (day * 0.9f), haze * 0.45f);
    // Twilight: warm band around the sun's azimuth, violet opposite.
    float dusk = exp(-(se - 0.02f) * (se - 0.02f) * 45.0f);
    float toSun = saturate(mu * 0.5f + 0.5f);
    float band = exp(-up * 5.5f);
    sky = sky + float3(1.45f, 0.48f, 0.13f) * (dusk * band * pow(toSun, 4.0f));
    sky = sky + float3(0.30f, 0.14f, 0.30f) * (dusk * exp(-up * 3.0f) * (1.0f - toSun));
    sky = sky + SunTransmittance(se) * (pow(saturate(mu), 24.0f) * 0.35f * smoothstep(-0.08f, 0.06f, se));
    float night = NightFactor(sunDir);
    float3 nsky = lerp(float3(0.030f, 0.040f, 0.075f), float3(0.004f, 0.008f, 0.024f), smoothstep(0.0f, 0.6f, up));
    nsky = nsky + float3(0.075f, 0.045f, 0.030f) * exp(-up * 9.0f);
    return sky + nsky * night;
}

static float3 SkyFull(float3 dir, float3 sunDir)
{
    float3 sky = SkyBase(dir, sunDir);
    float night = NightFactor(sunDir);
    float mu = dot(dir, sunDir);
    sky = sky + SunTransmittance(sunDir.y) * (smoothstep(0.99992f, 0.99996f, mu) * 40.0f * smoothstep(-0.02f, 0.02f, sunDir.y));
    // Stars and moon.
    if (night > 0.0f && dir.y > 0.0f)
    {
        float3 c = floor(dir * 260.0f);
        float h = Hash13(c);
        if (h > 0.9965f)
        {
            float3 f = dir * 260.0f - c - float3(0.5f, 0.5f, 0.5f);
            float s = saturate(1.0f - length(f) * 1.9f);
            sky = sky + float3(0.85f, 0.9f, 1.0f) * (s * night * (h - 0.9965f) * 420.0f * saturate(dir.y * 5.0f));
        }
        float mm = dot(dir, MoonDir());
        if (mm > 0.99990f)
        {
            float crater = 0.65f + 0.5f * Fbm4(dir * 320.0f);
            sky = sky + float3(1.5f, 1.55f, 1.65f) * (smoothstep(0.99990f, 0.99993f, mm) * crater * night);
        }
        sky = sky + float3(0.10f, 0.12f, 0.18f) * (pow(saturate(mm), 600.0f) * night);
    }
    // Scattered cloud layer.
    if (dir.y > 0.01f)
    {
        float k = 1.0f / (dir.y + 0.12f);
        float3 p = float3(dir.x * k * 1.3f, 3.7f, dir.z * k * 2.2f);
        float n = Fbm4(p) * 0.75f + Fbm4(p * 3.7f + float3(5.2f, 1.3f, 9.1f)) * 0.25f;
        float cov = smoothstep(0.50f, 0.74f, n) * smoothstep(0.01f, 0.16f, dir.y);
        float thin = smoothstep(0.50f, 0.90f, n);
        float3 lit = SunTransmittance(sunDir.y) * (smoothstep(-0.12f, 0.10f, sunDir.y) * (1.05f + 1.4f * pow(saturate(mu), 5.0f) * (1.0f - thin)));
        float3 shade = SkyBase(float3(0.0f, 1.0f, 0.0f), sunDir) * 1.05f + float3(0.012f, 0.010f, 0.012f) * night;
        float3 cloud = shade + lit * (1.0f - 0.55f * thin);
        sky = lerp(sky, cloud, cov * 0.85f);
    }
    return sky;
}

static float3 SkyAmbient(float3 n, float3 sunDir)
{
    float3 zen = SkyBase(float3(0.0f, 1.0f, 0.0f), sunDir);
    float3 side = SkyBase(normalize(float3(n.x + 0.001f, 0.22f, n.z + 0.001f)), sunDir);
    float3 bounce = (KeyColor(sunDir) * (saturate(KeyDir(sunDir).y) * 0.20f) + zen * 0.35f) * float3(0.95f, 0.88f, 0.72f);
    float3 sky = lerp(side, zen, saturate(n.y)) * 1.45f;
    float3 amb = lerp(sky, bounce, saturate(-n.y * 0.8f + 0.25f));
    // Overall skylight is slightly desaturated: clouds and the city bounce light back.
    float lum = dot(amb, float3(0.3f, 0.6f, 0.1f));
    return lerp(amb, float3(lum, lum, lum), 0.35f) + float3(0.010f, 0.012f, 0.020f) * NightFactor(sunDir);
}

// ---- analytic occlusion ------------------------------------------------------
static float BoxDist2D(float x, float z, float x0, float z0, float x1, float z1)
{
    float dx = max(max(x0 - x, x - x1), 0.0f);
    float dz = max(max(z0 - z, z - z1), 0.0f);
    return sqrt(dx * dx + dz * dz);
}

static float ContactAO(float3 p, float3 n)
{
    float ax = abs(p.x);
    float base = p.y > TERRACE_Y - 0.05f && ax < 25.8f && p.z > 62.0f ? TERRACE_Y : 0.0f;
    float h = max(p.y - base, 0.0f);
    // Footprints of the buildings around the court, mirrored in x.
    float d = min(BoxDist2D(ax, p.z, 54.3f, -38.0f, 74.0f, 88.0f), BoxDist2D(ax, p.z, 25.8f, 68.6f, 54.3f, 88.0f));
    d = min(d, BoxDist2D(ax, p.z, 0.0f, 69.5f, 25.8f, 119.0f));
    d = min(d, BoxDist2D(ax, p.z, 52.0f, -96.0f, 123.0f, -16.0f));
    float ao = 1.0f - 0.45f * exp(-d * 0.55f) * exp(-h * 0.45f);
    // Under the portico.
    if (ax < 21.9f && p.z > 65.3f && p.z < 69.6f && p.y < 16.6f && p.y > TERRACE_Y - 0.1f)
        ao *= lerp(1.0f, 0.55f, smoothstep(65.3f, 68.0f, p.z) * (0.4f + 0.6f * smoothstep(3.0f, 15.0f, p.y)));
    if (n.y < -0.5f) ao *= 0.75f;
    return ao;
}

#ifdef CAMPUS_CPU
static float WaterTime() { return 0.0f; }
#else
static float WaterTime(); // defined with the frame constants
#endif

// ---- materials ---------------------------------------------------------------
struct Surf
{
    float3 albedo;
    float3 normal;
    float3 emissive;
    float rough;
    float metal;
    float trans;   // translucency
    float ao;
};

static float3 Bump(float3 p, float3 n, float freq, float amp, float fw)
{
    float keep = saturate(1.5f - fw * freq * 2.5f);
    if (keep <= 0.0f) return n;
    float e = 0.35f;
    float3 q = p * freq;
    float c = Noise3(q);
    float3 g = float3(Noise3(q + float3(e, 0.0f, 0.0f)) - c, Noise3(q + float3(0.0f, e, 0.0f)) - c, Noise3(q + float3(0.0f, 0.0f, e)) - c);
    g = g - n * dot(g, n);
    return normalize(n - g * (amp * keep));
}

// One train of river waves: adds its slope along (dx, dz), and drops out before it
// gets too fine for the pixel to hold.
static float3 Wave(float3 p, float dx, float dz, float len, float steep, float warp, float fw)
{
    float k = 6.2832f / len;
    float keep = saturate(len / max(fw * 3.0f, 0.001f) - 0.5f);
    float phase = (p.x * dx + p.z * dz) * k - WaterTime() * sqrt(9.8f * k) + warp;
    float slope = steep * keep * cos(phase);
    return float3(dx * slope, 0.0f, dz * slope);
}

// Wind chop on the Charles: crossing wave trains from the south west, bent by noise so
// their crests are short, with slicks of calmer water between the gusts.
static float3 RiverNormal(float3 p, float fw)
{
    float a = Noise3(float3(p.x * 0.13f, 0.0f, p.z * 0.13f)) * 9.0f + Noise3(float3(p.x * 0.61f, 2.0f, p.z * 0.61f)) * 3.0f;
    float b = Noise3(float3(p.x * 0.37f + 9.0f, 0.0f, p.z * 0.37f)) * 8.0f + Noise3(float3(p.x * 1.10f, 6.0f, p.z * 1.10f)) * 2.5f;
    float gust = 0.35f + 0.85f * smoothstep(0.35f, 0.65f, Noise3(float3(p.x * 0.012f + WaterTime() * 0.03f, 4.0f, p.z * 0.035f)));
    float3 g = Wave(p, 0.55f, 0.835f, 7.3f, 0.026f, a, fw) + Wave(p, 0.91f, 0.41f, 4.1f, 0.038f, b, fw)
             + Wave(p, 0.17f, 0.985f, 2.3f, 0.065f, a * 1.7f, fw) + Wave(p, 0.80f, -0.60f, 1.37f, 0.055f, b * 1.6f, fw)
             + Wave(p, -0.30f, 0.954f, 0.83f, 0.062f, a * 2.6f, fw) + Wave(p, 0.99f, 0.14f, 0.47f, 0.055f, b * 2.9f, fw);
    // Fine chop from two more noise slopes, which have no rows to line up in.
    float fine = saturate(1.6f - fw * 3.5f) * 0.11f;
    float3 q = float3(p.x * 2.6f + WaterTime() * 0.7f, 0.0f, p.z * 2.6f + WaterTime() * 1.1f);
    float c = Noise3(q);
    g = g + float3((Noise3(q + float3(0.4f, 0.0f, 0.0f)) - c) * fine, 0.0f, (Noise3(q + float3(0.0f, 0.0f, 0.4f)) - c) * fine);
    return normalize(float3(-g.x * gust, 1.0f, -g.z * gust));
}

static float3 WaterNormal(float3 p, float3 n, float fw)
{
    if (p.y < -0.5f) return RiverNormal(p, fw);
    float3 q = p + float3(WaterTime() * 0.11f, 0.0f, WaterTime() * 0.07f);
    // A breath of wind ruffles the pool in patches and leaves the rest nearly still.
    float breeze = 0.45f + 1.4f * smoothstep(0.48f, 0.72f, Noise3(float3(p.x * 0.22f + WaterTime() * 0.05f, 0.0f, p.z * 0.11f + WaterTime() * 0.09f)));
    float3 r = Bump(q, n, 1.3f, 0.022f * breeze, fw * 0.25f);
    q = p - float3(WaterTime() * 0.05f, 0.0f, WaterTime() * 0.13f);
    return Bump(q, r, 4.2f, 0.007f * breeze, fw * 0.25f);
}

#ifdef CAMPUS_CPU
static float PbrAmount() { return 0.0f; }
#else
static float PbrAmount(); // 1 when scanned material maps are in use
#endif

// Turf colour at a point of the lawn: patches, dry spells, clover and mowing stripes.
static float3 LawnColour(float3 p, float fw)
{
    float patch = NoiseAA(p, 0.11f, fw);
    float mid = NoiseAA(p, 0.9f, fw);
    float stripe = smoothstep(-0.25f, 0.25f, sin(p.x * 1.4960f)) - 0.5f;
    float tuft = NoiseAA(p, 3.1f, fw);
    float3 g = lerp(float3(0.040f, 0.072f, 0.022f), float3(0.088f, 0.122f, 0.036f), patch);
    g = lerp(g, float3(0.130f, 0.135f, 0.058f), smoothstep(0.52f, 0.86f, mid) * 0.22f); // dry patches
    g = lerp(g, float3(0.030f, 0.062f, 0.026f), smoothstep(0.55f, 0.80f, NoiseAA(p, 0.37f, fw)) * 0.6f); // clover
    g = lerp(g, g * float3(1.16f, 1.08f, 0.78f), smoothstep(0.45f, 0.80f, NoiseAA(p, 0.23f, fw)) * 0.5f); // thinner, sun-tired turf
    g = g * (1.0f + stripe * 0.24f + (tuft - 0.5f) * 0.45f);
    g = g * float3(0.26f, 0.43f, 0.36f);
    return g;
}

// Darkening just below a projecting course, fading out over the next metre or so.
static float UnderLedge(float y, float ledge) { return saturate(1.0f - (ledge - y) * 0.8f) * step(y, ledge); }

// Old limestone is dirtiest where water runs off a ledge or lies on it. The heights
// are those of the courses the facades are built with.
static float3 Weather(int id, float3 p, float3 n, float3 albedo, float streak, float mid)
{
    float y = p.y;
    float dome = step(length(float3(p.x, 0.0f, p.z - 100.0f)), 20.5f) * step(30.5f, y);
    float under = max(max(UnderLedge(y, 4.6f), UnderLedge(y, 17.2f)), max(UnderLedge(y, 18.8f), UnderLedge(y, 26.0f)));
    under = max(under, dome * max(UnderLedge(y, 37.5f), UnderLedge(y, 38.2f)));
    float soot = under * (0.35f + 0.65f * smoothstep(0.35f, 0.75f, streak)) * (1.0f - abs(n.y));
    albedo = albedo * (1.0f - soot * 0.34f);
    // Soffits never get rained clean.
    albedo = albedo * (1.0f - saturate(-n.y) * 0.22f);
    if (id == M_TRIM)
    {
        // The crowns of the main cornices have gone dark and grey.
        float crown = max(step(19.0f, y) * step(y, 19.62f), step(20.1f, y) * step(y, 21.05f)) * step(y, 30.0f);
        albedo = lerp(albedo, float3(0.13f, 0.14f, 0.145f), crown * (0.35f + 0.4f * mid));
        // Verdigris from the copper on the stepped rings of the dome.
        float ring = dome * step(37.4f, y) * step(y, 38.6f) * smoothstep(0.35f, 0.9f, n.y + (mid - 0.5f) * 0.6f);
        albedo = lerp(albedo, float3(0.16f, 0.27f, 0.23f), ring * 0.75f);
    }
    return albedo;
}

// tint: tuft shade, blade shade and how far up the blade this is.
static float3 BladeColour(float3 g, float3 tint)
{
    float3 blade = lerp(g, g * float3(1.20f, 1.12f, 0.80f), tint.x * tint.x);
    return blade * (0.70f + 0.55f * tint.z) * (0.90f + 0.2f * tint.y);
}

static Surf MakeSurface(int id, float3 p, float3 n, float3 tint, float rough, float fw, float3 sunDir)
{
    Surf s;
    s.albedo = tint;
    s.normal = n;
    s.emissive = float3(0.0f, 0.0f, 0.0f);
    s.rough = rough;
    s.metal = 0.0f;
    s.trans = 0.0f;
    s.ao = 1.0f;
    float ax = abs(n.x);
    float ay = abs(n.y);
    float az = abs(n.z);
    float u = ax > az ? p.z : p.x;

    if (id == M_STONE || id == M_TRIM)
    {
        // Indiana limestone: coursed blocks, mottling, rain streaks and base soiling.
        float course = id == M_STONE ? 0.62f : 1.55f;
        float length0 = id == M_STONE ? 1.55f : 2.10f;
        float v = ay > 0.7f ? p.z : p.y;
        float uu = ay > 0.7f ? p.x : u;
        float row = floor(v / course);
        float off = Hash13(float3(row, 7.0f, 3.0f)) * length0;
        float col = floor((uu + off) / length0);
        float dv = GridDist(v, course);
        float du = GridDist(uu + off, length0);
        float joint = id == M_STONE ? max(LineAA(dv, 0.007f, fw), LineAA(du, 0.006f, fw)) : LineAA(dv, 0.004f, fw) * 0.6f;
        float tone = Hash13(float3(col, row, ax > az ? 1.0f : 2.0f));
        float blockKeep = saturate(1.6f - fw * 1.6f) * (1.0f - 0.7f * PbrAmount());
        float mott = NoiseAA(p, 0.23f, fw);
        float mid = NoiseAA(p, 1.7f, fw);
        float grain = NoiseAA(p, 23.0f, fw);
        float shade = 1.0f + (tone - 0.5f) * 0.20f * blockKeep + (mott - 0.5f) * 0.12f + (mid - 0.5f) * 0.07f + (grain - 0.5f) * 0.20f;
        float warm = (Hash13(float3(col + 31.0f, row, 5.0f)) - 0.5f) * blockKeep;
        s.albedo = s.albedo * shade * float3(1.0f + warm * 0.06f, 1.0f, 1.0f - warm * 0.08f);
        // Streaks gather in places rather than running evenly along every wall.
        float streak = NoiseAA(float3(uu * 1.1f + NoiseAA(p, 0.5f, fw) * 2.5f, v * 0.11f, ax * 9.0f), 1.0f, fw);
        float stain = smoothstep(0.66f, 0.95f, streak) * smoothstep(0.55f, 0.85f, NoiseAA(p, 0.07f, fw)) * (1.0f - ay);
        s.albedo = lerp(s.albedo, s.albedo * float3(0.74f, 0.73f, 0.70f), stain);
        s.albedo = Weather(id, p, n, s.albedo, streak, mid);
        float soil = saturate(1.0f - (p.y - 0.1f) * 0.8f) * (0.4f + 0.6f * mid);
        s.albedo = s.albedo * (1.0f - soil * 0.35f);
        joint *= 1.0f - PbrAmount();
        s.albedo = s.albedo * (1.0f - joint * 0.42f);
        s.normal = Bump(p, n, 9.0f, 0.22f * (1.0f - PbrAmount()), fw);
        if (ay < 0.7f && dv < 0.03f && PbrAmount() < 0.5f)
        {
            float side = frac(v / course) < 0.5f ? -1.0f : 1.0f;
            s.normal = normalize(s.normal + float3(0.0f, side * 0.35f * saturate(0.012f / max(fw, 0.004f)), 0.0f));
        }
        s.rough = 0.82f;
    }
    else if (id == M_GLASS)
    {
        // Rooms follow the bays, which are wider behind the portico.
        float bay = p.z > 66.0f && abs(p.x) < 22.5f ? 5.0f : 4.2f;
        float3 cell = float3(floor(p.x / bay + 0.5f), floor((p.y - 0.4f) / 4.1f), floor(p.z / 4.2f + 0.5f));
        float h = Hash13(cell + float3(11.0f, 5.0f, 2.0f));
        float lit = step(0.36f, h) * LampsOn(sunDir);
        float fy = frac((p.y - 0.4f) / 4.1f);
        // Blinds are drawn to a different height in each window.
        float3 sash = float3(floor(u / (bay / 3.0f)), cell.y, cell.z);
        float blind = step(0.92f - 0.6f * Hash13(cell + float3(3.0f, 1.0f, 9.0f)) - 0.18f * Hash13(sash), fy);
        float furn = smoothstep(0.34f, 0.30f, fy) * step(0.45f, NoiseAA(float3(u * 1.4f, p.y * 1.4f, 3.0f), 1.0f, fw));
        float3 warm = lerp(float3(1.0f, 0.55f, 0.22f), float3(1.0f, 0.86f, 0.62f), Hash13(cell));
        float level = 0.35f + 0.65f * Hash13(cell + float3(7.0f, 7.0f, 7.0f));
        float3 inside = warm * (level * (0.55f + 0.65f * fy));
        inside = lerp(inside, inside * float3(0.75f, 0.55f, 0.40f), blind);
        inside = inside * (1.0f - 0.65f * furn);
        // By day the rooms only show faintly: ceilings catch some light, blinds more.
        float3 dim = float3(0.55f, 0.55f, 0.52f) * (level * fy * fy * (1.0f - 0.6f * furn) + 0.7f * blind * step(0.5f, h));
        s.emissive = inside * (lit * 2.3f) + dim * (0.07f * (1.0f - LampsOn(sunDir)));
        float slat = 1.0f - 0.3f * LineAA(GridDist(p.y, 0.16f), 0.03f, fw);
        float drawn = blind * step(0.42f, h);
        float shade = Hash13(sash + float3(2.0f, 8.0f, 4.0f));
        s.albedo = float3(0.012f, 0.018f, 0.024f) + float3(0.09f, 0.09f, 0.085f) * (drawn * slat * (0.5f + 0.8f * shade));
        // Desks, lamps and shelving seen dimly through the lower panes.
        s.albedo = s.albedo + float3(0.035f, 0.028f, 0.020f) * (furn * (1.0f - drawn) * shade);
        // Slightly uneven panes catch the sky differently.
        float3 jitter = float3(Hash13(cell + float3(1.0f, 0.0f, 0.0f)), Hash13(cell + float3(0.0f, floor(p.y * 1.2f), 0.0f)), Hash13(cell + float3(0.0f, 0.0f, floor(u * 0.9f)))) - float3(0.5f, 0.5f, 0.5f);
        float3 pane = float3(floor(u / 0.62f), floor(p.y / 0.95f), ax * 5.0f);
        jitter = jitter + (float3(Hash13(pane), Hash13(pane + float3(9.0f, 0.0f, 0.0f)), Hash13(pane + float3(0.0f, 0.0f, 9.0f))) - float3(0.5f, 0.5f, 0.5f)) * (0.3f * saturate(1.5f - fw * 3.0f));
        s.normal = normalize(n + jitter * 0.045f);
        s.rough = 0.05f;
    }
    else if (id == M_FRAME)
    {
        s.albedo = float3(0.30f, 0.33f, 0.32f) * (0.85f + 0.3f * NoiseAA(p, 3.0f, fw));
        s.rough = 0.6f;
        s.metal = 0.0f;
    }
    else if (id == M_LAWN || id == M_BLADE)
    {
        float fine = NoiseAA(p, 14.0f, fw);
        float3 g = LawnColour(p, fw);
        if (id == M_BLADE)
        {
            float t = tint.z;
            s.albedo = BladeColour(g, tint);
            s.trans = 0.5f;
            s.ao = 0.62f + 0.38f * t;
            s.rough = 0.62f;
        }
        else
        {
            // Matched to the blades' average, so gaps between them never read as bare.
            s.albedo = g * (0.75f + 0.5f * fine) * 1.30f;
            s.trans = 0.5f; // turf is all blades, and lights up from behind like them
            s.normal = Bump(p, n, 18.0f, 0.9f, fw);
            s.rough = 0.95f;
        }
    }
    else if (id == M_PAVER || id == M_GRANITE)
    {
        float pw = id == M_PAVER ? 0.9f : 1.8f;
        float ph = id == M_PAVER ? 0.6f : 0.45f;
        float v = ay > 0.7f ? p.z : p.y;
        float uu = ay > 0.7f ? p.x : u;
        float row = floor(v / ph);
        float off = frac(row * 0.5f) * pw + Hash13(float3(row, 1.0f, 2.0f)) * 0.2f;
        float col = floor((uu + off) / pw);
        float joint = max(LineAA(GridDist(v, ph), 0.006f, fw), LineAA(GridDist(uu + off, pw), 0.006f, fw));
        float tone = Hash13(float3(col, row, 4.0f));
        float speck = NoiseAA(p, 38.0f, fw);
        float blot = NoiseAA(p, 0.45f, fw);
        // Slab to slab differences even out with distance, or the walks look blotched.
        float even = saturate(1.3f - fw * 3.0f);
        s.albedo = s.albedo * (0.98f + (tone - 0.5f) * (0.08f + 0.16f * even) + (speck - 0.5f) * 0.45f * even + (blot - 0.5f) * 0.12f);
        s.albedo = s.albedo * (1.0f - 0.5f * joint * (1.0f - PbrAmount()));
        s.normal = Bump(p, n, 14.0f, 0.25f, fw);
        s.rough = id == M_PAVER ? 0.86f : 0.78f; // dry stone: no mirror at grazing angles
        // The river keeps the foot of its wall dark with damp and weed.
        float wet = 1.0f - smoothstep(RIVER_Y + 0.5f, RIVER_Y + 0.95f, p.y + (blot - 0.5f) * 0.4f);
        s.albedo = s.albedo * lerp(float3(1.0f, 1.0f, 1.0f), float3(0.11f, 0.13f, 0.09f), wet);
        if (p.y < 0.36f && p.z < -170.0f) s.albedo = s.albedo * float3(0.62f, 0.62f, 0.64f); // weathered river wall
    }
    else if (id == M_BARK)
    {
        float ang = atan2(n.z, n.x);
        float ridge = NoiseAA(float3(ang * 7.0f, p.y * 1.6f, floor(p.x * 0.3f)), 1.0f, fw * 9.0f);
        float fine = NoiseAA(p, 17.0f, fw);
        ridge = lerp(ridge, NoiseAA(p, 9.0f, fw), smoothstep(3.0f, 5.0f, p.y));
        s.albedo = float3(0.115f, 0.088f, 0.066f) * (0.45f + 1.1f * ridge) * (0.7f + 0.6f * fine);
        s.albedo = lerp(s.albedo, float3(0.11f, 0.125f, 0.075f), smoothstep(0.62f, 0.8f, NoiseAA(p, 1.3f, fw)) * 0.4f);
        s.normal = Bump(p, n, 14.0f, 0.9f, fw);
        s.rough = 0.95f;
    }
    else if (id == M_LEAF || id == M_HEDGE)
    {
        float h = NoiseAA(p, 0.55f, fw);
        float h2 = NoiseAA(p, 6.0f, fw);
        float3 g = lerp(float3(0.030f, 0.064f, 0.020f), float3(0.092f, 0.132f, 0.032f), h);
        g = lerp(g, float3(0.145f, 0.125f, 0.040f), smoothstep(0.62f, 0.84f, NoiseAA(p, 0.21f, fw)) * 0.55f);
        g = lerp(g, float3(0.028f, 0.070f, 0.045f), smoothstep(0.55f, 0.80f, NoiseAA(p, 0.13f, fw)) * 0.6f);
        s.albedo = g * (0.55f + 0.9f * h2) * (tint * 2.0f);
        s.trans = 0.6f;
        s.rough = 0.62f;
        if (id == M_HEDGE)
        {
            s.albedo = s.albedo * 0.75f;
            s.normal = Bump(p, n, 11.0f, 2.2f, fw);
            s.ao = 0.55f + 0.45f * saturate(p.y / 1.0f);
            s.trans = 0.3f;
        }
    }
    else if (id == M_CARD)
    {
        s.albedo = tint;
        s.trans = 0.6f;
        s.rough = 0.68f;
    }
    else if (id == M_WATER)
    {
        s.normal = WaterNormal(p, n, fw);
        s.albedo = float3(0.010f, 0.020f, 0.022f);
        s.rough = 0.03f;
        if (p.y < -0.5f)
        {
            // Silty river water. Waves too small to see spread the sun into a glitter path.
            s.albedo = float3(0.014f, 0.017f, 0.012f);
            s.rough = clamp(0.11f + fw * 0.09f, 0.11f, 0.32f);
        }
    }
    else if (id == M_BRONZE)
    {
        float patina = smoothstep(0.50f, 0.75f, Fbm4(p * 2.4f));
        s.albedo = lerp(float3(0.23f, 0.14f, 0.065f), float3(0.09f, 0.19f, 0.15f), patina);
        s.metal = 1.0f - patina * 0.7f;
        s.rough = 0.35f + 0.35f * patina;
    }
    else if (id == M_LAMP)
    {
        s.albedo = float3(0.55f, 0.52f, 0.45f);
        s.emissive = float3(1.0f, 0.68f, 0.34f) * (9.0f * LampsOn(sunDir));
        s.rough = 0.2f;
    }
    else if (id == M_ROAD)
    {
        s.albedo = float3(0.085f, 0.083f, 0.080f) * (0.8f + 0.4f * NoiseAA(p, 9.0f, fw));
        // Older repairs in darker patches, and tar sealed cracks that wander only here
        // and there, so no mark comes round again with the texture.
        s.albedo = s.albedo * (1.0f - 0.22f * smoothstep(0.62f, 0.64f, Fbm4(float3(p.x * 0.09f, 3.0f, p.z * 0.35f))));
        float crack = LineAA(abs(Fbm4(float3(p.x * 0.45f, 7.0f, p.z * 0.45f)) - 0.5f), 0.0018f, fw * 0.2f);
        float run = smoothstep(0.52f, 0.7f, Fbm4(float3(p.x * 0.07f, 11.0f, p.z * 0.07f)));
        run *= smoothstep(0.45f, 0.62f, Noise3(float3(p.x * 0.9f, 5.0f, p.z * 0.9f))); // no closed loops
        s.albedo = s.albedo * (1.0f - 0.35f * crack * run);
        s.rough = 0.9f;
    }
    else if (id == M_ROOF)
    {
        // Flat roofing: ballast gravel or sheet membrane, lapped every few metres,
        // with drifts of grit and the dark rings where rain has stood.
        float grain = NoiseAA(p, 26.0f, fw) - 0.5f;
        float clump = NoiseAA(p, 5.0f, fw) - 0.5f;
        float flat = step(0.7f, n.y);
        float seam = LineAA(GridDist(p.x + Hash13(float3(floor(p.z / 11.0f), 2.0f, 5.0f)) * 3.0f, 3.2f), 0.035f, fw) * flat;
        float pond = smoothstep(0.55f, 0.72f, Fbm4(float3(p.x * 0.16f, 1.0f, p.z * 0.16f))) * flat;
        float grit = Fbm4(float3(p.x * 0.045f, 8.0f, p.z * 0.045f)) - 0.5f;
        s.albedo = s.albedo * (1.0f + grain * 0.7f + clump * 0.3f + grit * 0.7f);
        s.albedo = s.albedo * (1.0f - 0.28f * pond) * (1.0f - 0.3f * seam);
        s.rough = 0.88f - 0.2f * pond;
    }
    else if (id == M_SKYLINE)
    {
        // Distant buildings, each colour with its own kind of facade: punched
        // windows, ribbon windows or a glass curtain wall.
        float style = frac(tint.x * 41.0f + tint.z * 17.0f);
        float along = abs(n.x) > 0.5f ? p.z : p.x;
        float wide = style < 0.45f ? 2.7f : style < 0.72f ? 6.0f : 1.6f;
        float high = style < 0.72f ? 3.5f : 3.9f;
        float ww = style < 0.45f ? 0.5f : style < 0.72f ? 0.96f : 0.9f;
        float wh = style < 0.45f ? 0.55f : style < 0.72f ? 0.45f : 0.8f;
        float3 cell = float3(floor(along / wide), floor(p.y / high), floor(p.x * 0.03f + p.z * 0.07f));
        float wall = step(abs(n.y), 0.5f);
        float win = step(1.0f - ww, frac(along / wide)) * step(1.0f - wh, frac(p.y / high)) * wall;
        float keep = saturate(1.5f - fw * 0.7f);
        float cover = lerp(ww * wh * wall, win, keep);
        float3 glazing = float3(0.040f, 0.052f, 0.070f) * (0.6f + 0.9f * lerp(0.5f, Hash13(cell), keep));
        float soil = 0.85f + 0.3f * NoiseAA(p, 0.12f, fw);
        s.albedo = lerp(s.albedo * soil * (1.0f - 0.12f * LineAA(GridDist(p.y, high), 0.14f, fw) * wall), glazing, cover);
        float on = step(0.68f, Hash13(cell));
        s.emissive = float3(1.0f, 0.75f, 0.45f) * (LampsOn(sunDir) * lerp(0.10f * wall, on * win * 0.9f, keep));
        s.rough = lerp(0.8f, 0.18f, cover);
    }
    else if (id == M_METAL)
    {
        float band = GridDist(u + p.y * 0.3f, 1.3f);
        s.albedo = s.albedo * (0.85f + 0.3f * NoiseAA(p, 0.35f, fw)) * (1.0f - 0.3f * LineAA(band, 0.015f, fw));
        s.metal = 0.85f;
        s.rough = 0.32f;
    }
    else if (id == M_BRICK)
    {
        float row = floor(p.y / 0.085f);
        float joint = max(LineAA(GridDist(p.y, 0.085f), 0.006f, fw), LineAA(GridDist(u + row * 0.11f, 0.22f), 0.006f, fw));
        float tone = lerp(0.5f, Hash13(float3(floor((u + row * 0.11f) / 0.22f), row, 2.0f)), saturate(1.5f - fw * 12.0f));
        s.albedo = lerp(s.albedo * (0.7f + 0.6f * tone), float3(0.35f, 0.31f, 0.27f), joint);
        s.rough = 0.9f;
    }
    else if (id == M_WOOD)
    {
        float g = NoiseAA(float3(p.x * 2.0f, p.y * 40.0f, p.z * 2.0f), 1.0f, fw * 20.0f);
        s.albedo = float3(0.22f, 0.115f, 0.050f) * (0.6f + 0.8f * g);
        s.rough = 0.5f;
    }
    else if (id == M_LETTER)
    {
        s.albedo = float3(0.050f, 0.040f, 0.028f);
        s.rough = 0.6f;
    }
    else if (id == M_TAIL_LAMP)
    {
        s.emissive = s.albedo * (6.0f * LampsOn(sunDir));
    }
    return s;
}

// ---- lighting ----------------------------------------------------------------
static float3 LocalLight(float3 p, float3 n, float3 lp, float3 color, float radius)
{
    float3 d = lp - p;
    float d2 = dot(d, d);
    float win = saturate(1.0f - d2 / (radius * radius));
    if (win <= 0.0f) return float3(0.0f, 0.0f, 0.0f);
    float ndl = saturate(dot(n, d * (1.0f / sqrt(d2 + 0.0001f))) * 0.85f + 0.15f);
    return color * (ndl * win * win / (1.0f + d2 * 0.12f));
}

static float3 NightLights(float3 p, float3 n, float3 sunDir)
{
    float on = LampsOn(sunDir);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    if (on <= 0.0f) return sum;
    // Path lamps: nearest two posts in the nearest row.
    float side = p.x < 0.0f ? -1.0f : 1.0f;
    float k = clamp(floor((p.z - LAMP_Z0) / LAMP_DZ), 0.0f, LAMP_COUNT - 2.0f);
    for (int i = 0; i < 2; ++i)
    {
        float3 lp = float3(side * LAMP_X, LAMP_Y, LAMP_Z0 + (k + (float)i) * LAMP_DZ);
        sum = sum + LocalLight(p, n, lp, float3(1.0f, 0.66f, 0.34f) * 7.0f, 14.0f);
    }
    // Facade floodlights washing up the portico.
    if (p.z > 58.0f && abs(p.x) < 34.0f)
    {
        // Set into the terrace in front of every other bay.
        float j = clamp(floor(p.x / 9.0f), -2.0f, 1.0f);
        for (int i = 0; i < 2; ++i)
        {
            float3 lp = float3((j + (float)i) * 9.0f, TERRACE_Y + 0.25f, 64.6f);
            float3 d = lp - p;
            float d2 = dot(d, d);
            float ndl = saturate(dot(n, d * (1.0f / sqrt(d2 + 0.0001f))));
            float spread = 1.0f - smoothstep(24.0f, 34.0f, abs(p.x)); // no edge where the washes end
            sum = sum + float3(1.0f, 0.72f, 0.42f) * (ndl * 2.6f * spread / (1.0f + d2 * 0.012f));
        }
    }
    // A cooler wash along the entablature, so the lettering reads after dark.
    if (p.y > 16.5f && p.y < 21.2f && p.z < 66.0f && abs(p.x) < 23.0f)
        sum = sum + float3(0.82f, 0.87f, 0.95f) * (saturate(-n.z * 0.8f + 0.2f - n.y * 0.3f) * 0.65f * (1.0f - smoothstep(18.0f, 23.0f, abs(p.x))));
    // Attic and dome floods.
    if (p.y > 21.0f && p.z > 60.0f && abs(p.x) < 56.0f)
    {
        float facing = saturate(-n.z * 0.65f + abs(n.x) * 0.25f + 0.22f);
        float spread = (1.0f - smoothstep(20.0f, 55.0f, abs(p.x))) * smoothstep(21.0f, 25.0f, p.y);
        float high = smoothstep(29.0f, 32.0f, p.y);
        float3 flood = lerp(float3(0.95f, 0.78f, 0.55f) * 0.7f, float3(0.80f, 0.88f, 1.0f) * 1.2f, high);
        sum = sum + flood * (facing * spread * (1.0f - smoothstep(38.0f, 56.0f, p.y) * 0.45f));
    }
    return sum * on;
}

// Radiance seen along a reflection ray when no planar or probe reflection is supplied.
static float3 EnvReflect(float3 r, float3 sunDir, float rough)
{
    float3 sharp = r.y > -0.02f ? SkyFull(normalize(float3(r.x, max(r.y, 0.005f), r.z)), sunDir) : SkyAmbient(r, sunDir);
    float3 soft = SkyAmbient(r, sunDir);
    return lerp(sharp, soft, saturate(rough * 1.6f));
}

static float3 ApplyHaze(float3 c, float3 p, float3 cam, float3 sunDir)
{
    float3 d = p - cam;
    float dist = length(d);
    float f = 1.0f - exp(-max(dist - 60.0f, 0.0f) * 0.00075f);
    float3 h = SkyBase(normalize(float3(d.x, abs(d.y) * 0.3f + 0.03f * dist, d.z)), sunDir);
    return lerp(c, h, f);
}

#ifdef CAMPUS_CPU
static float3 AmbientLight(float3 n, float3 sunDir) { return SkyAmbient(n, sunDir); }
static float3 Reflection(float3 r, float3 sunDir, float rough) { return EnvReflect(r, sunDir, rough); }
static float3 GroundBounce(float3 p, float3 n) { return float3(0.0f, 0.0f, 0.0f); }
static float3 SkyColor(float3 d, float3 sunDir) { return SkyFull(d, sunDir); }
static float3 Haze(float3 c, float3 p, float3 cam, float3 sunDir) { return ApplyHaze(c, p, cam, sunDir); }
static float PixelAO() { return 1.0f; }
#else
static float3 AmbientLight(float3 n, float3 sunDir);
static float3 Reflection(float3 r, float3 sunDir, float rough);
static float3 GroundBounce(float3 p, float3 n);
static float3 SkyColor(float3 d, float3 sunDir);
static float3 Haze(float3 c, float3 p, float3 cam, float3 sunDir);
static float PixelAO();
#ifndef CAMPUS_CPU
static float UnderCars(float3 p, float3 n);
static float4 ProbeLight(float3 p, float3 n);
static void PbrApply(int id, float3 p, float3 n, float3 V, float3 L, float dist, float fw, inout Surf s, inout float shadow);
#endif
#endif

// shadow: visibility of the key light. refl: reflection radiance, used if hasRefl > 0.
static float3 ShadeSurface(int id, float3 p, float3 n, float3 tint, float rough, float3 cam, float3 sunDir, float shadow, float3 refl, float hasRefl, float3 detail)
{
    float3 toCam = cam - p;
    float dist = length(toCam);
    float3 V = toCam * (1.0f / max(dist, 0.0001f));
    if (id == M_SKY) return SkyColor(float3(-V.x, -V.y, -V.z), sunDir);

    float fw = dist * gPixelAngle / max(abs(dot(n, V)), 0.3f);
    Surf s = MakeSurface(id, p, n, tint, rough, fw, sunDir);
    s.albedo = s.albedo * detail; // scanned texture variation, (1,1,1) when absent
#ifndef CAMPUS_CPU
    PbrApply(id, p, n, V, KeyDir(sunDir), dist, fw, s, shadow);
#endif
    float3 N = s.normal;
    float screenAo = PixelAO(); // occlusion of ambient light only
    // The analytic and screen space estimates overlap, so take the stronger one
    // rather than multiplying them into black corners.
    float ao = s.ao * min(lerp(1.0f, ContactAO(p, n), 0.75f), lerp(1.0f, screenAo, 0.9f));
#ifndef CAMPUS_CPU
    float underCar = UnderCars(p, n);
    ao *= underCar;
    shadow *= lerp(1.0f, underCar, 0.45f);
#endif
    float3 L = KeyDir(sunDir);
    float3 key = KeyColor(sunDir);
    float ndl = saturate(dot(N, L));
    float ndv = saturate(dot(N, V));
    float3 diff = s.albedo * (1.0f - s.metal);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), s.albedo, s.metal);

    float3 amb = AmbientLight(N, sunDir);
    float3 bounced = amb + GroundBounce(p, N);
#ifndef CAMPUS_CPU
    float4 probes = ProbeLight(p, normalize(N + n));
    // Half way to the balance a camera would settle on for open shade.
    probes.rgb = lerp(dot(probes.rgb, float3(0.3f, 0.6f, 0.1f)) * float3(1.07f, 1.0f, 0.90f), probes.rgb, 0.35f);
    // Under dense crowns the grid finds almost no light; some always filters through.
    probes.rgb = max(probes.rgb * 1.3f, dot(amb, float3(0.3f, 0.6f, 0.1f)) * float3(0.46f, 0.45f, 0.43f));
    bounced = lerp(bounced, probes.rgb + float3(0.010f, 0.013f, 0.020f) * NightFactor(sunDir), probes.a);
    // The probes know what stands around; only what is smaller than a metre is left.
    ao = lerp(ao, s.ao * lerp(1.0f, screenAo, 0.9f) * underCar, probes.a);
#endif
    float3 color = diff * bounced * ao;
    color = color + diff * bounced * (s.trans * 0.7f); // leaves and blades also pass on skylight

    float3 H = normalize(L + V);
    float ndh = saturate(dot(N, H));
    float a = max(s.rough * s.rough, 0.02f);
    float a2 = a * a;
    float den = ndh * ndh * (a2 - 1.0f) + 1.0f;
    float D = a2 / (den * den);
    float k = a * 0.5f;
    float vis = 0.25f / ((ndl * (1.0f - k) + k) * (ndv * (1.0f - k) + k));
    float fh = pow(1.0f - saturate(dot(V, H)), 5.0f);
    float3 F = F0 + (float3(1.0f, 1.0f, 1.0f) - F0) * fh;
    float3 spec = F * min(D * vis * 0.318f, 60.0f);
    color = color + (diff + spec) * key * (ndl * shadow);

    if (s.trans > 0.0f)
    {
        float back = pow(saturate(-dot(V, L) * 0.5f + 0.5f), 4.0f);
        float wrap = saturate(-dot(N, L) * 0.6f + 0.4f);
        color = color + s.albedo * float3(1.25f, 1.25f, 0.6f) * key * (s.trans * (0.55f * back + 0.22f * wrap) * (0.35f + 0.65f * shadow));
    }

    float gloss = 1.0f - s.rough;
    float fv = pow(1.0f - ndv, 5.0f);
    float3 Fe = F0 + (float3(1.0f, 1.0f, 1.0f) - F0) * (fv * gloss * gloss);
    if (s.rough < 0.55f || s.metal > 0.5f)
    {
        float3 r = N * (2.0f * dot(N, V)) - V;
        float3 env = hasRefl > 0.0f ? refl : Reflection(r, sunDir, s.rough);
        if (id == M_GLASS)
        {
            // Glazing reflects the sky above and the court (trees, stone, lawn) below.
            // Trees stand to either side; only the middle of the front sees past them.
            float trees0 = p.z > 66.0f ? 0.30f * smoothstep(5.0f, 9.0f, abs(p.x)) + 0.02f : 0.22f;
            float treeline = trees0 + (0.09f + 0.5f * trees0) * Noise3(float3(r.x * 9.0f + p.x * 0.11f, 1.0f, r.z * 9.0f + p.z * 0.11f));
            float3 ground = AmbientLight(float3(0.0f, 0.2f, -1.0f), sunDir) * float3(0.11f, 0.13f, 0.09f);
            // Panes are never quite plumb, which tips them towards more or less sky.
            float3 up = normalize(float3(r.x, r.y + 0.22f, r.z));
            if (hasRefl <= 0.0f)
            {
                // The sky behind the viewer is rarely one flat blue: broad bright
                // shapes of cloud slide across neighbouring panes.
                float cloud = smoothstep(0.45f, 0.75f, Noise3(float3(r.x * 3.2f + p.x * 0.09f, r.y * 5.0f + p.y * 0.12f, r.z * 3.2f)));
                float3 above = Reflection(up, sunDir, s.rough);
                above = lerp(dot(above, float3(0.3f, 0.6f, 0.1f)) * float3(0.92f, 1.0f, 1.10f), above, 0.35f) * (1.0f + 1.1f * cloud); // old glass is grey
                env = lerp(ground, above, smoothstep(treeline - 0.05f, treeline + 0.05f, r.y));
            }
            Fe = float3(0.085f, 0.085f, 0.085f) + float3(0.85f, 0.85f, 0.85f) * fv;
        }
        if (id == M_WATER) Fe = float3(0.10f, 0.11f, 0.12f) + float3(0.85f, 0.85f, 0.85f) * pow(1.0f - ndv, 3.0f);
        // Looking down into the river shows its dark body; the far water mirrors.
        if (id == M_WATER && p.y < -0.5f) Fe = float3(0.035f, 0.035f, 0.035f) + float3(0.93f, 0.93f, 0.93f) * pow(1.0f - ndv, 4.0f);
        float strength = id == M_GLASS || id == M_WATER ? 1.0f : gloss;
        if (id == M_PAINT && s.rough < 0.32f)
        {
            // Lacquer and car glass mirror the sky above and the darker street below,
            // with a crisp line between them that shows the shape of the body.
            float3 street = AmbientLight(float3(0.0f, 1.0f, 0.0f), sunDir) * 0.10f;
            float3 up = Reflection(normalize(float3(r.x, max(r.y, 0.0f) + 0.12f, r.z)), sunDir, 0.08f);
            // Glass shows the outline of the trees; paint is softer and only a line of shade.
            bool pane = s.rough < 0.06f;
            float trees = pane ? 0.03f + 0.16f * Noise3(float3(r.x * 7.0f + p.x * 0.13f, 2.0f, r.z * 7.0f + p.z * 0.13f)) : 0.08f;
            float soft = pane ? 0.05f : 0.16f;
            env = lerp(street, up, smoothstep(trees - soft, trees + soft, r.y));
            float base = s.rough < 0.06f ? 0.16f : 0.07f;
            float edge = base + (1.0f - base) * fv;
            Fe = float3(edge, edge, edge);
            strength = 1.0f;
        }
        color = color * (float3(1.0f, 1.0f, 1.0f) - Fe * strength) + env * Fe * (strength * (id == M_WATER ? 1.0f : ao));
    }

    color = color + diff * NightLights(p, N, sunDir) * lerp(1.0f, ao, 0.7f) + s.emissive;
    return Haze(color, p, cam, sunDir);
}

#endif // CAMPUS_SHARED_ONCE

// ============================================================================
#ifndef CAMPUS_CPU

#define MAX_LIGHTS 16

cbuffer CameraCB : register(b0)
{
    row_major float4x4 gViewProj;
    float3 gCameraPos;
    float gExposure;
    float gAoStrength;
    float _padPost0;
    float _padPost1;
    float _padPost2;
};

cbuffer MaterialCB : register(b4)
{
    float4 gMatBaseColor;
    float3 gMatEmissive;
    float gMatRoughness;
    float gMatMetallic;
    uint gMatFlags;
    float _padMat0;
    float _padMat1;
};

struct LightData
{
    uint type;
    uint groupMask;
    uint _padU0;
    uint _padU1;
    float3 color;
    float intensity;
    float3 dir;
    float range;
    float3 pos;
    float innerConeCos;
    float outerConeCos;
    float _padF0;
    float _padF1;
    float _padF2;
};

cbuffer LightCB : register(b1)
{
    uint gLightCount;
    uint _pad0;
    uint _pad1;
    uint _pad2;
    LightData gLights[MAX_LIGHTS];
    row_major float4x4 gLightViewProj[3];
    float4 gCascadeSplitsNdc;
    uint gCascadeCount;
    float _padCsm0;
    float _padCsm1;
    float _padCsm2;
    float2 gShadowTexelSize;
    float gShadowBias;
    float gShadowStrength;
    float gShadowMinVisibility;
    float _padShadowMin0;
    float _padShadowMin1;
    float _padShadowMin2;
    float4 gShadowExtras;
    float4 gPointShadowParams;
    float2 gPointShadowTexelSize;
    float2 _padPointShadow;
};

cbuffer ShadowCB : register(b2)
{
    row_major float4x4 gShadowViewProj;
};

Texture2DArray<float> gShadowMap : register(t0);
Texture2DArray<float4> gMatColor : register(t6);  // one layer per material, see
Texture2DArray<float4> gMatNormal : register(t7); // PbrLayerOf and campus_scene.cpp
Texture2DArray<float4> gMatArm : register(t8);    // occlusion, roughness, metalness
SamplerComparisonState gShadowSamplerLinear : register(s1);
SamplerState gShadowSamplerPoint : register(s3);

// Shared with campus_post.hlsl and CinematicD3D11::FrameData.
cbuffer FrameCB : register(b5)
{
    row_major float4x4 gInvViewProj;
    row_major float4x4 gCurViewProj;
    row_major float4x4 gPrevViewProj;
    row_major float4x4 gFrameViewProj;
    float4 gEye;      // xyz camera, w seconds
    float4 gScreen;   // width, height, 1/width, 1/height
    float4 gSun;      // xyz true sun direction, w star and moon brightness
    float4 gKey;      // xyz key light direction, w reflection plane height
    float4 gKeyRgb;   // rgb key light, w fog density
    float4 gToggles;  // x image based light, y ground bounce, z ambient occlusion, w planar reflection
    float4 gToggles2; // x detail textures, y quality, z exposure, w bloom strength
    float4 gPost;     // x auto exposure, y temporal AA, z history valid, w lamp count
    float4 gCascadeInfo; // texel size in metres per cascade, w depth range
    float4 gSH[9];
    float4 gLampPos[24];
    float4 gLampRgb[24];
    float4 gStars;    // x local sidereal time in radians
    float4 gCars[32]; // xz position, zw half length along the heading
    float4 gCarCount; // x cars, y how much longer the lens is than usual
    float4 gOutput;   // size of the finished picture, laid out like gScreen
    float4 gJitter;   // xy camera offset in pixels, z texture level bias, w gScreen / gOutput
    row_major float4x4 gMirrorViewProj; // the camera when the mirror was last drawn
};

Texture2D<float4> gReflectionMap : register(t10); // mirrored view, with mips
Texture2D<float4> gAoMap : register(t11);         // r occlusion, g distance
Texture2D<float4> gSkyMap : register(t12);        // lat-long radiance, rough levels in the mips
Texture2DArray<float4> gProbeMap : register(t9);  // light probes, see ProbeVolume in cinematic.h
Texture2D<float4> gStarMap : register(t4);        // star brightness, square root, celestial lat-long
SamplerState gWrapSampler : register(s6);         // anisotropic, repeating
SamplerState gClampSampler : register(s7);

static float gPixelOcclusion = 1.0f;
static float PixelAO() { return gPixelOcclusion; }
static float WaterTime() { return gEye.w; }

// Skylight cannot get under a car: a soft pool of shade beneath each one, darkest
// where the tyres meet the road.
static float UnderCars(float3 p, float3 n)
{
    if (p.y > 0.2f || n.y < 0.7f) return 1.0f;
    float occ = 0.0f;
    int count = (int)gCarCount.x;
    for (int i = 0; i < count; ++i)
    {
        float2 d = p.xz - gCars[i].xy;
        if (dot(d, d) > 12.0f) continue;
        float half0 = max(length(gCars[i].zw), 0.01f);
        float2 t = gCars[i].zw / half0;
        float u = abs(dot(d, t));
        float v = abs(d.x * t.y - d.y * t.x);
        float2 q = max(float2(u - (half0 - 0.55f), v - 0.55f), float2(0.0f, 0.0f));
        float body = 1.0f - smoothstep(0.0f, 0.75f, length(q));
        float along = u - half0 * 0.61f;
        float tyre = exp(-(along * along * 14.0f + (v - 0.8f) * (v - 0.8f) * 30.0f));
        occ = max(occ, max(0.72f * body, 0.9f * tyre));
    }
    return 1.0f - occ;
}

static float2 SkyUV(float3 d)
{
    return float2(atan2(d.x, -d.z) * 0.15915494f + 0.5f, acos(clamp(d.y, -1.0f, 1.0f)) * 0.31830989f);
}

static float3 SkyProbe(float3 d, float level) { return gSkyMap.SampleLevel(gWrapSampler, SkyUV(d), level).rgb; }

static float3 SkyColor(float3 d, float3 sunDir)
{
    float3 sky = SkyProbe(normalize(float3(d.x, max(d.y, 0.004f), d.z)), 0.0f);
    // Sun, moon and stars are too small for the baked map.
    float mu = dot(d, sunDir);
    sky += SunTransmittance(sunDir.y) * (smoothstep(0.99990f, 0.99996f, mu) * 30.0f * smoothstep(-0.02f, 0.02f, sunDir.y));
    if (gSun.w > 0.0f && d.y > 0.0f)
    {
        // The real sky for Boston's latitude, from a star catalogue map in
        // celestial coordinates; gStars.x turns it to the hour.
        const float sinLat = 0.6738f, cosLat = 0.7389f;
        float sinDec = sinLat * d.y + cosLat * d.z;
        float hourAngle = atan2(-d.x, cosLat * d.y - sinLat * d.z);
        float2 uv = float2(frac(0.5f - (gStars.x - hourAngle) * 0.15915494f), acos(clamp(sinDec, -1.0f, 1.0f)) * 0.31830989f);
        float star = gStarMap.SampleLevel(gWrapSampler, uv, 0.0f).r;
        // Haze takes the low ones and cloud (brighter than clear sky) hides the rest.
        float clear = saturate((0.050f - dot(sky, float3(0.2f, 0.7f, 0.1f))) * 30.0f);
        sky += float3(0.86f, 0.91f, 1.0f) * (star * star * star * 2.6f * gSun.w * clear * smoothstep(0.03f, 0.35f, d.y));
        float mm = dot(d, MoonDir());
        if (mm > 0.99995f)
        {
            // A small crisp disc with faint seas and a slightly darker limb.
            float3 face = (d - MoonDir() * mm) * 125.0f;
            float r2 = saturate(dot(face, face));
            float seas = 1.0f - 0.34f * smoothstep(0.42f, 0.70f, Fbm4(face * 2.1f + float3(3.0f, 1.0f, 7.0f)));
            sky += float3(1.35f, 1.36f, 1.34f) * (smoothstep(0.999968f, 0.999976f, mm) * seas * (1.0f - 0.25f * r2 * r2) * gSun.w);
        }
        sky += float3(0.07f, 0.08f, 0.11f) * (pow(saturate(mm), 2500.0f) * gSun.w);
    }
    return sky;
}

static float3 ProbeLayer(float2 uv, float layer, float3 n)
{
    float s = layer * 4.0f;
    float3 c = gProbeMap.SampleLevel(gClampSampler, float3(uv, s), 0.0f).rgb + gProbeMap.SampleLevel(gClampSampler, float3(uv, s + 1.0f), 0.0f).rgb * n.x
             + gProbeMap.SampleLevel(gClampSampler, float3(uv, s + 2.0f), 0.0f).rgb * n.y + gProbeMap.SampleLevel(gClampSampler, float3(uv, s + 3.0f), 0.0f).rgb * n.z;
    return c;
}

// All the light that reaches p other than straight from the sun: xyz irradiance / pi,
// w how far inside the grid of probes the point is.
static float4 ProbeLight(float3 p, float3 n)
{
    if (gCarCount.z < 0.5f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 cell = (p.xz + float2(76.0f, 100.0f)) * 0.25f;
    float2 edge = min(cell, float2(38.0f, 57.0f) - cell);
    float inside = saturate(min(edge.x, edge.y) * 0.5f);
    if (inside <= 0.0f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    // Stand off the surface, so a wall is not lit by the probe behind it.
    float3 q = p + n * 2.0f;
    float2 uv = ((q.xz + float2(76.0f, 100.0f)) * 0.25f + 0.5f) / float2(39.0f, 58.0f);
    float layer = min((sqrt(5.29f + 2.6f * max(q.y - 1.0f, 0.0f)) - 2.3f) / 1.3f, 6.999f);
    float low = floor(layer);
    float3 c = lerp(ProbeLayer(uv, low, n), ProbeLayer(uv, low + 1.0f, n), layer - low);
    return float4(max(c, float3(0.0f, 0.0f, 0.0f)), inside);
}

static float3 AmbientLight(float3 n, float3 sunDir)
{
    if (gToggles.x < 0.5f) return SkyAmbient(n, sunDir);
    // Sky irradiance as spherical harmonics (already divided by pi).
    float3 c = gSH[0].rgb * 0.282095f + gSH[1].rgb * (0.488603f * n.y) + gSH[2].rgb * (0.488603f * n.z) + gSH[3].rgb * (0.488603f * n.x)
             + gSH[4].rgb * (1.092548f * n.x * n.y) + gSH[5].rgb * (1.092548f * n.y * n.z) + gSH[6].rgb * (0.315392f * (3.0f * n.z * n.z - 1.0f))
             + gSH[7].rgb * (1.092548f * n.x * n.z) + gSH[8].rgb * (0.546274f * (n.x * n.x - n.y * n.y));
    // Lifted: a single bounce and a clear sky alone leave shaded walls far darker
    // than the eye sees them.
    c = max(c, float3(0.0f, 0.0f, 0.0f));
    // A camera balances for the light it is in: left raw, the dusk sky turns brown
    // wood and green turf mauve and grey.
    c = lerp(float3(1.0f, 1.0f, 1.0f) * dot(c, float3(0.3f, 0.6f, 0.1f)), c, 0.62f);
    return c * 1.45f + float3(0.016f, 0.020f, 0.032f) * NightFactor(sunDir);
}

static float3 Reflection(float3 r, float3 sunDir, float rough)
{
    if (gToggles.x < 0.5f) return EnvReflect(r, sunDir, rough);
    float3 d = normalize(float3(r.x, max(r.y, 0.02f), r.z));
    float3 sky = SkyProbe(d, rough * 6.0f);
    float3 ground = AmbientLight(float3(0.0f, 1.0f, 0.0f), sunDir) * 0.22f;
    return lerp(ground, sky, smoothstep(-0.15f, 0.05f, r.y));
}

static float ShadowTap(float3 p, int c, float bias)
{
    float4 lp = mul(float4(p, 1.0f), gLightViewProj[c]);
    float3 ndc = lp.xyz / max(lp.w, 0.000001f);
    float2 uv = ndc.xy * float2(0.5f, -0.5f) + float2(0.5f, 0.5f);
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f || ndc.z < 0.0f || ndc.z > 1.0f) return -1.0f;
    return gShadowMap.SampleCmpLevelZero(gShadowSamplerLinear, float3(uv, (float)c), ndc.z - bias);
}

// Single tap from the finest cascade that covers the point.
static float ShadowCoarse(float3 p)
{
    if (gShadowStrength <= 0.0f) return 1.0f;
    for (int c = 0; c < (int)gCascadeCount; ++c)
    {
        float v = ShadowTap(p, c, gShadowBias * 2.0f);
        if (v >= 0.0f) return v;
    }
    return 1.0f;
}

// One bounce off the court, an approximation: the ground below is assumed flat and
// coloured by the layout (lawn or paving), lit by the key light where the shadow map
// says it is and by the sky.
static float3 GroundBounce(float3 p, float3 n)
{
    if (gToggles.y < 0.5f) return float3(0.0f, 0.0f, 0.0f);
    float3 up = max(gSH[0].rgb * 0.282095f + gSH[1].rgb * 0.488603f, float3(0.0f, 0.0f, 0.0f));
    // Light handed around by the surrounding stone walls: a warm, nearly even fill
    // that follows the sun.
    float3 around = (gKeyRgb.rgb * (0.045f + 0.075f * saturate(gKey.y)) + up * 0.22f) * float3(1.0f, 0.93f, 0.83f);
    float down = 0.5f - 0.5f * n.y;
    if (down <= 0.01f) return around;
    float ax = abs(p.x);
    float paved = max(smoothstep(11.0f, 13.0f, ax) * (1.0f - smoothstep(19.0f, 21.0f, ax)), smoothstep(43.0f, 47.0f, p.z));
    float3 albedo = lerp(float3(0.085f, 0.130f, 0.040f), float3(0.34f, 0.28f, 0.21f), paved);
    float3 q = float3(p.x + n.x * 3.0f, 0.15f, p.z + n.z * 3.0f);
    float3 irradiance = gKeyRgb.rgb * (saturate(gKey.y) * ShadowCoarse(q)) + up;
    return around + albedo * irradiance * (down * 1.7f * exp(-max(p.y, 0.0f) * 0.05f));
}

static float3 Haze(float3 c, float3 p, float3 cam, float3 sunDir)
{
    float3 d = p - cam;
    float dist = length(d);
    // Most of the haze lies low, so a view from high up looks through less of it.
    float f = 1.0f - exp(-max(dist - 150.0f, 0.0f) * lerp(0.0006f, 0.00022f, smoothstep(50.0f, 200.0f, cam.y)));
    float3 h = SkyProbe(normalize(float3(d.x, abs(d.y) * 0.3f + 0.03f * dist, d.z)), 4.0f);
    // Middle distances turn blue before they pale into the horizon.
    h = h * lerp(float3(0.62f, 0.78f, 1.0f), float3(1.0f, 1.0f, 1.0f), smoothstep(0.25f, 0.9f, f));
    return lerp(c, h, f);
}

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 iRow0 : TEXCOORD4;
    float4 iRow1 : TEXCOORD5;
    float4 iRow2 : TEXCOORD6;
    float4 iRow3 : TEXCOORD7;
    float4 nRow0 : TEXCOORD11;
    float4 nRow1 : TEXCOORD12;
    float4 nRow2 : TEXCOORD13;
    float4 nRow3 : TEXCOORD14;
    float4 albedo : COLOR0;
    float2 rm : TEXCOORD8;
    uint lightMask : TEXCOORD9;
    uint flags : TEXCOORD10;
};

struct VSOut
{
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float4 albedo : COLOR0;
    float2 rm : TEXCOORD2;
    nointerpolation uint flags : TEXCOORD3;
};

static float4 WorldPos(VSIn v)
{
    float4 lp = float4(v.pos, 1.0f);
    float4 w;
    w.x = dot(lp, float4(v.iRow0.x, v.iRow1.x, v.iRow2.x, v.iRow3.x));
    w.y = dot(lp, float4(v.iRow0.y, v.iRow1.y, v.iRow2.y, v.iRow3.y));
    w.z = dot(lp, float4(v.iRow0.z, v.iRow1.z, v.iRow2.z, v.iRow3.z));
    w.w = 1.0f;
    return w;
}

// Wind. Crowns sway slowly as a whole, more the higher up; leaves flutter faster
// on top of that. The motion is a few centimetres, small enough for the temporal
// filter, which has no per-object motion vectors to follow. See CutoutD3D11.
cbuffer WindCB : register(b3)
{
    float gWindTime;
    float gWindStrength;
    float gWindPrevTime;
    float gWindPad;
};

static float3 WindSway(float3 w, float3 origin, float t)
{
    float h = saturate((w.y - origin.y - 2.0f) / 11.0f);
    float phase = dot(origin.xz, float2(0.17f, 0.11f));
    float gust = sin(t * 1.15f + phase) + 0.45f * sin(t * 2.6f + phase * 2.3f + w.x * 0.25f + w.z * 0.2f);
    return float3(0.8f, 0.0f, 0.6f) * (gust * h * h * 0.055f * gWindStrength);
}

static float3 WindFlutter(float3 w, float3 origin, float t)
{
    float p = dot(w, float3(11.0f, 7.0f, 13.0f));
    float amp = 0.008f * smoothstep(0.2f, 1.6f, w.y - origin.y) * gWindStrength;
    return float3(sin(t * 4.3f + p), sin(t * 5.6f + p * 1.3f), sin(t * 3.7f + p * 0.7f)) * amp;
}

VSOut VSMain(VSIn v)
{
    VSOut o;
    float4 wpos = WorldPos(v);
    // Branches go with their leaves.
    if (((int)(v.albedo.a + 0.5f)) % M_TEXTURED == M_BARK) wpos.xyz += WindSway(wpos.xyz, v.iRow3.xyz, gWindTime);
    o.pos = mul(wpos, gViewProj);
    o.wpos = wpos.xyz;
    float4 ln = float4(v.nrm, 0.0f);
    o.nrm.x = dot(ln, float4(v.nRow0.x, v.nRow1.x, v.nRow2.x, v.nRow3.x));
    o.nrm.y = dot(ln, float4(v.nRow0.y, v.nRow1.y, v.nRow2.y, v.nRow3.y));
    o.nrm.z = dot(ln, float4(v.nRow0.z, v.nRow1.z, v.nRow2.z, v.nRow3.z));
    o.albedo = v.albedo;
    o.rm = v.rm;
    o.flags = v.flags;
    return o;
}

// ---- things that move ---------------------------------------------------------
// Cars, boats and birds are drawn a second time to record how far each pixel of
// them came since the last frame, for the temporal filter. The camera's own part
// of that motion it works out from depth, so this measures the object's alone.
// The rows that normally hold the normal matrix hold last frame's world matrix here.
cbuffer MovedCB : register(b8)
{
    row_major float4x4 gPrevView;
};

struct MovedOut
{
    float4 pos : SV_POSITION;
    float4 now : TEXCOORD0;
    float4 before : TEXCOORD1;
};

MovedOut VSMoved(VSIn v)
{
    MovedOut o;
    float4 wpos = WorldPos(v);
    o.pos = mul(wpos, gViewProj);
    o.now = mul(wpos, gPrevView);
    float4 was = v.pos.x * v.nRow0 + v.pos.y * v.nRow1 + v.pos.z * v.nRow2 + v.nRow3;
    o.before = mul(float4(was.xyz, 1.0f), gPrevView);
    return o;
}

float4 PSMoved(MovedOut i) : SV_TARGET
{
    float2 moved = (i.now.xy / i.now.w - i.before.xy / i.before.w) * float2(0.5f, -0.5f);
    return float4(moved, 0.0f, 1.0f);
}

// ---- leaf cards ---------------------------------------------------------------
// Alpha tested foliage. The same vertex shader serves the depth prepass, the lit
// pass and the mirror, so their depths agree; see CutoutD3D11.
Texture2D<float4> gCardAtlas : register(t3);
SamplerState gCardSampler : register(s8);

struct CardIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 iRow0 : TEXCOORD4;
    float4 iRow1 : TEXCOORD5;
    float4 iRow2 : TEXCOORD6;
    float4 iRow3 : TEXCOORD7;
    float4 nRow0 : TEXCOORD11;
    float4 nRow1 : TEXCOORD12;
    float4 nRow2 : TEXCOORD13;
    float4 nRow3 : TEXCOORD14;
    float4 albedo : COLOR0;
    float2 rm : TEXCOORD8;
    uint lightMask : TEXCOORD9;
    uint flags : TEXCOORD10;
    float4 card : TEXCOORD0; // u, v, half the light, a random number
};

struct CardOut
{
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float4 albedo : COLOR0;
    float2 rm : TEXCOORD2;
    nointerpolation uint flags : TEXCOORD3;
    float4 card : TEXCOORD4;
    nointerpolation float2 keep : TEXCOORD5; // share of the dither pattern this level covers
    float3 wprev : TEXCOORD6; // where the wind had this point a frame ago
};

static float4 CardRest(CardIn v)
{
    float4 lp = float4(v.pos, 1.0f);
    float4 w;
    w.x = dot(lp, float4(v.iRow0.x, v.iRow1.x, v.iRow2.x, v.iRow3.x));
    w.y = dot(lp, float4(v.iRow0.y, v.iRow1.y, v.iRow2.y, v.iRow3.y));
    w.z = dot(lp, float4(v.iRow0.z, v.iRow1.z, v.iRow2.z, v.iRow3.z));
    w.w = 1.0f;
    return w;
}

// `flutter` scales the leaves' own movement. Nothing here may read the camera: the
// shadow pass runs without one.
static float4 CardPosition(CardIn v, float t, float flutter)
{
    float4 w = CardRest(v);
    // A card's light is never zero; zero marks wood, which only sways.
    w.xyz += WindSway(w.xyz, v.iRow3.xyz, t) + (v.card.z > 0.0f ? WindFlutter(w.xyz, v.iRow3.xyz, t) * flutter : float3(0.0f, 0.0f, 0.0f));
    return w;
}

// Detail levels hand over by distance, each pixel going to one or the other. The
// roughness-metalness pair of a cutout instance carries its level: a quarter, a
// half or three quarters; anything else is always drawn. The distances match
// Campus::Update.
static float2 CardKeep(float level, float3 origin)
{
    if (level < 0.1f || level > 0.9f) return float2(0.0f, 1.0f);
    float2 to = float2(origin.x - gCameraPos.x, origin.z - gCameraPos.z);
    float d = sqrt(dot(to, to) + gCameraPos.y * gCameraPos.y * 0.25f) / max(gCarCount.w, 0.01f);
    float mid = smoothstep(13.0f, 18.0f, d);
    float far = smoothstep(34.0f, 44.0f, d);
    if (level < 0.4f) return float2(0.0f, 1.0f - mid);
    if (level < 0.6f) return float2(1.0f - mid, 1.0f - far);
    return float2(1.0f - far, 1.0f);
}

CardOut VSCardMain(CardIn v)
{
    CardOut o;
    // Far off, a leaf's own movement is under a pixel and only makes it sparkle.
    float flutter = 1.0f - smoothstep(18.0f, 34.0f, length(CardRest(v).xyz - gCameraPos));
    float4 wpos = CardPosition(v, gWindTime, flutter);
    o.wprev = CardPosition(v, gWindPrevTime, flutter).xyz;
    o.pos = mul(wpos, gViewProj);
    o.wpos = wpos.xyz;
    float4 ln = float4(v.nrm, 0.0f);
    o.nrm.x = dot(ln, float4(v.nRow0.x, v.nRow1.x, v.nRow2.x, v.nRow3.x));
    o.nrm.y = dot(ln, float4(v.nRow0.y, v.nRow1.y, v.nRow2.y, v.nRow3.y));
    o.nrm.z = dot(ln, float4(v.nRow0.z, v.nRow1.z, v.nRow2.z, v.nRow3.z));
    // No two plants are the same shade: each varies a little by where it stands.
    float own = frac(sin(dot(v.iRow3.xz, float2(12.9898f, 78.233f))) * 43758.5453f);
    float bright = 0.86f + 0.28f * frac(own * 7.31f);
    o.albedo = float4(v.albedo.rgb * lerp(float3(0.88f, 0.98f, 1.04f), float3(1.14f, 1.03f, 0.86f), own) * bright, v.albedo.a);
    o.rm = v.rm;
    o.flags = v.flags;
    o.card = v.card;
    o.keep = CardKeep(v.rm.y, v.iRow3.xyz);
    // A level that shows no pixel at this distance only casts the shadow.
    if (o.keep.x >= o.keep.y) o.pos = float4(0.0f, 0.0f, -1.0f, 1.0f);
    return o;
}

// The rippled, half size reflection does without three leaf cards in four: most of
// its cost, and the crowns read the same in the water.
CardOut VSCardMirrored(CardIn v)
{
    CardOut o = VSCardMain(v);
    if (v.card.z > 0.0f && frac(v.card.w * 31.7f) < 0.75f) o.pos = float4(0.0f, 0.0f, -1.0f, 1.0f);
    return o;
}

struct CardShadowOut
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float leaf : TEXCOORD1;
};

CardShadowOut VSCardShadow(CardIn v)
{
    CardShadowOut o;
    o.pos = mul(CardPosition(v, gWindTime, 1.0f), gShadowViewProj);
    o.leaf = v.card.z;
    // Shadows do with fewer leaves than the eye, above all from the detailed level.
    if (v.card.z > 0.0f && v.card.w < 0.99f && frac(v.card.w * 19.9f) < (v.rm.y < 0.4f ? 0.65f : 0.5f))
        o.pos = float4(0.0f, 0.0f, -1.0f, 1.0f);
    o.uv = v.card.xy;
    return o;
}

// Sharp close to, a level softer far off, where fine holes would sparkle.
static float CardBias(float3 wpos)
{
    return lerp(-0.4f, 0.1f, smoothstep(5.0f, 24.0f, length(wpos - gCameraPos) / max(gCarCount.y, 0.01f)));
}

// Further off, one card stands for a spray whose leaves are far smaller than those in the
// picture. Each cell of a fine grid plays one leaf: x and y are its random numbers, z how
// strongly it shows (nothing close to, or where a leaf is smaller than a pixel).
static float3 LeafCell(float2 uv, float level, float leaf)
{
    if (leaf <= 0.0f || level < 0.2f) return float3(0.5f, 0.5f, 0.0f);
    float cells = level < 0.7f ? 78.0f : 118.0f; // leaves of about 6 cm
    float2 at = uv * cells;
    at += 0.45f * float2(sin(at.y * 2.3f), sin(at.x * 2.7f));
    float2 size = fwidth(uv) * cells;
    float2 cell = floor(at);
    return float3(Hash13(float3(cell.x, cell.y, 3.0f)), Hash13(float3(cell.x, cell.y, 8.0f)), 1.0f - smoothstep(0.7f, 1.6f, max(size.x, size.y)));
}

// `own` is the card's random number; pass 1 to keep every card.
static float4 CardCut(float2 uv, float2 pixel, float2 keep, float3 wpos, float own, float leaf, float level)
{
    float4 texel = gCardAtlas.SampleBias(gCardSampler, uv, CardBias(wpos));
    // A card seen edge on smears into a streak; thin it away instead.
    float3 face = normalize(cross(ddx(wpos), ddy(wpos)));
    float3 toCard = wpos - gCameraPos;
    float open = abs(dot(face, normalize(toCard))) * 2.5f;
    // Looking up into a crown, some of the near cards step aside to let the sky in.
    float up = smoothstep(0.30f, 0.75f, normalize(toCard).y) * (1.0f - smoothstep(18.0f, 30.0f, length(toCard)));
    float3 bit = LeafCell(uv, level, leaf);
    if (leaf > 0.0f) clip(texel.a - 0.5f - (bit.x < 0.24f ? bit.z : 0.0f));
    // The pattern steps every frame so the temporal filter averages it away.
    float2 cell = pixel + 5.588238f * floor(frac(gEye.w * 7.5f) * 8.0f);
    float noise = frac(52.9829189f * frac(dot(cell, float2(0.06711056f, 0.00583715f))));
    if (noise < keep.x || noise >= keep.y || (leaf > 0.0f && (open < 0.55f || (own < 0.99f && frac(own * 17.31f) < 0.32f * up)))) discard;
    return texel;
}

void PSCardDepth(CardOut i) { CardCut(i.card.xy, i.pos.xy, i.keep, i.wpos, i.card.w, i.card.z, i.rm.y); }

void PSCardShadow(CardShadowOut i)
{
    float alpha = gCardAtlas.SampleBias(gCardSampler, i.uv, 0.9f).a;
    if (i.leaf > 0.0f) clip(alpha - 0.5f);
}

// The atlas leaves are a fresh studio green; the court's in summer are duller and
// lean yellow-grey, and no two cards are quite alike.
static float3 CardColor(float3 texel, float light, float hue, float3 tint)
{
    float grey = dot(texel, float3(0.30f, 0.59f, 0.11f));
    // The scan is evenly lit; leaves on a tree turn every way and shade one another.
    texel *= clamp(pow(max(grey, 0.004f) / 0.075f, 0.8f), 0.35f, 2.2f) * (0.6f + 0.8f * frac(hue * 41.3f));
    grey = dot(texel, float3(0.30f, 0.59f, 0.11f));
    float3 c = lerp(texel, grey * float3(1.08f, 1.02f, 0.70f), 0.30f);
    float3 lean = lerp(float3(0.82f, 0.94f, 0.92f), float3(1.04f, 1.02f, 0.90f), hue);
    lean = lerp(lean, float3(1.45f, 1.22f, 0.66f), smoothstep(0.86f, 1.0f, hue));
    return c * lean * (light * 2.0f) * tint * float3(0.56f, 0.60f, 0.62f);
}

// Light the side that is seen: bent normals point out of the crown, which on the
// far side is away from the viewer.
static float3 CardNormal(float3 nrm, float3 wpos)
{
    float3 N = normalize(nrm);
    float3 V = normalize(gCameraPos - wpos);
    float facing = dot(N, V);
    return facing < 0.1f ? normalize(N + V * (0.1f - facing)) : N;
}

// ---- grass --------------------------------------------------------------------
cbuffer GrassCB : register(b7)
{
    float4 gGrassMapInfo;    // origin x, z, one over size x, z
    float4 gGrassParams;     // seconds, tile size, blades in a full tile, far limit
    float4 gGrassTiles[256]; // origin x, z, per tile offset
};
Texture2D<float4> gGrassMap : register(t1); // r density, g height / 0.4 m
SamplerState gGrassSampler : register(s0);

// One cut blade of two triangles per six vertices; see GrassD3D11. Blades grow
// in tufts that share height, lean and colour, the way turf does.
VSOut VSGrass(uint vid : SV_VertexID, uint iid : SV_InstanceID)
{
    VSOut o;
    o.pos = float4(0.0f, 0.0f, 0.0f, 1.0f);
    o.wpos = float3(0.0f, 0.0f, 0.0f);
    o.nrm = float3(0.0f, 1.0f, 0.0f);
    o.albedo = float4(0.10f, 0.17f, 0.03f, (float)M_BLADE);
    o.rm = float2(0.6f, 0.0f);
    o.flags = 1u; // receives shadows

    float4 tile = gGrassTiles[iid];
    uint blade = vid / 6u;
    uint corner = vid - blade * 6u;
    // A low discrepancy sequence: any leading run of blades covers the tile evenly,
    // so thinning is just drawing fewer.
    float b = (float)blade;
    float2 spot = frac(float2(b * 0.7548776662f, b * 0.5698402910f) + tile.zw);
    float3 base = float3(tile.x + spot.x * gGrassParams.y, 0.0f, tile.y + spot.y * gGrassParams.y);

    float dist = length(base - gCameraPos);
    float keep = min(pow(10.0f / max(dist, 0.1f), 1.4f), 1.0f);
    float fade = saturate((keep - b / gGrassParams.z) / (0.2f * keep)) * saturate((gGrassParams.w - dist) / (0.3f * gGrassParams.w));
    if (fade <= 0.0f) return o;
    float2 cell = gGrassMap.SampleLevel(gGrassSampler, (base.xz - gGrassMapInfo.xy) * gGrassMapInfo.zw, 0.0f).rg;
    if (cell.r < 0.5f) return o;

    float h0 = Hash13(float3(base.x * 37.0f, base.z * 37.0f, 1.0f));
    float h1 = Hash13(float3(base.x * 37.0f, base.z * 37.0f, 2.0f));
    float h2 = Hash13(float3(base.x * 37.0f, base.z * 37.0f, 3.0f));
    float h3 = Hash13(float3(base.x * 37.0f, base.z * 37.0f, 4.0f));
    float2 tuft = floor(base.xz * 9.0f + float2(h2, h3) * 0.6f);
    float t0 = Hash13(float3(tuft.x, tuft.y, 5.0f));
    float t1 = Hash13(float3(tuft.x, tuft.y, 6.0f));

    float nominal = cell.g * 0.4f;
    float longness = saturate((nominal - 0.06f) / 0.09f);
    float clump = Noise3(base * 2.3f);
    float height = nominal * 1.05f * (0.75f + 0.35f * h0 + 0.3f * t0) * (0.75f + 0.5f * clump) * fade;
    // Through a long lens the same blades stand many pixels tall; a mown lawn reads as a carpet.
    height *= lerp(1.0f, 0.55f, saturate((gCarCount.y - 1.1f) * 2.0f));
    // Fewer blades further out, each wider, so the lawn keeps its cover.
    float width = 0.0058f * min(1.0f / sqrt(keep), 5.0f) * (0.75f + 0.5f * h1);

    float angle = t1 * 6.2831853f + (h2 - 0.5f) * 2.6f;
    float2 side = float2(cos(angle), sin(angle));
    float2 lean = float2(-side.y, side.x) * (height * (0.2f + 0.9f * h3));
    // Gusts roll across the grass; long blades bend with them, mown ones barely stir.
    float2 wind = float2(0.86f, 0.51f);
    float t = gGrassParams.x;
    float gust = sin(t * 1.4f - dot(base.xz, wind) * 0.55f) + 0.5f * sin(t * 3.1f - dot(base.xz, float2(-0.3f, 0.95f)) * 1.7f + h0 * 2.0f);
    float2 bend = lean + wind * (gust * height * (0.05f + 0.36f * longness));

    // A blade seen edge on would vanish into a thread, so it shows a little more.
    float2 toEye = normalize(gCameraPos.xz - base.xz + float2(0.0001f, 0.0f));
    width *= 1.0f + 0.9f * abs(dot(side, toEye));

    float along = corner == 0u || corner == 1u || corner == 3u ? 0.0f : 1.0f;
    float across = corner == 0u || corner == 3u || corner == 5u ? -1.0f : 1.0f;
    float3 pos = base;
    pos.xz += bend * along + side * (across * width * (1.0f - (0.45f + 0.35f * longness) * along));
    pos.y = height * along;

    float3 n = normalize(cross(float3(side.x, 0.0f, side.y), float3(bend.x, height, bend.y)));
    if (dot(n, gCameraPos - pos) < 0.0f) n = -n;
    // Rounded across the blade, and lit mostly like the lawn it covers.
    n = normalize(n + float3(side.x, 0.0f, side.y) * (across * 0.6f) + float3(0.0f, 1.1f, 0.0f));

    o.pos = mul(float4(pos, 1.0f), gViewProj);
    o.wpos = pos;
    o.nrm = n;
    o.albedo.rgb = float3(t0, h1, along);
    return o;
}

float4 VSDepthMain(VSIn v) : SV_POSITION
{
    return mul(WorldPos(v), gViewProj);
}

float4 VSShadowMain(VSIn v) : SV_POSITION
{
    return mul(WorldPos(v), gShadowViewProj);
}

// Percentage closer soft shadows: find how far away the casters are, then filter
// over a penumbra that widens with that distance. The tap pattern is fixed, so the
// result does not crawl or flicker from frame to frame.
static float2 Vogel(int i, int count)
{
    float r = sqrt(((float)i + 0.5f) / (float)count);
    float a = (float)i * 2.399963f;
    return float2(cos(a), sin(a)) * r;
}

static float gThinSurface; // set for grass, which is too fine to show a soft edge

// The pixel being shaded, which turns the shadow taps.
static float2 gShadowPixel = float2(0.0f, 0.0f);
static float2 Turned(float2 v, float2 cs) { return float2(v.x * cs.x - v.y * cs.y, v.x * cs.y + v.y * cs.x); }

static float SoftShadow(float3 wpos, float3 N, float3 L, int c)
{
    float texel = gCascadeInfo[c];
    float slope = 1.0f - saturate(dot(N, L));
    float3 p = wpos + N * (0.015f + texel * (0.8f + 1.6f * slope));
    float4 lp = mul(float4(p, 1.0f), gLightViewProj[c]);
    float3 ndc = lp.xyz / max(lp.w, 0.000001f);
    float2 uv = ndc.xy * float2(0.5f, -0.5f) + float2(0.5f, 0.5f);
    float depth = ndc.z - (0.02f + texel * (0.6f + 1.5f * slope)) / gCascadeInfo.w;
    float uvPerMetre = gShadowTexelSize.x / texel;
    if (gThinSurface > 0.5f)
    {
        // Four filtered taps: blades cover much of the screen and overlap.
        float tap = max(texel, 0.04f) * uvPerMetre;
        float lit = 0.0f;
        for (int k = 0; k < 4; ++k)
            lit += gShadowMap.SampleCmpLevelZero(gShadowSamplerLinear, float3(uv + Vogel(k, 4) * tap, (float)c), depth);
        return lit * 0.25f;
    }

    // The pattern turns from pixel to pixel and frame to frame, and the temporal filter
    // joins the turns up, so a few taps do the work of many.
    float turn = 6.2831853f * frac(52.9829189f * frac(dot(gShadowPixel + 5.588238f * floor(frac(gEye.w * 7.5f) * 8.0f), float2(0.06711056f, 0.00583715f))));
    float2 cs = float2(cos(turn), sin(turn));
    float blockers = 0.0f;
    float count = 0.0f;
    for (int s = 0; s < 6; ++s)
    {
        float d = gShadowMap.SampleLevel(gShadowSamplerPoint, float3(uv + Turned(Vogel(s, 6), cs) * (0.55f * uvPerMetre), (float)c), 0.0f).r;
        if (d < depth)
        {
            blockers += d;
            count += 1.0f;
        }
    }
    if (count < 0.5f)
    {
        float edge = 0.0f;
        for (int e = 0; e < 3; ++e)
            edge += gShadowMap.SampleCmpLevelZero(gShadowSamplerLinear, float3(uv + Turned(Vogel(e, 3), cs) * (max(texel * 1.4f, 0.035f) * uvPerMetre), (float)c), depth);
        return edge / 3.0f;
    }
    // The sun is half a degree wide; a slightly wider one reads softer and calmer.
    float penumbra = count > 0.0f ? (ndc.z - blockers / count) * gCascadeInfo.w * 0.022f : 0.0f;
    float radius = clamp(penumbra, max(texel * 1.4f, 0.035f), 0.75f) * uvPerMetre;
    float sum = 0.0f;
    for (int s = 0; s < 16; ++s)
        sum += gShadowMap.SampleCmpLevelZero(gShadowSamplerLinear, float3(uv + Turned(Vogel(s, 16), cs) * radius, (float)c), depth);
    // Under a tree the light comes through many small gaps. Sixteen taps miss most of
    // them and leave blotches, so partly lit points far from their casters take more.
    if (sum < 1.0f || sum > 15.0f || radius < 0.09f * uvPerMetre) return sum / 16.0f;
    float more = 0.0f;
    for (int e = 0; e < 20; ++e)
        more += gShadowMap.SampleCmpLevelZero(gShadowSamplerLinear, float3(uv + Turned(Vogel(e, 20).yx, cs) * radius, (float)c), depth);
    return (sum + more) / 36.0f;
}

// How far inside a cascade a point is, as a fraction of its width.
static float CascadeMargin(float3 p, int c)
{
    float4 lp = mul(float4(p, 1.0f), gLightViewProj[c]);
    float3 ndc = lp.xyz / max(lp.w, 0.000001f);
    float2 uv = ndc.xy * float2(0.5f, -0.5f) + float2(0.5f, 0.5f);
    if (ndc.z < 0.0f || ndc.z > 1.0f) return -1.0f;
    return min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
}

// The finest cascade that holds the point, blended into the next one near its edge.
static float ShadowVisibility(float3 wpos, float3 N, float3 L)
{
    if (gShadowStrength <= 0.0f || gCascadeCount == 0u) return 1.0f;
    for (int c = 0; c < (int)gCascadeCount; ++c)
    {
        float margin = CascadeMargin(wpos, c);
        if (margin <= 0.01f) continue;
        float v = SoftShadow(wpos, N, L, c);
        float inside = saturate((margin - 0.01f) / 0.08f);
        if (inside < 1.0f)
            v = lerp(c + 1 < (int)gCascadeCount ? SoftShadow(wpos, N, L, c + 1) : 1.0f, v, inside);
        return lerp(1.0f, v, saturate(gShadowStrength));
    }
    return 1.0f;
}

// The sun's true direction travels in a zero intensity spot light with group mask 0
// (created by king::campus). Falls back to the first directional light.
static float3 SunDirection()
{
    float3 fallback = float3(0.3f, 0.6f, -0.7f);
    uint n = min(gLightCount, (uint)MAX_LIGHTS);
    for (uint i = 0u; i < n; ++i)
        if (gLights[i].type == 2u && gLights[i].groupMask == 0u)
            return normalize(gLights[i].pos);
    for (uint j = 0u; j < n; ++j)
        if (gLights[j].type == 0u)
            return normalize(float3(-gLights[j].dir.x, -gLights[j].dir.y, -gLights[j].dir.z));
    return normalize(fallback);
}

// Which layer of the material arrays a surface uses, with the size of one repeat in
// metres, how far the photographed colour replaces the art directed one, and the
// strength of the normal map. Negative layer: no maps.
static float PbrLayerOf(int id, out float repeat, out float colour, out float bump)
{
    repeat = 2.0f;
    colour = 0.5f;
    bump = 1.0f;
    if (id == M_STONE || id == M_TRIM) { repeat = 3.1f; colour = 0.15f; bump = 0.6f; return 0.0f; }
    if (id == M_LAWN) { repeat = 2.6f; colour = 0.18f; bump = 1.0f; return 1.0f; }
    if (id == M_PAVER) { repeat = 2.6f; colour = 0.55f; bump = 1.0f; return 2.0f; }
    if (id == M_GRANITE) { repeat = 2.4f; colour = 0.35f; bump = 0.7f; return 3.0f; }
    if (id == M_ROAD) { repeat = 4.0f; colour = 0.8f; bump = 1.0f; return 4.0f; }
    if (id == M_BARK) { repeat = 1.1f; colour = 0.8f; bump = 1.6f; return 5.0f; }
    if (id == M_WOOD) { repeat = 1.3f; colour = 0.45f; bump = 0.7f; return 6.0f; }
    if (id == M_BRONZE) { repeat = 1.0f; colour = 0.35f; bump = 0.5f; return 7.0f; }
        return -1.0f;
}

static float PbrAmount() { return gToggles2.x; }

// Triplanar colour, normal and roughness/occlusion from the material arrays.
static float HeightAt(float3 p, float3 n, float k, float layer, float level)
{
    float2 uv = n.x > max(n.y, n.z) ? float2(p.z, -p.y) : n.y > n.z ? float2(p.x, p.z) : float2(p.x, -p.y);
    return gMatArm.SampleLevel(gWrapSampler, float3(uv * k, layer), level).b;
}

// Displacement: the surface is solid below its highest points, so the view ray is
// followed down into the height map to where it really lands. Returns that point, and
// takes the sun from places a ridge or an edge of stone stands in front of.
static float3 Displace(int id, float3 p, float3 n, float3 V, float3 L, float dist, float fw, float k, float layer, inout float shadow)
{
    float depth = id == M_BARK ? 0.040f : id == M_PAVER || id == M_GRANITE ? 0.014f : id == M_ROAD ? 0.012f : id == M_STONE || id == M_TRIM ? 0.013f : 0.0f;
    depth *= 1.0f - smoothstep(9.0f, 18.0f, dist);
    if (depth <= 0.0002f) return p;
    if (id == M_BARK) depth *= 1.0f - smoothstep(3.0f, 4.5f, p.y);
    float3 m = abs(n);
    float level = max(log2(max(fw * k * 1024.0f, 1.0f)) - 0.5f, 0.0f);
    float3 along = V * (-1.0f / max(dot(n, V), 0.22f)); // one metre down
    along += n * -dot(along, n);                         // the part that slides over the surface
    const int steps = 10;
    float was = 0.0f;
    float at = 0.0f;
    float floorWas = 0.0f;
    float ground = 0.0f;
    for (int i = 0; i <= steps; ++i)
    {
        at = depth * (float)i / (float)steps;
        ground = (1.0f - HeightAt(p + along * at, m, k, layer, level)) * depth;
        if (at >= ground) break;
        was = at;
        floorWas = ground;
    }
    float before = floorWas - was;
    float after = at - ground;
    at = lerp(was, at, saturate(before / max(before + after, 0.00001f)));
    float3 hit = p + along * at;
    float rise = dot(n, L);
    if (shadow > 0.0f && rise > 0.02f)
    {
        float3 slide = (L - n * rise) / max(rise, 0.15f);
        float dark = 0.0f;
        for (int j = 1; j <= 4; ++j)
        {
            float up = at * (float)j / 4.0f;
            dark = max(dark, (at - up) - (1.0f - HeightAt(hit + slide * up, m, k, layer, level)) * depth);
        }
        shadow *= 1.0f - saturate(dark / depth * 4.0f) * 0.8f;
    }
    return hit;
}

static void PbrApply(int id, float3 p, float3 n, float3 V, float3 L, float dist, float fw, inout Surf s, inout float shadow)
{
    float repeat, colour, bump;
    float layer = PbrLayerOf(id, repeat, colour, bump);
    if (layer < 0.0f || gToggles2.x < 0.5f) return;

    float3 w = n * n;
    w = w * w;
    w = w * (1.0f / max(w.x + w.y + w.z, 0.001f));
    float k = 1.0f / repeat;
    p = Displace(id, p, n, V, L, dist, fw, k, layer, shadow);
    float3 ux = float3(float2(p.z, -p.y) * k, layer);
    float3 uy = float3(float2(p.x, p.z) * k, layer);
    float3 uz = float3(float2(p.x, -p.y) * k, layer);
    if (id == M_ROAD)
    {
        // The photograph has long cracks down both sides. Take only the clean strip
        // between them, mirrored so that it joins itself.
        uy.x = 0.19f + 0.38f * abs(frac(p.x * 0.3f) * 2.0f - 1.0f);
    }

    float3 c = gMatColor.SampleBias(gWrapSampler, ux, gJitter.z).rgb * w.x + gMatColor.SampleBias(gWrapSampler, uy, gJitter.z).rgb * w.y + gMatColor.SampleBias(gWrapSampler, uz, gJitter.z).rgb * w.z;
    float3 mean = gMatColor.SampleLevel(gWrapSampler, float3(0.5f, 0.5f, layer), 16.0f).rgb;
    float limb = id == M_BARK ? smoothstep(3.0f, 4.5f, p.y) : 0.0f;
    c = lerp(c, mean, 0.85f * limb);
    bump *= 1.0f - 0.85f * limb;
    float3 ratio = c / max(mean, float3(0.02f, 0.02f, 0.02f));
    // Keep the designed brightness; take hue and variation from the photograph.
    float level = dot(s.albedo, float3(0.3f, 0.6f, 0.1f)) / max(dot(mean, float3(0.3f, 0.6f, 0.1f)), 0.02f);
    if (id == M_STONE || id == M_TRIM)
    {
        // The scan is a tanner stone than this one and its joints are faint at a
        // distance: keep its blocks, take out most of its hue and deepen the joints.
        float l = dot(c, float3(0.3f, 0.6f, 0.1f));
        float deep = lerp(1.0f, min(l / max(dot(mean, float3(0.3f, 0.6f, 0.1f)), 0.02f), 1.15f), 0.6f);
        c = lerp(float3(l, l, l), c, 0.45f) * (deep * sqrt(deep));
        ratio = ratio * deep;
    }
    // The paving scan runs pink; the walks here are grey concrete and granite.
    if (id == M_PAVER) c = lerp(float3(1.0f, 1.0f, 1.0f) * dot(c, float3(0.3f, 0.6f, 0.1f)), c, 0.2f);
    // The bronze scan is painted green and the planks a dead grey: take only their
    // wear, and keep the hues the bench and doors were given.
    if (id == M_BRONZE || id == M_WOOD) c = s.albedo / max(level, 0.001f) * dot(c, float3(0.3f, 0.6f, 0.1f));
    s.albedo = lerp(s.albedo * lerp(float3(1.0f, 1.0f, 1.0f), float3(1.0f, 1.0f, 1.0f) * dot(ratio, float3(0.3f, 0.6f, 0.1f)), id == M_STONE || id == M_TRIM ? 0.7f - 0.55f * smoothstep(0.01f, 0.06f, fw) : 0.75f), c * level, colour);

    // Surface gradients from each projection; the maps use the OpenGL green-up convention.
    float2 tx = gMatNormal.SampleBias(gWrapSampler, ux, gJitter.z).xy * 2.0f - 1.0f;
    float2 ty = gMatNormal.SampleBias(gWrapSampler, uy, gJitter.z).xy * 2.0f - 1.0f;
    float2 tz = gMatNormal.SampleBias(gWrapSampler, uz, gJitter.z).xy * 2.0f - 1.0f;
    float3 bend = float3(0.0f, tx.y, tx.x) * w.x + float3(ty.x, 0.0f, -ty.y) * w.y + float3(tz.x, tz.y, 0.0f) * w.z;
    s.normal = normalize(s.normal + bend * bump);

    float3 arm = gMatArm.SampleBias(gWrapSampler, ux, gJitter.z).rgb * w.x + gMatArm.SampleBias(gWrapSampler, uy, gJitter.z).rgb * w.y + gMatArm.SampleBias(gWrapSampler, uz, gJitter.z).rgb * w.z;
    float3 armMean = gMatArm.SampleLevel(gWrapSampler, float3(0.5f, 0.5f, layer), 16.0f).rgb;
    arm = lerp(arm, armMean, 0.85f * limb);
    s.ao *= lerp(1.0f, arm.r / max(armMean.r, 0.05f), 0.8f);
    s.rough = clamp(s.rough * lerp(1.0f, arm.g / max(armMean.g, 0.05f), 0.8f), 0.08f, 1.0f);
}

// Occlusion was measured on the last frame, so look up where this point was then.
static float ScreenOcclusion(float3 wpos)
{
    if (gToggles.z < 0.5f) return 1.0f;
    float4 was = mul(float4(wpos, 1.0f), gPrevViewProj);
    float2 uv = was.xy / max(was.w, 0.001f) * float2(0.5f, -0.5f) + 0.5f;
    if (was.w <= 0.0f || uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f) return 1.0f;
    float dist = length(gCameraPos - wpos);
    float2 half0 = floor(gScreen.xy * 0.5f);
    float2 at = uv * half0 - 0.5f;
    float2 base = floor(at);
    float2 f = at - base;
    float sum = 0.0f;
    float weight = 0.0f;
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
        {
            float2 t = gAoMap.SampleLevel(gClampSampler, (base + float2((float)x + 0.5f, (float)y + 0.5f)) / half0, 0.0f).rg;
            float w = (x == 0 ? 1.0f - f.x : f.x) * (y == 0 ? 1.0f - f.y : f.y);
            w = w / (0.02f + abs(t.g - dist) / (0.02f * dist + 0.1f));
            sum += t.r * w;
            weight += w;
        }
    // A point nothing matches was hidden last frame: call it open.
    return lerp(1.0f, sum / max(weight, 0.00001f), saturate(weight * 2.0f));
}

float4 PSMain(VSOut i) : SV_TARGET
{
    gPixelAngle = PIXEL_ANGLE / max(gCarCount.y, 0.01f);
    float3 N = normalize(i.nrm);
    int id = (int)(i.albedo.a + 0.5f);
    float3 detail = float3(1.0f, 1.0f, 1.0f);
    if (id >= M_TEXTURED) id -= M_TEXTURED;
    float3 sunDir = SunDirection();
    float dist = length(gCameraPos - i.wpos);
    float shadow = 1.0f;
    gThinSurface = id == M_BLADE ? 1.0f : 0.0f;
    gShadowPixel = i.pos.xy;
    if ((i.flags & 1u) != 0u && id != M_SKY) shadow = ShadowVisibility(i.wpos, N, KeyDir(sunDir));
    shadow = lerp(shadow, 1.0f, 0.7f * LampsOn(sunDir)); // moon shadows stay faint under city light
    if (id == M_PROBE) { shadow = 0.0f; id = M_PAINT; } // light probe markers show stored light only
    // KING_SHADOW_DEBUG=1: the shadow factor alone, for tests/shadow_rotation.py.
    if (gCascadeSplitsNdc.w > 0.5f) return float4(shadow.xxx * 0.8f + 0.1f, 1.0f);
    gPixelOcclusion = ScreenOcclusion(i.wpos);

    float3 refl = float3(0.0f, 0.0f, 0.0f);
    float hasRefl = 0.0f;
    if (id == M_WATER && gToggles.w > 0.5f && abs(i.wpos.y - gKey.w) < 0.3f)
    {
        float fw = dist * gPixelAngle / max(abs(gCameraPos.y - i.wpos.y) / dist, 0.3f);
        float3 wn = WaterNormal(i.wpos, N, fw);
        // The mirror is drawn every other frame: look where this water was then.
        float4 seen = mul(float4(i.wpos, 1.0f), gMirrorViewProj);
        float2 uv = seen.xy / max(seen.w, 0.001f) * float2(0.5f, -0.5f) + 0.5f;
        // Ripples bend the mirrored ray; the offset shrinks with distance on screen.
        uv += float2(wn.x, wn.z) * (1.6f / (dist + 9.0f));
        // Ripples smear a reflection downwards, and more the flatter the water is seen.
        // Reading a blurred level under them keeps bright windows from crawling.
        float river = i.wpos.y < -0.5f ? 1.0f : 0.0f;
        float grazing = saturate(1.0f - abs(gCameraPos.y - i.wpos.y) / dist * 4.0f);
        float lod = 0.45f + river * 0.9f + grazing * 0.3f + saturate(dist / 250.0f);
        float2 smear = float2(0.0f, gScreen.w * (0.9f + river * 3.6f + grazing * 0.8f));
        // Leaves and limbs against the sky break into single bright and dark pixels
        // that jump as the camera moves, so where they are mirrored read a coarser level.
        float foliage = saturate((1.0f - gReflectionMap.SampleLevel(gClampSampler, uv, 4.0f).a) * 3.0f);
        lod += 1.6f * foliage;
        for (int k = -2; k <= 2; ++k)
        {
            float3 tap = gReflectionMap.SampleLevel(gClampSampler, uv + smear * (float)k, lod).rgb;
            refl += min(tap, float3(9.0f, 9.0f, 9.0f)) * (k == 0 ? 0.30f : abs(k) == 1 ? 0.23f : 0.12f);
        }
        // Water slapping back off the river wall is too broken to mirror it cleanly,
        // which also keeps the pale reflection from reading as a sand bank.
        float offWall = saturate((-178.6f - i.wpos.z) / 16.0f);
        refl = refl * lerp(1.0f, lerp(0.22f, 1.0f, offWall), river);
        hasRefl = 1.0f;
    }

    float3 c = ShadeSurface(id, i.wpos, N, i.albedo.rgb, i.rm.x, gCameraPos, sunDir, shadow, refl, hasRefl, detail);
    // Blades have no material of their own, so ignore whichever one is bound.
    return float4(c + (id == M_BLADE ? float3(0.0f, 0.0f, 0.0f) : gMatEmissive), 1.0f);
}

// Grass blades cover much of the screen many times over, so they are lit directly
// with only what shows on them.
float4 PSGrass(VSOut i) : SV_TARGET
{
    gPixelAngle = PIXEL_ANGLE / max(gCarCount.y, 0.01f);
    float3 sunDir = SunDirection();
    float3 toCam = gCameraPos - i.wpos;
    float dist = length(toCam);
    float3 V = toCam * (1.0f / max(dist, 0.0001f));
    float3 N = normalize(i.nrm);
    float3 L = KeyDir(sunDir);
    float3 key = KeyColor(sunDir);
    float lamps = LampsOn(sunDir);
    gThinSurface = 1.0f;
    float shadow = lerp(ShadowVisibility(i.wpos, N, L), 1.0f, 0.7f * lamps);
    if (gCascadeSplitsNdc.w > 0.5f) return float4(shadow.xxx * 0.8f + 0.1f, 1.0f);

    float t = i.albedo.z;
    float3 albedo = BladeColour(LawnColour(i.wpos, dist * gPixelAngle * 3.0f), i.albedo.rgb);
    float ao = (0.62f + 0.38f * t) * min(1.0f, lerp(1.0f, ScreenOcclusion(i.wpos), 0.9f));
    // Skylight, ground bounce and what passes through the blade.
    float4 probes = ProbeLight(i.wpos, float3(0.0f, 1.0f, 0.0f));
    float3 sky = AmbientLight(N, sunDir);
    probes.rgb = lerp(dot(probes.rgb, float3(0.3f, 0.6f, 0.1f)) * float3(1.07f, 1.0f, 0.90f), probes.rgb, 0.35f);
    float3 c = albedo * lerp(sky + GroundBounce(i.wpos, N), max(probes.rgb * 1.3f, sky * 0.30f), probes.a) * (ao * 1.35f);

    float ndl = saturate(dot(N, L));
    float back = saturate(-dot(V, L) * 0.5f + 0.5f);
    back = back * back;
    float wrap = saturate(-dot(N, L) * 0.6f + 0.4f);
    float gloss = saturate(dot(N, normalize(L + V)));
    gloss = gloss * gloss;
    gloss = gloss * gloss;
    gloss = gloss * gloss;
    c += (albedo + float3(0.025f, 0.025f, 0.025f) * gloss) * key * (ndl * shadow);
    c += albedo * float3(0.625f, 0.625f, 0.3f) * key * ((0.55f * back * back + 0.22f * wrap) * (0.35f + 0.65f * shadow));
    if (lamps > 0.0f) c += albedo * NightLights(i.wpos, N, sunDir) * ao;
    return float4(c, 1.0f); // blades end well short of where haze starts
}

// The mirrored view: same materials, one shadow tap, nothing below the water plane.
float4 PSReflect(VSOut i) : SV_TARGET
{
    gPixelAngle = PIXEL_ANGLE / max(gCarCount.y, 0.01f);
    clip(i.wpos.y - gKey.w - 0.005f);
    float3 N = normalize(i.nrm);
    int id = (int)(i.albedo.a + 0.5f);
    if (id >= M_TEXTURED) id -= M_TEXTURED;
    float3 sunDir = SunDirection();
    float shadow = 1.0f;
    gShadowPixel = i.pos.xy;
    if ((i.flags & 1u) != 0u && id != M_SKY) shadow = ShadowCoarse(i.wpos + N * 0.12f);
    float3 c = ShadeSurface(id, i.wpos, N, i.albedo.rgb, i.rm.x, gCameraPos, sunDir, shadow, float3(0.0f, 0.0f, 0.0f), 0.0f, float3(1.0f, 1.0f, 1.0f));
    return float4(c, 1.0f);
}

// Oak wood from the scanned bark, laid along each limb by the model's own
// coordinates, so the grain follows a branch whichever way it goes.
static float3 LimbSurface(float2 stored, float3 wpos, inout float3 N)
{
    float2 uv = stored * 64.0f - 8.0f;
    float3 tone = float3(0.092f, 0.068f, 0.047f);
    float3 dpx = ddx(wpos), dpy = ddy(wpos);
    float2 dux = ddx(uv), duy = ddy(uv);
    if (gToggles2.x < 0.5f)
        return tone * (0.55f + 0.9f * NoiseAA(float3(uv.x * 9.0f, uv.y * 1.5f, 0.0f), 1.0f, abs(dux.x) * 9.0f));
    float3 at = float3(uv, 5.0f);
    float3 c = gMatColor.Sample(gWrapSampler, at).rgb;
    float3 mean = gMatColor.SampleLevel(gWrapSampler, float3(0.5f, 0.5f, 5.0f), 16.0f).rgb;
    float light = lerp(1.0f, dot(c, float3(0.3f, 0.6f, 0.1f)) / max(dot(mean, float3(0.3f, 0.6f, 0.1f)), 0.02f), 0.8f);
    float3 albedo = tone * lerp(float3(light, light, light), c / max(mean, float3(0.02f, 0.02f, 0.02f)), 0.5f) * (0.7f + 0.3f * light);
    // Tangents from how the coordinates run across the screen.
    float3 px = cross(dpy, N), py = cross(N, dpx);
    float3 T = px * dux.x + py * duy.x;
    float3 B = px * dux.y + py * duy.y;
    float inv = 1.0f / sqrt(max(max(dot(T, T), dot(B, B)), 1e-20f));
    float2 n = gMatNormal.Sample(gWrapSampler, at).xy * 2.0f - 1.0f;
    float side = dot(cross(dpx, dpy), N) < 0.0f ? -1.0f : 1.0f;
    N = normalize(N + (T * n.x - B * n.y) * (inv * side * 1.0f));
    return albedo;
}

// The lit pass also writes how far the wind moved each leaf on screen, for the
// temporal filter.
struct CardLit
{
    float4 color : SV_TARGET0;
    float2 moved : SV_TARGET1;
};

static float2 CardMoved(float3 now, float3 before)
{
    float4 a = mul(float4(now, 1.0f), gViewProj);
    float4 b = mul(float4(before, 1.0f), gViewProj);
    return (a.xy / a.w - b.xy / b.w) * float2(0.5f, -0.5f);
}

CardLit PSCardMain(CardOut i)
{
    CardLit o;
    // Cut out exactly as in the prepass, so only the leaf in front is shaded.
    float3 texel = CardCut(i.card.xy, i.pos.xy, i.keep, i.wpos, i.card.w, i.card.z, i.rm.y).rgb;
    bool wood = i.card.z <= 0.0f;
    float3 color = CardColor(texel, i.card.z, i.card.w, i.albedo.rgb);
    float3 N = CardNormal(i.nrm, i.wpos);
    float3 bit = LeafCell(i.card.xy, i.rm.y, i.card.z);
    // Every leaf is turned its own way, so some flash in the sun and others go dark.
    color *= lerp(1.0f, 0.35f + 1.5f * bit.y * bit.y + 0.4f * bit.y, bit.z);
    N = normalize(N + (float3(bit.x, bit.y, frac(bit.x * 7.3f + bit.y * 3.1f)) - 0.5f) * (1.3f * bit.z));
    if (wood) color = LimbSurface(i.card.xy, i.wpos, N);
    float3 sunDir = SunDirection();
    float shadow = 1.0f;
    gThinSurface = wood ? 0.0f : 1.0f;
    gShadowPixel = i.pos.xy;
    if ((i.flags & 1u) != 0u) shadow = ShadowVisibility(i.wpos, N, KeyDir(sunDir));
    shadow = lerp(shadow, 1.0f, 0.7f * LampsOn(sunDir));
    o.moved = CardMoved(i.wpos, i.wprev);
    o.color = float4(shadow.xxx * 0.8f + 0.1f, 1.0f);
    if (gCascadeSplitsNdc.w > 0.5f) return o;
    gPixelOcclusion = ScreenOcclusion(i.wpos);
    float3 c = ShadeSurface(wood ? M_LIMB : M_CARD, i.wpos, N, color, wood ? 0.92f : i.rm.x, gCameraPos, sunDir, shadow, float3(0.0f, 0.0f, 0.0f), 0.0f,
                            float3(1.0f, 1.0f, 1.0f));
    // Seen from underneath, thin leaves glow with the light coming through them.
    float under = saturate(normalize(i.wpos - gCameraPos).y * 1.7f - 0.15f);
    if (!wood) c += color * KeyColor(sunDir) * (under * (0.07f + 0.22f * shadow) * (0.4f + 1.2f * frac(i.card.w * 5.7f)));
    o.color = float4(c, 1.0f);
    return o;
}

float4 PSCardReflect(CardOut i) : SV_TARGET
{
    clip(i.wpos.y - gKey.w - 0.005f);
    float4 texel = CardCut(i.card.xy, i.pos.xy, i.keep, i.wpos, 1.0f, i.card.z, i.rm.y);
    bool wood = i.card.z <= 0.0f;
    float3 color = CardColor(texel.rgb, i.card.z, i.card.w, i.albedo.rgb);
    float3 N = CardNormal(i.nrm, i.wpos);
    if (wood) color = LimbSurface(i.card.xy, i.wpos, N);
    float3 sunDir = SunDirection();
    float shadow = 1.0f;
    if ((i.flags & 1u) != 0u) shadow = ShadowCoarse(i.wpos + N * 0.12f);
    float3 c = ShadeSurface(wood ? M_LIMB : M_CARD, i.wpos, N, color, wood ? 0.92f : i.rm.x, gCameraPos, sunDir, shadow, float3(0.0f, 0.0f, 0.0f), 0.0f,
                            float3(1.0f, 1.0f, 1.0f));
    // Alpha 0 tells the water this is foliage.
    return float4(c, 0.0f);
}

struct PSOut
{
    float4 hdr : SV_TARGET0;
    float4 normal : SV_TARGET1;
};

PSOut PSMainMRT(VSOut i)
{
    PSOut o;
    o.hdr = PSMain(i);
    o.normal = float4(normalize(i.nrm) * 0.5f + float3(0.5f, 0.5f, 0.5f), 1.0f);
    return o;
}

#endif // CAMPUS_CPU
