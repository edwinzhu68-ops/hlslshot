// Sparks: every instance is one glowing streak on its own ballistic path. Use with blend=additive,
// cull=none, mesh=quad and count=N. SPDX-License-Identifier: MIT
#include "common.hlsl"

cbuffer Sparks
{
    float Duration = 1.6;           // seconds that Progress covers
    float Speed = 7;
    float Gravity = 7;
    float Drag = 1.6;
    float Width = 0.022;
    float Streak = 0.035;           // seconds of motion a streak shows
    float Intensity = 30;
};

// Position after t seconds with linear air drag, starting at the origin of the draw.
float3 fly(float3 velocity, float t)
{
    float slowed = (1 - exp(-Drag * t)) / Drag;
    float3 p = velocity * slowed;
    p.y -= Gravity * (t - slowed) / Drag;
    return p;
}

void VSMain(float3 position : POSITION, float2 uv : TEXCOORD0, uint id : SV_InstanceID,
            out float4 clip : SV_Position, out float2 at : TEXCOORD0, out float heat : TEXCOORD1)
{
    float turn = random(id * 5) * 2 * PI, lift = lerp(0.05, 1, random(id * 5 + 1));
    float flat2 = sqrt(1 - lift * lift * 0.85);
    float3 velocity = float3(cos(turn) * flat2, lift, sin(turn) * flat2) * Speed * lerp(0.35, 1.25, random(id * 5 + 2));
    float life = lerp(0.35, 1, random(id * 5 + 3)), t = Progress * Duration;
    float3 origin = mul(World, float4(0, 0, 0, 1)).xyz;
    float3 head = origin + fly(velocity, t), tail = origin + fly(velocity, max(t - Streak, 0));
    head.y = max(head.y, 0.02);
    tail.y = max(tail.y, 0.02);
    float3 side = normalize(cross(head - tail + float3(0, 1e-4, 0), CameraPosition - head));
    float3 p = lerp(tail, head, uv.x) + side * position.y * Width;
    float age = t / (Duration * life);
    heat = pow(saturate(1 - age), 1.5);
    clip = mul(ViewProjection, float4(p, 1));
    at = uv;
}

float4 PSMain(float4 clip : SV_Position, float2 at : TEXCOORD0, float heat : TEXCOORD1) : SV_Target
{
    float shape = saturate(1 - abs(at.y * 2 - 1)) * smoothstep(0, 1, at.x);
    float3 color = float3(1, 0.25 + 0.4 * heat, 0.04 + 0.25 * heat * heat);
    return float4(color * heat * shape * Intensity, 0);
}
