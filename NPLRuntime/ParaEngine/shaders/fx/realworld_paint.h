#ifdef REALWORLD_MODELS
float4 vPaintEye : worldcamerapos;
float4 vPaintSun : sunvector;
float4 vPaintGrid : ConstVector0;
texture paintRoof : TEXTURE;
sampler paintRoofSampler : register(s3) = sampler_state
{
    Texture = <paintRoof>;
    AddressU = clamp;
    AddressV = clamp;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = NONE;
};
#endif

// Height-field visibility for a reflected ray. Each tap samples the exact
// centre of a rain texel, avoiding interpolation across integer byte carries.
// A ray can reach off-screen buildings without an extra reflection pass.
float RoofVisibility(float3 p,float3 r)
{
    float3 stepRay=r/max(.34,max(abs(r.x),abs(r.z)));
    float cover=0;
    [unroll] for(int i=0;i<10;++i)
    {
        float3 pt=p+stepRay*(1.41+2.54*i);
        float2 cell=floor(pt.xz);
#ifdef REALWORLD_MODELS
        float2 h=floor(tex2D(paintRoofSampler,(cell+.5)/64).rg*255+.5);
#else
        float2 h=floor(tex2D(tex1Sampler,(cell+.5)/64).rg*255+.5);
#endif
        float top=h.x+256*h.y+1;
        float border=32-max(abs(pt.x-32),abs(pt.z-32));
        float weight=saturate(.18*border)*(1-step(65535,top));
        cover=max(cover,weight*smoothstep(-.58,1.08,top-pt.y));
    }
    return cover;
}

#ifdef REALWORLD_MODELS
// Apply the enamel response before deferred lighting. The source vertex
// pigment remains the base coat. All calculations use render-space metres.
float3 PaintLobe(float3 base,float3 ray,float3 n,float light)
{
    float3 eye=-normalize(ray);
    float3 r=reflect(-eye,n);
    float edge=1-saturate(dot(eye,n));
    float fresnel=.113+.66*edge*edge;
    float elevation=smoothstep(-.065,.083,r.y);
    float haze=exp2(-23*abs(r.y-.044));
    float day=saturate(vPaintSun.w*3.4)*saturate(light*1.41);
    float sun=saturate(dot(r,vPaintSun.xyz));
    float3 sky=lerp(float3(.94,.88,.80),float3(.35,.58,.86),smoothstep(0,.72,r.y));
    float3 reflected=lerp(float3(.094,.087,.074),sky,elevation);
    reflected+=haze*float3(.82,.77,.69);
    float cover=0;
#ifndef PARA_FL_9_3
    [branch]
#endif
    if(vPaintGrid.w>0 && r.y>-.09 && r.y<.97 && dot(ray,ray)<841)
    {
        float3 cell=(ray+vPaintEye.xyz-vPaintGrid.xyz)*vPaintGrid.w;
        cover=RoofVisibility(cell,r)*(1-smoothstep(20,29,length(ray)));
        reflected=lerp(reflected,float3(.13,.157,.188),cover*.882);
    }
    float highlight=pow(sun,154.0)+.14*pow(sun,22.0);
    float bounce=.63+.37*smoothstep(-.33,.27,n.y);
    float3 pigment=base*lerp(1,bounce,day);
    return lerp(pigment,reflected,day*fresnel)+day*(1-cover)*highlight*float3(.86,.81,.70);
}
#endif
