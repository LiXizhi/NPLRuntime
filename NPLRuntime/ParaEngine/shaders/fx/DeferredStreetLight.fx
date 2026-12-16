// Batwing road illumination and the horizontal optical streak are separate:
// yaw turns the pool on the road, while the streak stays level with the lens.
float4 RoadProjection; // x and y scales, principal point
float4 RoadUV;         // clip coordinates to G-buffer UV
float4x4 matView;

texture tex1 : TEXTURE;
sampler roadDepth : register(s1) = sampler_state
{
    Texture = <tex1>;
    MinFilter = Point;
    MagFilter = Point;
    MipFilter = None;
    AddressU = clamp;
    AddressV = clamp;
};

texture tex2 : TEXTURE;
sampler roadNormal : register(s2) = sampler_state
{
    Texture = <tex2>;
    MinFilter = Point;
    MagFilter = Point;
    MipFilter = None;
    AddressU = clamp;
    AddressV = clamp;
};

struct RoadVarying
{
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
    float3 ray : TEXCOORD1;
    float4 lamp : TEXCOORD2;
    float3 tint : TEXCOORD3;
    float2 axis : TEXCOORD4;
};

RoadVarying RoadVS(float3 p : POSITION, float3 center : NORMAL, float2 rg : TEXCOORD0, float2 byaw : TEXCOORD1)
{
    RoadVarying o;
    o.pos = float4(p.xy, 0, 1);
    o.uv = p.xy * RoadUV.xy + RoadUV.zw;
    o.ray = float3((p.xy - RoadProjection.zw) / RoadProjection.xy, 1);
    o.lamp = float4(center, p.z);
    o.tint = float3(rg, byaw.x);
    o.axis = float2(sin(byaw.y), cos(byaw.y));
    return o;
}

struct RoadOutput
{
    float4 albedo : COLOR0;
    float4 blocks : COLOR1;
};

RoadOutput RoadPS(RoadVarying i)
{
    RoadOutput o;
    o.albedo = float4(0,0,0,0);
    o.blocks = float4(0,0,0,0);
    float z = tex2D(roadDepth, i.uv).r;
    float3 delta = mul((float3x3)matView, i.ray * z - i.lamp.xyz);
    float d2 = dot(delta, delta);
    float r2 = d2 / (i.lamp.w * i.lamp.w);
    if (z <= 0.001 || delta.y >= 0 || r2 >= 1) return o;

    float3 dir = delta * rsqrt(max(d2, 0.00001));
    float along = dot(dir.xz, i.axis);
    float across = dot(dir.xz, float2(i.axis.y, -i.axis.x));
    // Reduce nadir intensity and spread more light along the street. Cut
    // off the wings before the horizon and keep the transverse spill narrow.
    float spread = max(0.0, 1.0 - 3.6 * across * across);
    float wings = (0.36 + 1.95 * along * along) * smoothstep(0.15, 0.52, -dir.y);
    float3 normal = tex2D(roadNormal, i.uv).rgb * 2.0 - 1.0;
    float incident = saturate(dot(normal, -dir));
    float intensity = saturate(incident * spread * wings * (1.0 - smoothstep(0.1, 1.0, r2)));
    float peak = max(i.tint.x, max(i.tint.y, i.tint.z));
    o.albedo = float4(i.tint * (0.38 * intensity), 0);
    o.blocks.b = 0.93 * peak * intensity;
    return o;
}

float4 StreetGlarePS(RoadVarying i) : COLOR0
{
    float2 center = i.lamp.xy / i.lamp.z;
    float2 sourceUV = (center * RoadProjection.xy + RoadProjection.zw) * RoadUV.xy + RoadUV.zw;
    float z = tex2D(roadDepth, sourceUV).r;
    float visible = z > 0.001 ? smoothstep(-0.28, -0.04, z - i.lamp.z) : 1;
    // Size is angular, with a small floor so distant lamps stay legible.
    float2 p = abs(i.ray.xy - center) / i.lamp.w;
    float r = length(p);
    float glow = 1.6 * exp2(-r*r) + 0.58 * exp2(-0.44*r);
    float streak = exp2(-0.115*p.x) * (0.76*exp2(-6.5*p.y) + 0.22*exp2(-1.6*p.y));
    float fade = (1.0 - smoothstep(23.0, 36.0, p.x)) * (1.0 - smoothstep(8.0, 13.0, p.y));
    return float4(i.tint * (glow + streak) * (visible * fade), 0);
}

technique StreetLights
{
    pass Road
    {
        VertexShader = compile vs_3_0 RoadVS();
        PixelShader = compile ps_3_0 RoadPS();
        CullMode = None;
        ZEnable = false;
        ZWriteEnable = false;
        StencilEnable = false;
        AlphaTestEnable = false;
        AlphaBlendEnable = true;
        SrcBlend = One;
        DestBlend = InvSrcColor;
    }
    pass Glare
    {
        VertexShader = compile vs_3_0 RoadVS();
        PixelShader = compile ps_3_0 StreetGlarePS();
        CullMode = None;
        ZEnable = false;
        ZWriteEnable = false;
        StencilEnable = false;
        AlphaTestEnable = false;
        AlphaBlendEnable = true;
        SrcBlend = One;
        DestBlend = One;
    }
}
