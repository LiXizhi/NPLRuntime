// Visible part of a deferred spotlight, over the resolved sky, water and solids.
// All distances are in view space. Only the projected light bounds are drawn.
float4 BeamUV;        // clip coordinates to G-buffer UV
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
    float4 origin : TEXCOORD2;
    float4 axis : TEXCOORD3;
    float4 color : TEXCOORD4;
    float aperture : TEXCOORD5;
};

BeamVertex BeamVS(float3 pos : POSITION, float4 origin : TEXCOORD0, float4 axis : TEXCOORD1, float4 color : TEXCOORD2)
{
    BeamVertex o;
    o.pos = float4(pos.xy, 0, 1);
    o.uv = pos.xy * BeamUV.xy + BeamUV.zw;
    o.origin = origin;
    o.axis = axis;
    o.color = color;
    o.aperture = pos.z;
    o.ray = float3(pos.xy * BeamRay.xy + BeamRay.zw, 1);
    return o;
}

// Clip the eye ray to the cone's two end planes and to the first visible
// surface. Dividing the perpendicular offsets by their local cone radii
// maps the segment to a line in the unit disk. Its closest approach gives
// a soft shaft without ray marching, even when looking along the beam.
float Shaft(BeamVertex i, float3 ray, float limit, float aperture)
{
    float3 axis = i.axis.xyz;
    float s0 = -dot(i.origin.xyz, axis);
    float ds = dot(ray, axis);
    float slope = ds < 0 ? min(ds, -0.00001) : max(ds, 0.00001);
    float ta = -s0 / slope;
    float tb = (i.origin.w - s0) / slope;
    float lo = max(0.0, min(ta, tb));
    float hi = min(limit, max(ta, tb));
    if (hi <= lo) return 0;

    float a = max(0.0, s0 + lo * ds);
    float b = max(0.0, s0 + hi * ds);
    float ra = aperture + a * i.axis.w;
    float rb = aperture + b * i.axis.w;
    float3 u = (ray * lo - i.origin.xyz - a * axis) / ra;
    float3 v = (ray * hi - i.origin.xyz - b * axis) / rb;
    float3 delta = v - u;
    float f = saturate(-dot(u, delta) / max(dot(delta, delta), 0.000001));
    float radial = length(u + f * delta);
    float s = lerp(a, b, f * ra / lerp(rb, ra, f));
    float edge = 1.0 - smoothstep(i.color.w * 0.85, 1.0, radial);
    float side = radial * (aperture + s * i.axis.w);
    float fade = saturate(1.0 - length(float2(s, side)) / i.origin.w);
    return edge * (1.0 - 0.38 * radial) * fade * fade * saturate((hi - lo) / aperture);
}

float4 BeamPS(BeamVertex i) : COLOR0
{
    float depth = tex2D(beamDepth, i.uv).r;
    float3 ray = normalize(i.ray);
    float limit = depth > 0.001 ? depth / ray.z : length(i.origin.xyz) + max(i.origin.w, i.aperture);
    float aperture = i.aperture;
    float shaft = 0;
    if (i.origin.w > 0.001) shaft = Shaft(i, ray, limit, aperture);

    float along = dot(i.origin.xyz, ray);
    float r = length(i.origin.xyz - along * ray) / aperture;
    float visible = smoothstep(0.0, aperture, along) * smoothstep(-aperture, aperture, limit - along);
    float glow = (1.5 * exp2(-0.75 * r * r) + 0.63 * exp2(-0.32 * r)) * visible;
    return float4(i.color.rgb * (glow + 0.48 * shaft), 0.0);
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
