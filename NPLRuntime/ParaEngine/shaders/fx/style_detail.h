// Folded and rounded faces use the same texture, tint and alpha as the
// original block. The mesh normals and surface finish carry the style.
float3 MeadowMotion(float3 p,float key,float2 uv)
{
#ifdef PARA_FL_9_3
    // Reuse the smaller vertex path within the level 9_3 instruction budget.
    return RealWorldMotion(p,key,uv);
#else
    DETAIL_BRANCH if(DetailKind(key)!=9) return RealWorldMotion(p,key,uv);
    float2 pos=p.xz+frac(SectionXZ()/256.0)*256.0;
    float sway=.035*sin(dot(pos,float2(8,11))*.024543693+g_parameter0.x*.00119);
    p.xz+=float2(sway,sway*.61);
    return p;
#endif
}

BlockPSOut DetailSurface(BasicBlockVSOut input)
{
    BlockPSOut o;
    float kind=DetailKind(input.detail.w);
    o.Color=tex2D(tex0Sampler,input.sourceUV)*input.color;
    // Extra meadow geometry has no authored block face of its own.
    if(kind==11 || IsSpray(kind))
    {
        if(kind!=11)
        {
            float4 blade=SpraySample(input.texcoord,kind,DetailSeed(input.detail.w));
            clip(blade.a-.5);
            o.Color.rgb*=blade.rgb;
        }
        o.Color.rgb*=lerp(.55,1.2,1-input.texcoord.y);
    }
    float gloss=.06;
#ifdef STYLE_CRAFT
    if(kind==7 || kind==8 || kind==19) gloss=.38;
    else if(kind==10) gloss=.66;
    else if(kind==5) gloss=.2;
    else if(kind==24) gloss=.58;
#endif
    float3 n=normalize(input.normal*2-1);
    o.Normal=float4(n*.5+.5,1-(.006+.51*gloss*gloss));
    o.BlockInfo=float4(input.depth.rgb,0);
    o.Depth=float4(input.depth.a,0,0,1);
    return o;
}

float4 DetailCutout(BasicBlockVSOut input,float4 texel,bool glassOnly)
{
    return texel;
}

float DetailShadow(float2 uv,float key,float alpha)
{
    float kind=DetailKind(key);
    if(IsSpray(kind)) return SpraySample(uv,kind,DetailSeed(key)).a;
    return alpha;
}
