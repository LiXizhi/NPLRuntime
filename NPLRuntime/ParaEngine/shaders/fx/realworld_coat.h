// Shared by opt-in rigid and skinned effects. Profiles use bind-space
// units and their original follicle weights. Artist-tagged drawings use
// one normalized span regardless of their voxel pitch.
struct CoatVSOut
{
	float4 pos : POSITION;
	float4 color : TEXCOORD0;
	float3 normal : TEXCOORD1;
	float4 rest : TEXCOORD2;
};

float4 FinishRest(float3 p, float alpha)
{
	// Drawing eyes and bare patches use alpha 254. Opacity is supplied
	// separately by the object. Existing profile weights remain unchanged.
	return bmaxCategory.y>0 ? float4(p*bmaxCategory.y,saturate(1.0-255.0*(1.0-alpha))) : float4(p,255.0*(1.0-alpha));
}

float CoatHash(float2 p)
{
	float3 q = frac(p.xyx*float3(.1031,.103,.0973));
	q += dot(q, q.yzx + 33.33);
	return frac((q.x+q.y)*q.z);
}

float CoatNoise(float2 p)
{
	float2 a = floor(p);
	float2 f = frac(p);
	f = f*f*(3.0-2.0*f);
	float x = lerp(CoatHash(a), CoatHash(a+float2(1,0)), f.x);
	float y = lerp(CoatHash(a+float2(0,1)), CoatHash(a+float2(1,1)), f.x);
	return lerp(x,y,f.y) - .5;
}

BlockPSOut CoatPS(CoatVSOut input)
{
	VSOut base;
	base.pos = input.pos;
	base.color = input.color;
	base.normal = input.normal;
	BlockPSOut o = MainPS(base);
	// Two oblique projections give a continuous direction across flanks,
	// head and limbs. Fade frequencies above the screen sampling rate.
	float3 p = input.rest.xyz;
	float coat = saturate(input.rest.w)*(1.0+bmaxCategory.z);
	float vertical = saturate((input.rest.w-1.0)*.125);
	float pixel = max(length(ddx(p)), length(ddy(p)));
	float2 side = float2(p.x + .28*p.y, p.y - .33*p.x + .43*p.z);
	float2 back = float2(p.x + .63*p.y, p.z + .21*p.y - .13*p.x);
	float2 limb = float2(p.y+.28*p.z, p.x+.38*p.z-.16*p.y);
	float curl = CoatNoise(side*float2(30,68));
	float tuft = CoatNoise(back*float2(59,171) + curl*.64);
	float2 shift = curl*.92+tuft*.54;
	float strand = lerp(CoatNoise(side*float2(87,441) + shift),
		CoatNoise(limb*float2(82,424) + shift),vertical);
	float fine = 1.0-smoothstep(.0016,.0057,pixel);
	float middle = 1.0-smoothstep(.005,.014,pixel);
	float gain = ((curl*.068+tuft*.129)*middle + strand*.246*fine)*coat;
	o.Color.rgb *= 1.0 + gain;
	float3 n = input.normal*2.0-1.0;
	o.Normal.xyz = normalize(n+float3(.087*tuft*middle*coat,gain*.45,-gain*.29))*.5+.5;
	return o;
}

// Rows of overlapping scales in bind space. Fade the relief at subpixel
// size and let deferred lighting handle the highlights as the fish turns.
BlockPSOut ScalePS(CoatVSOut input)
{
	VSOut base;
	base.pos=input.pos;
	base.color=input.color;
	base.normal=input.normal;
	BlockPSOut o=MainPS(base);
	float3 p=input.rest.xyz;
	float2 uv=float2(p.x*66.0,(p.y+.38*abs(p.z)-.127*p.x)*89.0);
	float weight=saturate(input.rest.w)*(1.0+bmaxCategory.z)*(1-smoothstep(.24,.76,max(length(ddx(uv)),length(ddy(uv)))));
	uv.x+=.5*frac(.5*floor(uv.y))*2;
	float2 f=frac(uv)-.5;
	float arc=frac(f.x+1.456*f.y*f.y+.634);
	float edge=1-smoothstep(.018,.174,min(arc,1-arc));
	float fleck=CoatHash(floor(uv))-.5;
	float gain=weight*(.17*fleck+.14*(arc-.5)-.234*edge);
	o.Color.rgb*=1+gain;
	o.Color.rgb+=weight*float3(.017,.037,.048)*saturate(.8-arc+fleck);
	float3 n=input.normal*2-1;
	o.Normal.xyz=normalize(n+weight*float3(.141*(arc-.5),f.y*.124,.087*fleck))*.5+.5;
	return o;
}
