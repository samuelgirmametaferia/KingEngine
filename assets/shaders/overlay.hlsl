// Flat coloured quads and text for the in-engine controls (see king/ui/overlay.cpp).

cbuffer ScreenCB : register(b0)
{
    float4 gScreen; // 1/width, 1/height
};

Texture2D<float4> gFont : register(t0);
SamplerState gSmooth : register(s0);

struct UiIn
{
    float2 pos : POSITION; // pixels from the top left
    float2 uv : TEXCOORD0; // negative for a solid quad
    float4 color : COLOR0; // as seen on the display
};

struct UiOut
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

UiOut VSMain(UiIn v)
{
    UiOut o;
    o.pos = float4(v.pos.x * gScreen.x * 2.0f - 1.0f, 1.0f - v.pos.y * gScreen.y * 2.0f, 0.0f, 1.0f);
    o.uv = v.uv;
    o.color = v.color;
    return o;
}

float4 PSMain(UiOut i) : SV_TARGET
{
    float coverage = 1.0f;
    // Blending is linear, which fattens light text on dark; the power thins it back.
    if (i.uv.x >= 0.0f) coverage = pow(gFont.Sample(gSmooth, i.uv).r, 1.35f);
    // The back buffer blends in linear space.
    return float4(pow(i.color.rgb, float3(2.2f, 2.2f, 2.2f)), i.color.a * coverage);
}
