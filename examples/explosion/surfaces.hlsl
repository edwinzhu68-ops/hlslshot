// Paints the two tiling surfaces of the scene, PSCrate and PSConcrete, and the mask of the scorch mark, PSScorch. SPDX-License-Identifier: MIT
#include "common.hlsl"

void VSMain(float3 position : POSITION, float2 uv : TEXCOORD0, out float4 clip : SV_Position, out float2 at : TEXCOORD0)
{
    clip = float4(position.xy * 2, 0, 1);
    at = uv;
}

float cell(int2 p, int wrap) { uint2 q = uint2(p + wrap * 16) % uint(wrap); return random(q.x + q.y * 4096); }
float noise(float2 p, int wrap)     // value noise that repeats every `wrap` cells
{
    int2 i = int2(floor(p));
    float2 f = smoothstep(0, 1, frac(p));
    return lerp(lerp(cell(i, wrap), cell(i + int2(1, 0), wrap), f.x), lerp(cell(i + int2(0, 1), wrap), cell(i + int2(1, 1), wrap), f.x), f.y);
}

float3 plank(float2 p, float seed)  // p.x along the grain, p.y across from 0 to 1
{
    float bend = noise(float2(p.x * 3, seed * 17), 64) * 0.5;
    float grain = noise(float2(p.x * 5 + seed * 31, (p.y + bend) * 14), 64) * 0.6 + noise(float2(p.x * 12 + seed * 7, (p.y + bend) * 40), 64) * 0.4;
    float3 color = lerp(float3(0.30, 0.155, 0.06), float3(0.62, 0.37, 0.17), grain) * (0.8 + 0.4 * random(uint(seed * 91)));
    float edge = min(p.y, 1 - p.y);
    return color * lerp(0.22, 1, smoothstep(0, 0.07, edge));
}

float4 PSCrate(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    float3 color = plank(float2(at.x, frac(at.y * 6)), floor(at.y * 6) + 1) * 0.75;
    float border = 0.13;
    float across = (at.x - at.y) / 0.17 + 0.5;                      // diagonal brace
    if (across > 0 && across < 1) color = plank(float2(at.x + at.y, across), 9);
    else if (across > -0.25 && across < 1.25) color *= 0.55;        // its shadow
    float2 edge = min(at, 1 - at);
    if (min(edge.x, edge.y) < border + 0.02) color *= 0.5;
    if (edge.y < border) color = plank(float2(at.x, edge.y / border), at.y < 0.5 ? 11 : 12);
    if (edge.x < border) color = plank(float2(at.y, edge.x / border), at.x < 0.5 ? 13 : 14);
    float2 nail = abs(edge - border * 0.5);
    if (length(nail) < 0.014) color = float3(0.12, 0.12, 0.13);
    return float4(color, 1);
}

float4 PSConcrete(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    float stain = noise(at * 6, 6) * 0.5 + noise(at * 13, 13) * 0.3 + noise(at * 29, 29) * 0.2;
    float grit = noise(at * 260, 260);
    float3 color = lerp(float3(0.20, 0.20, 0.205), float3(0.36, 0.35, 0.33), stain) * (0.86 + 0.28 * grit);
    float2 tile = abs(frac(at * 4) - 0.5);                          // 4 x 4 slabs with joints
    float joint = 0.5 - max(tile.x, tile.y);
    color *= lerp(0.30, 1, smoothstep(0.006, 0.018, joint)) * (0.90 + 0.2 * cell(int2(at * 4), 64));
    return float4(color, 1);
}

// White = burnt. Soot is thrown outward, so the rim is broken into tongues and the soot thins out into specks.
float4 PSScorch(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    float2 p = at * 2 - 1;
    float radius = length(p), turn = atan2(p.y, p.x) / (2 * PI) + 0.5;
    float tongues = noise(float2(turn * 11, 0.5), 11) * 0.5 + noise(float2(turn * 37, 3.5), 37) * 0.32 + noise(float2(turn * 90, 7.5), 90) * 0.18;
    float blotch = noise(at * 7, 7) * 0.5 + noise(at * 17, 17) * 0.3 + noise(at * 43, 43) * 0.2;
    float rim = 0.34 + 0.50 * tongues + 0.22 * (blotch - 0.5);
    float soot = smoothstep(rim + 0.10, rim - 0.16, radius) * lerp(0.62, 1, smoothstep(0.30, 0.62, blotch));
    float specks = smoothstep(0.70, 0.80, noise(at * 74, 74)) * smoothstep(0.95, 0.45, radius) * 0.55;
    return float4((max(soot, specks) * smoothstep(1, 0.9, radius)).xxx, 1);
}
