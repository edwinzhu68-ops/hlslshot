// Plays a sprite sheet on a card. The sheet is data, not color:
//   red = heat, green = light received from the main light, blue = openness to ambient light, alpha = opacity.
// Keeping heat separate lets the fire be brighter than 1 and recolored from the scene file.
// Use with blend=premultiplied and billboard=1. SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Flipbook
{
    float2 Cells = float2(8, 8);        // columns, rows
    float3 SmokeColor = float3(0.30, 0.27, 0.25);
    float3 HeatColor = float3(1.0, 0.42, 0.12);
    float HeatIntensity = 12;
    float FadeDistance = 0.4;           // soft edge where the card cuts into geometry
    float Fade = 1;
};
Texture2D Sheet;
SamplerState SheetSampler;              // declare it with wrap=clamp in the scene
Texture2D SceneDepth;

struct Card { float4 clip : SV_Position; float2 uv : TEXCOORD0; };

Card VSMain(float3 position : POSITION, float2 uv : TEXCOORD0)
{
    Card c;
    c.clip = mul(ViewProjection, mul(World, float4(position, 1)));
    c.uv = uv;
    return c;
}

float viewDistance(float depth)
{
    return CameraRange.x * CameraRange.y / (CameraRange.y - depth * (CameraRange.y - CameraRange.x));
}

float4 readCell(float2 uv, float index)
{
    float2 cell = float2(fmod(index, Cells.x), floor(index / Cells.x));
    float4 data = Sheet.SampleLevel(SheetSampler, (cell + clamp(uv, 0.004, 0.996)) / Cells, 0);
    return float4(data.rgb * data.a, data.a);
}

float4 PSMain(Card c) : SV_Target
{
    float last = Cells.x * Cells.y - 1;
    float at = Progress * last;
    float4 data = lerp(readCell(c.uv, floor(at)), readCell(c.uv, min(floor(at) + 1, last)), frac(at));
    // Cooling gas goes from white through yellow and orange to a dark red: blue fades first, red last.
    float heat = data.a > 0 ? data.r / data.a : 0;
    float3 fire = pow(max(heat, 1e-4), 2.2 / sqrt(max(HeatColor, 0.02))) * HeatIntensity * data.a;
    float3 smoke = SmokeColor * (data.g * LightColor + data.b * SkyColor);
    float behind = viewDistance(SceneDepth.Load(int3(c.clip.xy, 0)).r);
    float soft = saturate((behind - viewDistance(c.clip.z)) / max(FadeDistance, 1e-4)) * Fade;
    return float4(fire + smoke, data.a) * soft;
}
