// Invisible floor that only shows the shadow falling on it, so a model sits in front of any backdrop.
// Use with blend=alpha. SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Floor
{
    float3 ShadowColor = float3(0.05, 0.06, 0.09);
    float ShadowStrength = 0.6;
    float ContactRadius = 1;        // extra darkening under a round base of this radius
    float ContactStrength = 0.5;
    float ContactWidth = 0.5;
};

void VSMain(float3 position : POSITION, out float4 clip : SV_Position, out float3 world : TEXCOORD0)
{
    world = mul(World, float4(position, 1)).xyz;
    clip = mul(ViewProjection, float4(world, 1));
}

float4 PSMain(float4 clip : SV_Position, float3 world : TEXCOORD0) : SV_Target
{
    float shadow = (1 - shadowAt(world, float3(0, 1, 0), clip.xy)) * ShadowStrength;
    float3 center = mul(World, float4(0, 0, 0, 1)).xyz;
    float outside = max(length(world.xz - center.xz) - ContactRadius, 0) / ContactWidth;
    float contact = ContactStrength * exp(-outside * outside * 2);
    return float4(ShadowColor, 1 - (1 - shadow) * (1 - contact));
}
