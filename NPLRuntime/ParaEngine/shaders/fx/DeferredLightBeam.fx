// Visible part of a deferred spotlight, over the resolved sky, water and solids.
// All distances are in view space. Only the projected light bounds are drawn.
float4 BeamOrigin;    // xyz and range
float4 BeamAxis;      // unit direction and tangent of half the outer angle
float4 BeamColor;     // RGB scaled by intensity and relative inner radius
float4 BeamRay;       // inverse projection scale and offset

texture tex0 : TEXTURE;
sampler beamDepth : register(s0) = sampler_state
{
    Texture = <tex0>;
    MinFilter = Point;
    MagFilter = Point;
    MipFilter = None;
    AddressU = clamp;
    AddressV = clamp;
};

struct BeamVertex
{
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
    float3 ray : TEXCOORD1;
};

BeamVertex BeamVS(float3 pos : POSITION, float2 uv : TEXCOORD0)
{
    BeamVertex o;
    o.pos = float4(pos, 1);
    o.uv = uv;
    o.ray = float3(pos.xy * BeamRay.xy + BeamRay.zw, 1);
    return o;
}

// Clip the eye ray to the cone's two end planes and to the first visible
// surface. Dividing the perpendicular offsets by their local cone radii
// maps the segment to a line in the unit disk. Its closest approach gives
// a soft shaft without ray marching, even when looking along the beam.
float Shaft(float3 ray, float limit, float aperture)
{
    float3 axis = BeamAxis.xyz;
    float s0 = -dot(BeamOrigin.xyz, axis);
    float ds = dot(ray, axis);
    float slope = ds < 0 ? min(ds, -0.00001) : max(ds, 0.00001);
    float ta = -s0 / slope;
    float tb = (BeamOrigin.w - s0) / slope;
    float lo = max(0.0, min(ta, tb));
    float hi = min(limit, max(ta, tb));
    if (hi <= lo) return 0;

    float a = max(0.0, s0 + lo * ds);
    float b = max(0.0, s0 + hi * ds);
    float ra = aperture + a * BeamAxis.w;
    float rb = aperture + b * BeamAxis.w;
    float3 u = (ray * lo - BeamOrigin.xyz - a * axis) / ra;
    float3 v = (ray * hi - BeamOrigin.xyz - b * axis) / rb;
    float3 delta = v - u;
    float f = saturate(-dot(u, delta) / max(dot(delta, delta), 0.000001));
    float radial = length(u + f * delta);
    float s = lerp(a, b, f * ra / lerp(rb, ra, f));
    float edge = 1.0 - smoothstep(BeamColor.w * 0.85, 1.0, radial);
    float side = radial * (aperture + s * BeamAxis.w);
    float fade = saturate(1.0 - length(float2(s, side)) / BeamOrigin.w);
    return edge * (1.0 - 0.38 * radial) * fade * fade * saturate((hi - lo) / aperture);
}

float4 BeamPS(BeamVertex i) : COLOR0
{
    float depth = tex2D(beamDepth, i.uv).r;
    float3 ray = normalize(i.ray);
    float limit = depth > 0.001 ? depth / ray.z : length(BeamOrigin.xyz) + BeamOrigin.w;
    float aperture = clamp(BeamOrigin.w * 0.003, 0.015, 0.22);
    float shaft = Shaft(ray, limit, aperture);

    float along = dot(BeamOrigin.xyz, ray);
    float r = length(BeamOrigin.xyz - along * ray) / aperture;
    float visible = smoothstep(0.0, aperture, along) * smoothstep(-aperture, aperture, limit - along);
    float glow = (1.5 * exp2(-0.75 * r * r) + 0.63 * exp2(-0.32 * r)) * visible;
    return float4(BeamColor.rgb * (glow + 0.48 * shaft), 0.0);
}

technique LightBeam
{
    pass VisibleShaft
    {
        VertexShader = compile vs_3_0 BeamVS();
        PixelShader = compile ps_3_0 BeamPS();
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
