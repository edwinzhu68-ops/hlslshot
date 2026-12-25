// Shared by the sample shaders. SPDX-License-Identifier: MIT
//
// hlslshot fills shader parameters by name, so a shader may declare any subset of these, in any
// constant buffer. Values with "= ..." are defaults that a scene can override.
#ifndef HLSLSHOT_COMMON
#define HLSLSHOT_COMMON

static const float PI = 3.14159265;

cbuffer FrameParameters
{
    float4x4 ViewProjection;        // the light's matrix while the shadow map is drawn
    float4x4 LightViewProjection;
    float4 RenderSize;              // pixels of the supersampled image: width, height, 1/width, 1/height
    float3 CameraPosition;
    float Time;                     // seconds since the start of the clip
    float3 LightDirection;          // unit vector toward the main light
    float3 LightColor;
    float2 ShadowInfo;              // shadow map width in pixels, width of the shadow box in world units
    float2 CameraRange;             // near and far plane
    float3 SkyColor = float3(0.30, 0.38, 0.50);     // ambient light from above
    float3 GroundColor = float3(0.16, 0.13, 0.11);  // ambient light from below
    float3 LampPosition = 0;        // one small extra light with inverse-square falloff
    float3 LampColor = 0;
    float LampRadius = 0.5;
    float ShadowSoftness = 0.03;    // width of the light, relative to its distance
    float LeastOpenness = 0.3;      // ambient light that still reaches the deepest corner, 0 to 1
};

cbuffer DrawParameters
{
    float4x4 World;
    float4x4 NormalMatrix;
    float Progress;                 // 0 to 1 over the time this draw is visible
};

Texture2D ShadowMap;
SamplerComparisonState ShadowCompare;

// Knuth's multiplicative hash followed by a Marsaglia xorshift ("Xorshift RNGs", 2003), 0 to 1.
float random(uint seed)
{
    uint x = (seed + 1) * 2654435761u;
    [unroll] for (int i = 0; i < 2; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; }
    return (x >> 8) / 16777216.0;
}

// Point i of n on a disc, spread by the golden angle (H. Vogel, "A better way to construct the
// sunflower head", 1979).
float2 discPoint(uint i, uint n, float turn)
{
    float angle = i * 2.39996323 + turn;
    return sqrt((i + 0.5) / n) * float2(cos(angle), sin(angle));
}

// Percentage-closer soft shadows (R. Fernando, 2005): the farther the blocker, the wider the filter.
// 1 = fully lit.
float shadowAt(float3 position, float3 normal, float2 pixel)
{
    float texelWorld = ShadowInfo.y / ShadowInfo.x;
    position += normal * texelWorld * 1.5;              // step off the surface to avoid self-shadowing
    float3 p = mul(LightViewProjection, float4(position, 1)).xyz;
    float2 uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (any(uv < 0) || any(uv > 1) || p.z > 1) return 1;
    float turn = random(uint(pixel.x) + uint(pixel.y) * 16384) * 2 * PI;
    float boxDepth = 2 * ShadowInfo.y;                  // world distance covered by the depth range
    float search = max(ShadowSoftness * 2 / ShadowInfo.y, 2 / ShadowInfo.x);
    float blockers = 0, sum = 0;
    uint i;
    [loop] for (i = 0; i < 24; i++) {
        float2 at = uv + discPoint(i, 24, turn) * search;
        if (any(at < 0) || any(at >= 1)) continue;
        float depth = ShadowMap.Load(int3(at * ShadowInfo.x, 0)).r;
        if (depth < p.z - 0.0002) { blockers++; sum += depth; }
    }
    if (blockers == 0) return 1;
    float gap = (p.z - sum / blockers) * boxDepth;
    float radius = clamp(gap * ShadowSoftness / ShadowInfo.y, 1.2 / ShadowInfo.x, search);
    float lit = 0;
    [loop] for (i = 0; i < 40; i++)
        lit += ShadowMap.SampleCmpLevelZero(ShadowCompare, uv + discPoint(i, 40, turn) * radius, p.z - 0.0002);
    return lit / 40;
}

// Lambert diffuse plus normalized Blinn-Phong highlight (Akenine-Moller et al., "Real-Time Rendering",
// 3rd edition, section 7.6) with Schlick's Fresnel approximation (1994).
float3 lit(float3 albedo, float3 specular, float gloss, float3 normal, float3 toEye, float3 toLight)
{
    float facing = saturate(dot(normal, toLight));
    float3 middle = normalize(toLight + toEye + normal * 1e-4);     // the last term avoids a zero vector
    float power = exp2(1 + gloss * 9);
    float3 fresnel = specular + (1 - specular) * pow(1 - saturate(dot(toLight, middle)), 5);
    float3 highlight = fresnel * (power + 8) / (8 * PI) * pow(saturate(dot(normal, middle)), power);
    return (albedo / PI + highlight) * facing;
}

// Everything a surface needs: main light with shadow, the lamp, and two-color ambient light.
float3 shade(float3 albedo, float specular, float gloss, float openness, float3 position, float3 normal, float2 pixel)
{
    openness = lerp(LeastOpenness, 1, openness);
    float3 toEye = normalize(CameraPosition - position);
    float3 color = lit(albedo, specular, gloss, normal, toEye, LightDirection) * LightColor * PI
                 * shadowAt(position, normal, pixel);
    float3 toLamp = LampPosition - position;
    float distance2 = dot(toLamp, toLamp);
    color += lit(albedo, specular, gloss, normal, toEye, toLamp / sqrt(max(distance2, 1e-6))) * LampColor * PI
           / max(distance2 + LampRadius * LampRadius, 1e-4) * lerp(0.4, 1, openness);
    float3 ambient = lerp(GroundColor, SkyColor, normal.y * 0.5 + 0.5) * openness;
    float edge = pow(1 - saturate(dot(normal, toEye)), 5);
    return color + ambient * (albedo + (specular + (1 - specular) * edge) * gloss * 0.5);
}

#endif
