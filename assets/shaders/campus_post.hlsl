// Screen-space passes of the cinematic pipeline (see cinematic_d3d11.cpp): ambient
// occlusion, volumetric light, temporal antialiasing, bloom, exposure and tone mapping.

#define MAX_LIGHTS 16

// Shared with campus.hlsl and CinematicD3D11::FrameData.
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
    float4 gStars;
    float4 gCars[32];
    float4 gCarCount;
    float4 gOutput;   // size of the finished picture, laid out like gScreen
    float4 gJitter;   // xy camera offset in pixels, z texture level bias, w gScreen / gOutput
    row_major float4x4 gMirrorViewProj; // the camera when the mirror was last drawn
};

cbuffer PassCB : register(b6)
{
    float4 gPass; // per pass: xy source texel size, z and w pass specific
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

Texture2DArray<float> gShadowMap : register(t0);
Texture2D<float4> gDepthMap : register(t13);
Texture2D<float4> gInput : register(t14);
Texture2D<float4> gSecond : register(t15);
Texture2D<float4> gThird : register(t9);
Texture2D<float4> gSunSeen : register(t11);
Texture2D<float2> gMoved : register(t12); // screen motion of wind-blown leaves
SamplerComparisonState gShadowSampler : register(s1);
SamplerState gPointSampler : register(s2);
SamplerState gLinearSampler : register(s7);

struct FSOut
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

FSOut VSFullscreenMain(uint vid : SV_VertexID)
{
    float2 uv = float2(vid == 2u ? 2.0f : 0.0f, vid == 1u ? -1.0f : 1.0f);
    FSOut o;
    o.pos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    o.uv = uv;
    return o;
}

static float Luminance(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

// Interleaved gradient noise, shifted every frame so temporal AA averages it out.
static float Jitter(float2 pixel)
{
    float shift = gPost.y > 0.5f ? frac(gEye.w * 37.0f) * 64.0f : 0.0f;
    float2 p = pixel + float2(shift, shift * 0.7f);
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

static float3 WorldAt(float2 uv, float depth)
{
    float4 p = mul(float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f), gInvViewProj);
    return p.xyz / p.w;
}

static float DepthAt(float2 uv) { return gDepthMap.SampleLevel(gPointSampler, uv, 0.0f).r; }

// ---- ambient occlusion -------------------------------------------------------
// Half resolution scalable obscurance: nearby depth samples that rise above the
// surface's tangent plane hide part of the sky from it.
float4 PSAo(FSOut i) : SV_TARGET
{
    float2 texel = gScreen.zw;
    float2 uv = (floor(i.uv * gScreen.xy) + float2(0.5f, 0.5f)) * texel;
    float d = DepthAt(uv);
    if (d >= 0.99999f) return float4(1.0f, 60000.0f, 0.0f, 1.0f);
    float3 p = WorldAt(uv, d);
    float dist = length(p - gEye.xyz);

    float3 right = WorldAt(uv + float2(texel.x, 0.0f), DepthAt(uv + float2(texel.x, 0.0f))) - p;
    float3 left = p - WorldAt(uv - float2(texel.x, 0.0f), DepthAt(uv - float2(texel.x, 0.0f)));
    float3 down = WorldAt(uv + float2(0.0f, texel.y), DepthAt(uv + float2(0.0f, texel.y))) - p;
    float3 up = p - WorldAt(uv - float2(0.0f, texel.y), DepthAt(uv - float2(0.0f, texel.y)));
    float3 dx = dot(right, right) < dot(left, left) ? right : left;
    float3 dy = dot(down, down) < dot(up, up) ? down : up;
    float3 n = normalize(cross(dx, dy));
    if (dot(n, gEye.xyz - p) < 0.0f) n = -n;

    const float radius = 1.3f;
    float pixels = clamp(radius * gScreen.y * 0.866f / dist, 3.0f, 140.0f);
    int count = gToggles2.y > 1.5f ? 16 : 9;
    float angle = Jitter(i.pos.xy) * 6.2831853f;
    float occlusion = 0.0f;
    for (int s = 0; s < count; ++s)
    {
        float t = ((float)s + 0.5f) / (float)count;
        float a = angle + (float)s * 2.399963f;
        float2 offset = float2(cos(a), sin(a)) * (pixels * sqrt(t));
        float2 q = uv + offset * texel;
        float3 v = WorldAt(q, DepthAt(q)) - p;
        float vv = dot(v, v);
        float falloff = saturate(1.0f - vv / (radius * radius));
        occlusion += max(dot(v, n) - 0.012f - dist * 0.0006f, 0.0f) / (vv + 0.04f) * falloff;
    }
    float ao = saturate(1.0f - occlusion * 1.15f / (float)count);
    return float4(ao * ao, dist, 0.0f, 1.0f);
}

// Separable blur that does not cross depth edges.
static float4 AoBlur(float2 uv, float2 step0)
{
    float2 c = gInput.SampleLevel(gPointSampler, uv, 0.0f).rg;
    float sum = c.r;
    float weight = 1.0f;
    for (int k = -3; k <= 3; ++k)
    {
        if (k == 0) continue;
        float2 t = gInput.SampleLevel(gPointSampler, uv + step0 * (float)k, 0.0f).rg;
        float w = exp(-(float)(k * k) * 0.12f) * saturate(1.0f - abs(t.g - c.g) / (0.015f * c.g + 0.12f));
        sum += t.r * w;
        weight += w;
    }
    return float4(sum / weight, c.g, 0.0f, 1.0f);
}

float4 PSAoBlurX(FSOut i) : SV_TARGET { return AoBlur(i.uv, float2(gPass.x, 0.0f)); }
float4 PSAoBlurY(FSOut i) : SV_TARGET { return AoBlur(i.uv, float2(0.0f, gPass.y)); }

// ---- volumetric light --------------------------------------------------------
static float SunVisibility(float3 p)
{
    for (int c = 0; c < (int)gCascadeCount; ++c)
    {
        float4 lp = mul(float4(p, 1.0f), gLightViewProj[c]);
        float3 ndc = lp.xyz / max(lp.w, 0.000001f);
        float2 uv = ndc.xy * float2(0.5f, -0.5f) + float2(0.5f, 0.5f);
        if (uv.x > 0.0f && uv.x < 1.0f && uv.y > 0.0f && uv.y < 1.0f && ndc.z > 0.0f && ndc.z < 1.0f)
            return gShadowMap.SampleCmpLevelZero(gShadowSampler, float3(uv, (float)c), ndc.z - gShadowBias);
    }
    return 1.0f;
}

// Light scattered toward the eye by a thin haze: marched against the shadow map for
// the sun (shafts), integrated in closed form for the lamps (halos).
float4 PSVolume(FSOut i) : SV_TARGET
{
    float d = DepthAt(i.uv);
    float3 p = WorldAt(i.uv, min(d, 0.99999f));
    float3 ray = p - gEye.xyz;
    float dist = length(ray);
    float3 dir = ray / max(dist, 0.001f);
    float3 sum = float3(0.0f, 0.0f, 0.0f);

    int steps = (int)gPass.z;
    if (steps > 0 && gKeyRgb.w > 0.0f && gShadowStrength > 0.0f)
    {
        float reach = min(dist, 130.0f);
        float stride = reach / (float)steps;
        float t = stride * Jitter(i.pos.xy);
        float mu = dot(dir, gKey.xyz);
        const float g = 0.62f;
        float phase = (1.0f - g * g) / pow(1.0f + g * g - 2.0f * g * mu, 1.5f) * 0.25f + 0.12f;
        float lit = 0.0f;
        for (int s = 0; s < steps; ++s)
        {
            float3 q = gEye.xyz + dir * t;
            lit += SunVisibility(q) * exp(-max(q.y, 0.0f) * 0.07f) * stride;
            t += stride;
        }
        // Seen from high up the haze lies below, so the shafts fade out with height.
        sum = gKeyRgb.rgb * (lit * gKeyRgb.w * phase * smoothstep(45.0f, 12.0f, gEye.y));
    }

    int lamps = (int)gPost.w;
    for (int k = 0; k < lamps; ++k)
    {
        float3 to = gLampPos[k].xyz - gEye.xyz;
        float along = dot(to, dir);
        float range = gLampPos[k].w;
        float h2 = max(dot(to, to) - along * along, 0.0f);
        if (h2 >= range * range) continue;
        float h = sqrt(h2 + 0.4f);
        float half0 = sqrt(range * range - h2);
        float t0 = max(along - half0, 0.0f);
        float t1 = min(along + half0, dist);
        if (t1 <= t0) continue;
        float integral = (atan((t1 - along) / h) - atan((t0 - along) / h)) / h;
        float window = 1.0f - h2 / (range * range);
        sum += gLampRgb[k].rgb * (integral * window * window * 1.3f);

        // Damp evening air makes a round glow about each globe, brightest at the
        // glass and gone by a few metres.
        const float reach = 3.2f;
        if (h2 >= reach * reach) continue;
        float near = sqrt(h2 + 0.12f);
        float width = sqrt(reach * reach - h2);
        float a = max(along - width, 0.0f);
        float b = min(along + width, dist);
        if (b <= a) continue;
        float fade = 1.0f - sqrt(h2) / reach;
        sum += gLampRgb[k].rgb * ((atan((b - along) / near) - atan((a - along) / near)) / near * fade * fade * fade * 2.4f);
    }
    return float4(sum, dist);
}

// ---- lens flare --------------------------------------------------------------
// Screen position of the sun; z is 1 when it is in front of the camera and up.
static float3 SunOnScreen()
{
    float4 clip = mul(float4(gSun.xyz, 0.0f), gCurViewProj);
    float ahead = clip.w > 0.01f && gSun.y > 0.0f ? 1.0f : 0.0f;
    float2 ndc = clip.xy / max(clip.w, 0.01f);
    return float3(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f, ahead);
}

// How much of the sun's disc is clear sky: written to one texel.
float4 PSSunVisibility(FSOut i) : SV_TARGET
{
    float3 sun = SunOnScreen();
    float seen = 0.0f;
    for (int k = 0; k < 24; ++k)
    {
        float r = sqrt(((float)k + 0.5f) / 24.0f) * 0.012f;
        float a = (float)k * 2.399963f;
        float2 uv = sun.xy + float2(cos(a) * r * gScreen.y / gScreen.x, sin(a) * r);
        if (uv.x > 0.0f && uv.x < 1.0f && uv.y > 0.0f && uv.y < 1.0f && DepthAt(uv) > 0.99995f) seen += 1.0f;
    }
    // Fade as the sun leaves the frame.
    float2 off = max(abs(sun.xy - 0.5f) - 0.5f, float2(0.0f, 0.0f));
    return float4((seen / 24.0f) * sun.z * saturate(1.0f - length(off) * 12.0f), 0.0f, 0.0f, 1.0f);
}

static float3 LensFlare(float2 uv, float visible)
{
    float3 sun = SunOnScreen();
    float2 aspect = float2(gScreen.x * gScreen.w, 1.0f);
    float2 d = (uv - sun.xy) * aspect;
    float r = length(d);
    // Glare, a thin horizontal streak and six faint blades from the aperture.
    float glow = 0.55f * exp(-r * 22.0f) + 0.10f * exp(-r * 5.0f);
    float streak = 0.38f * exp(-abs(d.y) * 220.0f) * exp(-abs(d.x) * 3.0f);
    float blades = 0.2f * pow(abs(cos(atan2(d.y, d.x) * 3.0f + 0.3f)), 60.0f) * exp(-r * 9.0f);
    float3 c = float3(1.0f, 0.86f, 0.66f) * (glow + streak + blades);
    // Ghosts from reflections inside the lens, strung through the centre.
    float2 axis = float2(0.5f, 0.5f) - sun.xy;
    for (int k = 0; k < 5; ++k)
    {
        float along = k == 0 ? 0.55f : (k == 1 ? 0.85f : (k == 2 ? 1.3f : (k == 3 ? 1.65f : 2.0f)));
        float size = k == 0 ? 0.022f : (k == 1 ? 0.012f : (k == 2 ? 0.045f : (k == 3 ? 0.028f : 0.085f)));
        float3 tint = k % 2 == 0 ? float3(0.35f, 0.75f, 0.55f) : float3(0.55f, 0.45f, 0.90f);
        float q = length((uv - (sun.xy + axis * along)) * aspect) / size;
        c += tint * ((smoothstep(1.0f, 0.75f, q) * 0.045f) + exp(-(q - 0.92f) * (q - 0.92f) * 90.0f) * 0.035f);
    }
    return c * visible;
}

float4 PSComposite(FSOut i) : SV_TARGET
{
    float3 c = gInput.SampleLevel(gPointSampler, i.uv, 0.0f).rgb;
    float d = DepthAt(i.uv);
    float dist = length(WorldAt(i.uv, min(d, 0.99999f)) - gEye.xyz);
    float2 half0 = floor(gScreen.xy * gPass.z);
    float2 pos = i.uv * half0 - 0.5f;
    float2 base = floor(pos);
    float2 f = pos - base;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
        {
            float4 v = gSecond.SampleLevel(gPointSampler, (base + float2((float)x + 0.5f, (float)y + 0.5f)) / half0, 0.0f);
            float w = (x == 0 ? 1.0f - f.x : f.x) * (y == 0 ? 1.0f - f.y : f.y) + 0.001f;
            w = w / (0.05f + abs(min(v.a, 140.0f) - min(dist, 140.0f)) / (0.05f * dist + 0.2f));
            sum += v.rgb * w;
            weight += w;
        }
    return float4(c + sum / weight, 1.0f);
}

// ---- temporal antialiasing ---------------------------------------------------
// The camera is jittered by a sub-pixel amount each frame; static surfaces converge
// to a supersampled image, which keeps thin lettering, leaves and step edges intact.
static float3 Compress(float3 c) { return c / (1.0f + Luminance(c)); }
static float3 Expand(float3 c) { return c / max(1.0f - Luminance(c), 0.0001f); }

// Catmull-Rom in five bilinear taps. Resampling the history every frame with
// plain bilinear blurs anything that creeps by less than a pixel.
static float3 SharpHistory(float2 uv)
{
    float2 at = uv * gOutput.xy;
    float2 centre = floor(at - 0.5f) + 0.5f;
    float2 f = at - centre;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2;
    float2 p0 = (centre - 1.0f) * gOutput.zw;
    float2 p12 = (centre + w2 / w12) * gOutput.zw;
    float2 p3 = (centre + 2.0f) * gOutput.zw;
    float4 sum = float4(gThird.SampleLevel(gLinearSampler, float2(p12.x, p0.y), 0.0f).rgb, 1.0f) * (w12.x * w0.y)
               + float4(gThird.SampleLevel(gLinearSampler, float2(p0.x, p12.y), 0.0f).rgb, 1.0f) * (w0.x * w12.y)
               + float4(gThird.SampleLevel(gLinearSampler, p12, 0.0f).rgb, 1.0f) * (w12.x * w12.y)
               + float4(gThird.SampleLevel(gLinearSampler, float2(p3.x, p12.y), 0.0f).rgb, 1.0f) * (w3.x * w12.y)
               + float4(gThird.SampleLevel(gLinearSampler, float2(p12.x, p3.y), 0.0f).rgb, 1.0f) * (w12.x * w3.y);
    return max(sum.rgb / sum.a, float3(0.0f, 0.0f, 0.0f));
}

float4 PSTaa(FSOut i) : SV_TARGET
{
    // The scene is drawn smaller than the finished picture and from a slightly different
    // place each frame. Every output pixel takes the drawn samples around it, weighted by
    // how close each one fell, and the history fills in the detail between them.
    float2 texel = gScreen.zw;
    float2 at = i.uv * gScreen.xy + gJitter.xy;
    float2 centre = floor(at) + 0.5f;
    float2 off = centre - at;
    float2 here = centre * texel;
    float3 lo = float3(1000.0f, 1000.0f, 1000.0f);
    float3 hi = float3(0.0f, 0.0f, 0.0f);
    float3 mean = float3(0.0f, 0.0f, 0.0f);
    float3 square = float3(0.0f, 0.0f, 0.0f);
    float3 current = float3(0.0f, 0.0f, 0.0f);
    float total = 0.0f;
    float nearest = 1.0f;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            float2 step0 = float2((float)x, (float)y);
            float2 q = here + step0 * texel;
            float3 c = Compress(gInput.SampleLevel(gPointSampler, q, 0.0f).rgb);
            float2 d = off + step0;
            float w = exp(-2.6f * dot(d, d));
            current += c * w;
            total += w;
            lo = min(lo, c);
            hi = max(hi, c);
            mean += c;
            square += c * c;
            nearest = min(nearest, DepthAt(q));
        }
    current = current / total;
    if (gPost.z < 0.5f) return float4(Expand(current), 1.0f);
    mean = mean / 9.0f;
    float3 deviation = sqrt(max(square / 9.0f - mean * mean, float3(0.0f, 0.0f, 0.0f)));
    // One when a sample fell right on this pixel, small when all of them missed it.
    float2 miss = off / gJitter.w;
    float hit = gJitter.w > 0.99f ? 1.0f : 0.12f + 1.6f * exp(-1.4f * dot(miss, miss));

    // Depth gives where the camera moved a pixel from; leaves in the wind add their own.
    float3 world = WorldAt(at * texel, min(nearest, 0.99999f));
    float4 now = mul(float4(world, 1.0f), gCurViewProj);
    float4 before = mul(float4(world, 1.0f), gPrevViewProj);
    float2 motion = (now.xy / now.w - before.xy / before.w) * float2(0.5f, -0.5f);
    float2 leaf = gMoved.SampleLevel(gPointSampler, here, 0.0f);
    motion += leaf;
    float2 from = i.uv - motion;
    if (before.w <= 0.0f || from.x < 0.0f || from.x > 1.0f || from.y < 0.0f || from.y > 1.0f) return float4(Expand(current), 1.0f);

    float stirred = length((abs(leaf) + abs(gMoved.SampleLevel(gPointSampler, here + texel * 2.0f, 0.0f))
                            + abs(gMoved.SampleLevel(gPointSampler, here - texel * 2.0f, 0.0f))) * gOutput.xy);
    float moving = saturate(length((motion - leaf) * gOutput.xy) * 0.5f + stirred);
    // Alpha remembers how far away each pixel was, negated where the pixel was on the
    // move. Something much nearer there last frame has gone (a post passed close by),
    // and so has a moving thing where this pixel is still: a car stands barely above
    // the road behind it, too close for distance alone to tell. Neither may linger.
    // Taken over the neighbours too: the pixels right beside a moving thing still
    // have it in their clamp, so they must be cleaned again once it has gone.
    float2 beside = abs(leaf)
                  + abs(gMoved.SampleLevel(gPointSampler, here + texel * float2(1.0f, 1.0f), 0.0f))
                  + abs(gMoved.SampleLevel(gPointSampler, here + texel * float2(-1.0f, 1.0f), 0.0f))
                  + abs(gMoved.SampleLevel(gPointSampler, here + texel * float2(1.0f, -1.0f), 0.0f))
                  + abs(gMoved.SampleLevel(gPointSampler, here + texel * float2(-1.0f, -1.0f), 0.0f));
    float mover = step(0.35f, length(beside * gOutput.xy));
    float was = gThird.SampleLevel(gPointSampler, from, 0.0f).a;
    // Clamping is not enough: a red car clamped to grey road still comes out pink.
    float gone = max(step(abs(was) * 1.3f + 0.6f, before.w), step(was, 0.0f) * (1.0f - mover));
    moving = max(moving, gone);
    float3 history = Compress(length(motion * gOutput.xy) > 0.01f ? SharpHistory(from) : gThird.SampleLevel(gLinearSampler, from, 0.0f).rgb);
    // Jitter moves thin detail in and out of the neighbourhood, so a still picture
    // that clamps tightly blinks. Trust history more the less the pixel moves.
    float spread = lerp(5.0f, 1.0f, moving);
    float3 low3 = mean - deviation * spread;
    float3 high3 = mean + deviation * spread;
    history = clamp(history, lerp(low3, max(lo, low3), moving), lerp(high3, min(hi, high3), moving));
    history = lerp(history, mean, gone); // nothing to remember: start again
    float3 result = lerp(history, current, saturate(lerp(0.05f, 0.16f, moving) * hit));
    return float4(Expand(max(result, float3(0.0f, 0.0f, 0.0f))), min(now.w, 60000.0f) * (1.0f - 2.0f * mover));
}

// ---- bloom -------------------------------------------------------------------
static float3 Box4(float2 uv, float2 texel)
{
    float3 a = gInput.SampleLevel(gLinearSampler, uv + texel * float2(-1.0f, -1.0f), 0.0f).rgb;
    float3 b = gInput.SampleLevel(gLinearSampler, uv + texel * float2(1.0f, -1.0f), 0.0f).rgb;
    float3 c = gInput.SampleLevel(gLinearSampler, uv + texel * float2(-1.0f, 1.0f), 0.0f).rgb;
    float3 d = gInput.SampleLevel(gLinearSampler, uv + texel * float2(1.0f, 1.0f), 0.0f).rgb;
    return (a + b + c + d) * 0.25f;
}

// First level keeps only what is brighter than a lit wall, with a soft knee.
float4 PSBloomFirst(FSOut i) : SV_TARGET
{
    float3 c = Box4(i.uv, gPass.xy);
    float peak = max(c.r, max(c.g, c.b)) * gToggles2.z;
    float soft = clamp(peak - gPass.z + 0.5f, 0.0f, 1.0f);
    float keep = max(soft * soft * 0.5f, peak - gPass.z) / max(peak, 0.0001f);
    c = min(c * keep, float3(24.0f, 24.0f, 24.0f));
    return float4(c, 1.0f);
}

float4 PSBloomDown(FSOut i) : SV_TARGET { return float4(Box4(i.uv, gPass.xy), 1.0f); }

float4 PSBloomUp(FSOut i) : SV_TARGET
{
    float2 o = gPass.xy;
    float3 sum = gInput.SampleLevel(gLinearSampler, i.uv, 0.0f).rgb * 4.0f;
    sum += (gInput.SampleLevel(gLinearSampler, i.uv + float2(o.x, 0.0f), 0.0f).rgb + gInput.SampleLevel(gLinearSampler, i.uv - float2(o.x, 0.0f), 0.0f).rgb +
            gInput.SampleLevel(gLinearSampler, i.uv + float2(0.0f, o.y), 0.0f).rgb + gInput.SampleLevel(gLinearSampler, i.uv - float2(0.0f, o.y), 0.0f).rgb) * 2.0f;
    sum += gInput.SampleLevel(gLinearSampler, i.uv + o, 0.0f).rgb + gInput.SampleLevel(gLinearSampler, i.uv - o, 0.0f).rgb +
           gInput.SampleLevel(gLinearSampler, i.uv + float2(o.x, -o.y), 0.0f).rgb + gInput.SampleLevel(gLinearSampler, i.uv + float2(-o.x, o.y), 0.0f).rgb;
    return float4(sum / 16.0f, 1.0f);
}

// ---- exposure ----------------------------------------------------------------
float4 PSLuminance(FSOut i) : SV_TARGET
{
    float3 c = gInput.SampleLevel(gLinearSampler, i.uv, 0.0f).rgb;
    return float4(log(max(Luminance(c), 0.0005f)), 0.0f, 0.0f, 1.0f);
}

// Centre weighted average, eased toward over time.
float4 PSAdapt(FSOut i) : SV_TARGET
{
    float sum = 0.0f;
    float weight = 0.0f;
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 16; ++x)
        {
            float2 uv = float2(((float)x + 0.5f) / 16.0f, ((float)y + 0.5f) / 9.0f);
            float2 q = uv - 0.5f;
            float w = 1.0f - 0.8f * saturate(dot(q, q) * 2.5f);
            sum += gInput.SampleLevel(gLinearSampler, uv, 0.0f).r * w;
            weight += w;
        }
    float now = sum / weight;
    float before = gThird.SampleLevel(gPointSampler, float2(0.5f, 0.5f), 0.0f).r;
    float value = gPost.z > 0.5f ? lerp(before, now, gPass.z) : now;
    return float4(value, 0.0f, 0.0f, 1.0f);
}

// ---- final image -------------------------------------------------------------
// Fitted ACES (Stephen Hill): keeps hue and rolls highlights off without the flat
// white of the single curve approximation.
static float3 Filmic(float3 c)
{
    float3 v = float3(dot(c, float3(0.59719f, 0.35458f, 0.04823f)), dot(c, float3(0.07600f, 0.90834f, 0.01566f)), dot(c, float3(0.02840f, 0.13383f, 0.83777f)));
    float3 a = v * (v + 0.0245786f) - 0.000090537f;
    float3 b = v * (0.983729f * v + 0.4329510f) + 0.238081f;
    v = a / b;
    return saturate(float3(dot(v, float3(1.60475f, -0.53108f, -0.07367f)), dot(v, float3(-0.10208f, 1.10813f, -0.00605f)), dot(v, float3(-0.00327f, -0.07276f, 1.07602f))));
}

float4 PSFinal(FSOut i) : SV_TARGET
{
    if (gPass.w > 0.5f) return float4(gInput.SampleLevel(gPointSampler, i.uv, 0.0f).rgb, 1.0f); // debug views

    float exposure = gToggles2.z;
    if (gPost.x > 0.5f)
    {
        float average = exp(gThird.SampleLevel(gPointSampler, float2(0.5f, 0.5f), 0.0f).r);
        exposure *= clamp(pow(gPass.z / max(average, 0.001f), 0.6f), 0.72f, 1.9f);
    }
    float3 bloom = float3(0.0f, 0.0f, 0.0f);
    if (gToggles2.w > 0.0f) bloom = gSecond.SampleLevel(gLinearSampler, i.uv, 0.0f).rgb * gToggles2.w;

    float3 c = Filmic((gInput.SampleLevel(gPointSampler, i.uv, 0.0f).rgb + bloom) * exposure);
    float3 flare = float3(0.0f, 0.0f, 0.0f);
    if (gPass.x > 0.5f)
    {
        float visible = gSunSeen.SampleLevel(gPointSampler, float2(0.5f, 0.5f), 0.0f).r;
        if (visible > 0.001f) flare = LensFlare(i.uv, visible);
    }
    if (gPost.y > 0.5f)
    {
        // Temporal filtering softens slightly; put the local contrast back.
        float3 around = float3(0.0f, 0.0f, 0.0f);
        around += Filmic((gInput.SampleLevel(gPointSampler, i.uv + float2(gOutput.z, 0.0f), 0.0f).rgb + bloom) * exposure);
        around += Filmic((gInput.SampleLevel(gPointSampler, i.uv - float2(gOutput.z, 0.0f), 0.0f).rgb + bloom) * exposure);
        around += Filmic((gInput.SampleLevel(gPointSampler, i.uv + float2(0.0f, gOutput.w), 0.0f).rgb + bloom) * exposure);
        around += Filmic((gInput.SampleLevel(gPointSampler, i.uv - float2(0.0f, gOutput.w), 0.0f).rgb + bloom) * exposure);
        c = saturate(c + clamp((c - around * 0.25f) * (0.35f + 0.45f * saturate(gJitter.w < 0.999f ? 1.0f : 0.0f)), -0.12f, 0.12f));
    }
    c = c + flare * (float3(1.0f, 1.0f, 1.0f) - c); // screened on, never clipping
    // Gentle saturation and vignette.
    float grey = Luminance(c);
    c = saturate(lerp(float3(grey, grey, grey), c, 1.10f));
    // A little more depth in the darks, as a camera's own curve gives.
    c = lerp(c, c * c * (3.0f - 2.0f * c), 0.08f);
    float2 q = i.uv - 0.5f;
    c *= 1.0f - 0.10f * pow(saturate(dot(q, q) * 2.0f), 1.6f);
    // Dither in display space to hide banding in the sky.
    float3 display = pow(c, float3(1.0f, 1.0f, 1.0f) / 2.2f);
    display += (Jitter(i.pos.xy) - 0.5f) / 255.0f;
    return float4(pow(saturate(display), float3(2.2f, 2.2f, 2.2f)), 1.0f);
}
