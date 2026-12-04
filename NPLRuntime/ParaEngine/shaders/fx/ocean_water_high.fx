// Author: LiXizhi
// Desc: Based on the Vertex Texture Fetch paper on Nvida.developer's website.
/** in meters, how much is the shorelone away from the edge*/
#define SHORELINE_DEPTH	2
/** define this to enable fog effect on the water surface. */
#ifdef OCEAN_GBUFFER
const float4x4 mView : VIEW;
#else
#define WATER_FOG_ENALBED
#endif

// parameters
const float4x4 mViewProj: VIEWPROJECTION;
const float4 vWorldPos: worldpos;
const float4 vCameraPos: worldcamerapos;
const float4 sun_vec: sunvector;
const float4 sun_color: suncolor;
const float4 posOffset : posScaleOffset;
const float4 psFresnelR0: FresnelR0;
const float3	 psTotalInternalReflectionSlopeBias : ConstVector0;
// each field is listed as normal sign, time at [0,100]
const float4 g_oceanParams1 : ConstVector1;
const float4 g_oceancolor : ConstVector2;
#ifdef WATER_FOG_ENALBED
float4   g_fogParam : fogparameters; // (fogstart, fogrange, fogDensity, reserved)
float4    g_fogColor : fogColor;
#endif
// direction and speed of the wind. how many U,V per second. Since, time is time % 100; x,y has to be 0.01*n, where n is integer.
//const float2 g_bumpSpeed = {-0.02, 0.0}; 
const float4 g_bumpSpeed : ConstVector3;// default is {-0.02, 0.0}; 
// since the ocean size is 100, texture scale has to be 0.01*n, where n is integer.
const float2 g_textureScale = {0.08,0.08};
//const float2 g_textureScale = {0.16,0.16};

texture tex1 : TEXTURE; 
// normal map
sampler normalSampler : register(s1) = sampler_state
{
    texture = <tex1>;
    AddressU  = wrap;        
    AddressV  = wrap;
    MagFilter = Linear;	
	MinFilter = Linear;
	MipFilter = Linear;
};

struct Interpolants
{
  float4 positionSS                                 : POSITION;         // Screen space position
  float3 positionWS                                 : TEXCOORD0;        // normal in world space
  float3 normalWS                                   : TEXCOORD1;        // normal in world space
  float3 eyeVectorWS                                : TEXCOORD2;        // eye vector in world space
  float4 bumpCoord0									: TEXCOORD3;        // normal texture cooridnates. 
  float2 bumpCoord1									: TEXCOORD4;        // normal texture cooridnates. 
};

////////////////////////////////////////////////////////////////////////////////
//
//
//                              Vertex Shader
//
//
////////////////////////////////////////////////////////////////////////////////

Interpolants vertexShader(	float2	Pos		: POSITION,
							float	ZPos0	: TEXCOORD0,
							float2	Norm0	: NORMAL0,
							float	ZPos1	: TEXCOORD1,
							float2	Norm1	: TEXCOORD2,
							float	terrainHeight : TEXCOORD3)
{
	Interpolants o = (Interpolants)0;
	float4	positionWS;
	float4	flatPositionWS;
	float2	nXY;
	float1  waveHeight;
	// offset xy and interpolate z to get world position	
	flatPositionWS = float4(Pos.x+posOffset.z, vWorldPos.y, Pos.y+posOffset.w, 1);
	waveHeight = lerp(ZPos0, ZPos1, posOffset.x);
	positionWS = flatPositionWS;
	positionWS.y += waveHeight; // make smaller wave

	// transform and output
	o.positionSS = 	mul(positionWS, mViewProj);
	o.positionWS = positionWS.xyz;
	
	// Output the eye vector in world space
	o.eyeVectorWS = vCameraPos - positionWS;
	float eyeDistance = length(o.eyeVectorWS);
	o.eyeVectorWS /= max(eyeDistance, 0.0001);
	// FFT slopes are measured per tile. Use the tile width at grazing angles
	// so the Fresnel term stays stable; retain the stronger waves when looking down.
	float normalScale = lerp(vWorldPos.z, 8.0f, smoothstep(0.06f, 0.25f, abs(o.eyeVectorWS.y)));
	nXY = lerp(Norm0, Norm1, posOffset.x);
	o.normalWS = normalize(float3(nXY.x, normalScale, nXY.y));
#ifdef OCEAN_GBUFFER
	o.bumpCoord0.z = mul(positionWS, mView).z;
#else
	o.bumpCoord0.z = eyeDistance;
	#ifdef WATER_FOG_ENALBED
	o.bumpCoord0.z = saturate( (o.bumpCoord0.z - g_fogParam.x)/g_fogParam.y);
	#endif
#endif
	
	//////////////////////////////////////////////////////////////////////////////////
	//
	//                   Calculate reflection map coordinates
	//
	//////////////////////////////////////////////////////////////////////////////////
	
	o.bumpCoord0.w = max(terrainHeight-vWorldPos.x, -SHORELINE_DEPTH);
	o.bumpCoord0.w = posOffset.y > 0 ? min(0, o.bumpCoord0.w) : -SHORELINE_DEPTH;
	o.bumpCoord0.xy = Pos.xy*g_textureScale*1.5 + g_oceanParams1.y*g_bumpSpeed.yx;
	o.bumpCoord1.xy = Pos.xy*g_textureScale + g_oceanParams1.y*g_bumpSpeed;
	return o;
}
float3 oceanSurfaceNormal(Interpolants i)
{
	// The ripple map stores world-space X/Z slopes in red/blue.
	float rippleMipBias = g_oceanParams1.x < 0.0f ? 2.0f : 0.0f;
	half2 fineSlope = tex2Dbias(normalSampler, float4(i.bumpCoord0.xy, 0, rippleMipBias)).rb - 0.5;
	half2 broadSlope = tex2Dbias(normalSampler, float4(i.bumpCoord1, 0, rippleMipBias)).rb - 0.5;
	i.normalWS.xz += fineSlope * 0.35 + broadSlope * 0.7;
	return normalize(i.normalWS) * g_oceanParams1.x;
}

#ifdef OCEAN_GBUFFER
struct OceanPSOut
{
	float4 color : COLOR0;
	float4 depth : COLOR1;
	float4 material : COLOR2;
	float4 normal : COLOR3;
};
OceanPSOut pixelShader(Interpolants i)
{
	i.normalWS = oceanSurfaceNormal(i);
	float coverage = saturate(-i.bumpCoord0.w / SHORELINE_DEPTH);
	clip(coverage - 1.0 / 255.0);
	OceanPSOut o;
	o.color = float4(g_oceancolor.rgb, coverage * 0.65);
	o.depth = float4(i.bumpCoord0.z, 0, 0, 1);
	o.material = float4(8.0 / 255.0, 1, 0, 1);
	o.normal = float4(i.normalWS * 0.5 + 0.5, 1);
	return o;
}
#else
half4 pixelShader(Interpolants i) : COLOR
{
	i.normalWS = oceanSurfaceNormal(i);
	i.eyeVectorWS = normalize(i.eyeVectorWS);

	float3 halfVectorWS = normalize(i.eyeVectorWS + sun_vec.xyz);
	half highlight = saturate(dot(halfVectorWS, i.normalWS));
	half3 specular = sun_color.rgb * (0.35 * pow(highlight, 32.0));

	// Handle total internal reflection
	half viewCosine = dot(i.eyeVectorWS, i.normalWS);
	half refractionVisibility = saturate(viewCosine);
	refractionVisibility = saturate((refractionVisibility - psTotalInternalReflectionSlopeBias.y) * psTotalInternalReflectionSlopeBias.x +psTotalInternalReflectionSlopeBias.z);
	
	// Schlick Fresnel uses the same view angle as underwater transmission.
	half grazing = 1.0 - saturate(abs(viewCosine));
	half grazing2 = grazing * grazing;
	half fresnel = lerp(psFresnelR0.x, 1.0, grazing2 * grazing2 * grazing);

	half4 o;
	o.w = saturate(-i.bumpCoord0.w / SHORELINE_DEPTH);
	o.xyz = g_fogColor.rgb * fresnel + specular +
		g_oceancolor.rgb * (refractionVisibility * (1.0 - fresnel) * o.w);

	#ifdef WATER_FOG_ENALBED
	//calculate the fog factor
	o.xyz = lerp(o.xyz, g_fogColor.xyz, i.bumpCoord0.z);
	#endif
	return o;
}
#endif

////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////
//
//
//                              Technique
//
//
////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////
technique OceanWater_vs30_ps30
{
	pass P0
	{
		ZENABLE = TRUE;
		ZWRITEENABLE = TRUE;
		ZFUNC = LESSEQUAL;
		
		AlphaBlendEnable = true;
		SrcBlend = SrcAlpha;
		DestBlend = InvSrcAlpha;
		AlphaTestEnable = false;
		FogEnable = false;

		// shaders
		VertexShader = compile vs_3_0 vertexShader();
		PixelShader  = compile ps_3_0 pixelShader();
	}
}
#ifndef OCEAN_GBUFFER
technique OceanWater_vs20_ps20
{
	pass P0
	{
		ZENABLE = TRUE;
		ZWRITEENABLE = TRUE;
		ZFUNC = LESSEQUAL;
		
		AlphaBlendEnable = true;
		AlphaTestEnable = false;
		FogEnable = false;

		// shaders
		VertexShader = compile vs_2_0 vertexShader();
		PixelShader  = compile ps_2_0 pixelShader();
	}  
}

#endif
