// Author: ParaEngine F1H2O Water AR Overlay Shader
// Desc: Crisp anti-aliased dashed course lines, scrolling directional chevrons, and glowing water task zone rings.

float4x4 mWorldViewProj : worldviewprojection;
float4   g_overlayParams0 : ConstVector0; // (timeSec, mode[0=dash,1=dash_arrow,2=ring], dashLen, gapLen)
float4   g_overlayParams1 : ConstVector1; // (scrollSpeed, emissiveGain, ringThicknessNorm, pulseSpeed)

struct Interpolants
{
    float4 positionSS   : POSITION;
    float2 tex          : TEXCOORD0; // Spline: x=[0..1] width, y=arcLen(m); Ring: x,y=[-1..1]
    float4 colorDiffuse : COLOR0;    // rgba tint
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

float4 pixelShader(Interpolants i) : COLOR
{
    float t = g_overlayParams0.x;
    float mode = g_overlayParams0.y;
    float dashLen = max(g_overlayParams0.z, 0.25);
    float gapLen = max(g_overlayParams0.w, 0.05);
    float scrollSpeed = g_overlayParams1.x;
    float emissiveGain = max(g_overlayParams1.y, 1.0);
    float ringThickness = clamp(g_overlayParams1.z, 0.02, 0.45);
    float pulseSpeed = g_overlayParams1.w;

    float mask = 0.0;
    float glow = 0.0;

    if (mode > 1.5)
    {
        // Mode 2: Glowing pulsing water zone ring + subtle translucent inner disc
        float r = length(i.tex);
        clip(1.0 - r);

        float outerEdge = 1.0 - smoothstep(0.94, 1.0, r);
        float innerRing = smoothstep(1.0 - ringThickness - 0.06, 1.0 - ringThickness, r) * outerEdge;

        // Animated dashed outer perimeter + pulsing radar wave inside
        float angle = atan2(i.tex.y, i.tex.x);
        float seg = smoothstep(0.15, 0.35, sin(angle * 18.0 + t * 1.2) * 0.5 + 0.5);
        float pulseR = frac(t * max(pulseSpeed, 0.15) * 0.35);
        float pulseRing = exp(-pow((r - pulseR) * 14.0, 2.0)) * (1.0 - pulseR) * 0.45;
        float discFill = 0.14 * (1.0 - r * 0.5);

        mask = saturate(innerRing * (0.72 + 0.28 * seg) + pulseRing + discFill);
        glow = innerRing * 0.85 + pulseRing * 0.5;
    }
    else
    {
        // Mode 0 (dashed) & Mode 1 (dashed + scrolling directional chevron)
        float across = abs(i.tex.x - 0.5) * 2.0; // 0 center .. 1 edge
        float edgeAA = 1.0 - smoothstep(0.68, 1.0, across);

        float period = dashLen + gapLen;
        float s = i.tex.y - t * scrollSpeed;
        float localS = frac(s / period) * period;

        if (mode > 0.5)
        {
            // Directional chevron arrow: forward tip at center, swept back toward edges
            float chevronShift = across * (dashLen * 0.45);
            float chevS = frac((s + chevronShift) / period) * period;
            float inDash = smoothstep(0.0, 0.18, chevS) * (1.0 - smoothstep(dashLen - 0.18, dashLen, chevS));
            mask = inDash * edgeAA;
            glow = inDash * (1.0 - across * 0.65);
        }
        else
        {
            float inDash = smoothstep(0.0, 0.16, localS) * (1.0 - smoothstep(dashLen - 0.16, dashLen, localS));
            mask = inDash * edgeAA;
            glow = inDash * (1.0 - across * 0.5);
        }
    }

    float alpha = saturate(mask * i.colorDiffuse.a);
    clip(alpha - 0.015);

    float3 rgb = i.colorDiffuse.rgb * lerp(1.0, emissiveGain, saturate(glow));
    return float4(rgb, alpha);
}

technique WaterOverlay_vs30_ps30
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
