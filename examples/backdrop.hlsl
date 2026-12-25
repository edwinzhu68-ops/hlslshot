// Studio background: a vertical gradient with a soft pool of light. Draw it first, on the built-in quad,
// with cull=none depth=off. SPDX-License-Identifier: MIT
cbuffer Backdrop
{
    float3 Top = float3(0.20, 0.30, 0.42);
    float3 Bottom = float3(0.62, 0.66, 0.66);
    float3 Pool = float3(0.25, 0.22, 0.16);
    float2 PoolCenter = float2(0.5, 0.55);
    float PoolSize = 0.55;
};

void VSMain(float3 position : POSITION, float2 uv : TEXCOORD0, out float4 clip : SV_Position, out float2 at : TEXCOORD0)
{
    clip = float4(position.xy * 2, 1, 1);       // the quad is one unit wide, the screen is two
    at = uv;
}

float4 PSMain(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    float2 fromPool = (at - PoolCenter) / PoolSize;
    return float4(lerp(Top, Bottom, smoothstep(0, 1, at.y)) + Pool * exp(-dot(fromPool, fromPool)), 1);
}
