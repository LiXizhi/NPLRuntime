// Author: LiXizhi
// Desc: 2009/8/12

#define ALPHA_TESTING_REF  0.5
////////////////////////////////////////////////////////////////////////////////
//  Per frame parameters
float4x4 mWorldViewProj: worldviewprojection;

////////////////////////////////////////////////////////////////////////////////
// per technique parameters
float4   g_fogParam : fogparameters; // (fogstart, fogrange, fogDensity, reserved)
float4    g_fogColor : fogColor;

// border offsets in unit space. 
float3    g_offsets;
// 1 for [0,1] clip depth, 2 for OpenGL [-1,1], 0 for the shifted fallback.
float g_selectionMask;
float4 g_maskTransform;
bool g_alphaBlending : alphablending;

// static branch boolean constants
bool g_bAlphaTesting	:alphatesting;

// texture 0
texture tex0 : TEXTURE; 
sampler tex0Sampler : register(s0) = sampler_state 
{
    texture = <tex0>;
};

struct Interpolants
{
  float4 positionSS			: POSITION;         // Screen space position
  float4 tex				: TEXCOORD0;        // texture coordinates
};

////////////////////////////////////////////////////////////////////////////////
//
//                              Vertex Shader
//
////////////////////////////////////////////////////////////////////////////////

Interpolants vertexShader(	float4	Pos			: POSITION,
							float3	Norm		: NORMAL,
							float2	Tex			: TEXCOORD0)
{
	Interpolants o = (Interpolants)0;
	// screen space position
	o.positionSS = 	mul(Pos, mWorldViewProj);
	o.tex.xy = Tex;
	o.tex.zw = o.positionSS.zw;
	if (g_selectionMask > 0.5)
		o.positionSS.xy = o.positionSS.xy * g_maskTransform.xy + o.positionSS.w * g_maskTransform.zw;
	o.positionSS.xyz = o.positionSS.xyz+g_offsets;
	return o;
}

////////////////////////////////////////////////////////////////////////////////
//
//                              Pixel Shader
//
////////////////////////////////////////////////////////////////////////////////


float4 pixelShader(Interpolants i) : COLOR
{
	half4 normalColor = tex2D(tex0Sampler, i.tex.xy);
	
	if(g_bAlphaTesting)
	{
		// alpha testing and blending
		clip(normalColor.w-ALPHA_TESTING_REF);
	}
	if (g_selectionMask > 0.5)
	{
		if (g_alphaBlending)
			clip(normalColor.a - 0.004);
		float depth = saturate(g_selectionMask > 1.5 ? 0.5 + 0.5 * i.tex.z / i.tex.w : i.tex.z / i.tex.w);
		// Store the upper 24 bits of normalized depth in an RGBA8 target.
		float3 bytes = floor(max(1-depth, 1.0/16711680.0) * float3(255.0, 65280.0, 16711680.0));
		bytes.yz -= bytes.xy * 256.0;
		return float4(bytes / 255.0, 1);
	}
	normalColor.rgb = half3(1,1,0);
	return normalColor;
}

////////////////////////////////////////////////////////////////////////////////
//
//                              Technique
//
////////////////////////////////////////////////////////////////////////////////
technique SimpleMesh_vs30_ps30
{
	pass P0
	{
		// shaders
		VertexShader = compile vs_2_0 vertexShader();
		PixelShader  = compile ps_2_0 pixelShader();
		
		FogEnable = false;
		ZWRITEENABLE = FALSE;
	}
}
