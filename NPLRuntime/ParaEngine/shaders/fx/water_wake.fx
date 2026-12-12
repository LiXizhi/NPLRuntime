// Author: ParaEngine F1H2O Water Wake Shader
// Desc: Procedural Kelvin V-wake crest & dissolving frothy foam trail for high-speed watercraft.

float4x4 mWorldViewProj : worldviewprojection;
float4   g_wakeParams   : ConstVector0; // (timeSec, foamScale, dissolveStrength, sunBoost)
float3   colorAmbient   : ambientlight;
float4   sun_color      : suncolor;

struct Interpolants
{
    float4 positionSS   : POSITION;
    float4 tex          : TEXCOORD0; // across, arc length, normalized age, metres aft of this strip's tip
    float4 colorDiffuse : COLOR0;    // rgb: foam tint, a: speed-dependent opacity at emission
};

Interpolants vertexShader(
    float4 Pos   : POSITION,
    float2 Tex   : TEXCOORD0,
    float4 Color : COLOR0)
{
    Interpolants o = (Interpolants)0;
    o.positionSS = mul(Pos, mWorldViewProj);
    float packedU = abs(Tex.x);
    o.tex = float4(sign(Tex.x), Tex.y, frac(packedU) * 2.0, (floor(packedU) - 1.0) / 64.0);
    o.colorDiffuse = Color;
    return o;
}

float hash21(float2 p)
{
    p = frac(p * (float2(211.0, 233.0) / 2048.0));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float valueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Keep the thin walls between bubbles visible at a distance. As the
// contours get smaller than a pixel, blend to their mean coverage.
float foamFilament(float field, float width)
{
    float footprint = fwidth(field);
    float aa = 0.018 + min(0.16, 0.5 * footprint);
    float wall = 1.0 - smoothstep(width - aa, width + aa, abs(field - 0.5));
    return lerp(wall, width * 2.8, smoothstep(0.20, 0.65, footprint));
}

float4 pixelShader(Interpolants i) : COLOR
{
    float t = g_wakeParams.x;
    float foamScale = max(g_wakeParams.y, 0.25);
    float age = saturate(i.tex.z);
    float across = i.tex.x;
    float edgeDist = abs(across);

    // Sample along the recorded path, so bubbles remain in the bend
    // after the boat turns. Shear the fine foam around the larger eddies.
    float2 uv = float2(across * (2.6 + age * 6.0), i.tex.y * 0.76 + t * 0.20) * foamScale;
    float eddy = valueNoise(uv);
    float swirl = valueNoise(uv * 2.15 + float2(13.7, 0.22 * t));
    float2 warp = float2(eddy, swirl) - 0.5;
    float2 flow = uv * float2(4.2, 3.35) + warp * 1.72;
    float nMain = valueNoise(flow);
    float2 fine = flow * 2.20 + float2(7.1, t * 0.51) + 1.45 * warp.yx + 1.18 * nMain;
    float nFine = valueNoise(fine);
    float fleck = valueNoise(fine * 3.9 + float2(3.2, 0.37 * t));
    float lace = foamFilament(lerp(nMain, nFine, 0.30), 0.074 - 0.041 * age);
    float fizzWidth = 0.092 - 0.042 * age;
    float fizz = foamFilament(lerp(nFine, fleck, 0.32), fizzWidth);
    // Filter only after evaluating both contours to avoid nested derivatives.
    float2 footprint = fwidth(fine);
    float pixelSpan = max(footprint.x, footprint.y);
    fleck = lerp(fleck, 0.5, smoothstep(0.19, 0.65, pixelSpan));
    fizz = lerp(fizz, fizzWidth * 2.8, smoothstep(0.55, 1.5, pixelSpan));

    // Dense prop wash and twin crests at the stern. As entrained air
    // escapes, the solid white core opens into streaks and scattered cells.
    float young = 1.0 - smoothstep(0.015, 0.29, age);
    float jitter = (eddy - 0.5) * (0.12 + 0.44 * age) + (swirl - 0.5) * 0.135;
    float ridgeDist = (edgeDist - 0.62 + jitter) * (6.0 + 2.0 * young);
    float washDist = (across + jitter) * (2.75 + 2.1 * age);
    float ridge = exp2(-ridgeDist * ridgeDist);
    float centerWash = exp2(-washDist * washDist);
    float profile = ridge + 0.83 * centerWash;
    float patch = 0.36 * eddy + 0.27 * swirl + 0.21 * nMain + 0.16 * nFine;
    float threshold = 0.43 + age * 0.13 * g_wakeParams.z - 0.17 * profile;
    float bubbles = smoothstep(threshold - 0.05, threshold + 0.12, patch);
    float foam = profile * (0.31 * young + 0.16 * bubbles)
               + bubbles * (0.11 * young + 0.12 + 0.36 * lace + 0.51 * fizz + 0.57 * (fleck - 0.5));
    float rim = clamp(0.87 - jitter - 0.22 * (nMain - 0.5), 0.65, 1.0);
    float outerMask = 1.0 - smoothstep(rim - 0.30, rim, edgeDist);
    float lifeFade = 1.0 - smoothstep(0.30, 1.0, age);

    // Let the twin sponsons displace water first. The prop wash blooms
    // farther aft, leaving translucent, broken water between the hulls.
    // Shape the gradient in metres so speed and frame rate do not move it.
    float wing = smoothstep(0.18, 0.68, edgeDist);
    float breakup = 1.0 + 0.54 * (nMain - 0.5) + 0.64 * (nFine - 0.5);
    float contact = smoothstep(lerp(0.34, 0.04, wing), lerp(2.35, 1.55, wing), i.tex.w * breakup);
    float startFade = smoothstep(0.0, 1.15, i.tex.y * breakup);
    float alpha = saturate(foam * outerMask * lifeFade * i.colorDiffuse.a * 0.84) * contact * startFade;
    clip(alpha - 0.015);

    // Bright sunlit white foam with subtle turquoise shadow in thinner regions
    float3 litBase = saturate(colorAmbient.rgb * 0.45 + sun_color.rgb * 0.75 + float3(0.32, 0.36, 0.40));
    float3 thinTint = float3(0.76, 0.94, 0.97);
    float3 foamRGB = lerp(thinTint, float3(1.0, 1.0, 1.0), saturate(0.55 * lace + 0.35 * fizz + 0.4 * young * profile)) * litBase * i.colorDiffuse.rgb;

    return float4(foamRGB, alpha);
}

technique WaterWake_vs30_ps30
{
    pass P0
    {
        VertexShader = compile vs_3_0 vertexShader();
        PixelShader  = compile ps_3_0 pixelShader();
        CullMode = None;
        ZEnable = true;
        ZWriteEnable = false;
        AlphaBlendEnable = true;
        SrcBlend = SrcAlpha;
        DestBlend = InvSrcAlpha;
        AlphaTestEnable = false;
        FogEnable = false;
    }
}
