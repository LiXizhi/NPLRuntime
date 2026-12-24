/**
Author: LiXizhi
Company: ParaEngine 
Date: 2013.10.5
Desc: Deferred shading post processing 
References: 
http://www.gamedev.net/topic/506573-reconstructing-position-from-depth-data/
http://www.crytek.com/cryengine/presentations/real-time-atmospheric-effects-in-games-revisited
CustomBuild:"$(DXSDK_DIR)/Utilities/bin/x86/fxc.exe" /Tfx_2_0 /Gfp /nologo /Fo %(RelativeDir)/%(Filename).fxo %(FullPath) 
OUTPUT:%(RelativeDir)%(Filename).fxo
*/

/** only for debugging purposes*/
// #define DEBUG_MODE_SHOW_DEPTH

#include "CommonFunction.h"
#include "atmosphere.h"
#include "distant_depth.h"
float CloudThickness;
float rainStrength;

float4x4 matView;
float4x4 matViewInverse;
float4x4 matProjection;
float4x4 mShadowMapTex;
float4x4 mShadowMapViewProj;
float2	viewportOffset;
float2	viewportScale;

float3  g_FogColor;
float2	g_shadowFactor = float2(0.35,0.65);
// x is shadow map size(such as 2048), y = 1/x
float2  ShadowMapSize;
// usually 40 meters
float	ShadowRadius;

#define SHADOW_BIAS 0.0001
/** define this to sample shadowmap 16 times to obtain soft shadow value. undefine to sample once*/
#define MULTI_SAMPLE_SHADOWMAP
/** whether to desaturate and apply blue tint at dark night. This is usually not necessary since the sun color is already blue at night. */
// #define NIGHT_EYE_EFFECT

/** Make the graphics a little brighter. 
TODO: Disable this macro, when HDR and block level color is implemented.  */
// #define HSV_CORRECTION_TODO_REMOVE_THIS

// x enables sun shadows, y enables water reflection, z selects authored scene fog.
float3 RenderOptions;

float2 screenParam;
float ViewAspect;
float TanHalfFOV; 
float cameraFarPlane;
float FogStart;
float FogEnd;
float3 cameraPosition;
float3 sunDirection;
float3 sunAmbient;
float3 SunColor;
float3 TorchLightColor;
float sunIntensity = 1.0; // 1 is noon. 0 is night
float timeMidnight = 0.0; // 1 is midnight.
texture sourceTexture0;
sampler colorSampler:register(s0) = sampler_state
{
    Texture = <sourceTexture0>;
    MinFilter = Linear;
    MagFilter = Linear;
    AddressU = clamp;
    AddressV = clamp;
};

texture sourceTexture1;
sampler matInfoSampler:register(s1) = sampler_state
{
    Texture = <sourceTexture1>;
    MinFilter = Linear;
    MagFilter = Linear;
    AddressU = clamp;
    AddressV = clamp;
};

texture sourceTexture2 : TEXTURE; 
sampler ShadowMapSampler: register(s2) = sampler_state 
{
    texture = <sourceTexture2>;
    MinFilter = Linear;  
    MagFilter = Linear;
    MipFilter = None;
    AddressU  = BORDER;
    AddressV  = BORDER;
    BorderColor = 0x0;
};

texture sourceTexture3;
sampler depthSampler:register(s3) = sampler_state
{
    Texture = <sourceTexture3>;
    MinFilter = Linear;
    MagFilter = Linear;
    AddressU = clamp;
    AddressV = clamp;
};

texture sourceTexture4;
sampler normalSampler:register(s4) = sampler_state
{
    Texture = <sourceTexture4>;
    MinFilter = Linear;
    MagFilter = Linear;
    AddressU = clamp;
    AddressV = clamp;
};

// Opaque view-space depth before water replaces the visible surface.
float HasWaterDepth;
float4 DistantBand;
sampler distantDepthSampler:register(s9) = sampler_state {MinFilter=Point;MagFilter=Point;MipFilter=None;};
float liteFarDepth(float2 uv) {return DistantBand.w>0.5 ? tex2D(distantDepthSampler,uv).r : 0;}
sampler bedDepthSampler : register(s5) = sampler_state
{
    MinFilter = Point;
    MagFilter = Point;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VSOutput
{
  float4 pos			: POSITION;         // Screen space position
  float2 texCoord		: TEXCOORD0;        // texture coordinates
  float3 CameraEye		: TEXCOORD2;      // texture coordinates
};

//Function that retrieves the screen space surface normals. Used for lighting calculations
float4  GetNormal(float2 texCoord) {
	float4 norm = tex2D(normalSampler, texCoord);
	return float4(norm.rgb * 2.0 - 1.0, norm.w);
}

#ifdef HSV_CORRECTION_TODO_REMOVE_THIS
float3 HUEtoRGB(in float H)
{
	float R = abs(H * 6 - 3) - 1;
	float G = 2 - abs(H * 6 - 2);
	float B = 2 - abs(H * 6 - 4);
	return saturate(float3(R,G,B));
}

float RGBCVtoHUE(in float3 RGB, in float C, in float V)
{
    float3 Delta = (V - RGB) / C;
    Delta.rgb -= Delta.brg;
    Delta.rgb += float3(2,4,6);
    // NOTE 1
    Delta.brg = step(V, RGB) * Delta.brg;
    float H;
    H = max(Delta.r, max(Delta.g, Delta.b));
    return frac(H / 6);
}

float3 HSVtoRGB(in float3 HSV)
{
	float3 RGB = HUEtoRGB(HSV.x);
	return ((RGB - 1) * HSV.y + 1) * HSV.z;
}

float3 RGBtoHSV(in float3 RGB)
{
	float3 HSV = 0;
	HSV.z = max(RGB.r, max(RGB.g, RGB.b));
	float M = min(RGB.r, min(RGB.g, RGB.b));
	float C = HSV.z - M;
	if (C != 0)
	{
		HSV.x = RGBCVtoHUE(RGB, C, HSV.z);
		HSV.y = C / HSV.z;
	}
	return HSV;
}
#endif
//Desaturates any color input at night, simulating the rods in the human eye
// @param amount: How much will the new desaturated and tinted image be mixed with the original image
float3 	DoNightEye(float3 color, float amount) 
{			
	float3 rodColor = float3(0.2, 0.5, 1.0); 	//Cyan color that humans percieve when viewing extremely low light levels via rod cells in the eye
	float colorDesat = dot(color, float3(1,1,1)); 	//Desaturated color
	return lerp(color, rodColor*colorDesat, amount);
}

VSOutput CompositeQuadVS(float3 iPosition:POSITION,
					float2 texCoord:TEXCOORD0)
{
	VSOutput o;
	o.pos = float4(iPosition,1);
	o.texCoord = texCoord + 0.5 / screenParam;

	// for reconstructing world position from depth value
	float3 outCameraEye = float3(iPosition.x*TanHalfFOV*ViewAspect, iPosition.y*TanHalfFOV, 1);
	o.CameraEye = outCameraEye;
	return o;
}


#include "screen_space_reflection.h"
#include "water_transmission.h"
float4 WaterView = float4(0, 0, 0, 0);

float4 ComputeRayTraceWaterReflection(float3 cameraSpacePosition, float3 cameraSpaceNormal, bool fromWater)
{
	float2 texCoord;
	if (!TraceScreenReflection(cameraSpacePosition, cameraSpaceNormal, fromWater, 16, 1.44f, 5, texCoord))
		return 0;
	float3 base = tex2D(colorSampler, texCoord).rgb;
	float2 lights = tex2D(matInfoSampler, texCoord).gb;
	float sun = lights.x * sunIntensity;
	float torch = lights.y;
	float diffuse = max(0, dot(sunDirection, GetNormal(texCoord)));
	float3 sunlight = base * SunColor.rgb * sun * (diffuse * g_shadowFactor.x + g_shadowFactor.y);
	float3 torchlight = base * TorchLightColor.rgb * torch;
	float3 lit = lerp(torchlight + sunlight, sunlight, sun / (torch + sun + 0.001f));
	float2 offset = (texCoord - viewportOffset) / viewportScale - 0.5f;
	return float4(lit, saturate(1.0f - 4.0f * dot(offset, offset)));
}

//Calculates direct sunlight without visibility check. mainly depends on surface normal. 
float 	CalculateDirectLighting(float3 normal, int category_id)
{
	float NdotL = dot(sunDirection, normal);
	float directSunLight;
	if (category_id == 31)
	{
		// grass 
		directSunLight = 0.9;
	}
	else if (category_id == 18)
	{
		// leaves
		if (NdotL > -0.01)
			directSunLight = max(0, NdotL);
		else
			directSunLight = abs(NdotL) * 0.25;
	}
	else
	{
		// default sun light 
		directSunLight = max(0, NdotL);
	}
	return directSunLight;
}

// compute sun shading
// @return shadow: 1 is no shadow, 0 is full shadow(dark)
float ComputeSunShading(float directSunLight, float sun_light_strength, float localLight, float4 vWorldPosition, float depth)
{
	// 1 is no shadow, 0 is full shadow(dark)
	float shadow = 1;

	// only apply global sun shadows when there is enough sun light on the material
	if(RenderOptions.x > 0 && sun_light_strength > 0)
	{
		if(directSunLight > 0)
		{
			float4 shadowPosition = mul(vWorldPosition, mShadowMapTex);
			float4 shadowViewPosition = mul(vWorldPosition, mShadowMapViewProj);
			if (depth < ShadowRadius && shadowViewPosition.z > 0 && all(shadowPosition.xy > 0) && all(shadowPosition.xy < 1)) {
				float2 coord = shadowPosition.xy / shadowPosition.w;
				float testDepth = shadowPosition.z - lerp(0.0018, 0.00065, saturate(directSunLight));
				float2 offset = ShadowMapSize.yy * 0.75;
				shadow = getShadowFactor(ShadowMapSampler, coord + offset, testDepth, ShadowMapSize.x, ShadowMapSize.y);
				shadow += getShadowFactor(ShadowMapSampler, coord - offset, testDepth, ShadowMapSize.x, ShadowMapSize.y);
				shadow += getShadowFactor(ShadowMapSampler, coord + float2(offset.x, -offset.y), testDepth, ShadowMapSize.x, ShadowMapSize.y);
				shadow += getShadowFactor(ShadowMapSampler, coord + float2(-offset.x, offset.y), testDepth, ShadowMapSize.x, ShadowMapSize.y);
				shadow = lerp(shadow * 0.25, 1.0, calculatefadeShadowFactor(depth, ShadowRadius));
			}
			// this final step is important to obtain the final sun's shading
			shadow = directSunLight * lerp(shadow, 1.0f, smoothstep(0.0f, 1.0f, localLight));
		}
		else
		{
			shadow = 0;
		}
	}
	return shadow;
}

#ifdef 	DEBUG_MODE_SHOW_DEPTH
float4 DebugMode_ShowDepthPS(VSOutput input) :COLOR
{
	float2 texCoord = input.texCoord;
	float4 color = tex2D(colorSampler, texCoord);
	// get world space normal
	float3 normal = GetNormal(texCoord);

	// screen space depth value. 
	float depth = tex2D(depthSampler, texCoord).x / 40.f;
	color.xyzw = float4(depth, depth, depth, 1);
	return color;
}
#endif

float3 ApplyDistanceFog(float3 color, float depth, float3 cameraEye)
{
	if (FogStart >= FogEnd || WaterView.x > 0.0)
		return color;
	if (RenderOptions.z > 0.0)
	{
		float haze = saturate((depth - FogStart) / (FogEnd - FogStart));
		return haze > 0.0001 ? lerp(color, g_FogColor, haze) : color;
	}

	float haze = smoothstep(FogStart, FogEnd, length(cameraEye) * depth);
	if (haze <= 0.0001)
		return color;
	float3 ray = mul(normalize(cameraEye), (float3x3)matViewInverse);
	float height = timeMidnight > 0.0 ? -sunDirection.y : sunDirection.y;
	float3 horizon = AtmosphereHorizon(g_FogColor, ray, sunDirection, height, CloudThickness);
	return lerp(color, horizon, lerp(haze, haze * (2.0 - haze), rainStrength));
}

#include "composite_fl93.h"

#ifdef PARA_FL_9_3
float4 ResolveLite93(float2 uv)
{
	float z = tex2D(depthSampler, uv).r;
	float4 color = LightScene93(uv, sunIntensity);
	return distantWins(liteFarDepth(uv), z, uv * screenParam, DistantBand) ? tex2D(colorSampler, uv) : color;
}
#endif

float4 Composite1PS(VSOutput input):COLOR
{
#ifdef PARA_FL_9_3
	return ResolveLite93(input.texCoord);
#else
	float2 texCoord = input.texCoord;
	float4 color = tex2D(colorSampler, texCoord);

#ifdef HSV_CORRECTION_TODO_REMOVE_THIS	
	float3 hsv = RGBtoHSV(color.rgb);
	hsv.y *= 1.3;
	color.rgb = HSVtoRGB(hsv);
#endif

	float depth = tex2D(depthSampler, texCoord).x;
	[branch] if (depth <= 0.01f || distantWins(liteFarDepth(texCoord), depth, texCoord * screenParam, DistantBand))
		return float4(color.rgb, 1.0f);

	// r:category id,  g: sun light value, b: torch light value
	float4 block_info = tex2D(matInfoSampler, texCoord);
	int category_id = (int)(block_info.r * 255.0 + 0.4);
	
	float sun_light_strength = block_info.g*sunIntensity;
	
	float torch_light_strength = block_info.b;
	// get world space normal
	float4 normal_ = GetNormal(texCoord);
	float3 normal = normal_.xyz;
	float specular = 1.0-normal_.w;

	// Calculates direct sunlight without visibility check
	float directSunLight = CalculateDirectLighting(normal, category_id);
	// also give torch light some fake shading to make it look more dimentional at night. 
	if (category_id == 255)
		torch_light_strength *= (directSunLight*0.3 + 0.7);
	
	{
		// reconstruct world space vector from depth
		float3 cameraSpacePosition = input.CameraEye * depth;
		float4 vWorldPosition = float4(cameraSpacePosition, 1);
		vWorldPosition = mul(vWorldPosition, matViewInverse);

		// 1 is no shadow, 0 is full shadow(dark)
		float shadow = ComputeSunShading(directSunLight, sun_light_strength, block_info.b, vWorldPosition, depth);
		
		
		// other blocks
		float3 sun_light = color.xyz * SunColor.rgb * sun_light_strength;

#ifdef NIGHT_EYE_EFFECT
		// map from [-1, 1] range to [0,0.8]. 
		sun_light = DoNightEye(sun_light, timeMidnight*0.8);
#endif
		float sky = saturate(0.5 + 0.5 * normal.y);
		float3 hemisphere = lerp(float3(0.86,0.74,0.63), float3(0.91,1.02,1.17), sky);
		sun_light *= shadow * g_shadowFactor.x + g_shadowFactor.y * hemisphere;
		float3 torch_light = color.xyz * TorchLightColor.rgb * torch_light_strength;

		// compose and interpolate so that the strength of light is almost linear 
		color.xyz = lerp(torch_light.xyz+sun_light.xyz, sun_light.xyz, sun_light_strength / (torch_light_strength + sun_light_strength+0.001));
		
		// CalculateSpecularHighlight
		if (category_id == 50 || specular > 0.01)
		{
			float3 cameraSpaceViewDir = normalize(cameraSpacePosition);
			float3 cameraSpaceNormal = mul(normal, (float3x3)matView);
			// For fake specular light, we will assume light and eye are on the same point, so half vector is actually -viewDir.
			float viewVector = dot(-cameraSpaceViewDir, cameraSpaceNormal);
			if (viewVector > 0)
			{
				float spec = pow(viewVector, 60.0)*specular;
				float3 fakeSpecularColor = (TorchLightColor.rgb*torch_light_strength + SunColor * sun_light_strength);
				color.xyz = lerp(color.xyz, fakeSpecularColor, spec);
			}
		}

		float waterCoverage = 1.0;
		if (RenderOptions.z > 0.0 && category_id == 8)
		{
			if (HasWaterDepth > 0.5 && WaterView.x <= 0.0)
			{
				float bedDepth = tex2D(bedDepthSampler, texCoord).r;
				if (bedDepth<=0.01) bedDepth=liteFarDepth(texCoord);
				float3 worldRay = mul(input.CameraEye, (float3x3)matViewInverse);
				if (bedDepth > 0.01)
					waterCoverage = smoothstep(0.0, 2.0, max(bedDepth - depth, 0.0) * abs(worldRay.y));
			}
			float3 cameraNormal = mul(normal, (float3x3)matView);
			float grazing = 1.0 - saturate(abs(dot(normalize(cameraNormal), normalize(input.CameraEye))));
			float3 waterColor = lerp(color.rgb * sunAmbient, g_FogColor, pow(grazing, 5.0));
			color.rgb = lerp(color.rgb, waterColor, waterCoverage);
		}

		if ((category_id == 8 || category_id == 9) && RenderOptions.y > 0)
		{
			// water blocks: smoothly damp high-frequency normal jitter with distance for crisp reflections
			float waterDist = length(cameraSpacePosition);
			float distSmooth = saturate((waterDist - 12.0) / 42.0);
			float3 smoothNormal = (category_id == 8 && normal.y > 0.65)
				? normalize(lerp(float3(0, 1, 0), normal, lerp(0.32, 0.06, distSmooth)))
				: normal;
			float3 cameraSpaceNormal = mul(smoothNormal, (float3x3)matView);
			float4 reflection = ComputeRayTraceWaterReflection(cameraSpacePosition, cameraSpaceNormal, category_id == 8);

#define USE_WATER_REFLECTION_FRESNEL_EFFECT
#ifdef USE_WATER_REFLECTION_FRESNEL_EFFECT
			float3 cameraSpaceViewDir = -normalize(cameraSpacePosition);
			const float fresnelPower = 3.0;
			float fresnel = pow(saturate(1.0 - dot(cameraSpaceViewDir, cameraSpaceNormal)), fresnelPower) * 0.98 + 0.02;
			float3 horizon = lerp(g_FogColor, sunAmbient, 0.25);
			reflection.rgb = lerp(horizon, reflection.rgb, reflection.a);
			reflection.a = fresnel * lerp(0.36, 1.0, reflection.a);
#endif
			color.xyz = lerp(color.xyz, reflection.rgb, reflection.a * waterCoverage);
		}

		color.xyz = ApplyDistanceFog(color.xyz, depth, input.CameraEye);
	}
		
	// Put color into gamma space for correct display
	// color.rgb = pow(color.rgb, (1.0f / 2.2f)); 
	return float4(color.rgb, 1.0);
#endif
}

// without water reflection
float4 CompositeLitePS(VSOutput input):COLOR
{
#ifdef PARA_FL_9_3
	return ResolveLite93(input.texCoord);
#else
	float2 texCoord = input.texCoord;
	float4 color = tex2D(colorSampler, texCoord);
	
	float depth = tex2D(depthSampler, texCoord).x;
	[branch] if (depth <= 0.01f || distantWins(liteFarDepth(texCoord), depth, texCoord * screenParam, DistantBand))
		return color;

	// r:category id,  g: sun light value, b: torch light value
	float4 block_info = tex2D(matInfoSampler, texCoord);
	int category_id = (int)(block_info.r * 255.0 + 0.4);
	
	float sun_light_strength = block_info.g*sunIntensity;
	float torch_light_strength = block_info.b;
	// get world space normal
	float3 normal = GetNormal(texCoord);

	// Calculates direct sunlight without visibility check
	float directSunLight = CalculateDirectLighting(normal, category_id);
	// also give torch light some fake shading to make custom model look more dimentional at night. 
	if (category_id == 255)
		torch_light_strength *= (directSunLight*0.3 + 0.7);
	
	{
		// reconstruct world space vector from depth
		float3 cameraSpacePosition = input.CameraEye * depth;
		float4 vWorldPosition = float4(cameraSpacePosition, 1);
		vWorldPosition = mul(vWorldPosition, matViewInverse);

		// 1 is no shadow, 0 is full shadow(dark)
		float shadow = ComputeSunShading(directSunLight, sun_light_strength, block_info.b, vWorldPosition, depth);

		// other blocks
		float3 sun_light = color.xyz * SunColor.rgb * sun_light_strength;

		float sky = saturate(0.5 + 0.5 * normal.y);
		float3 hemisphere = lerp(float3(0.86,0.74,0.63), float3(0.91,1.02,1.17), sky);
		sun_light *= shadow * g_shadowFactor.x + g_shadowFactor.y * hemisphere;
		float3 torch_light = color.xyz * TorchLightColor.rgb * torch_light_strength;
		
		// compose and interpolate so that the strength of light is almost linear 
		color.xyz = lerp(torch_light.xyz+sun_light.xyz, sun_light.xyz, sun_light_strength / (torch_light_strength + sun_light_strength+0.001));

		color.xyz = ApplyDistanceFog(color.xyz, depth, input.CameraEye);
	}
	return color;
#endif
}

float4 CompositeFXAA(VSOutput input) :COLOR
{
#ifdef PARA_FL_9_3
	return FilterEdges93(input.texCoord);
#else
	float4 color = FxaaPixelShader(
		input.texCoord,							// FxaaFloat2 pos,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsolePosPos,
		colorSampler,							// FxaaTex tex,
		colorSampler,							// FxaaTex fxaaConsole360TexExpBiasNegOne,
		colorSampler,							// FxaaTex fxaaConsole360TexExpBiasNegTwo,
		1.0 / screenParam,							// FxaaFloat2 fxaaQualityRcpFrame,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsoleRcpFrameOpt,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsoleRcpFrameOpt2,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsole360RcpFrameOpt2,
		0.63f,									// FxaaFloat fxaaQualitySubpix,
		0.145f,									// FxaaFloat fxaaQualityEdgeThreshold,
		0.0833f,								// FxaaFloat fxaaQualityEdgeThresholdMin,
		0.0f,									// FxaaFloat fxaaConsoleEdgeSharpness,
		0.0f,									// FxaaFloat fxaaConsoleEdgeThreshold,
		0.0f,									// FxaaFloat fxaaConsoleEdgeThresholdMin,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f)		// FxaaFloat fxaaConsole360ConstDir,
		);
	if (WaterView.x > 0.0f)
	{
		float depth = tex2D(depthSampler, input.texCoord).x;
		float farZ = liteFarDepth(input.texCoord);
		if (distantWins(farZ, depth, input.texCoord * screenParam, DistantBand)) depth = farZ;
		float hitDistance = depth > 0.01f ? depth * length(input.CameraEye) : 80.0f;
		float3 ray = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
		float path = SubmergedRayLength(hitDistance, WaterView.x, ray.y);
		float daylight = saturate(1.0f - timeMidnight * 1.6f) * exp(-0.13f * WaterView.x);
		float3 linearColor = pow(max(color.rgb, 0.0f), 2.2f);
		color.rgb = pow(WaterTransmission(linearColor, path, daylight), 1.0f / 2.2f);
	}
	return color;
#endif
}

technique Default_Normal
{
    pass P0
    {
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		VertexShader = compile vs_3_0 CompositeQuadVS();
#ifdef 	DEBUG_MODE_SHOW_DEPTH
		PixelShader = compile ps_3_0 DebugMode_ShowDepthPS();
#else
        PixelShader = compile ps_3_0 Composite1PS();
#endif
    }
	pass P1
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 CompositeFXAA();
	}
}

technique Default_Lite
{
    pass P0
    {
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		VertexShader = compile vs_3_0 CompositeQuadVS();
        PixelShader = compile ps_3_0 CompositeLitePS();
    }
}
