// Shallow water: tinted by depth, mirrors a simple sky, with small ripples. Use with blend=alpha.
// SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Water
{
    float3 Shallow = float3(0.20, 0.52, 0.50);
    float3 Deep = float3(0.02, 0.17, 0.24);
    float Clarity = 0.35;           // depth at which the ground disappears
};
Texture2D SceneDepth;

void VSMain(float3 position : POSITION, out float4 clip : SV_Position, out float3 world : TEXCOORD0)
{
    world = mul(World, float4(position, 1)).xyz;
    clip = mul(ViewProjection, float4(world, 1));
}

float viewDistance(float depth)
{
    return CameraRange.x * CameraRange.y / (CameraRange.y - depth * (CameraRange.y - CameraRange.x));
}

float2 ripple(float2 p, float2 direction, float frequency, float speed)
{
    return direction * cos(dot(p, direction) * frequency + Time * speed);
}

float4 PSMain(float4 clip : SV_Position, float3 world : TEXCOORD0) : SV_Target
{
    float2 slope = ripple(world.xz, float2(0.8, 0.6), 23, 2.0) + ripple(world.xz, float2(-0.4, 0.92), 31, 2.6)
                 + ripple(world.xz, float2(0.98, -0.2), 47, 3.1) * 0.6;
    float3 normal = normalize(float3(slope.x * 0.045, 1, slope.y * 0.045));
    float3 toEye = normalize(CameraPosition - world);
    float thickness = viewDistance(SceneDepth.Load(int3(clip.xy, 0)).r) - viewDistance(clip.z);
    float murk = 1 - exp(-max(thickness, 0) / Clarity);
    float shadow = shadowAt(world, float3(0, 1, 0), clip.xy);
    float3 body = lerp(Shallow, Deep, murk) * (LightColor * 0.30 * shadow + SkyColor * 0.8);
    float mirror = 0.03 + 0.97 * pow(1 - saturate(dot(normal, toEye)), 5);
    float3 sky = lerp(float3(1.0, 0.72, 0.50), float3(0.42, 0.62, 0.86), saturate(reflect(-toEye, normal).y)) * 1.2;
    float3 middle = normalize(toEye + LightDirection);
    float glint = pow(saturate(dot(normal, middle)), 700) * 30 * shadow;
    float foam = smoothstep(0.075, 0.03, thickness) * 0.5;
    float3 color = lerp(body, sky, mirror) + LightColor * glint + foam * (LightColor * 0.3 * shadow + SkyColor);
    return float4(color, saturate(lerp(0.45, 1, murk) + mirror + glint + foam));
}
