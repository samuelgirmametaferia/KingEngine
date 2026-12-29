// The living room. Soft light comes baked in the length of each vertex normal; the
// materials are procedural and polished surfaces mirror the room's large shapes.
cbuffer CameraCB : register(b0)
{
    row_major float4x4 gViewProj;
    float3 gCameraPos;
    float gExposure;
    float gAoStrength;
    float _padPost_x; float _padPost_y; float _padPost_z;
};
cbuffer ShadowCB : register(b2) { row_major float4x4 gShadowViewProj; };

Texture2D gScreen : register(t5);
SamplerState gScreenSampler : register(s4);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 iRow0 : TEXCOORD4; float4 iRow1 : TEXCOORD5; float4 iRow2 : TEXCOORD6; float4 iRow3 : TEXCOORD7;
    float4 nRow0 : TEXCOORD11; float4 nRow1 : TEXCOORD12; float4 nRow2 : TEXCOORD13; float4 nRow3 : TEXCOORD14;
    float4 albedo : COLOR0;
    float2 rm : TEXCOORD8;
    nointerpolation uint lightMask : TEXCOORD9;
    nointerpolation uint flags : TEXCOORD10;
};
struct VSOut
{
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float4 nrm : TEXCOORD1; // direction, light
    nointerpolation float kind : TEXCOORD2;
};

float3 World(VSIn v) { float4 p = float4(v.pos, 1.0); return p.x * v.iRow0.xyz + p.y * v.iRow1.xyz + p.z * v.iRow2.xyz + v.iRow3.xyz; }
VSOut VSMain(VSIn v)
{
    VSOut o;
    o.wpos = World(v);
    o.pos = mul(float4(o.wpos, 1.0), gViewProj);
    float e = max(length(v.nrm), 1e-5);
    o.nrm = float4(v.nrm / e, e);
    o.kind = v.albedo.a;
    return o;
}
float4 VSDepthMain(VSIn v) : SV_POSITION { return mul(float4(World(v), 1.0), gViewProj); }
float4 VSShadowMain(VSIn v) : SV_POSITION { return mul(float4(World(v), 1.0), gShadowViewProj); }

float H1(float3 p) { p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419)); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float N3(float3 x)
{
    float3 i = floor(x), f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(H1(i), H1(i + float3(1, 0, 0)), f.x), lerp(H1(i + float3(0, 1, 0)), H1(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(H1(i + float3(0, 0, 1)), H1(i + float3(1, 0, 1)), f.x), lerp(H1(i + float3(0, 1, 1)), H1(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
float Fbm(float3 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 5; ++i) { s += a * N3(p); p = p * 2.03 + 11.7; a *= 0.5; } return s / 0.97; }
float3 Lin(float r, float g, float b) { float3 c = float3(r, g, b) / 255.0; return pow(c, 2.2); }

static const float2 kTv = float2(0.565, 0.66);
// The television's picture around p, averaged over `size` metres.
float3 Screen(float2 p, float2 size)
{
    float2 uv = float2((p.x + kTv.x) / (2.0 * kTv.x), 1.0 - p.y / kTv.y), d = size / float2(2.0 * kTv.x, kTv.y);
    float3 sum = 0.0;
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x)
        {
            float2 q = uv + d * (float2(x, y) - 2.5) / 6.0;
            float inside = step(abs(q.x - 0.5), 0.5) * step(abs(q.y - 0.5), 0.5);
            sum += gScreen.SampleLevel(gScreenSampler, q, 0.0).rgb * inside;
        }
    return sum / 36.0;
}

// What a mirror at p sees along d: the big shapes of the room in flat colours.
float Slab(float3 p, float3 d, float3 lo, float3 hi)
{
    float3 a = (lo - p) / d, b = (hi - p) / d, n = min(a, b), f = max(a, b);
    float t0 = max(n.x, max(n.y, n.z)), t1 = min(f.x, min(f.y, f.z));
    return t0 < t1 && t0 > 0.001 ? t0 : 1e6;
}
float3 Mirror(float3 p, float3 d, float rough)
{
    d += (abs(d) < 1e-5) * 1e-5;
    float3 wall = Lin(214, 203, 184), c = wall * 0.85;
    float tx = ((d.x > 0.0 ? 2.5 : -1.5) - p.x) / d.x, ty = ((d.y > 0.0 ? 2.05 : -0.598) - p.y) / d.y, tz = ((d.z > 0.0 ? 0.33 : -5.0) - p.z) / d.z;
    float t = min(tx, min(ty, tz));
    float3 h = p + d * t;
    if (t == ty) c = d.y > 0.0 ? wall * 0.95 : Lin(120, 100, 78) * 0.5;
    if (t == tz && d.z < 0.0) // the window behind the viewer
    {
        float2 w = smoothstep(0.0, 0.05 + rough, float2(1.1 - abs(h.x + 0.25), 0.8 - abs(h.y - 1.0)));
        c = lerp(wall * 0.45, float3(1.7, 1.75, 1.8), w.x * w.y);
    }
    if (t == ty && d.y > 0.0)
    {
        float2 w = smoothstep(0.0, 0.05 + rough, float2(0.45 - abs(h.x + 0.15), 0.45 - abs(h.z + 1.85)));
        c = lerp(c, float3(1.9, 1.8, 1.6), w.x * w.y);
    }
    float b;
    b = Slab(p, d, float3(-0.99, -0.165, -0.07), float3(-0.632, 0.336, 0.33)); if (b < t) { t = b; c = Lin(212, 206, 196) * 0.8; }
    b = Slab(p, d, float3(0.574, -0.165, -0.07), float3(0.924, 0.336, 0.33)); if (b < t) { t = b; c = Lin(212, 206, 196) * 0.8; }
    b = Slab(p, d, float3(-0.99, 0.345, -0.074), float3(-0.632, 0.405, 0.33)); if (b < t) { t = b; c = Lin(38, 28, 27); }
    b = Slab(p, d, float3(0.574, 0.345, -0.074), float3(0.924, 0.405, 0.33)); if (b < t) { t = b; c = Lin(38, 28, 27); }
    b = Slab(p, d, float3(-0.63, -0.598, -0.07), float3(0.574, -0.19, 0.33)); if (b < t) { t = b; c = Lin(24, 18, 18); }
    b = Slab(p, d, float3(-0.565, 0.0, 0.0), float3(0.565, 0.66, 0.05));
    if (b < t) { t = b; h = p + d * b; c = Screen(h.xy, 0.004 + rough * b * float2(0.5, 1.2)) * 1.25 + 0.004; }
    b = Slab(p, d, float3(-0.29, -0.207, -2.15), float3(0.545, -0.149, -0.71)); if (b < t) { t = b; c = Lin(196, 128, 74) * 0.55; }
    b = Slab(p, d, float3(-1.45, -0.4, -2.1), float3(-1.05, 0.3, -0.45)); if (b < t) { t = b; c = Lin(92, 92, 95) * 0.6; }
    return c;
}

// The brightness curve of the final pass, run backwards, so colours below are display colours.
float3 Undo(float3 y)
{
    y = saturate(y) * 0.985;
    float3 a = 2.51 - 2.43 * y, b = 0.03 - 0.59 * y, c = -0.14 * y;
    return (-b + sqrt(max(b * b - 4.0 * a * c, 0.0))) / (2.0 * a);
}

float Checks(float2 p) { p = abs(frac(p) - 0.5); return p.x + p.y; }

float4 PSMain(VSOut i) : SV_TARGET
{
    int kind = (int)(i.kind + 0.5);
    float3 p = i.wpos, n = normalize(i.nrm.xyz), v = normalize(gCameraPos - p);
    float light = i.nrm.w, gloss = 0.0, rough = 0.02, f0 = 0.04, sheen = 0.0;
    float3 c = 0.5, extra = 0.0;
    float footprint = max(length(ddx(p)), length(ddy(p)));

    if (kind == 0 || kind == 19) { c = Lin(229, 219, 203) * (0.97 + 0.05 * Fbm(p * 2.3)) * (0.985 + 0.03 * N3(p * 160.0)); }
    else if (kind == 1) { float g = Fbm(float3(p.x * 3.0, p.y * 60.0, p.z * 5.0)); c = lerp(Lin(26, 17, 17), Lin(52, 33, 31), g * g); gloss = 0.35; rough = 0.10; }
    else if (kind == 2) { c = Lin(216, 211, 202); gloss = 0.30; rough = 0.16; }
    else if (kind == 3) { c = Lin(16, 16, 18); gloss = 0.6; rough = 0.05; }
    else if (kind == 4)
    {
        float3 s = Screen(p.xy, float2(length(float2(ddx(p.x), ddy(p.x))), length(float2(ddx(p.y), ddy(p.y)))) * 1.1);
        // Letters glow a little into the glass around them.
        float3 halo = Screen(p.xy, 0.03) * 0.05;
        extra = s * 1.02 + halo + Lin(13, 15, 30);
        c = 0.004; gloss = 0.30; rough = 0.10;
    }
    else if (kind == 5)
    {
        // Painted marble: feathered bands of honey, orange and rust.
        float3 q = float3(p.x, p.y * 0.5, p.z);
        float w = Fbm(q * 3.4 + 4.0), w2 = Fbm(q * 13.0 + 17.0);
        float across = p.x * 0.80 + p.z * 0.42 + (w - 0.5) * 0.34;
        float feather = Fbm(float3(across * 9.0, 2.0, (p.z * 0.80 - p.x * 0.42) * 70.0)) - 0.5;
        float band = sin(across * 36.0 + feather * 2.6 + w2 * 3.4) * 0.46 + 0.5 + feather * 0.25;
        float slow = Fbm(q * 5.5 + 31.0);
        c = lerp(Lin(182, 116, 66), Lin(212, 150, 86), smoothstep(0.0, 0.9, band));
        c = lerp(c, Lin(240, 196, 122), smoothstep(0.55, 1.15, band + (slow - 0.5) * 1.1) * 0.8);
        c = lerp(c, Lin(160, 78, 48), smoothstep(0.55, 1.15, 1.0 - band + (slow - 0.5) * 1.1 + feather * 0.7) * 0.7);
        c = lerp(c, Lin(128, 82, 52), smoothstep(0.60, 0.75, Fbm(q * 6.0 + 60.0)) * 0.5);
        if (n.y < 0.75) c = lerp(c, Lin(190, 96, 66), 0.65) * (0.75 + 0.5 * Fbm(float3(p.x * 30, p.y * 60, p.z * 30)));
        gloss = 0.75; rough = 0.022;
    }
    else if (kind == 6) { float g = Fbm(float3(p.x * 14.0, p.y * 14.0, p.z * 14.0) + Fbm(p * 5.0) * 3.0); c = lerp(Lin(66, 21, 11), Lin(118, 46, 22), g); gloss = 0.55; rough = 0.04; }
    else if (kind == 7)
    {
        float nap = Fbm(p * float3(15.0, 15.0, 15.0) + Fbm(p * 7.0) * 2.2), fine = N3(p * 420.0);
        c = lerp(Lin(76, 77, 80), Lin(106, 107, 111), smoothstep(0.25, 0.85, nap)) * (0.9 + 0.2 * fine);
        sheen = 0.22;
    }
    else if (kind == 8) { c = lerp(Lin(206, 200, 192), Lin(246, 243, 238), N3(p * float3(60.0, 20.0, 60.0))); sheen = 0.12; }
    else if (kind == 9) { c = Lin(150, 150, 150) * 0.4; gloss = 1.0; f0 = 0.75; rough = 0.1; }
    else if (kind == 10)
    {
        float2 q = p.xz * 5.5; float flower = N3(float3(q, 1.0) + Fbm(float3(q * 1.7, 0.0)) * 1.5);
        c = lerp(Lin(96, 76, 52), Lin(196, 178, 146), smoothstep(0.42, 0.55, flower));
        c = lerp(c, Lin(120, 58, 40), smoothstep(0.68, 0.74, flower)) * (0.8 + 0.4 * N3(p * 300.0));
    }
    else if (kind == 11) { c = Lin(236, 236, 234); gloss = 0.4; rough = 0.08; }
    else if (kind == 12) { c = Lin(30, 30, 32); gloss = 0.4; rough = 0.12; }
    else if (kind == 13) { float slot = step(0.5, frac(p.y * 70.0)) * step(abs(p.y - 0.50), 0.05) * step(n.z, -0.5) * step(p.x, -0.66); c = Lin(196, 184, 160) * (1.0 - 0.7 * slot); gloss = 0.2; rough = 0.2; }
    else if (kind == 14) { c = Lin(20, 20, 24); gloss = 0.6; rough = 0.06; }
    else if (kind == 15) { float g = Fbm(p * 3.0); c = lerp(Lin(126, 134, 142), Lin(188, 190, 188), smoothstep(0.3, 0.75, g + p.y * 0.25 - 0.1)); gloss = 0.5; rough = 0.04; }
    else if (kind == 16) { c = Lin(22, 26, 27); gloss = 0.9; rough = 0.03; }
    else if (kind == 17)
    {
        float2 q = float2((p.x + 0.35 * (p.z + 0.1)) * 24.0, p.y * 24.0);
        float stripe = step(p.x, 1.045);
        float k = Checks(q * 0.9);
        c = lerp(Lin(150, 188, 214), lerp(Lin(150, 134, 62), lerp(Lin(82, 82, 46), Lin(58, 92, 122), step(0.72, H1(float3(floor(q * 0.9), 3.0)))), step(0.55, k)), stripe) * (0.85 + 0.25 * N3(p * 500.0));
        sheen = 0.06;
    }
    else if (kind == 18) c = Lin(176, 58, 44);
    else if (kind == 20) { c = Lin(168, 124, 52); gloss = 0.8; f0 = 0.35; rough = 0.12; }
    else if (kind == 21) { c = Lin(178, 178, 180); gloss = 0.5; f0 = 0.25; rough = 0.2; }
    else if (kind == 22) { c = lerp(Lin(186, 166, 160), Lin(158, 138, 136), smoothstep(0.75, 0.95, abs(frac(dot(p, float3(6.0, 5.0, 17.0)) * 1.6) * 2.0 - 1.0))) * (0.9 + 0.2 * N3(p * 400.0)); }
    else if (kind == 23) { c = Lin(40, 41, 44); gloss = 0.25; rough = 0.25; }

    // The blue and red of the screen on what stands close to it.
    float3 toTv = float3(clamp(p.x, -0.5, 0.5), clamp(p.y, 0.05, 0.6), 0.0) - p;
    float r2 = dot(toTv, toTv);
    float3 glow = kind == 4 ? 0.0 : Lin(150, 120, 150) * saturate(dot(n, toTv) / sqrt(r2 + 1e-4)) * saturate(-p.z * 8.0) * 0.10 / (0.12 + r2);

    float3 col = c * (light * float3(1.0, 0.985, 0.955) + glow);
    float nv = saturate(dot(n, v)), fr = pow(1.0 - nv, 5.0);
    col += c * sheen * pow(1.0 - nv, 2.5) * light * 3.0;
    if (gloss > 0.0)
    {
        float f = (f0 + (1.0 - f0) * fr) * gloss;
        float3 r = reflect(-v, n), m = Mirror(p + n * 0.002, r, rough);
        float shade = kind == 4 ? 0.55 : saturate(light * 1.5);
        // Screens keep their colour; other mirrored light is dimmed where the surface sits in shade.
        col = col * (1.0 - f) + m * f * lerp(shade, 1.0, 0.5);
    }
    return float4(Undo(col + extra), 1.0);
}
