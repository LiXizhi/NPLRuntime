#include "wet_glass.h"
// x is rain strength, y is crosswind in m/s, z is animation time.
float4 wetGlassWeather;
// Author: LiXizhi@yeah.net
// Date: 2015/5/22
// Desc: block max model shader.

////////////////////////////////////////////////////////////////////////////////
//  Per frame parameters
float4 bmaxCategory : ConstVector1;
float4x4 mWorldViewProj : worldviewprojection;
float4x4 mWorldView: worldview;
float4x4 mWorld: world;

float3	colorDiffuse:materialdiffuse;
float3	colorAmbient:ambientlight;
/** x is sun light strength, y is block light strength. */
float3	BlockLightStrength: LightStrength;
float g_opacity : opacity = 1.0;

// block material params
float4 materialUV	: materialUV;
float4 materialBaseColor : materialBaseColor;
float4 materialEmissiveColor : materialEmissiveColor;
float materialMetallic : materialMetallic;
float materialHasNormal : materialHasNormal = -1.0;
float materialRoughness : materialRoughness;
float materialSpecular : materialSpecular;


// texture 0
texture tex0 : TEXTURE;
sampler tex0Sampler: register(s0) = sampler_state
{
	Texture = <tex0>;

	MinFilter = POINT;
	MagFilter = POINT;
};

// texture 1
texture tex1 : TEXTURE;
sampler tex1Sampler: register(s1) = sampler_state
{
	Texture = <tex1>;
	AddressU = wrap;
	AddressV = wrap;
	MagFilter = Linear;
	MinFilter = Linear;
	MipFilter = Linear;
};

// normal map
texture tex2 : TEXTURE;
sampler normalSampler = sampler_state
{
	texture = <tex2>;
	AddressU = wrap;
	AddressV = wrap;
	MagFilter = Linear;
	MinFilter = Linear;
	MipFilter = Linear;
};

struct VSOut
{
	float4 pos	:POSITION;
	float4 color			: TEXCOORD0;		// diffuse color
	float3 normal				: TEXCOORD1;		
};

VSOut MainVS(float4 pos		: POSITION,
	float3	Norm : NORMAL,
	half4 color : COLOR0
	)
{
	VSOut output;
	output.pos = mul(pos, mWorldViewProj);
	// camera space position
	float4 cameraPos = mul(pos, mWorldView);

	// world space normal
	float3 worldNormal = normalize(mul(Norm, (float3x3)mWorld));
	output.normal = worldNormal*0.5 + 0.5;

	output.color.xyz = color.rgb * colorDiffuse;

	// calculate the fog factor
	output.color.w = cameraPos.z;
	return output;
}

struct BlockPSOut
{
	// standard color
	float4 Color	: COLOR0;
	// r is 32bits depth
	float4 Depth	: COLOR1;
	// r is category id, g is sun light, b is block light
	float4 BlockInfo : COLOR2;
	float4 Normal : COLOR3;
};

BlockPSOut MainPS(VSOut input)
{
	BlockPSOut output;
	output.Color = float4(input.color.rgb, g_opacity);
	// Glass tints the color target while preserving the surface behind it in the G-buffer.
	float coverage = bmaxCategory.x == 73.0 ? 0.0 : 1.0;
	float category = bmaxCategory.x == 50.0 ? 50.0 / 255.0 : 1.0;
	output.BlockInfo = float4(category, BlockLightStrength.x, BlockLightStrength.y, coverage);
	output.Depth = float4(input.color.w, 0, 0, coverage);
	output.Normal = float4(input.normal.xyz, bmaxCategory.x == 50.0 ? 0.25 : coverage);
	return output;
}

#ifdef REALWORLD_MODELS
#include "realworld_coat.h"

CoatVSOut CoatVS(float4 pos : POSITION, float3 norm : NORMAL, half4 color : COLOR0)
{
	VSOut base=MainVS(pos,norm,color);
	CoatVSOut o;
	o.pos=base.pos;
	o.color=base.color;
	o.normal=base.normal;
	o.rest=FinishRest(pos.xyz,color.a);
	return o;
}

// The paint layer belongs to generated parts only. Use the existing scene
// sunlight, diffuse lighting and deferred highlights without a reflection map.
struct PaintVSOut
{
	float4 pos : POSITION;
	float4 color : TEXCOORD0;
	float3 normal : TEXCOORD1;
	float3 ray : TEXCOORD2;
};

PaintVSOut PaintVS(float4 pos : POSITION, float3 norm : NORMAL, half4 color : COLOR0)
{
	VSOut base = MainVS(pos,norm,color);
	PaintVSOut o;
	o.pos = base.pos;
	o.color = base.color;
	o.normal = base.normal;
	o.ray = mul(pos,mWorld).xyz-vPaintEye.xyz;
	return o;
}

BlockPSOut PaintPS(PaintVSOut input)
{
	VSOut base;
	base.pos=input.pos;
	base.color=input.color;
	base.normal=input.normal;
	BlockPSOut o=MainPS(base);
	float3 n=normalize(2.0*input.normal-1.0);
	o.Color.rgb=PaintLobe(o.Color.rgb,input.ray,n,BlockLightStrength.x);
	o.BlockInfo.x=1;
	o.Normal=float4(n*.5+.5,.63);
	return o;
}
#endif
struct WetGlassVSOut
{
	float4 pos	: POSITION;
	float4 color	: TEXCOORD0;
	float3 normal	: TEXCOORD1;
	float2 paneUV	: TEXCOORD2;
};

WetGlassVSOut WetGlassVS(float4 pos : POSITION,
	float3 Norm : NORMAL,
	half4 color : COLOR0)
{
	WetGlassVSOut output;
	output.pos = mul(pos, mWorldViewProj);
	float4 cameraPos = mul(pos, mWorldView);
	float3 worldNormal = normalize(mul(Norm, (float3x3)mWorld));
	output.normal = worldNormal * 0.5 + 0.5;
	output.color.xyz = color.rgb * colorDiffuse;
	output.color.w = cameraPos.z;
	output.paneUV = WetGlassPaneUVFromNormal(pos.xyz, Norm);
	return output;
}

BlockPSOut WetGlassPS(WetGlassVSOut input)
{
	BlockPSOut output;
	output.Color = float4(input.color.rgb, g_opacity);
	if (wetGlassWeather.x > 0.0 && input.color.w < 5.0)
	{
		float3 n = input.normal * 2.0 - 1.0;
		float bead = WetGlassCoverage(input.paneUV, n, wetGlassWeather.y, wetGlassWeather.z,
			wetGlassWeather.x * (1.0 - smoothstep(1.0, 5.0, input.color.w)));
		output.Color.rgb = lerp(output.Color.rgb, float3(0.77, 0.85, 0.92), bead * 0.65);
		output.Color.a = max(output.Color.a, bead * 0.85);
	}
	output.BlockInfo = float4(1.0, BlockLightStrength.x, BlockLightStrength.y, 0.0);
	output.Depth = float4(input.color.w, 0.0, 0.0, 0.0);
	output.Normal = float4(input.normal.xyz, 0.0);
	return output;
}


struct MaterialVSOut
{
	float4 pos		: POSITION;
	float4 color	: COLOR0;
	float2 texcoord : TEXCOORD0;
	float3 normal   : TEXCOORD1;
	float3 tangent  : TEXCOORD2;
	float3 binormal : TEXCOORD3;
};

MaterialVSOut MaterialMainVS(float4 pos		: POSITION,
	float3	Norm : NORMAL,
	half4 color : COLOR0
)
{
	MaterialVSOut output;
	output.pos = mul(pos, mWorldViewProj);
	// camera space position
	float4 cameraPos = mul(pos, mWorldView);

	// world space normal
	float3 worldNormal = normalize(mul(Norm, (float3x3)mWorld));
	
	output.color.xyz = color.rgb * colorDiffuse;

	// calculate the fog factor
	output.color.w = cameraPos.z;

	float3 worldblockPos = mul(pos.xyz, (float3x3)mWorld).xyz;
	float3 normal = worldNormal;
	float3 binormal;
	float3 tangent;
	if (normal.x > 0.5) {
		//  1.0,  0.0,  0.0
		tangent = (float3(0.0, 0.0, -1.0));
		binormal = (float3(0.0, -1.0, 0.0));
		output.texcoord = worldblockPos.zy;
	}
	else if (normal.x < -0.5) {
		// -1.0,  0.0,  0.0
		tangent = (float3(0.0, 0.0, 1.0));
		binormal = (float3(0.0, -1.0, 0.0));
		output.texcoord = float2(32000.0 - worldblockPos.z, worldblockPos.y);
	}
	else if (normal.y > 0.5) {
		//  0.0,  1.0,  0.0
		tangent = (float3(1.0, 0.0, 0.0));
		binormal = (float3(0.0, 0.0, 1.0));
		output.texcoord = worldblockPos.xz;
	}
	else if (normal.y < -0.5) {
		//  0.0, -1.0,  0.0
		tangent = (float3(1.0, 0.0, 0.0));
		binormal = (float3(0.0, 0.0, 1.0));
		output.texcoord = float2(32000.0 - worldblockPos.x, worldblockPos.z);
	}
	else if (normal.z > 0.5) {
		//  0.0,  0.0,  1.0
		tangent = (float3(1.0, 0.0, 0.0));
		binormal = (float3(0.0, -1.0, 0.0));
		output.texcoord = float2(32000.0 - worldblockPos.x, worldblockPos.y);
	}
	else if (normal.z < -0.5) {
		//  0.0,  0.0, -1.0
		tangent = (float3(-1.0, 0.0, 0.0));
		binormal = (float3(0.0, -1.0, 0.0));
		output.texcoord = worldblockPos.xy;
	}
	output.texcoord += materialUV.zw;
	output.tangent = tangent;
	output.binormal = binormal;

	if (materialHasNormal > 0.5 || (materialHasNormal < 0.0 && materialMetallic > 0.1))
	{
		output.normal = normal;
	}
	else
	{
		output.normal = Norm * 0.5 + 0.5;
	}

	return output;
}

BlockPSOut MaterialMainPS(MaterialVSOut input)
{
	BlockPSOut o;
	
	float2 uv = (input.texcoord - floor(input.texcoord / materialUV.xy)*materialUV.xy) / materialUV.xy;
	uv.y = 1.0 - uv.y;

	float4 albedoColor = tex2D(tex0Sampler, uv);
	albedoColor = albedoColor * materialBaseColor;

	//o.Color = float4(albedoColor.xyz * input.color.xyz, g_opacity);
	o.Color = float4(albedoColor.xyz, g_opacity);

	o.BlockInfo = float4(1, BlockLightStrength.x, BlockLightStrength.y, 1);
	o.Depth = float4(input.color.w, 0, 0, 1);

	if (materialEmissiveColor.a > 0)
	{
		float4 emissiveColor = tex2D(tex1Sampler, uv);
		emissiveColor.rgb *= materialEmissiveColor.rgb;
		emissiveColor.a *= materialEmissiveColor.a;
		o.Color.rgb = lerp(o.Color.rgb, emissiveColor.rgb, emissiveColor.a);
		o.BlockInfo.b = clamp(o.BlockInfo.b + emissiveColor.a, 0, 1.0);
	}

	float invSpec = 1.0 - saturate(materialSpecular) * (1.0 - 0.75 * saturate(materialRoughness));
	if (materialHasNormal > 0.5 || (materialHasNormal < 0.0 && materialMetallic > 0.1))
	{
		float3 normal = input.normal.xyz;
		// tagent to world space row major matrix
		float3x3 tbnMatrix = float3x3(input.tangent, input.binormal, normal);

		// normal map 
		float4 normalColor = tex2D(normalSampler, uv);
		float3 bumpNormal = mul((normalColor.xyz * 2.0 - 1.0), tbnMatrix);
		normal = normalize(bumpNormal);
		normal = normal * 0.5 + 0.5;
		o.Normal = float4(normal.xyz, normalColor.w * invSpec);
	}
	else
	{
		o.Normal = float4(input.normal.xyz, invSpec);
	}
	if (materialMetallic > 0.1) o.BlockInfo.r = 50.0 / 255.0;
	return o;
}


////////////////////////////////////////////////////////////////////////////////
//
//                              shadow map : VS and PS
//
////////////////////////////////////////////////////////////////////////////////

void VertShadow(float4 Pos		: POSITION,
float3	Norm : NORMAL,
half4 color : COLOR0,
out float4 oPos : POSITION,
out float2 Depth : TEXCOORD1)
{
	oPos = mul(Pos, mWorldViewProj);
	Depth.xy = oPos.zw;
}

float4 PixShadow(float2 Depth : TEXCOORD1) : COLOR
{
	return float4(Depth.x, 0.0, 0.0, 1.0);
}

technique SimpleMesh_vs20_ps20
{
	pass P0
	{
		VertexShader = compile vs_2_0 MainVS();
		PixelShader = compile ps_2_0 MainPS();
		FogEnable = false;
	}
	pass P1
	{
		VertexShader = compile vs_2_0 MaterialMainVS();
		PixelShader = compile ps_2_0 MaterialMainPS();
		FogEnable = false;
	}
	pass P2
	{
		VertexShader = compile vs_3_0 WetGlassVS();
		PixelShader = compile ps_3_0 WetGlassPS();
		FogEnable = false;
	}
#ifdef REALWORLD_MODELS
	pass P3
	{
		VertexShader = compile vs_3_0 CoatVS();
		PixelShader = compile ps_3_0 CoatPS();
	}

	pass P4
	{
		VertexShader = compile vs_3_0 CoatVS();
		PixelShader = compile ps_3_0 ScalePS();
	}

	pass P5
	{
		VertexShader = compile vs_3_0 PaintVS();
		PixelShader = compile ps_3_0 PaintPS();
		FogEnable = false;
	}
#endif
}

technique GenShadowMap
{
	pass p0
	{
		VertexShader = compile vs_2_a VertShadow();
		PixelShader = compile ps_2_a PixShadow();
		FogEnable = false;
	}
	pass p1
	{
		VertexShader = compile vs_2_a VertShadow();
		PixelShader = compile ps_2_a PixShadow();
		FogEnable = false;
	}
}
