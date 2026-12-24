// Opaque distant terrain stores positive view-space Z. Zero is an uncovered texel.
float4x4 farWVP;
float4x4 farWV;
float4 heightParams; // local scale, absolute y offset, eye altitude, fog base
float4 terrainSun;   // world direction to sun, daylight
float4 sunColor;     // sun diffuse RGB, normalized moonlight strength
float4 skyAmbient;  // sky colour, blocks per world unit
float4 terrainFog;   // horizon color, inverse visibility distance
float4 nearCoverage; // ready 4x4 columns, unused, bias towards owner of boundary walls
float4 projectionZ;  // coefficients of the active near projection, mapped to window depth
float4 waterViewUp;  // world up in view space, reflection enabled
float4 waterProjection; // view slope to full-screen UV, scale and offset
float4 sampleParams; // pixel dimensions of the layer, diagnostic mode, near depth available
float4 handoff;      // near radius, overlap width, surface tolerance, projection-independent world scale
texture colorMap;
texture farMap;
texture nearMap;
sampler farColorSampler : register(s0) = sampler_state {Texture=<colorMap>;MinFilter=Point;MagFilter=Point;MipFilter=None;};
sampler farDepthSampler : register(s1) = sampler_state {Texture=<farMap>;MinFilter=Point;MagFilter=Point;MipFilter=None;};
sampler nearDepthSampler : register(s2) = sampler_state {Texture=<nearMap>;MinFilter=Point;MagFilter=Point;MipFilter=None;};

struct TerrainVertex { float4 pos:POSITION; float4 color:COLOR0; float3 viewPos:TEXCOORD0; float3 localPos:TEXCOORD1; float3 clipXYW:TEXCOORD2; };
TerrainVertex terrainVS(float4 pos:POSITION, float4 color:COLOR0) {
    TerrainVertex o;
    o.pos=mul(pos,farWVP); o.clipXYW=o.pos.xyw; o.viewPos=mul(pos,farWV).xyz;
    o.localPos=pos.xyz*heightParams.x; o.localPos.y+=heightParams.y;
    o.color=color;
    return o;
}
// Map colours and atlas albedo arrive in display space. Convert the light
// multiplier too, so the composite's later gamma decode applies light once.
float3 distantLight(float3 normal, float dist) {
    float hemi=saturate(normal.y*0.5+0.5);
    float3 ambient=lerp(float3(0.09,0.08,0.07),max(skyAmbient.rgb,0.13),hemi);
    float direct=saturate(dot(normal,terrainSun.xyz));
    // At distance the sunlit tops of individual steps become subpixel strips.
    // Blend toward diffuse skylight, preserving orientation and emissive colour.
    float soften=smoothstep(72.0,420.0,dist*skyAmbient.w);
    float3 indirect=ambient+terrainSun.w*float3(0.10,0.14,0.20)*soften;
    float3 light=indirect+sunColor.rgb*(terrainSun.w*direct*(1.0-0.55*soften));
    // Tint the reflected light only. Lights and luminous impostors keep their own emission.
    light*=lerp(float3(1,1,1),float3(0.018,0.04,0.09),sunColor.w);
    return sqrt(saturate(light));
}
float4 terrainSurface(TerrainVertex i, uniform bool layered) {
    float3 normal=cross(ddx(i.localPos),ddy(i.localPos));
    normal*=rsqrt(max(dot(normal,normal),1.e-10));
    // The geometry supplies only camera-facing faces, orient the derivatives toward the camera.
    float3 viewNormal=cross(ddx(i.viewPos),ddy(i.viewPos));
    normal*=dot(viewNormal,-i.viewPos)>=0 ? 1 : -1;
    float daylight=terrainSun.w*(1.0-sunColor.w);
    float dist=length(i.viewPos);
    float material=layered ? floor(i.color.a*255.0+0.5) : 0.0;
    float emission=layered ? fmod(material,16.0)/15.0 : i.color.a;
    float3 albedo=i.color.rgb;
    if (material >= 32.0 && emission == 0.0) {
        // A solid distant canopy lacks the gaps and secondary colours in leaf textures.
        // Reduce excess green chroma without brightening other alpha-tested blocks.
        float leaves=saturate((albedo.g-max(albedo.r,albedo.b))*5.0);
        float luma=dot(albedo,float3(0.299,0.587,0.114));
        albedo=lerp(albedo,luma.xxx,leaves*(0.18+0.20*smoothstep(32,128,dist*skyAmbient.w)));
    }
    float3 surface=albedo*distantLight(normal,dist) + float3(1,0.75,0.43)*emission*(1-0.7*daylight);
    float reflection=0;
    if (material >= 16.0 && material < 32.0) {
        // Retain the sky as a fallback where the reflection leaves the screen.
        float facing=saturate(abs(dot(viewNormal,i.viewPos))*rsqrt(max(dot(viewNormal,viewNormal)*dist*dist,1.e-10)));
        float3 sky=terrainFog.rgb*float3(0.75,0.78,0.85);
        float3 water=lerp(surface, float3(0.12,0.34,0.44)*(0.25+0.75*daylight), 0.72);
        surface=lerp(water,sky,lerp(0.24,0.72,1.0-facing));
        reflection=step(0.8,normal.y)*lerp(0.12,0.57,(1-facing)*(1-facing));
    }
    float x=clamp((i.localPos.y-heightParams.z)*0.004,-12.0,12.0);
    float integral=abs(x)<0.001 ? 1.0-0.5*x : (1.0-exp(-x))/x;
    float density=exp(clamp((heightParams.w-heightParams.z)*0.004,-8.0,8.0));
    float tau=dist*terrainFog.w*(0.24+0.42*density*integral);
    float visibility=exp(-min(tau,12.0));
    // This intermediate layer is opaque. Resolve consumes the spare alpha and restores it to one.
    return float4(lerp(terrainFog.rgb,surface,visibility),1.0-reflection*visibility);
}
float4 terrainPS(TerrainVertex i):COLOR0 { return terrainSurface(i,false); }
struct TerrainOutput {float4 color:COLOR0;float4 depth:COLOR1;};
TerrainOutput layerPS(TerrainVertex i) {
    TerrainOutput o;
    o.color=terrainSurface(i,true);
    // Clip only the covered part of the coarse mesh, before it can populate either render target.
    // Transparent near water gets its reflection after the opaque resolve. Prefer it until the last 1.5 blocks.
    bool water=i.color.a>=15.5/255.0 && i.color.a<31.5/255.0;
    float width=water ? min(handoff.y,handoff.z) : handoff.y;
    if (nearCoverage.x > 0 && i.viewPos.z < handoff.x-width) {
        if (nearCoverage.x == 65535.0) discard;
        float2 cell=clamp(floor((i.localPos.xz*skyAmbient.w+nearCoverage.zw)/16.0),0,3);
        float bit=cell.x+4*cell.y;
        if (fmod(floor((nearCoverage.x+0.5)*exp2(-bit)),2) > 0.5) discard;
    }
    o.depth=float4(i.viewPos.z,0,0,1);
    return o;
}
struct Screen { float4 pos:POSITION;float2 uv:TEXCOORD0; };
Screen screenVS(float4 p:POSITION,float2 uv:TEXCOORD0) {Screen o;o.pos=p;o.uv=uv;return o;}
#include "distant_depth.h"
float4 overlapPS(TerrainVertex i):COLOR0 {
    float z=i.viewPos.z;
    if (z<handoff.x-handoff.y || z>handoff.x) discard;
    float2 pixel=(float2(i.clipXYW.x,-i.clipXYW.y)/i.clipXYW.z*0.5+0.5)*sampleParams.xy;
    if (bayer4(pixel)<saturate((handoff.x-z)/handoff.y)) discard;
    return terrainPS(i);
}
#ifndef PARA_FL_9_3
float3 reflectedWater(float2 uv, float z, float4 surface) {
    float3 viewRay=float3((uv-waterProjection.zw)/waterProjection.xy,1);
    float3 reflected=reflect(viewRay,waterViewUp.xyz);
    if (reflected.z<=0.05 || dot(viewRay,waterViewUp.xyz)>=0) return surface.rgb;
    // A point on the reflected ray projects to uv + delta * (1 - z / hitZ).
    float2 delta=(reflected.xy/reflected.z-viewRay.xy)*waterProjection.xy;
    float2 bounds=lerp(uv,1-uv,step(0,delta))/max(abs(delta),1.e-5);
    float stride=min(0.95,min(bounds.x,bounds.y))/6.0;
    float pixels=length(delta*sampleParams.xy);
    if (pixels*stride<0.5) return surface.rgb;
    float hit=0;
    [unroll] for (int k=1; k<=6; ++k) {
        float t=stride*k;
        float sampleZ=tex2Dlod(farDepthSampler,float4(uv+delta*t,0,0)).r;
        float f=1.0-z/max(sampleZ,1.e-4);
        if (hit==0 && f>0 && f<=t && f>=t-stride) hit=f;
    }
    if (hit==0) return surface.rgb;
    float2 coord=uv+delta*hit;
    float actual=tex2Dlod(farDepthSampler,float4(coord,0,0)).r;
    float nearZ=tex2Dlod(nearDepthSampler,float4(coord,0,0)).r;
    float4 sampleColor=tex2Dlod(farColorSampler,float4(coord,0,0));
    // Never reflect other water, a hole, or a distant surface hidden behind near geometry.
    if (actual<=z || sampleColor.a<0.999 || (nearZ>0 && nearZ<actual)) return surface.rgb;
    float confidence=1-smoothstep(1.0,5.0,abs(1-z/actual-hit)*pixels);
    float2 border=min(coord,1-coord)*sampleParams.xy;
    confidence*=saturate(min(border.x,border.y)/12.0);
    return lerp(surface.rgb,sampleColor.rgb,confidence*(1-surface.a));
}
#endif
void resolvePS(Screen i,out float4 color:COLOR0,out float depth:DEPTH) {
    float z=tex2D(farDepthSampler,i.uv).r;
    float n=sampleParams.w>0.5 ? tex2D(nearDepthSampler,i.uv).r : 0;
    if(sampleParams.z>0.5) {
        float value=sampleParams.z<1.5 ? z : n;
        color=float4(value>0 ? saturate(log2(1+value)/14.0).xxx : float3(0,0,0),1);
        depth=0; return;
    }
    // Keep the resolve and all depth consumers consistent, even when equal
    // window depths outside the blend band would both pass LessEqual.
    if (!distantWins(z,n,i.uv*sampleParams.xy,handoff)) discard;
    color=tex2D(farColorSampler,i.uv);
    // Level 9_3 lacks explicit pixel-shader LOD. Keep the sky reflection
    // already shaded by terrainSurface, including its fog and water tint.
#ifndef PARA_FL_9_3
    if (waterViewUp.w>0.5 && color.a<0.999)
        color.rgb=reflectedWater(i.uv,z,color);
#endif
    color.a=1;
    depth=saturate((z*projectionZ.x+projectionZ.y)/(z*projectionZ.z+projectionZ.w));
    // Near-only and far-only silhouettes retain all their covered pixels.
    if(n>0 && abs(z-n)<handoff.z && n>=handoff.x-handoff.y && n<=handoff.x) {
        depth=saturate(((n-handoff.z)*projectionZ.x+projectionZ.y)/((n-handoff.z)*projectionZ.z+projectionZ.w));
    }
}
texture proxyColorMap;
texture proxyMaterialMap;
sampler proxyColorSampler : register(s3) = sampler_state {Texture=<proxyColorMap>;MinFilter=Linear;MagFilter=Linear;MipFilter=Linear;AddressU=Clamp;AddressV=Clamp;};
sampler proxyMaterialSampler : register(s4) = sampler_state {Texture=<proxyMaterialMap>;MinFilter=Linear;MagFilter=Linear;MipFilter=Linear;AddressU=Clamp;AddressV=Clamp;};
float4 proxyEye;
float4 proxyAhead;
float4 proxyLayout;
struct ProxyVertex {float4 pos:POSITION; float3 uvz:TEXCOORD0; float4 color:COLOR0; float3 normal:TEXCOORD1; float2 rotation:TEXCOORD2; float3 viewPos:TEXCOORD3;};
struct ProxyIn {float4 pos:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float4 center:TEXCOORD1;float4 rotation:TEXCOORD2;float4 tint:TEXCOORD3;};
float3 proxyRotate(float3 n,float2 sc) {return float3(n.x*sc.y+n.z*sc.x,n.y,n.z*sc.y-n.x*sc.x);}
ProxyVertex proxyVS(ProxyIn i, uniform bool card) {
    ProxyVertex o;
    float3 p;
    o.color=i.tint; o.rotation=i.rotation.xy;
    if(card) {
        float3 d=proxyEye.w>0.5 ? normalize(proxyEye.xyz-i.center.xyz) : -proxyAhead.xyz;
        float3 local=proxyRotate(d,float2(-i.rotation.x,i.rotation.y));
        float2 oct=0.5+0.5*float2(local.x+local.z,local.z-local.x)/max(0.0001,dot(abs(local),float3(1,1,1)));
        float2 cell=clamp(floor(oct*proxyLayout.y),0,proxyLayout.y-1);
        float2 lo=floor(cell*proxyLayout.x/proxyLayout.y),hi=floor((cell+1)*proxyLayout.x/proxyLayout.y);
        o.uvz.xy=lerp(lo+2,hi-2,i.uv)/proxyLayout.x;
        // Align the polar view with the baked model-space basis, also when looking straight down.
        float3 r=dot(local.xz,local.xz)<1.e-8 ? float3(1,0,0) : normalize(float3(-local.z,0,local.x));
        r=proxyRotate(r,i.rotation.xy);
        p=i.center.xyz+(r*i.pos.x+cross(r,d)*i.pos.y)*i.center.w;
        o.normal=float3(0,1,0);
    } else {
        p=i.center.xyz+proxyRotate(i.pos.xyz,i.rotation.xy)*i.rotation.z;
        o.normal=proxyRotate(i.normal,i.rotation.xy);
        o.uvz.xy=0;
        o.color.rgb*=float3(fmod(i.uv.y,256), floor(i.uv.x/256),fmod(i.uv.x,256))/255.0;
    }
    o.pos=mul(float4(p,1),farWVP);o.viewPos=mul(float4(p,1),farWV).xyz;
    o.uvz.z=p.y+proxyLayout.z;return o;
}
float4 proxyShade(ProxyVertex i, uniform bool card) {
    float3 n=i.normal,albedo=i.color.rgb;
    float emissive=0;
    if(card) {
        float4 color=tex2D(proxyColorSampler,i.uvz.xy);
        clip(color.a-0.45);albedo*=color.rgb;
        float4 material=tex2D(proxyMaterialSampler,i.uvz.xy);
        float2 f=2*material.xy-1;
        n=float3(f,1-abs(f.x)-abs(f.y));
        if(n.z<0)n.xy=(1-abs(n.yx))*float2(n.x<0?-1:1,n.y<0?-1:1);
        n=proxyRotate(normalize(n),i.rotation);emissive=material.a;
    }
    float dist=length(i.viewPos);
    float3 light=distantLight(n,dist);
    float x=clamp((i.uvz.z-heightParams.z)*.004,-12,12);
    float integral=abs(x)<.001?1-.5*x:(1-exp(-x))/x;
    float tau=dist*terrainFog.w*(.24+.42*exp(clamp((heightParams.w-heightParams.z)*.004,-8,8))*integral);
    return float4(lerp(albedo*(light+emissive),terrainFog.rgb,1-exp(-min(tau,12))),1);
}
ProxyVertex proxyMeshVS(ProxyIn i){return proxyVS(i,false);}
ProxyVertex proxyCardVS(ProxyIn i){return proxyVS(i,true);}
float4 proxyMeshPS(ProxyVertex i):COLOR0{return proxyShade(i,false);}
float4 proxyCardPS(ProxyVertex i):COLOR0{return proxyShade(i,true);}
TerrainOutput proxyMeshLayer(ProxyVertex i){TerrainOutput o;o.color=proxyShade(i,false);o.depth=float4(i.viewPos.z,0,0,1);return o;}
TerrainOutput proxyCardLayer(ProxyVertex i){TerrainOutput o;o.color=proxyShade(i,true);o.depth=float4(i.viewPos.z,0,0,1);return o;}
technique Distant {
    pass Forward {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 terrainVS();PixelShader=compile ps_3_0 terrainPS();}
    pass Layer {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 terrainVS();PixelShader=compile ps_3_0 layerPS();}
    pass Resolve {CullMode=None;ZEnable=true;ZWriteEnable=false;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 screenVS();PixelShader=compile ps_3_0 resolvePS();}
    pass Overlap {CullMode=None;ZEnable=true;ZWriteEnable=false;ZFunc=Equal;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 terrainVS();PixelShader=compile ps_3_0 overlapPS();}
    pass MeshForward {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 proxyMeshVS();PixelShader=compile ps_3_0 proxyMeshPS();}
    pass MeshLayer {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 proxyMeshVS();PixelShader=compile ps_3_0 proxyMeshLayer();}
    pass CardForward {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 proxyCardVS();PixelShader=compile ps_3_0 proxyCardPS();}
    pass CardLayer {CullMode=None;ZEnable=true;ZWriteEnable=true;ZFunc=LessEqual;AlphaBlendEnable=false;
        VertexShader=compile vs_3_0 proxyCardVS();PixelShader=compile ps_3_0 proxyCardLayer();}
}
