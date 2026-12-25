// The built-in post-processing shader, compiled at start-up.
// SPDX-License-Identifier: MIT
#pragma once

static const char* const POST_SHADER = R"hlsl(
cbuffer Post
{
    float2 SourceTexel;
    float Exposure, Bloom, Threshold, Saturation, Vignette, Tonemap;
    uint Supersample, Transparent;
};
Texture2D Source : register(t0);
Texture2D BloomImage : register(t1);
SamplerState Smooth : register(s0);     // bilinear, clamped

// One triangle that covers the picture.
void FullScreen(uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0);
    position = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1);
}

// Average of the supersamples. max() also turns NaN into 0, so one bad pixel cannot spread through the bloom.
float4 Resolve(float4 position : SV_Position) : SV_Target
{
    float4 sum = 0;
    int2 corner = int2(position.xy) * Supersample;
    for (uint y = 0; y < Supersample; y++)
        for (uint x = 0; x < Supersample; x++)
            sum += min(max(Source.Load(int3(corner + int2(x, y), 0)), 0), float4(1000, 1000, 1000, 1));
    return sum / (Supersample * Supersample);
}

// Bloom: keep what is brighter than the threshold, shrink it step by step, then blur it back up and
// add the sizes together. The idea of a progressive down/up chain is described in J. Jimenez,
// "Next Generation Post Processing in Call of Duty: Advanced Warfare", SIGGRAPH 2014.
float4 BloomDown(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float3 sum = 0;
    [unroll] for (int i = 0; i < 4; i++) {
        float2 offset = float2(i & 1 ? 1 : -1, i & 2 ? 1 : -1);
        sum += Source.SampleLevel(Smooth, uv + offset * SourceTexel, 0).rgb;
    }
    return float4(max(sum / 4 - Threshold, 0), 1);      // Threshold is 0 after the first step
}

float4 BloomUp(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float3 sum = 0;
    [unroll] for (int y = -1; y <= 1; y++)
        [unroll] for (int x = -1; x <= 1; x++)
            sum += Source.SampleLevel(Smooth, uv + float2(x, y) * SourceTexel, 0).rgb * ((2 - abs(x)) * (2 - abs(y)));
    return float4(sum / 16, 1);
}

// Fitted ACES curve by Stephen Hill (@self_shadow), from BakingLab by MJP and David Neubelt:
// https://github.com/TheRealMJP/BakingLab/blob/master/BakingLab/ACES.hlsl
// MIT License, Copyright (c) 2016 MJP. Full text in THIRD_PARTY_NOTICES.md.
float3 AcesFit(float3 color)
{
    static const float3x3 toAces = {
        0.59719, 0.35458, 0.04823,
        0.07600, 0.90834, 0.01566,
        0.02840, 0.13383, 0.83777 };
    static const float3x3 fromAces = {
         1.60475, -0.53108, -0.07367,
        -0.10208,  1.10813, -0.00605,
        -0.00327, -0.07276,  1.07602 };
    float3 v = mul(toAces, color);
    v = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);
    return saturate(mul(fromAces, v));
}

// IEC 61966-2-1 (sRGB) transfer function.
float3 EncodeSrgb(float3 c)
{
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 1e-6), 1 / 2.4) - 0.055;
}

// Knuth's multiplicative hash followed by a Marsaglia xorshift ("Xorshift RNGs", 2003), 0 to 1.
float Noise(uint2 pixel)
{
    uint x = (pixel.x + pixel.y * 16384 + 1) * 2654435761u;
    [unroll] for (int i = 0; i < 2; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; }
    return (x >> 8) / 16777216.0;
}

float4 Finish(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 picture = Source.Load(int3(position.xy, 0));
    float3 color = picture.rgb;
    if (Transparent) color = picture.a > 0 ? color / picture.a : 0;     // PNG stores straight alpha
    else if (Bloom > 0) color += BloomImage.SampleLevel(Smooth, uv, 0).rgb * Bloom;
    color *= Exposure;
    float2 fromCenter = uv - 0.5;
    color *= saturate(1 - Vignette * dot(fromCenter, fromCenter));
    color = Tonemap > 0 ? AcesFit(color) : saturate(color);
    float gray = dot(color, float3(0.2126, 0.7152, 0.0722));            // Rec. 709 luminance
    color = EncodeSrgb(saturate(lerp(gray, color, Saturation)));
    if (!Transparent) {                                                 // half a step of noise hides banding
        color += (Noise(uint2(position.xy)) - 0.5) / 255;
    }
    return float4(color, Transparent ? picture.a : 1);
}
)hlsl";
