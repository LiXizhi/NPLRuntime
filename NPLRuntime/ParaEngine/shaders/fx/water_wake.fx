// Author: ParaEngine F1H2O Water Wake Shader
// Desc: Procedural Kelvin V-wake crest & dissolving frothy foam trail for high-speed watercraft.

float4x4 mWorldViewProj : worldviewprojection;
float4   g_wakeParams   : ConstVector0; // (timeSec, foamScale, dissolveStrength, sunBoost)
float3   colorAmbient   : ambientlight;
float4   sun_color      : suncolor;

struct Interpolants
{
    float4 positionSS   : POSITION;
    float2 tex          : TEXCOORD0; // x: across wake [0..1], y: arc length (meters)
    float4 colorDiffuse : COLOR0;    // rgb: foam tint, a: combined speed & life fade [0..1]
};

Interpolants vertexShader(
    float4 Pos   : POSITION,
    float2 Tex   : TEXCOORD0,
    float4 Color : COLOR0)
{
    Interpolants o = (Interpolants)0;
    o.positionSS = mul(Pos, mWorldViewProj);
    o.tex = Tex;
    o.colorDiffuse = Color;
    return o;
}

float hash21(float2 p)
{
    p = frac(p * float2(123.34, 456.21));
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

float foamFbm(float2 p)
{
    float v = 0.0;
    v += 0.55 * valueNoise(p);
    v += 0.30 * valueNoise(p * 2.13 + float2(13.7, 7.3));
    v += 0.15 * valueNoise(p * 4.31 + float2(5.1, 19.4));
    return v;
}

float4 pixelShader(Interpolants i) : COLOR
{
    float t = g_wakeParams.x;
    float foamScale = max(g_wakeParams.y, 0.25);
    float dissolveStrength = g_wakeParams.z;
    float lifeFade = saturate(i.colorDiffuse.a);

    // Symmetric coordinate across wake: 0 at centerline, 1 at outer edge
    float edgeDist = abs(i.tex.x - 0.5) * 2.0;

    // Soft envelope fading out at outer wings
    float outerMask = 1.0 - smoothstep(0.72, 1.0, edgeDist);

    // Dual Kelvin V-crest ridges near edges + turbulent center prop wash
    float ridgeMask = exp(-pow((edgeDist - 0.72) * 5.2, 2.0)) * 1.15;
    float centerWash = exp(-pow(edgeDist * 2.3, 2.0)) * 0.88;
    float baseProfile = saturate(max(ridgeMask, centerWash) + 0.28 * outerMask);

    // Animated frothy cellular/FBM foam stretched slightly along arc length
    float2 uvMain = float2(i.tex.x * 5.5 * foamScale, i.tex.y * 0.55 * foamScale - t * 0.65);
    float2 uvFine = float2(i.tex.x * 11.0 * foamScale + 3.1, i.tex.y * 1.15 * foamScale - t * 1.15);
    float nMain = foamFbm(uvMain);
    float nFine = valueNoise(uvFine);
    float foamPattern = saturate(nMain * 0.68 + nFine * 0.42);

    // Lacy noise-driven dissolve as wake ages (lifeFade drops from 1 -> 0)
    float age = 1.0 - lifeFade;
    float threshold = age * (0.65 + 0.35 * dissolveStrength);
    float lacy = smoothstep(threshold, threshold + 0.34, foamPattern * baseProfile + ridgeMask * 0.22);

    // Boost bright white frothy core right behind stern
    float sternCore = smoothstep(0.55, 0.98, lifeFade) * centerWash * 0.55;
    float alpha = saturate((lacy * baseProfile + sternCore) * outerMask * lifeFade * 1.15);
    clip(alpha - 0.015);

    // Bright sunlit white foam with subtle turquoise shadow in thinner regions
    float3 litBase = saturate(colorAmbient.rgb * 0.45 + sun_color.rgb * 0.75 + float3(0.32, 0.36, 0.40));
    float3 thinTint = float3(0.76, 0.94, 0.97);
    float3 foamRGB = lerp(thinTint, float3(1.0, 1.0, 1.0), saturate(lacy * 0.8 + sternCore)) * litBase * i.colorDiffuse.rgb;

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
