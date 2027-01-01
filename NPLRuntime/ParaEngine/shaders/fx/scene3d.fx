// Runtime shapes. Positions are relative to the same floating origin as the block world.
float4x4 shapesVP;
float4x4 shapesView;
float4 shapesSun;
float4 shapesEye;
float4 shapesLamp;
float4 shapesLampColor;
float4 shapesLamp2;
float4 shapesLampColor2;
float4 shapesLamp3;
float4 shapesLampColor3;
float4 shapesLamp4;
float4 shapesLampColor4;
float4 shapesSky;
float4 shapesGround;

struct ShapeOut {
    float4 pos : POSITION;
    float4 normalDepth : TEXCOORD0;
    float4 color : TEXCOORD1;
    float4 surface : TEXCOORD2;
    float3 world : TEXCOORD3;
    float4 radiance : TEXCOORD4;
    float4 layer : TEXCOORD5;
};
ShapeOut ShapeVS(float3 p : POSITION, float3 n : NORMAL,
    float4 x : TEXCOORD0, float4 y : TEXCOORD1, float4 z : TEXCOORD2,
    float4 tint : TEXCOORD3, float4 surface : BLENDWEIGHT, float4 finish : BLENDINDICES)
{
    ShapeOut o;
    float4 v = float4(p,1);
    float4 wp = float4(dot(x,v),dot(y,v),dot(z,v),1);
    o.pos = mul(wp,shapesVP);
    // Cofactors give the inverse transpose, including nonuniform parent scales.
    float3 nx = cross(y.xyz,z.xyz);
    float3 ny = cross(z.xyz,x.xyz);
    float3 nz = cross(x.xyz,y.xyz);
    float3 normal = normalize(float3(dot(n,nx),dot(n,ny),dot(n,nz)));
    o.normalDepth = float4(dot(x.xyz,nx) < 0 ? -normal : normal, mul(wp,shapesView).z);
    o.world = wp.xyz;
    o.color = tint;
    o.surface = surface;
    o.radiance = float4(finish.xyz, step(.5,finish.w));
    // Decode layer amounts before interpolation, including the +1 presence bit.
    float4 fields = floor(max(0.0,finish.w-1.0)/float4(1,32,1024,32768));
    o.layer = (fields - 32.0*floor(fields/32.0))/31.0;
    return o;
}
float3 Lamp(ShapeOut i)
{
    float3 delta = shapesLamp.xyz - i.world;
    float a = saturate(1.0-length(delta)*shapesLamp.w);
    return shapesLampColor.xyz*a*a*saturate(dot(normalize(delta),i.normalDepth.xyz));
}
#include "surface_lighting.h"
float3 LocalRadiance(ShapeOut i, float3 n, float3 v, float3 base, float4 lightPos, float4 lightColor)
{
    float3 delta = lightPos.xyz-i.world;
    float dist = length(delta);
    float fade = saturate(1.0-dist*lightPos.w);
    if (fade <= 0.0) return 0;
    float3 l = delta/max(dist,0.0001);
    return ShapeLight(n,v,l,base,i.surface.xy,i.layer.xyz) * lightColor.rgb * (fade * fade);
}
// xyz is the combined radiance. w estimates the direct fraction so the
// world shadow map attenuates sun light without extinguishing local lights.
float4 PhysicalRadiance(ShapeOut i)
{
    float3 n = normalize(i.normalDepth.xyz);
    float3 v = normalize(shapesEye.xyz-i.world);
    float3 base = pow(saturate(i.color.rgb),2.2);
    float3 sun;
    float3 ambient = LayeredSurface(n,v,base,i.surface,i.layer.xyz,shapesGround.rgb,shapesSky.rgb,shapesSun,sun);
    float3 light = 0;
    if (shapesLampColor.w>0) light += LocalRadiance(i,n,v,base,shapesLamp,shapesLampColor);
    if (shapesLampColor2.w>0) light += LocalRadiance(i,n,v,base,shapesLamp2,shapesLampColor2);
    if (shapesLampColor3.w>0) light += LocalRadiance(i,n,v,base,shapesLamp3,shapesLampColor3);
    if (shapesLampColor4.w>0) light += LocalRadiance(i,n,v,base,shapesLamp4,shapesLampColor4);
    float3 total = ambient + sun + light + i.radiance.rgb;
    float3 weights = float3(.2126,.7152,.0722);
    return float4(total,dot(weights,sun)/max(.0001,dot(weights,total)));
}
float4 ForwardPS(ShapeOut i) : COLOR0
{
    if (i.radiance.w > .5)
        return float4(pow(PhysicalRadiance(i).rgb,1.0/2.2),i.color.a);
    float3 n = normalize(i.normalDepth.xyz);
    float3 l = shapesSun.xyz;
    float3 h = normalize(l + normalize(shapesEye.xyz-i.world));
    float rough = i.surface.x;
    float metal = i.surface.y;
    float lit = i.surface.z*shapesSun.w;
    float3 base = i.color.rgb;
    float3 diffuse = base * (0.25 + 0.16*n.y + 0.76*saturate(dot(n,l))*lit + i.surface.w*0.5 + Lamp(i));
    float3 spec = lerp(float3(0.22,0.22,0.22),base,metal);
    spec *= pow(saturate(dot(n,h)),lerp(140.0,6.0,rough))*lit*(1.0-rough);
    return float4(diffuse + spec, i.color.a);
}
struct ShapeMRT {
    float4 color : COLOR0;
    float4 depth : COLOR1;
    float4 info : COLOR2;
    float4 normal : COLOR3;
};
ShapeMRT DeferredPS(ShapeOut i)
{
    ShapeMRT o;
    o.depth = float4(i.normalDepth.w,0,0,1);
    if (i.color.a > 2.5)
    {
        // Opaque deferred material. Leave the sky and torch channels intact.
        float id = floor(i.color.a-2.5);
        float page = floor(id/256.0);
        o.color = float4(i.color.rgb,(id-256*page)/255.0);
        o.info = float4(1,i.surface.z,i.surface.w,(251.0+page)/255.0);
        float ssr = floor(i.layer.w*31.0+.5)*8.0 + floor(i.surface.x*7.0+.5);
        o.normal = float4(normalize(i.normalDepth.xyz)*.5+.5,1.0-ssr/255.0);
        return o;
    }
    if (i.color.a < 1.5 && i.radiance.w > .5)
    {
        float4 lighting = PhysicalRadiance(i);
        // RGB stores square-root encoded linear radiance up to 8. The material
        // byte is reserved only for Scene3D. Normal alpha carries five bits
        // of reflection strength and three bits of reflection roughness.
        o.color = float4(sqrt(saturate(lighting.rgb * .125)),1);
        o.info = float4(1,i.surface.z,lighting.w,251.0/255.0);
        float ssr = floor(i.layer.w*31.0+.5)*8.0 + floor(i.surface.x*7.0+.5);
        o.normal = float4(normalize(i.normalDepth.xyz)*.5+.5,1.0-ssr/255.0);
        return o;
    }
    float code = 128.0 + floor(i.surface.y*7.0+0.5)*15.0 + floor(i.surface.x*14.0+0.5);
    o.color = float4(i.color.a > 1.5 ? i.color.rgb : i.color.rgb*(1.0+Lamp(i)),1);
    o.info = float4(1,i.surface.z,i.surface.w,code/255.0);
    o.normal = float4(normalize(i.normalDepth.xyz)*0.5+0.5,1);
    return o;
}
// The shadow pass only consumes position and three affine rows. Avoid
// interpolating the lighting inputs or computing the normal matrix.
struct ShadowOut {
    float4 pos : POSITION;
    float depth : TEXCOORD0;
};
float4 ShadowPS(ShadowOut i) : COLOR0
{
    return float4(i.depth,0,0,1);
}
ShadowOut ShadowVS(float3 p : POSITION,
    float4 x : TEXCOORD0, float4 y : TEXCOORD1, float4 z : TEXCOORD2)
{
    ShadowOut o;
    float4 v = float4(p,1);
    float4 wp = float4(dot(x,v),dot(y,v),dot(z,v),1);
    o.pos = mul(wp,shapesVP);
    o.depth = o.pos.z;
    return o;
}
technique Shapes
{
    pass forward {
        VertexShader = compile vs_3_0 ShapeVS();
        PixelShader = compile ps_3_0 ForwardPS();
    }
    pass deferred {
        VertexShader = compile vs_3_0 ShapeVS();
        PixelShader = compile ps_3_0 DeferredPS();
    }
    pass shadow {
        VertexShader = compile vs_3_0 ShadowVS();
        PixelShader = compile ps_3_0 ShadowPS();
    }
}
