// Bakes one frame of a rolling fireball by marching rays through a noisy sphere.
// The output is data for shaders/flipbook.hlsl: red = heat, green = light from the main light,
// blue = openness to ambient light, alpha = opacity. SPDX-License-Identifier: MIT
#include "common.hlsl"

void VSMain(float3 position : POSITION, float2 uv : TEXCOORD0, out float4 clip : SV_Position, out float2 at : TEXCOORD0)
{
    clip = float4(position.xy * 2, 0, 1);
    at = float2(uv.x * 2 - 1, 1 - uv.y * 2);
}

// Value noise on a lattice. The three factors are those of Teschner et al., "Optimized Spatial
// Hashing for Collision Detection of Deformable Objects", 2003.
float lattice(int3 p) { return random((uint(p.x) * 73856093u) ^ (uint(p.y) * 19349663u) ^ (uint(p.z) * 83492791u)); }
float noise(float3 p)
{
    int3 i = int3(floor(p));
    float3 f = frac(p);
    f = f * f * f * (f * (f * 6 - 15) + 10);                        // Ken Perlin, "Improving Noise", 2002
    float4 a = float4(lattice(i), lattice(i + int3(0, 1, 0)), lattice(i + int3(0, 0, 1)), lattice(i + int3(0, 1, 1)));
    float4 b = float4(lattice(i + int3(1, 0, 0)), lattice(i + int3(1, 1, 0)), lattice(i + int3(1, 0, 1)), lattice(i + int3(1, 1, 1)));
    float4 x = lerp(a, b, f.x);
    float2 y = lerp(x.xz, x.yw, f.y);
    return lerp(y.x, y.y, f.z);
}

// Turns the lattice between octaves so that its axes do not show (rotation by 50 degrees around 1,2,3).
static const float3x3 TURN = {
     0.66833, -0.56311,  0.48596,
     0.66517,  0.74485, -0.05169,
    -0.33289,  0.35779,  0.87244 };

// Round lumps, like the surface of a cauliflower: the absolute value folds the noise into creases.
float lumps(float3 p, int octaves)
{
    float sum = 0, weight = 0.5;
    p = mul(TURN, p);
    [loop] for (int i = 0; i < octaves; i++) {
        sum += weight * abs(noise(p) * 2 - 1);
        p = mul(TURN, p) * 2.03 + 7.1;
        weight *= 0.5;
    }
    return sum;
}

// Distance-like value: positive inside the cloud.
float cloud(float3 p, int octaves)
{
    float grow = 1 - exp(-6 * Progress);
    float radius = 0.16 + 0.44 * grow + 0.06 * Progress;
    float3 center = float3(0, -0.12 + 0.20 * Progress, 0);
    float3 q = p - center;
    q.y *= 1.0 + 0.25 * saturate(-q.y * 2);                         // flatter below
    float curl = Progress * 1.6;                                    // the hot middle rises, the rim rolls over
    float3 flow = float3(0, -curl * 0.40 + length(q.xz) * curl * 0.35, 0);
    float detail = lumps((q + flow) * (3.4 - 1.1 * grow) + float3(3.7, 1.3, 9.2), octaves);
    float erode = 1.25 * pow(smoothstep(0.30, 1.08, Progress), 1.5);   // eats the thin rim first, then the rest
    return radius - length(q) + (detail - 0.22) * 0.75 * (0.35 + 0.65 * grow) * 1.05 - erode * (1.1 - detail);
}

float4 PSMain(float4 clip : SV_Position, float2 at : TEXCOORD0) : SV_Target
{
    static const int STEPS = 110;
    static const float SIZE = 2.0 / STEPS;
    float thickness = 34 * lerp(1, 0.18, smoothstep(0.35, 1, Progress));
    float cooling = saturate((exp(-3.6 * Progress) - 0.115) / 0.885);     // no heat is left after 60 %
    float clear = 1, heat = 0, lit = 0, open = 0;
    float start = random(uint(clip.x) + uint(clip.y) * 16384 + 77);
    [loop] for (int i = 0; i < STEPS && clear > 0.01; i++) {
        float3 p = float3(at, 1 - (i + start) * SIZE);
        if (dot(p.xy, p.xy) > 1.1) break;
        float depth = cloud(p, 5);
        if (depth <= 0) continue;
        float density = saturate(depth * 9) * thickness;
        float shade = 0;
        [loop] for (int s = 1; s <= 10; s++) shade += saturate(cloud(p + LightDirection * s * 0.055, 3) * 9);
        float above = 0;
        [loop] for (int a = 1; a <= 5; a++) above += saturate(cloud(p + float3(0, 0.7, 0.7) * a * 0.09, 2) * 9);
        // Fire shows in the creases and deep inside, where the surface has not cooled yet.
        float crease = lumps((p + float3(0, -Progress * 0.8, 0)) * 2.7 + 21, 4);
        float hot = saturate(cooling * (1.45 - 3.6 * crease + depth * 1.2) + 0.25 * exp(-20 * Progress));
        float absorbed = clear * (1 - exp(-density * SIZE));
        heat += absorbed * hot;
        lit += absorbed * exp(-shade * 0.42);
        open += absorbed * exp(-above * 0.45);
        clear -= absorbed;
    }
    float fade = smoothstep(1, 0.86, length(at)) * smoothstep(1, 0.60, Progress) * smoothstep(0, 0.02, Progress + 0.012);
    float alpha = (1 - clear) * fade;
    return float4(float3(heat, lit, open) * fade, alpha);
}
