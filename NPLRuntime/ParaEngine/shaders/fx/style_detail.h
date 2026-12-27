// Paper and handmade surfaces. Each color is the average of the block's own
// texture tile, so packs and dyed blocks keep their identity. No extra maps.
float3 StylePigment(float2 uv,float layout)
{
    float cell=layout<0 ? .5 : 1;
    float2 tile=floor(uv/cell)*cell;
    float4 sum=0;
    [unroll] for(int i=0;i<8;++i)
    {
        float2 q=frac(float2(.13,.29)+i*float2(.618034,.381966));
        float4 c=tex2Dlod(tex0Sampler,float4(tile+cell*(.08+.84*q),0,0));
        sum+=float4(c.rgb*c.a,c.a);
    }
    return sum.rgb/max(sum.a,.01);
}
float StyleNoise(float3 p)
{
    return (Grain(p.xz+p.y*float2(.37,.71))+Grain(p.xy+p.z*float2(.53,.29))+Grain(p.zy+p.x*float2(.19,.61)))/3;
}
float StyleLine(float v,float width)
{
    float w=fwidth(v)+.0001;
    return 1-smoothstep(width,width+1.4*w,abs(v));
}
#ifdef STYLE_PAPER
// Printed washi motifs: linked circles, dots and a diamond lattice.
float StylePrint(float2 p,float pick)
{
    if(pick>.90)
    {
        float2 q=frac(p*.9)-.5;
        float ring=length(q);
        return max(StyleLine(ring-.42,.018),max(StyleLine(ring-.27,.018),StyleLine(ring-.12,.018)));
    }
    if(pick>.78)
    {
        float2 q=p*1.7; q.x+=.5*fmod(floor(abs(q.y)),2);
        return 1-smoothstep(.15,.15+fwidth(q.y)*1.4+.0001,length(frac(q)-.5));
    }
    if(pick>.68)
    {
        float2 q=float2(p.x+p.y,p.x-p.y)*.9;
        return max(StyleLine(frac(q.x)-.5,.022),StyleLine(frac(q.y)-.5,.022));
    }
    return 0;
}
#endif
// xyz color, w roughness. Bends n for fibres and tool marks.
float4 StyleShade(float3 base,float3 p,float kind,float2 uv,float2 card,float depth,inout float3 n)
{
    float near=1-smoothstep(12,60,depth);
    float rough=.94;
    float3 axis=abs(n);
#ifdef STYLE_PAPER
    float fibre=StyleNoise(p*float3(3,11,3))*.6+StyleNoise(p*float3(13,4,13))*.4;
    base=lerp(base,sqrt(max(base,0)),.16);
    base*=.90+.19*fibre;
    // Every facet has its own sheet tone and occasionally a print.
    float3 facet=floor(n*9+.5);
    float2 block=floor(p.xz*.25)+floor(p.y*.25)*7;
    float pick=GrainHash(block+facet.xy*3.1+facet.z*5.7);
    base*=.95+.11*GrainHash(facet.xz*1.7+facet.y*2.9);
    [branch] if(kind>=5 && kind!=9) base=lerp(base,min(1,base*1.3+.09),.5*StylePrint(uv,pick)*near);
    // Worn mountain folds catch the light along every sheet edge.
    float2 e=min(card,1-card),w=fwidth(card)+.0001;
    float crease=1-saturate(min(e.x/w.x,e.y/w.y)/1.5);
    float terrace=kind>=1 && kind<=4 ? .5 : 1;
    base*=1-.09*(1-smoothstep(0,.16,min(e.x,e.y)))*terrace;
    base=lerp(base,min(1,base*1.22+.13),crease*lerp(.10,.45,near)*terrace);
#else
    float fuzz=StyleNoise(p*9)*.55+StyleNoise(p*27)*.45;
    bool felt=kind==1 || kind==2 || kind==4 || kind==9 || kind==12;
    if(felt)
    {
        base*=.74+.50*fuzz;
        float3 bump=float3(Grain(p.xz*15),Grain(p.zy*15+9),Grain(p.xy*15+21))-.5;
        n=normalize(n+.55*near*bump);
        rough=1;
    }
    else if(kind==7 || kind==8 || kind==19)
    {
        float2 g=kind==8 ? uv.yx : uv;
        float ring=sin((g.y*7+2.2*Grain(g*float2(.6,3)))*5);
        base*=.84+.09*ring+.24*Grain(g*float2(3,40));
        rough=.62;
    }
    else if(kind==10)
    {
        // Glazed clay tiles pick up a soft highlight.
        base*=.86+.24*StyleNoise(p*3);
        rough=.34;
    }
    else if(kind==3 || kind==6 || kind==18)
    {
        base*=.76+.30*StyleNoise(p*5)+.18*StyleNoise(p*21);
        float3 bump=float3(Grain(p.xz*7),Grain(p.zy*7+9),Grain(p.xy*7+21))-.5;
        n=normalize(n+.35*near*bump);
        rough=.9;
    }
    else if(kind==5)
    {
        float2 course=uv*float2(2,3);
        course.x+=.5*fmod(floor(abs(course.y)),2);
        float2 edge=abs(frac(course)-.5);
        float joint=smoothstep(.42,.48,max(edge.x,edge.y));
        base*=(.80+.36*GrainHash(floor(course)))*(1-.42*joint*near);
        rough=.8;
    }
    else
    {
        // Painted wooden toy bricks.
        base*=.90+.10*StyleNoise(p*2)+.07*Grain(uv*float2(4,44));
        rough=.42;
    }
#endif
    return float4(saturate(base),rough);
}
// The closed canopy moves as one body. Shared vertices must stay together.
float3 MeadowMotion(float3 p,float key,float2 uv)
{
    [branch] if(DetailKind(key)!=9) return RealWorldMotion(p,key,uv);
    float2 pos=p.xz+frac(SectionXZ()/256.0)*256.0;
    float sway=.035*sin(dot(pos,float2(8,11))*.024543693+g_parameter0.x*.00119);
    p.xz+=float2(sway,sway*.61);
    return p;
}
BlockPSOut DetailSurface(BasicBlockVSOut input)
{
    BlockPSOut o;
    float3 p=input.detail.xyz;
    p.xz=SurfaceXZ(p.xz);
    float kind=DetailKind(input.detail.w);
    float3 n=normalize(input.normal*2-1),axis=abs(n);
    float2 uv=axis.y>.65 ? p.xz : float2(axis.x>axis.z ? p.z : p.x,p.y);
    float layout=g_parameter0.w;
    float2 card=input.texcoord;
    // Ground uses its shape coordinates for biome weights. Fold on the grid.
    if(kind>=1 && kind<=4) card=frac(uv);
    float3 base=StylePigment(input.sourceUV,layout)*input.color.rgb;
    float4 s;
    if(kind==11 || IsSpray(kind))
    {
        float4 blade=float4(1,1,1,1);
        if(kind!=11) { blade=SpraySample(card,kind,DetailSeed(input.detail.w)); clip(blade.a-.5); }
        base=base*blade.rgb*lerp(.55,1.2,1-card.y);
        s=float4(saturate(base),1);
    }
    else s=StyleShade(base,p,kind,uv,card,input.depth.a,n);
    if(kind==15) s=float4(s.rgb*.5,.6);
    float gloss=1-saturate(s.w);
    o.Color=float4(s.rgb,1);
    o.Normal=float4(n*.5+.5,1-(.006+.51*gloss*gloss));
    o.BlockInfo=float4(input.depth.rgb,0);
    o.Depth=float4(input.depth.a,0,0,1);
    return o;
}
float4 DetailCutout(BasicBlockVSOut input,float4 texel,bool glassOnly)
{
    float kind=DetailKind(input.detail.w);
    [branch] if(kind==9 && !glassOnly)
    {
        // Solid folded or felted foliage instead of a cutout texture.
        float3 p=input.detail.xyz;
        p.xz=SurfaceXZ(p.xz);
        float3 n=normalize(input.normal*2-1);
        return float4(StyleShade(StylePigment(input.sourceUV,1),p,9,p.xz,input.texcoord,input.depth.a,n).rgb,1);
    }
    return RealWorldCutout(input,texel,glassOnly);
}
float DetailShadow(float2 uv,float key,float alpha)
{
    return DetailKind(key)==9 ? 1 : RealWorldShadow(uv,key,alpha);
}
