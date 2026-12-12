// Opaque distant terrain stores positive view-space Z. Zero is an uncovered texel.
float4x4 farWVP;
float4x4 farWV;
float4 heightParams; // local scale, absolute y offset, eye altitude, fog base
float4 terrainSun;   // world direction to sun, daylight
float4 sunColor;
float4 skyAmbient;  // sky colour, blocks per world unit
float4 terrainFog;   // horizon color, inverse visibility distance
float4 projectionZ;  // coefficients of the active near projection, mapped to window depth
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
    return sqrt(saturate(light));
}
float4 terrainPS(TerrainVertex i):COLOR0 {
    float3 normal=cross(ddx(i.localPos),ddy(i.localPos));
    normal*=rsqrt(max(dot(normal,normal),1.e-10));
    // The geometry supplies only camera-facing faces, orient the derivatives toward the camera.
    float3 viewNormal=cross(ddx(i.viewPos),ddy(i.viewPos));
    normal*=dot(viewNormal,-i.viewPos)>=0 ? 1 : -1;
    float daylight=terrainSun.w;
    float dist=length(i.viewPos);
    float3 surface=i.color.rgb*distantLight(normal,dist) + float3(1,0.75,0.43)*i.color.a*(1-0.7*daylight);
    float x=clamp((i.localPos.y-heightParams.z)*0.004,-12.0,12.0);
    float integral=abs(x)<0.001 ? 1.0-0.5*x : (1.0-exp(-x))/x;
    float density=exp(clamp((heightParams.w-heightParams.z)*0.004,-8.0,8.0));
    float tau=dist*terrainFog.w*(0.24+0.42*density*integral);
    return float4(lerp(surface,terrainFog.rgb,1.0-exp(-min(tau,12.0))),1.0);
}
struct TerrainOutput {float4 color:COLOR0;float4 depth:COLOR1;};
TerrainOutput layerPS(TerrainVertex i) {
    TerrainOutput o; o.color=terrainPS(i); o.depth=float4(i.viewPos.z,0,0,1); return o;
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
