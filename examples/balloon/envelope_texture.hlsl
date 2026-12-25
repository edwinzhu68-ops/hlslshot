// Paints the fabric of the balloon: colored panels, zigzag bands, seams. u runs around, v from top to bottom.
// SPDX-License-Identifier: MIT
#include "common.hlsl"

void VSMain(float3 position : POSITION, float2 uv : TEXCOORD0, out float4 clip : SV_Position, out float2 at : TEXCOORD0)
{
    clip = float4(position.xy * 2, 0, 1);
    at = uv;
}

static const float GORES = 20;

float4 PSMain(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    float3 cream = float3(0.86, 0.76, 0.56), coral = float3(0.76, 0.12, 0.07), teal = float3(0.02, 0.23, 0.27), gold = float3(0.90, 0.46, 0.06);
    float gore = at.x * GORES;
    float across = frac(gore), index = floor(gore);
    float zigzag = abs(frac(gore * 0.5) * 2 - 1);           // one tooth over two panels
    float v = at.y;

    float3 color = fmod(index, 2) < 1 ? coral : cream;      // striped crown
    float band = v - (0.23 + zigzag * 0.045);
    if (band > 0) color = teal;
    if (band > 0.035) color = gold;
    if (band > 0.065) color = cream;
    if (band > 0.095) color = coral;
    if (band > 0.21) color = cream;
    if (band > 0.24) color = teal;
    float lower = v - (0.60 - zigzag * 0.045);
    if (lower > 0) color = cream;
    if (lower > 0.03) color = gold;
    if (lower > 0.06) color = fmod(index, 2) < 1 ? coral : cream;
    if (v > 0.93) color = teal;

    // A row of upright diamonds on the coral belt.
    float2 diamond = float2(abs(across - 0.5) * 0.115, abs(v - 0.405));
    if (band > 0.095 && band < 0.21 && diamond.x + diamond.y < 0.034) color = cream;
    if (band > 0.095 && band < 0.21 && diamond.x + diamond.y < 0.018) color = teal;

    // A sun on one side and a moon on the other, so the turn is easy to follow. Distances are in world units.
    float2 size = float2(12.0, 6.5);
    float2 sun = float2(frac(at.x + 0.45) - 0.5, at.y - 0.445) * size;      // centered at u = 0.05
    float2 moon = float2(frac(at.x + 0.95) - 0.5, at.y - 0.445) * size;     // centered at u = 0.55
    float2 away = abs(sun.x) < abs(moon.x) ? sun : moon;
    if (length(away) < 1.03) color = cream;
    if (length(away) < 0.92) color = teal;
    float ray = abs(frac(atan2(sun.y, sun.x) / (2 * PI) * 12) - 0.5) * 2;
    if (length(sun) < 0.80 - ray * 0.26) color = gold;
    if (length(sun) < 0.46) color = teal;
    if (length(sun) < 0.42) color = gold;
    if (length(moon) < 0.66 && length(moon - float2(0.27, -0.10)) > 0.52) color = cream;
    float2 star = abs(moon - float2(0.30, -0.12));
    if (sqrt(star.x) + sqrt(star.y) < 0.46) color = gold;

    float seam = min(across, 1 - across);
    color *= lerp(0.55, 1, smoothstep(0.008, 0.03, seam));  // vertical load tapes
    float panel = abs(frac(v * 26 + 0.5) - 0.5);
    color *= lerp(0.86, 1, smoothstep(0.01, 0.05, panel));  // horizontal seams
    color *= 0.97 + 0.05 * random(uint(index) * 64 + uint(v * 26 + 0.5));
    return float4(color, 1);
}
