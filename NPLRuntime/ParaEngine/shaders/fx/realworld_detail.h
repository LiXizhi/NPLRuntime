// Match RealWorld::packUV. Both words are exactly representable by the
// existing float vertex stream. Unmodified blocks keep native coordinates.
float2 SourceUV(float2 uv)
{
    if(uv.x>-65536) return uv;
    return frac(float2(-uv.x,uv.y)/8192.0)*2-.5;
}
float2 DetailUV(float2 uv)
{
    if(uv.x>-65536) return uv;
    float code=floor(frac(-uv.x/65536.0)*8)+8*floor(uv.y/8192.0);
    return float2(floor(code/128),code-128*floor(code/128))/127;
}
// XZ section origins are whole blocks. The camera-relative transform
// can put them just below an integer after conversion back to block units.
float2 SectionXZ()
{
    return floor(vWorldPos.xz/BLOCK_SIZE+.5);
}
float4 DetailPosition(float3 p,float2 uv,float variation)
{
    float tag=uv.x>-65536 ? 0 : floor(-uv.x/65536.0)+variation*(255.0/512.0);
    // Keep the interpolated position small enough for millimetre detail
    // even at the far end of the map. Y spans only one column of blocks.
    p.xz+=frac((SectionXZ()+512)/2048)*2048-1024;
    p.y+=vWorldPos.y/BLOCK_SIZE+256;
    return float4(p,tag);
}
float2 SurfaceXZ(float2 pos)
{
    // Mirror the procedural field across period boundaries after
    // interpolation. A root or bank can extend into the next section.
    // Both owners of the same point must sample the same grain.
    float2 d=abs(pos);
    return min(d,2048-d);
}
float GrainHash(float2 p)
{
    float3 q=frac(p.x*float3(.31831,.24277,.15713)+p.y*float3(.11373,.38197,.26713));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float Grain(float2 p)
{
    float2 f=frac(p),i=floor(p);
    f=f*f*(3-2*f);
    return lerp(lerp(GrainHash(i),GrainHash(i+float2(1,0)),f.x),
                lerp(GrainHash(i+float2(0,1)),GrainHash(i+1),f.x),f.y);
}
// Detail tags use integer material/flag bits plus an 8-bit per-spray seed.
float DetailKind(float key)
{
    float tag=floor(key+.5);
    return tag-32*floor(tag/32);
}
float DetailSeed(float key)
{
    // Recover the original byte before hashing. Perspective interpolation
    // can nudge even a constant key as a card sways, rerolling its blades
    // independently in the visible and shadow passes.
    float variation=floor((key-floor(key+.5))*512+.5);
    return variation/256;
}
bool IsSpray(float kind) { return kind==16 || kind==17 || (kind>=20 && kind<=23); }

// The shared composite lights both sides of foliage equally. Keep that
// shadow path and model the directional response of a thin leaf here,
// once per vertex. A canopy in a cave or after sunset gets no sun lobe.
float3 CanopyLight(float key,float3 normal,float3 eye,float sky)
{
    float tag=frac(floor(key+.5)/128)*128;
    if(DetailKind(key)!=9 || (tag>=32 && tag<64)) return float3(1,1,1);
    float3 sun=realWorldSun.xyz;
    float3 light=mul(sun,(float3x3)mWorldView)/BLOCK_SIZE;
    float through=saturate(dot(eye,light)*rsqrt(max(.0001,dot(eye,eye))));
    through*=through;
    float forward=through*through*through;
    float facing=dot(normal,sun);
    float incident=.79+.22*saturate(.34+.76*facing);
    float transmit=forward*(.47+.53*abs(facing));
    float daylight=saturate(realWorldSun.w*2.7)*saturate(1.34*sky-.13);
    return lerp(float3(1,1,1),incident+float3(.44,.39,.18)*transmit,daylight*g_parameter0.z);
}

float3 MeadowMotion(float3 p,float key,float2 uv)
{
    float kind=DetailKind(key);
    if(kind==9 || kind==11 || IsSpray(kind))
    {
        float t=g_parameter0.x*.001;
        float2 pos=p.xz+frac(SectionXZ()/256.0)*256.0;
        float gust=sin(dot(pos,float2(20,33))*.024543693+t*1.847);
        float rustle=sin(4.656*t+DetailSeed(key)*6.28);
        float bend=(kind==22?1:1-uv.y)*(.026*gust+.009*rustle)*(kind==20?2.35:1);
        if(kind==9)
        {
            // The base of each shoot stays fixed to its branch. A lower
            // frequency gust travels across the canopy, even across chunks.
            float sway=sin(dot(pos,float2(8,11))*.024543693+t*1.19);
            bend=(1-uv.y)*(.064*sway+.018*gust+.011*rustle);
            p.y+=bend*(uv.x-.5)*.73;
        }
        p.xz+=float2(bend,bend*.61);
    }
    return p;
}

// Thin curved ribbons, seed heads and flowers on the geometry of the
// spray. The same silhouettes are used in the depth-only sun pass.
float4 SpraySample(float2 uv,float kind,float seed)
{
    float h=1-uv.y;
#ifdef PARA_FL_9_3
    // Share one inexpensive silhouette between the surface, normal and
    // shadow passes. The full set of species exceeds 32 pixel constants.
    float2 d=uv*2-1;
    if(kind==22)
        return float4(lerp(float3(1,.92,.73),float3(.96,.34,.15),seed),step(dot(d,d),.6));
    if(kind==21 || kind==23)
        return float4(float3(.61,.87,.55)*(.55+.65*h),step(dot(d,d),.9));
    float lanes=kind==16 ? 13 : kind==17 ? 3 : 7;
    float x=uv.x*lanes+.45*h*(seed-.5);
    float y=h/(.44+.56*frac(floor(x)*.73+seed));
    float width=kind==17 ? .045 : .26;
    float stem=step(abs(frac(x)-.5),width*saturate(1-.9*y))*step(y,1);
    float bloom=kind==17 ? step(abs(y-.9),.09)*step(abs(frac(x)-.5),.14) : 0;
    return float4(lerp(float3(.63,.74,.39)*(.5+.65*h),float3(1,.82,.32),bloom),max(stem,bloom));
#else
    if(kind==23)
    {
        // Alternating leaflets share a curved stem. The far tips taper
        // in both width and length instead of ending at the card edge.
        float x=uv.x*2-1+.064*sin(h*5+seed*9);
        float r=abs(x);
        float row=h*(9+4*seed)-r*(.53+.78*h)+.4*step(0,x);
        float f=frac(row)-.5;
        float reach=saturate(sin(h*3.14159)*1.15)*(.81+.13*sin(floor(row)*19.2+seed));
        float pinna=step(r+.66*f*f,reach)*step(abs(f),.41-.29*r);
        float rib=step(r,.050*(1-h));
        float light=.5+.49*h+.18*seed+.2*step(x,0)+.32*rib+.16*step(abs(f),.06);
        return float4(float3(.61,.96,.64)*light,max(pinna,rib));
    }
    if(kind==21)
    {
        float x=abs(uv.x*2-1+.12*sin(h*5+seed*13));
        float vein=frac(h*8.3-.46*x);
        float span=.046+.86*sin(h*3.14159)*(.86+seed*.21)+.083*abs(vein-.5);
        float light=.42+.48*h+.32*seed+.12*step(uv.x,.5);
        light+=.22*(1-smoothstep(0,.049,x))+.14*smoothstep(.82,1,vein);
        return float4(float3(.61,.87,.55)*light,step(x,span));
    }
    if(kind==22)
    {
        float2 d=uv*2-1;
        float radius=length(d);
        float petal=.5+.5*cos((5+floor(3*seed))*atan2(d.y,d.x+.00001)+seed*11);
        float3 color=lerp(float3(.98,.94,.79),float3(.94,.24,.17),smoothstep(.29,.57,seed));
        if(seed>.79) color=float3(.96,.58,.16);
        color=lerp(float3(.87,.51,.084),color,smoothstep(.19,.3,radius));
        return float4(color*(.89+.14*radius+.12*petal),step(radius,.56+.40*sqrt(petal)));
    }
    float lanes=kind==16 ? 13 : kind==17 ? 3 : 7;
    float u=uv.x*lanes+1.28*h*sin(seed*27+uv.x*7+h*1.8);
    float lane=floor(u);
    float r=GrainHash(float2(lane,seed*131));
    float h2=GrainHash(float2(lane+14,seed*238));
    float length=.27+.72*r;
    float y=h/length;
    float x=frac(u)-.5+(.5-h2)*(.74-1.35*y*y);
    float w=kind==16 ? .22+.18*h2 : kind==17 ? .027 : .13+.16*h2;
    float stem=step(abs(x),w*(1-.89*y*y))*step(y,1);
    float opacity=stem;
    float3 pigment=lerp(float3(.63,.74,.39),float3(1.12,1.10,.81),.54*seed+.46*r);
    pigment*=lerp(.41,1.36,saturate(y+.14*h2));
    if(kind==20)
    {
        float head=step(.71,h2)*step(.74,y)*step(y,.97)*step(abs(x),.158);
        pigment=lerp(pigment,float3(.52,.36,.23),head);
        opacity=max(opacity,head);
    }
    if(kind==17)
    {
        float2 d=float2(x,(y-.89)*2.48);
        float d2=dot(d,d);
        float bloom=step(d2,.013+.012*h2+.007*sin(5*atan2(d.y,d.x+.00001)));
        float3 petal=lerp(float3(.94,.96,1.06),float3(1.02,.62,.13),step(.62,seed));
        float3 head=lerp(petal,float3(.89,.44,.055),step(d2,.0026));
        pigment=lerp(float3(.26,.41,.13),head,bloom);
        opacity=max(opacity,bloom);
    }
    return float4(pigment,opacity);
#endif
}

// A branchlet carries overlapping sub-branches. Color and coverage vary
// together so the tips read against both bright sky and shaded vegetation.
float4 LeafSample(float2 uv,float key,float depth)
{
    float seed=DetailSeed(key);
    float2 v=float2(abs(uv.x*2-1),1-uv.y);
#ifdef PARA_FL_9_3
    // Keep the twig and alternating rows in both the color and shadow
    // passes, leaving enough constants for the wet glass overlay.
    float row=v.y*(6+2*seed)-v.x+.31*step(.5,uv.x);
    float span=key>=128 ? 1-v.y : 4*v.y*(1-v.y);
    float leaf=step(v.x,span)*step(abs(frac(row)-.5),.43-.24*v.x);
    float twig=step(v.x,.03*(1-v.y));
    return float4((.64+.56*v.y+.14*seed).xxx,max(leaf,twig));
#else
    float side=step(.5,uv.x);
    float mask,light;
    float3 tone;
    float twig;
    if(key>=128)
    {
        float arch=v.x*(1.23+seed*.88-v.x*.61);
        float row=v.y*(7+seed*2)-arch+.31*side+.17*sin(v.y*7+seed*8);
        float r=GrainHash(float2(floor(row)+side*12,seed*247));
        float extent=(.24+.76*sin(saturate(floor(row)*.111+.17)*3.14159))*(.52+.49*r);
        float t=v.x/max(.04,extent);
        float across=abs(frac(row)-.5+.084*sin(t*5.7+r*6));
        float spine=step(across,.061*(1-t)+.017);
        float tip=abs(frac(t*(10+r*4)-across*(2.3+r*1.5))-.5);
        float needle=step(across,.28+.17*r)*step(tip,.42-across*.61);
        float fade=smoothstep(9,30,depth);
        needle=lerp(needle,step(across,.30+.068*r),fade);
        twig=step(v.x,.024*(1-v.y));
        mask=max(max(spine,needle)*step(t,1.0-across*.36),twig);
        light=.72+.29*v.y+.19*min(1,t)+.24*r;
        tone=lerp(float3(.52,.71,.69),float3(1.07,1.14,1.20),v.y*.39+seed*.61);
    }
    else
    {
        float row=v.y*(5.7+1.5*seed)-v.x*(1.37+.58*seed)+.31*side;
        row+=.19*sin(v.x*5.3+seed*7.5);
        float offset=GrainHash(float2(floor(row)+side*17,seed*231));
        float2 q=float2(v.x*(3.12+offset*.76)+offset,row);
        float r=GrainHash(floor(q)+float2(seed*31,side*9));
        float2 d=frac(q)-.5;
        d.y+=d.x*(r-.5)*1.6+.052*(offset-.5);
        // Taper the tip and expose gaps to the sky between adjacent leaves.
        float dist=dot(d,d*float2(2.63,3.93))+abs(d.x*d.y)*1.27;
        float leaf=step(dist,.31+.63*r-.41*d.x*d.x);
        float stem=step(abs(frac(q.y)-.5),.029);
        float2 ellipse=float2(v.x,v.y*2-1);
        float edge=dot(ellipse,ellipse)+.21*(offset-.5);
        twig=step(v.x,.025*(1-v.y*.87));
        mask=max(max(leaf,stem)*step(edge,.61+.55*r),twig);
        float vein=(1-smoothstep(.013,.041,abs(d.y)))*(1-smoothstep(4,11,depth));
        float curl=saturate(.5+d.y*(2*r-1)*1.3);
        light=.56+.34*r+.33*v.y+.22*(1-dist)+vein*.27+.27*curl;
        tone=lerp(float3(.54,.79,.64),float3(1.41,1.22,.77),.68*seed+.32*v.y);
    }
    return float4(lerp(tone*light,float3(.62,.47,.36),twig),step(.5,mask));
#endif
}
float PaneMask(float2 uv,bool storefront)
{
    float2 edge=min(uv,1-uv);
    if(storefront) return 1-step(.013,min(edge.x,edge.y));
    float frame=1-step(.034,min(edge.x,edge.y));
    float mullion=1-step(.012,min(abs(uv.x-.5),abs(uv.y-.5)));
    return max(frame,mullion);
}

// Second use of the same pane quads after opaque lighting. Reflection
// is an analytic sky lobe using the scene's actual sun and view vector.
// Hardware depth keeps opaque frames, characters and walls in front.
WindowVSOut WindowVS(float4 position:POSITION,float3 normal:NORMAL,half4 color:COLOR0,float2 uv:TEXCOORD0)
{
    WindowVSOut o;
    o.pos=mul(position,mWorldViewProj);
    float3 eye=mul(position,mWorldView).xyz;
    float3 dir=normalize(mul(eye,(float3x3)mWorldView));
    o.pane=float4(DetailUV(uv),SourceUV(uv));
    o.reflection=float4(reflect(dir,normal),-dot(dir,normal));
    // Subtract the integer column origin at the vertex, before interpolation.
    o.column=position.xyz+floor(vWorldPos.xyz/vWorldPos.w-light_params.xyz+.5)+normal*.51;
    float key=uv.x>-65536 ? 0 : floor(-uv.x/65536.0);
    o.cover=float3(DetailKind(key)==13 ? (key>=128 ? 2 : 1) : 0,color.x,eye.z);
    return o;
}
float4 WindowPS(WindowVSOut input) : COLOR0
{
    bool storefront=input.cover.x>1.5;
    clip(min(input.cover.x,1)-.5-PaneMask(input.pane.xy,storefront));
    float3 r=normalize(input.reflection.xyz);
    float edge=1-saturate(input.reflection.w);
    float fresnel=.126+.53*edge*edge*edge*edge*edge;
    float daylight=saturate(g_parameter0.w*3.4);
    float sun=saturate(dot(r,g_parameter0.xyz));
    float3 horizon=lerp(float3(.93,.64,.45),float3(.82,.9,.96),daylight);
    float3 sky=lerp(horizon,float3(.22,.49,.81),smoothstep(-.11,.74,r.y));
    sky=lerp(float3(.14,.23,.19),sky,smoothstep(-.13,.06,r.y));
    float3 reflected=lerp(float3(.09,.13,.19),sky,sqrt(daylight));
    reflected+=float3(1,.79,.55)*pow(sun,32.0)*.61*daylight;
    float4 glass=tex2D(tex0Sampler,input.pane.zw);
    float edgeDust=1-smoothstep(.36,.46,max(abs(input.pane.x-.5),abs(input.pane.y-.5)));
    float smudge=Grain(input.pane.xy*float2(37,6))*(.012+.038*(1-edgeDust));
    float alpha=(fresnel+smudge+.34*pow(sun,196.0))*saturate(.46+input.cover.y);
    if(storefront)
    {
        float glare=Grain(r.xz*12+float2(0,r.y*2));
        reflected=lerp(reflected,horizon,(.12+.31*glare)*daylight*saturate(r.y*3));
        alpha+=.078*daylight+.063*edge;
    }
    DETAIL_BRANCH if(light_params.w>.5 && input.cover.z<39)
    {
        float shadow=RoofVisibility(input.column,r)*(1-smoothstep(29,39,input.cover.z));
        float3 shade=lerp(float3(.055,.073,.094),float3(.153,.178,.212),daylight);
        shade*=.74+.56*Grain(r.xz*float2(13,17)+r.y*6);
        reflected=lerp(reflected,shade,shadow*(storefront ? .87 : .64));
        alpha*=1-.28*shadow;
    }
    alpha*=1-smoothstep(22,42,input.cover.z);
    return float4(lerp(reflected,glass.rgb,.08*glass.a),saturate(alpha));
}
// Generated silhouettes can cover the holes in the player's sprite.
// Recover the pigment from the same texture without dark fringes. The
// offset samples are confined to standalone textures. With no opaque
// sample, a neutral luminance leaves the vertex tint in control.
float3 CutoutPigment(float2 uv,float4 texel,bool frame)
{
    float3 fallback=frame ? float3(.54,.54,.54) : float3(.44,.44,.44);
    DETAIL_BRANCH if(texel.a<.98 && g_parameter0.w>0)
    {
        float2 a=frame ? float2(.016,.46) : frac(uv+float2(.083,.071));
        float2 b=frame ? float2(.74,.012) : frac(uv-float2(.055,.116));
        float4 nearA=tex2D(tex0Sampler,a);
        float4 nearB=tex2D(tex0Sampler,b);
        float sum=nearA.a+nearB.a;
        float3 color=(nearA.rgb*nearA.a+nearB.rgb*nearB.a)/max(.001,sum);
        fallback=lerp(fallback,color,saturate(sum));
    }
    return lerp(fallback,texel.rgb,texel.a);
}
float4 DetailCutout(BasicBlockVSOut input,float4 texel,bool glassOnly)
{
    float key=input.detail.w,kind=DetailKind(key);
    float flags=frac(floor(key+.5)/128)*128;
    if(!glassOnly && kind==9)
    {
        float4 leaf=LeafSample(input.texcoord,key,input.depth.a);
        if(flags>=32 && flags<64) leaf.rgb=1;
        else
        {
            // The original pack supplies the pigment. Transparent texels
            // contribute no black fringe to the new branch silhouette.
            float3 pigment=CutoutPigment(input.sourceUV,texel,false);
            if(flags>=64) pigment=lerp(pigment,pigment.ggr*float3(1.51,.83,.47),.85);
            leaf.rgb=lerp(pigment,pigment*leaf.rgb,g_parameter0.z);
        }
        return leaf;
    }
    if(kind==15 || kind==13)
    {
        float3 frame=CutoutPigment(input.sourceUV,texel,true)*lerp(.77,.47,g_parameter0.z);
#ifndef PARA_FL_9_3
        if(key>=128 && kind==15)
        {
            // The same pack pigment drives the seal, drip edge, stone
            // ledge and metal extrusion. They share the pane's draw call.
            float role=DetailSeed(key);
            float3 p=input.detail.xyz;
            float weather=Grain(float2(p.x+p.z,p.y*.17)*8.1)-.5;
            float value=role<.37 ? .41 : role<.63 ? .74 : role<.87 ? 2.37 : 1.31;
            float edge=role>.63 && role<.87 ? .081 : .013;
            frame=lerp(frame,frame*(value+weather*.14)+edge,g_parameter0.z);
        }
#endif
        return float4(frame,kind==15 ? 1 : PaneMask(input.texcoord,key>=128));
    }
    return texel;
}
float DetailShadow(float2 uv,float key,float alpha)
{
    float kind=DetailKind(key);
    if(kind==9) return LeafSample(uv,key,16).a;
    if(kind==13) return PaneMask(uv,key>=128);
    if(kind==15) return 1;
    if(IsSpray(kind)) return SpraySample(uv,kind,DetailSeed(key)).a;
    return alpha;
}

// The player's texture remains the source of the material. The ordinary
// block sampler uses point filtering. Interpolate low-resolution texels in
// this variant only, without changing the sampler for authored surfaces.
float3 PackSample(float2 uv,float size)
{
    float2 p=uv*size-.5;
    float2 f=frac(p);
    float2 a=(floor(p)+.5)/size;
    float stepUV=1/size;
    float3 top=lerp(tex2D(tex0Sampler,a).rgb,tex2D(tex0Sampler,a+float2(stepUV,0)).rgb,f.x);
    float3 bottom=lerp(tex2D(tex0Sampler,a+float2(0,stepUV)).rgb,tex2D(tex0Sampler,a+stepUV).rgb,f.x);
    return lerp(top,bottom,f.y);
}

float3 PackColor(float2 uv,float3 p,float kind,bool post)
{
    float size=abs(g_parameter0.w);
    [branch] if(size<8 || size>128) return tex2D(tex0Sampler,uv).rgb;
    bool three=g_parameter0.w<0;
    float2 tile=three ? floor(clamp(uv,.001,.999)*2)*.5 : float2(0,0);
    float span=three ? .5 : 1;
    float2 local=(uv-tile)/span;
    if(kind==7 || kind==19)
    {
        // Continue the grain over beam joints. Timber posts read the
        // plank grain vertically. Preserve the wood in the selected tile.
        if(post) local=local.yx;
        local=local*float2(.75,.84)+float2(.125,.08);
    }
    if(kind==8 && three && tile.y>.25)
    {
        // Mirror the middle of the bark tile across vertical repeats.
        // A sharp wrap here would turn dark sprite borders into hoops.
        float x=local.x;
        local.x+=.084*(Grain(float2(5*x,p.y*1.4))-.5);
        float h=.25*p.y+.19*Grain(p.xz*5.5)+.06*Grain(p.xz*17);
        local.y=.16+.68*abs(2*frac(h)-1);
    }
    float pad=.6/size;
    float2 st=tile+clamp(local*span,pad,span-pad);
    float3 pigment=PackSample(st,size);
    // Reduce the excess chroma and bright flat fill of low-resolution
    // sprites. A high resolution pack keeps its original albedo.
    float amount=1-smoothstep(32,128,size*span);
    float lum=dot(pigment,float3(.30,.59,.11));
    float weather=kind==8 ? .53 : (kind==19 || kind==7 ? .46 : .27);
    float3 faded=lerp(pigment,lum.xxx,weather);
    if(kind==8) faded=faded*float3(.96,1.02,1.04)+lum*.12;
    else if(kind==19 || kind==7) faded*=.78;
    return lerp(pigment,faded,amount);
}

// An authored normal map supplies the complete finish. Reconstruct
// the tangent frame on the actual slope, bevel or cylinder, using the
// same oriented UVs for both maps. Edge lips can have degenerate UVs.
// Age the pack's own albedo and normal, in world units. Leave the painted
// street symbols, material roughness, glow and lighting channels intact.
BlockPSOut DetailCity(BumpBlockVSOut input,BlockPSOut o)
{
    float slot=floor(input.detail.w+.5);
    float wear=saturate(g_parameter0.y);
    float3 p=input.detail.xyz;
    p.xz=SurfaceXZ(p.xz);
    float2 uv=float2(dot(abs(input.tangent),p),dot(abs(input.binormal),p));
    float footprint=max(length(ddx(uv)),length(ddy(uv)));
    float close=1-smoothstep(.007,.039,footprint);
    float medium=1-smoothstep(.026,.135,footprint);
    float cloud=Grain(uv*.63)-.5;
    float pits=GrainHash(floor(uv*76))-.5;
    float rough=Grain(uv*6.3)-.5;
    float value=1+cloud*.172+rough*.084*medium;
    // On generated city faces the fallback block colour repeats part of
    // the texture's own value. Recover luminance without changing its hue.
    float gain=1/max(.252,input.shape.x);
    float relief=.057;
    float stain=0;
    float3 bevel=0;
    [branch] if (slot<=116 && slot!=105)
    {
        // Softer gilded aggregate and long polished runs, parallel to traffic.
        float2 along=frac(slot*.5)>.25 ? uv : uv.yx;
        float tracks=Grain(along*float2(4.65,.39));
        float tire=smoothstep(.44,.89,tracks+rough*.21);
        float marking=slot>=109 && slot<=114 ? 1 : 0;
        float chalk=marking*smoothstep(.26,.64,max(o.Color.r,o.Color.g));
        value+=.069-tire*.171+(.56-.28*chalk)*pits*close;
        value-=chalk*smoothstep(.26,.53,rough+pits*.42)*.31*medium;
        value*=lerp(1,gain,.93*saturate(1.1-(input.shape.x-input.shape.y)*2));
        stain=saturate((.4-tracks+cloud)*.46);
        relief=.149;
        o.Normal.w=saturate(o.Normal.w-wear*tire*.063*(1-chalk));
    }
    else if(slot>=123)
    {
        // Match the generated pack UVs. Preserve individual colours on
        // the stock shelves and plaques, including their original signs.
        float2 tile=frac(input.texcoord/materialUV.xy);
        tile.y=1-tile.y;
        if(slot==123)
        {
            float slat=frac(tile.y*16);
            float shade=1-smoothstep(.013,.23,slat);
            value*=1+close*(.27*slat-.33*shade);
            bevel=input.binormal*(.32*shade-.116);
        }
        else if(slot==124)
        {
            float shelf=frac(tile.y*4);
            float led=1-smoothstep(.095,.178,shelf);
            float lit=saturate(o.BlockInfo.b*2);
            value*=lerp(1,gain,.84)*(1+medium*(.21*led*lit-.078*shelf));
            o.BlockInfo.b=saturate(o.BlockInfo.b+wear*lit*led*.12*medium);
        }
        else
        {
            float2 edge=min(tile,1-tile);
            float rim=min(edge.x,edge.y);
            value*=lerp(1,min(2.17,gain),.61);
            value*=1+medium*(.13*smoothstep(.008,.024,rim)-.23*(1-smoothstep(.013,.037,rim)));
        }
        relief=.017;
    }
    else
    {
        // Concrete control joints and soft rain streaks. Fade fine detail as
        // soon as the groove becomes narrower than a pixel.
        float run=Grain(uv*float2(7.25,.48));
        float2 seam=abs(frac(uv+.5)-.5);
        float margin=min(seam.x,seam.y);
        float seamLine=1-smoothstep(.004,.014+footprint*.38,margin+rough*.006);
        float chips=(1-smoothstep(.008,.052,margin))*saturate(.36-rough*1.8);
        float concrete=slot==105 || slot==118 ? 1 : 0;
        float panel=concrete+((slot==119 || slot==120 || slot==121) ? .64 : 0);
        float drift=(GrainHash(floor(uv))-.5)*panel;
        value+=drift*.127+close*pits*.18;
        value-=medium*(seamLine*.39+chips*.17)*panel;
        value+=close*(1-smoothstep(0,.019,abs(margin-.018)))*panel*.087;
        stain=saturate((.53-run+cloud*.32)*(.38+chips*.4));
        value-=stain*.245;
        value*=lerp(1,min(gain,1.86),.68);
        if (slot==117)
        {
            // Align firing variations and chipped edges with the running
            // bond in SimCity's four-by-eight clinker tile.
            float2 tile=input.texcoord/materialUV.xy*float2(4,-8);
            tile.x+=.5*floor(tile.y);
            float2 offset=frac(tile+.5)-.5;
            float2 lip=1-smoothstep(float2(.013,.026),float2(.071,.142),abs(offset));
            bevel=-(input.tangent*sign(offset.x)*lip.x+input.binormal*sign(offset.y)*lip.y)*.33;
            value*=.93+(GrainHash(floor(tile)+floor(uv*.5))-.5)*.207;
            value-=.076*max(lip.x,lip.y)*close;
        }
        if (slot==122) { value=lerp(1,value,.38); relief=.011; }
    }
    float3 tint=value*(1+stain*float3(.039,.002,-.058));
    o.Color.rgb*=lerp(float3(1,1,1),tint,wear);
    float3 normal=o.Normal.xyz*2-1;
    normal+=wear*(relief*(input.tangent*pits+input.binormal*(rough-pits*.4))+bevel)*close;
    o.Normal.xyz=normalize(normal)*.5+.5;
    return o;
}

BlockPSOut DetailBump(BumpBlockVSOut input,float4 albedo,float4 normalColor)
{
    BlockPSOut o;
    float3 n=normalize(input.normal);
    float3 dx=ddx(input.detail.xyz),dy=ddy(input.detail.xyz);
    float2 u=ddx(input.texcoord),v=ddy(input.texcoord);
    float orientation=sign(u.x*v.y-u.y*v.x);
    float3 tangent=dx*v.y-dy*u.y;
    float3 bitangent=dy*u.x-dx*v.x;
    tangent-=n*dot(n,tangent);
    bitangent-=n*dot(n,bitangent);
    float tx=dot(tangent,tangent),ty=dot(bitangent,bitangent);
    float kind=DetailKind(input.detail.w);
    if(IsSpray(kind))
    {
        float4 color=SpraySample(input.shape,kind,DetailSeed(input.detail.w));
        clip(color.a-.5);
        albedo.rgb=(kind==22 ? input.color.rgb : albedo.rgb)*color.rgb;
    }
    else if(kind!=11 && orientation!=0 && min(tx,ty)>1.e-15)
    {
        float3 bump=normalColor.rgb*2-1;
        n=normalize(n*max(.001,bump.z)+orientation*(tangent*(bump.x*rsqrt(tx))+bitangent*(bump.y*rsqrt(ty))));
    }
    o.Color=albedo;
    o.Normal=float4(n*.5+.5,normalColor.w);
    o.BlockInfo=float4(input.depth.rgb,g_parameter0.z);
    o.Depth=float4(input.depth.a,0,0,1);
    return o;
}

BlockPSOut DetailSurface(BasicBlockVSOut input)
{
    BlockPSOut o;
    float3 p=input.detail.xyz;
    p.xz=SurfaceXZ(p.xz);
    float tag=floor(input.detail.w+.5);
    bool post=tag>=128;
    if(post) tag-=128;
    float kind=tag-32*floor(tag/32);
    float3 n=normalize(input.normal*2-1);
    float3 axis=abs(n);
    float2 uv=axis.y>.65 ? p.xz : float2(axis.x>axis.z ? p.z : p.x,p.y);
    // Never bake a style into the cached geometry. At zero wear the
    // authored surface uses its original sampler, tint and mesh normal.
    float wear=saturate(g_parameter0.y);
    bool sprite=kind==11 || IsSpray(kind);
    float seed=DetailSeed(input.detail.w);
    bool roots=kind==1 && seed>.75;
    DETAIL_BRANCH if(wear<=0 && tag<32 && !sprite && kind!=15)
    {
        o.Color=tex2D(tex0Sampler,input.sourceUV)*input.color;
        o.Normal=float4(n*.5+.5,1);
        o.BlockInfo=float4(input.depth.rgb,max(g_parameter0.z,0));
        o.Depth=float4(input.depth.a,0,0,1);
        return o;
    }
    // Read the same live texture and vertex tint as BasicBlockPS. No
    // texture names, file lookups or replacement maps are baked into a mesh.
#ifdef PARA_FL_9_3
    // Use the original pack sample instead of procedural surface wear.
    float3 pigment=tex2D(tex0Sampler,input.sourceUV).rgb;
#else
    bool turfTile=kind==1 && g_parameter0.w<=-8 && g_parameter0.w>=-128 && (tag<32 || tag>=64);
    float3 pigment=float3(1,1,1);
    [branch] if(!turfTile) pigment=PackColor(input.sourceUV,p,kind,post);
#endif
    float3 albedo=pigment*input.color.xyz;
    float3 base=tag>=32 && tag<64 ? input.color.xyz : albedo;
    float rough=.82;
    float close=1-smoothstep(10,38,input.depth.a);
    DETAIL_BRANCH if(sprite && kind!=11)
    {
        float4 sampleColor=SpraySample(input.texcoord,kind,seed);
        clip(sampleColor.a-.5);
        // The roots of reeds and planter foliage are not grass blocks.
        // Borrow the live turf tile when present, including its pack style.
        if(g_parameter0.w>0 && g_parameter0.z<=-8 && (kind==21 || kind==20 || kind==16))
            base=tex2D(tex1Sampler,float2(.12,.29)+seed*float2(.29,.137)).rgb*input.color.rgb;
        base*=sampleColor.rgb;
        if(kind==22 || (kind==17 && sampleColor.b>.5)) base=sampleColor.rgb*input.color.rgb;
        if(post) base*=float3(1.38,.91,.77);
    }
    else if(kind==11)
        base*=lerp(.39,1.23,1-input.texcoord.y)*(.77+.41*seed);
#ifndef PARA_FL_9_3
    else if(tag<32 || tag>=64)
    {
        float2 s=uv;
        bool ground=kind<=4 || kind==12 || kind==18;
        // The normals that make a slope smooth can point up even on a
        // vertical triangle beside a pinned door or tree. Include the
        // actual triangle when projecting soil and shoreline deposits.
        float3 projection=axis;
        if(ground)
        {
            float3 plane=abs(cross(ddx(input.detail.xyz),ddy(input.detail.xyz)));
            projection=normalize(axis+.83*plane*rsqrt(max(1.e-15,dot(plane,plane))));
        }
        // Cross-fade independent planes on slopes. Interpolating the
        // coordinates themselves would stretch grains along the shoreline.
        if(ground) s=p.xz+p.y*float2(.13,.09);
        float macro=Grain(s*.47);
        float stain=Grain(s*2.7+macro*.9);
        float detail=Grain(s*14.0+stain);
        float pore=Grain(s*65.0);
        float grain=lerp(detail,pore,.52*close);
        float relief=(detail-.5)*.007+(pore-.5)*.002;
        base*=.64+.32*stain+.35*grain;
        float turf=0, beach=0;
        [branch] if(ground)
        {
            float3 w=axis*axis;
            float2 yz=p.zy+float2(4.1,8.7),xy=p.xy+float2(8.4,2.1);
            float chip=Grain(p.zy*4.0+p.x*float2(-1.8,3.1)+detail*.6);
            stain=dot(w,float3(Grain(yz*3),stain,Grain(xy*3)));
            detail=dot(w,float3(Grain(yz*14),detail,Grain(xy*14)));
            pore=dot(w,float3(Grain(yz*65),pore,Grain(xy*65)));
            grain=lerp(detail,pore,.52*close);
            base=input.color.xyz*(.72+.22*stain+.29*grain);
            float3 soilPigment=pigment;
            float mottled=macro*.45+.55*stain;
            base*=lerp(float3(.81,.79,.74),float3(1.23,1.20,1.17),mottled);
            base*=.84+.32*chip;
            relief=(chip-.5)*.013+(stain-.5)*.026+(detail-.5)*.009+(pore-.5)*.0018;
            if(kind==1 || kind==2 || kind==4)
            {
                // Continuous turf, exposed earth and damp sand. The two
                // interpolated coverages come from the shared 8-cell corner.
                float breakup=.32*(detail-.5)+.19*(stain-.5)+.14*(pore-.5);
                turf=smoothstep(.12,.79,input.texcoord.x+breakup)
                    *smoothstep(.14,.74,min(n.y,projection.y)+breakup);
                beach=smoothstep(.05,.78,input.texcoord.y-breakup*.86);
                float straw=Grain(float2(s.x+s.y*.42,s.y)*float2(53,17)+stain*2);
                float partner=-g_parameter0.z;
                bool sandTile=kind==4 && g_parameter0.w>=8 && g_parameter0.w<=128;
                bool mixed=partner>=8 && sandTile && input.texcoord.x>.002;
                if(turfTile || mixed)
                {
                    // Both sides of the boundary evaluate the same weights
                    // and projections. All pigment comes from resident blocks.
                    float size=mixed ? partner : -g_parameter0.w;
                    float pad=.65/size;
                    float2 top=clamp(frac(p.xz+float2(.08,.11)*stain)*.5,pad,.5-pad);
                    float2 under=clamp(frac(s+float2(.12,.23)*macro)*.5,pad,.5-pad);
                    float3 turfColor,soil;
                    if(mixed)
                    {
                        turfColor=tex2D(tex1Sampler,top).rgb;
                        soil=tex2D(tex1Sampler,float2(.5,0)+under).rgb;
                    }
                    else
                    {
                        turfColor=PackSample(top,size);
                        soil=PackSample(float2(.5,0)+under,size);
                    }
                    float low=1-smoothstep(32,128,size);
                    float3 natural=lerp(turfColor,dot(turfColor,float3(.30,.59,.11)).xxx,.36);
                    turfColor=lerp(turfColor,natural*float3(.83,.93,.88),low);
                    soilPigment=lerp(soil,turfColor,turf);
                    if(roots)
                    {
                        float mulch=1-smoothstep(.32,.57,length(frac(p.xz)-.5)+.17*(grain-.5));
                        soilPigment=lerp(turfColor,soil,mulch);
                    }
                    else if(partner>=8 && input.texcoord.y>.002)
                    {
                        float2 shore=frac(s+float2(.43,.27)*stain+.14*detail);
                        float3 sand=mixed ? PackSample(shore,g_parameter0.w) : tex2D(tex1Sampler,shore).rgb;
                        soilPigment=lerp(soilPigment,sand,beach);
                    }
                }
                float3 grass=post ? float3(1.39,.91,.71) : float3(1,1,1);
                grass*=lerp(float3(.69,.82,.57),float3(1.10,1.14,.97),macro*.63+.37*grain);
                grass+=float3(.13,.09,.046)*smoothstep(.62,.9,straw)*close;
                float damp=smoothstep(.49,.86,stain+.2*(macro-.5));
                float3 beachColor=lerp(float3(1.04,1.02,.98),float3(.69,.67,.64),damp);
                beachColor+=.14*smoothstep(.71,.92,pore)*close;
                base*=lerp(lerp(float3(.90,.85,.78),beachColor,beach),grass,turf);
                rough=lerp(.86,.76-damp*.27,beach);
                if(seed>.002 && !roots)
                {
                    // The band follows nearby surface water, including
                    // excavated canals and changes at the edge of a chunk.
                    float level=floor(seed*256+.5)-.20;
                    float height=frac((p.y-level)/128+.5)*128-64;
                    float wet=1-smoothstep(.015,.29,height+.16*(stain-.5)+.07*(pore-.5));
                    base*=lerp(float3(1,1,1),float3(.62,.66,.69),wet);
                    rough=lerp(rough,.26+.09*detail,wet);
                }
                relief+=turf*(straw-.5)*.009;
            }
            // Water exposes fine beds of sediment in the steep bank.
            // On gentler ground scatter grit in patches. The particle
            // highlights, contact shadows and relief share one contour.
            if(kind!=12 && kind!=18 && turf<.998)
            {
                float exposed=1-turf;
                float steep=1-smoothstep(.36,.89,projection.y);
                float strata=p.y*5.1+chip*.49+stain*1.22+grain*.15;
                float split=1-smoothstep(.012,.14,abs(frac(strata)-.5));
                float bed=steep*exposed*(.37+.63*stain);
                base*=1+bed*(.17*sin(strata*6.28)-.26*split);
                relief-=bed*.012*split;
                float2 place=uv*float2(15,19)+.29*float2(stain,detail);
                float rock=GrainHash(floor(place));
                float2 center=frac(place)-.5+.29*(float2(rock,frac(rock*73))-.5);
                float d=dot(center,center)*(.73+.61*pore);
                float radius=.009+.049*frac(rock*13.51);
                float density=smoothstep(.53,.83,rock+.52*(stain-.5));
                float amount=close*exposed*density;
                float pebble=(1-smoothstep(.54,1.18,d/radius))*amount;
                float occlusion=(1-smoothstep(1,2.3,d/radius))*amount-pebble;
                float3 grit=lerp(base,base.ggg*float3(.94,.98,1.03),.57);
                base=lerp(base,grit*(.78+.57*frac(rock*41.7)),pebble)*(1-.21*occlusion);
                relief+=.0038*pebble-.001*occlusion;
            }
            if(kind==3 || kind==18)
            {
                float fleck=smoothstep(.68,.89,pore+.21*(detail-.5));
                base*=lerp(.81,1.19,smoothstep(.18,.74,stain))+.42*fleck*close;
                base*=lerp(float3(.73,.80,.90),float3(1.13,1.04,.96),chip);
                rough=.71+.21*stain;
                if(kind==18)
                {
                    base*=lerp(float3(.69,.73,.78),float3(1.29,1.21,1.06),seed);
                    rough=.48+.26*seed;
                }
            }
            base*=soilPigment;
        }
        [branch] if(kind==7 || kind==8 || kind==19)
        {
            // Long fibres bend around knots. Bark uses vertical fissures.
            float2 wood=(kind==8 || post) ? uv.yx : uv;
            float2 scaled=wood*float2(.36,1.78);
            float2 knot=frac(scaled)-.5;
            knot-=(float2(GrainHash(floor(scaled)),GrainHash(floor(scaled)+7))-.5)*.48;
            float warp=Grain(wood*float2(.9,4.8));
            float swell=exp(-44*dot(knot,knot));
            float radial=wood.y+.053*warp+.096*swell+.011*stain;
            float flow=Grain(float2(wood.x*3.2,radial*49));
            float ring=sin(radial*148+flow*3);
            float row=floor(wood.y*4);
            float run=wood.x*.231+GrainHash(float2(row,14.5));
            float layer=GrainHash(float2(row,floor(run)));
            float joint=smoothstep(.43,.49,abs(frac(wood.y*4)-.5));
            float cut=1-smoothstep(.0009,.0032,min(frac(run),1-frac(run)));
            float crack=smoothstep(.54,.89,flow+.21*detail);
            if(kind==7)
            {
                base*=.89+.23*layer+.07*ring*close+.22*(flow-.5)-.28*swell-.31*joint-.24*cut;
                if(post) base*=.83+.29*joint;
                base*=lerp(float3(.87,.82,.73),float3(1.09,1.12,1.14),stain);
                rough=.59+.21*layer;
                relief+=.006*flow-(post?.001:.011)*joint-.01*cut;
                if(!post && axis.y>.86)
                {
                    // Paired countersunk heads along a floor joist. Fade
                    // the metal and the recess together outside closeups.
                    float2 fastener=frac(wood*float2(.75,8)+float2(.19,0))-.5;
                    fastener*=float2(10.667,1);
                    float r2=dot(fastener,fastener);
                    float nearDeck=1-smoothstep(1.6,8,input.depth.a);
                    float socket=nearDeck*(1-smoothstep(.004,.016,r2));
                    float head=nearDeck*(1-smoothstep(.002,.005,r2));
                    base*=1-.63*socket+.35*head;
                    rough=lerp(rough,.28,head);
                    relief+=.002*head-.0035*socket;
                }
            }
            else if(kind==19)
            {
                float grainLine=Grain(float2(wood.x*.81,radial*47));
                float split=smoothstep(.68,.83,grainLine+.14*flow);
                base*=.95+.28*flow+.14*detail-.23*split-.32*swell;
                base=lerp(base,base.bgr*.39+base*.59,.43*macro);
                rough=.66+.18*warp;
                relief+=.007*ring+.005*flow-.014*split;
            }
            else
            {
                float ridges=Grain(p.xz*22+float2(.37,-.11)*p.y+stain*.34);
                float furrow=Grain(float2(wood.x*2.7,radial*26)+stain);
                float scale=smoothstep(.43,.71,furrow+flow*.21);
                float split=1-smoothstep(.07,.28,ridges+.18*(pore-.5));
                float moss=smoothstep(.64,.9,macro+.31*(detail-.5)+.1*stain);
                base*=.55+.36*flow+.28*detail+.31*scale-.21*crack+.44*ridges-.31*split;
                base*=lerp(float3(1.04,1.02,1.01),float3(.95,1.13,.83),moss);
                // Break low-resolution stripes into raised scales along
                // the cylindrical unwrap. A second, shorter set of cracks
                // runs across the ridges. Fade both beyond their footprint.
                float arc=g_parameter0.w<0 ? (input.sourceUV.x-.005)/.49 : input.sourceUV.x;
                float turn=Grain(p.xz*6.9+float2(.8,-.4)*p.y);
                float rib=arc*43+2.4*turn+.97*ridges+.46*detail;
                float vertical=abs(frac(rib)-.5);
                float across=abs(frac(p.y*2.81+GrainHash(float2(floor(rib+.5),4))+.63*turn+.41*grain)-.5);
                float lip=min(vertical,4.7*across);
                float barkCut=(1-smoothstep(.025,.21,lip))*smoothstep(.26,.79,detail+.28*ridges);
                float curl=smoothstep(.038,.15,lip)*(1-smoothstep(.15,.4,lip));
                float nearBark=1-smoothstep(3,12,input.depth.a);
                float flake=Grain(float2(rib*2.9,p.y*12)+.68*pore);
                base*=1+nearBark*(.09*curl-.27*barkCut+.53*(flake-.5));
                rough=.88;
                relief+=.031*flow+.034*scale-.021*crack+.031*ridges-.021*split;
                relief+=nearBark*(.006*curl-.011*barkCut+.006*flake);
                if(seed>.002)
                {
                    // Humus at a root flare, a narrower damp band on
                    // pilings. Only the ring next to the contact is marked.
                    bool rooted=seed>.75;
                    float level=floor(seed*256+.5)-.20;
                    float height=rooted ? frac(p.y) : frac((p.y-level)/128+.5)*128-64;
                    float foot=1-smoothstep(.018,rooted?.54:.235,height+.23*(stain-.5)+.09*(pore-.5));
                    base*=lerp(float3(1,1,1),float3(.51,.66,.53),foot);
                    rough=lerp(rough,rooted?.78:.37,foot);
                }
            }
        }
        [branch] if(kind==5 || kind==6 || kind==10)
        {
            float2 course=uv;
            if(kind==10) course=float2(axis.x>axis.z?p.z:p.x,p.y);
            course*=kind==5?float2(2,4):kind==6?float2(2,2):float2(3,3);
            if(kind!=10) course.x+=frac(floor(course.y)*.5);
            float2 edge=abs(frac(course)-.5);
            float edgeNoise=.049*(grain-.5)+.02*(pore-.5);
            float joint=smoothstep(.444,.49,max(edge.x,edge.y)+edgeNoise);
            float unitTone=GrainHash(floor(course));
            float fired=GrainHash(floor(course)+float2(2,51));
            base*=.83+.27*unitTone;
            base*=lerp(float3(.88,.89,.87),float3(1.11,1.09,1.03),stain);
            if(kind==10)
            {
                float ash=Grain(s*.71+float2(9.1,.4))+.25*(stain-.5);
                base*=lerp(float3(.84,.91,1),float3(1.11,1.16,1.03),fired);
                base=lerp(base,base*float3(.59,.77,.60),smoothstep(.58,.86,ash));
                joint=smoothstep(.446,.493,max(edge.x,edge.y)+.56*edgeNoise);
                base*=1-.43*joint;
                rough=.58+.23*grain;
            }
            else
            {
                float pits=smoothstep(.59,.82,pore+.14*(grain-.5));
                base*=1-.24*close*pits;
                float3 mortar=lerp(albedo,dot(albedo,float3(.30,.59,.11)).xxx,.56)*(.68+.47*grain);
                if(kind==5) base*=lerp(float3(.92,.76,.68),float3(1.04,1.15,1.19),fired);
                if(kind==6 && axis.y>.71)
                {
                    mortar*=.35+.41*grain;
                    joint=smoothstep(.452,.493,max(edge.x,edge.y)+.08*(grain-.5));
                    base*=lerp(float3(.75,.84,.72),float3(1.06,1.02,1.07),macro);
                }
                base=lerp(base,mortar,joint*.84);
                rough=.86-.14*grain;
                relief-=pits*.003;
            }
            relief+=.008*detail-.012*joint;
        }
        if(kind==5 || kind==6 || kind==7 || kind==19)
        {
            // Rain darkens the foot of timber and masonry. Paving takes
            // its moss from the soil-facing side, not every tile seam.
            float streaks=Grain(float2(uv.x*18,uv.y*1.77)+.28*detail);
            float landing=input.texcoord.x;
            float drip=input.texcoord.y;
            float wet=smoothstep(.57,.97,landing+.27*(stain-.5)+.15*(streaks-.5));
            float edge=smoothstep(.72,1,drip);
            float patina=smoothstep(.27,.82,drip)*smoothstep(.47,.89,streaks+.18*(stain-.5));
            float moss=smoothstep(.55,.88,grain*.58+detail*.42+.23*macro)*wet;
            base*=1-.31*wet-.17*patina-.24*edge;
            base=lerp(base,base.ggg*float3(.82,1.09,.61),moss*.72);
            relief+=.006*moss-.003*wet;
            rough=lerp(rough,.42+.19*stain,wet);
        }
        // Surface-gradient bump mapping, in block units. No tangent basis
        // or extra vertex stream is needed on sloping or bevelled surfaces.
        // Differentiate the physical surface, never the mirrored texture.
        float3 dx=ddx(input.detail.xyz),dy=ddy(input.detail.xyz);
        float3 r1=cross(dy,n),r2=cross(n,dx);
        float det=dot(dx,r1);
        float3 g=sign(det)*(ddx(relief)*r1+ddy(relief)*r2);
        float3 slope=g/max(abs(det),.000001);
        // Let the player's high resolution artwork carry fine detail.
        wear*=1-.75*smoothstep(128,256,abs(g_parameter0.w));
        n=normalize(n-.64*wear*close*slope*rsqrt(1+dot(slope,slope)));
        rough+=(grain-.5)*.21;
        [branch] if(wear<1)
        {
            base=lerp(tex2D(tex0Sampler,input.sourceUV).rgb*input.color.xyz,base,wear);
            rough=lerp(.84,rough,wear);
        }
        if(tag>=64)
        {
            float2 border=abs(frac(uv)-.5);
            base=lerp(base,float3(.98,.70,.13),smoothstep(.478,.498,max(border.x,border.y)));
        }
    }
#endif
    DETAIL_BRANCH if(kind==14 && tag<32)
    {
        // The card runs bottom to top along x, and across one pane
        // along y. Keep the glowing centre away from the cold frame.
        // The light block's own pigment supplies the emission colour.
        float2 q=2*input.texcoord-1;
        float rim=smoothstep(.83,.98,max(abs(q.x),abs(q.y)));
        float facing=dot(n,mul(float3(0,0,1),(float3x3)mWorldView));
        float core=saturate(1-q.x*q.x-.08*q.y*q.y)*(.18+.82*facing*facing);
        float film=wear*(1-.75*smoothstep(128,256,abs(g_parameter0.w)));
        base*=lerp(1,(.41+1.21*core)*(1-.63*rim*close),film);
        rough=lerp(rough,.19,film);
    }
    if(kind==15) { base*=.35; rough=.34; }
    o.Color=float4(saturate(base),1);
    // The shared composite reads inverse specularity from normal alpha.
    float gloss=1-saturate(rough);
    o.Normal=float4(n*.5+.5,1-(.006+.51*gloss*gloss));
    o.BlockInfo=float4(input.depth.rgb,0);
    o.Depth=float4(input.depth.a,0,0,1);
    return o;
}
