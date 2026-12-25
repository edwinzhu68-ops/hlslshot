// Glowing translucent card. Without a texture it draws a soft disc, or a ring when InnerRadius > 0.
// Use with blend=premultiplied: Opacity 0 only adds light, Opacity 1 also hides what is behind.
// SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Glow
{
    float3 Color = 1;
    float Intensity = 1;            // values above the bloom threshold start to bleed light
    float Opacity = 0;
    float InnerRadius = 0;          // 0 to 1, in units of the card's half width
    float Falloff = 2;              // higher = tighter
    float FadeDistance = 0.3;       // world units over which the card fades out where it cuts into geometry
};
Texture2D Mask;                     // use @white for none
SamplerState MaskSampler;
Texture2D SceneDepth;               // depth of what has been drawn so far

struct Card { float4 clip : SV_Position; float2 uv : TEXCOORD0; };

Card VSMain(float3 position : POSITION, float2 uv : TEXCOORD0)
{
    Card c;
    c.clip = mul(ViewProjection, mul(World, float4(position, 1)));
    c.uv = uv;
    return c;
}

// Turns a depth buffer value into a distance from the camera plane.
float viewDistance(float depth)
{
    return CameraRange.x * CameraRange.y / (CameraRange.y - depth * (CameraRange.y - CameraRange.x));
}

float4 PSMain(Card c) : SV_Target
{
    float radius = length(c.uv * 2 - 1);
    float inside = radius < InnerRadius ? radius / max(InnerRadius, 1e-4) : (1 - radius) / max(1 - InnerRadius, 1e-4);
    float shape = pow(smoothstep(0, 1, saturate(inside)), max(Falloff, 1e-3));
    shape *= Mask.Sample(MaskSampler, c.uv).r;
    float behind = viewDistance(SceneDepth.Load(int3(c.clip.xy, 0)).r);
    shape *= saturate((behind - viewDistance(c.clip.z)) / max(FadeDistance, 1e-4));
    return float4(Color * Intensity * shape, Opacity * shape);
}
