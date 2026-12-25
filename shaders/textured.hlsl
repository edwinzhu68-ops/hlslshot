// Opaque surface: texture times vertex color, main light with soft shadow, ambient light, one lamp.
// The alpha of the vertex color says how open the spot is to ambient light (1 = open, 0 = deep corner).
// SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Material
{
    float3 BaseColor = 1;
    float3 Emission = 0;
    float Specular = 0.04;
    float Gloss = 0.4;              // 0 = dull, 1 = sharp highlight
    float2 TextureRepeat = 1;
};
Texture2D Albedo;
SamplerState AlbedoSampler;

struct Surface
{
    float4 clip : SV_Position;
    float3 position : TEXCOORD0;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD1;
    float4 color : COLOR;
};

Surface VSMain(float3 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0, float4 color : COLOR)
{
    Surface s;
    s.position = mul(World, float4(position, 1)).xyz;
    s.clip = mul(ViewProjection, float4(s.position, 1));
    s.normal = mul((float3x3)NormalMatrix, normal);
    s.uv = uv * TextureRepeat;
    s.color = color;
    return s;
}

float4 PSMain(Surface s, bool front : SV_IsFrontFace) : SV_Target
{
    float3 normal = normalize(s.normal) * (front ? 1 : -1);     // for cull=none: light the back like a front
    float3 albedo = Albedo.Sample(AlbedoSampler, s.uv).rgb * s.color.rgb * BaseColor;
    float3 color = shade(albedo, Specular, Gloss, s.color.a, s.position, normal, s.clip.xy);
    return float4(color + Emission * albedo, 1);
}
