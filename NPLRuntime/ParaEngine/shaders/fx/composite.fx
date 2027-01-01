/**
Author: LiXizhi
Company: ParaEngine
Date: 2015.5.10
Desc: Deferred shading post processing: 4 passes as below
pass0 (lightmap + shadow + HDR + nighteye + sunspot + torch glow) + (TODO:ssao, underwater, specularity)
pass1 (reflection) + (TODO:sunspot in water)
pass2 (bloom textures) + (TODO:average luminance)
final (DepthOfView + Bloom + RainFog + Vignette + ToneMap)  + (TODO: motionBlur + luminanceToneMap)

References:
http://www.gamedev.net/topic/506573-reconstructing-position-from-depth-data/
http://www.crytek.com/cryengine/presentations/real-time-atmospheric-effects-in-games-revisited
SUES v10.1: Sonic Ether's unbelievable shader
CustomBuild:"$(DXSDK_DIR)/Utilities/bin/x86/fxc.exe" /Tfx_2_0 /Gfp /nologo /Fo %(RelativeDir)/%(Filename).fxo %(FullPath)
OUTPUT:%(RelativeDir)%(Filename).fxo
*/
/** whether to enable debug view. lt:bloom textures, lr:bloom sum, lb:original, rb:final. */
// #define SHOW_DEBUG_VIEW

#include "CommonFunction.h"

float4x4 matView;
float4x4 matViewInverse;
float4x4 matProjection;
float4x4 mShadowMapTex;
float4x4 mShadowMapViewProj;
float2	viewportOffset;
float2	viewportScale;

float3   g_FogColor;

// x is shadow map size(such as 2048), y = 1/x
float2  ShadowMapSize;
// usually 40 meters
float	ShadowRadius; 

/** whether to desaturate and apply blue tint at dark night. */
#define NIGHT_EYE_EFFECT

// x>0 use sun shadow map, y>0 use water reflection, z>=1 bloom, z>=2 depth of view. 
float3 RenderOptions;


float2 screenParam;
float centerDepthSmooth = 15.f;
// between [0,1]
float rainStrength = 0.f;
// Display-referred photographic controls: warmth, saturation offset, lifted blacks and split tone.
float4 PhotoGrade = float4(0, 0, 0, 0);
float EyeBrightness = 0.2f;
float EyeContrast = 0.5f;
float BloomEnabled = 1.0f;
// Ambient occlusion, contact shadows, light shafts and bloom intensity.
float4 LightingStrength = float4(1, 1, 1, 1);
float4 BlockSkyVolume;
float BlockReflectionEnabled = 0;
float HasWaterDepth = 0;
float WaterWind = 0; // Opt-in wind strength for exposed block water, 0..1.
float BlockLook = 0; // Opt-in block style: 1 folded paper, 2 handmade.
// Camera submersion in world units, animation time in seconds, absolute camera XZ.
float4 WaterView = float4(0, 0, 0, 0);
float QualityLevel = 4.0f;
#ifdef FILM_EFFECTS
// Fill intensity, wave amplitude, wave speed, bevel radius in blocks.
float4 FilmSettings = float4(1.0, 1.0, 1.0, 0.055);
// FancyV1 resolves the palette before drawing. The fourth components pack
// sky falloff, glow, clear distance, side fill and the two Fresnel coefficients.
float4 FilmHorizon = float4(0.72,0.81,1.0,5.0);
float4 FilmZenith = float4(0.045,0.24,0.56,0.0);
float4 FilmSunTint = float4(0,0,0,9.0);
float4 FilmAmbient = float4(0.30,0.34,0.44,1.0);
float4 FilmShallow = float4(0.008,0.185,0.21,0.16);
float4 FilmDeep = float4(0.005,0.084,0.173,0.76);
#endif
float SkyVisibilityView = 0.0f;
float TransparentSky = 0.0f;
#ifdef BLOCK_SURFACE_EFFECTS
float BevelEnabled = 0.0f;
float ZigZagEnabled = 0.0f;
float4 BlockGridOrigin = float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
// Slot 6 carries the column height map during the reflection pass.
float4 RainGridOrigin = float4(0, 0, 0, 0);
float2 RainSurfaceStrength = float2(0, 0);
float BounceEnabled = 0.0f;
float MaxDOFBlur = 0.00045f;
float ViewAspect;
float TanHalfFOV;
float cameraFarPlane;
float3 cameraPosition;
float3 sunDirection;
float3 SunColor;
float3 TorchLightColor;
float timeNoon = 1.0; // 1 is noon. 0 is night
float timeMidnight = 0.0; // 1 is midnight.
float DepthOfViewFactor = 0.00045f;	//aperture - bigger values for shallower depth of field
float FogStart = 100.0;
float UseSceneFog = 0;
float3 sunAmbient;
float FogEnd = 140.0;
float CloudThickness = 0.0;

static const float bloom_threshold = 0.7;
// offset_x, offset_y, scale_factor
static const float3 offsets[16] = {
	float3(0.008, 0.0, 1.0), float3(0.006, 0.0, 1.2), float3(0.004, 0.0, 1.3), float3(0.002, 0.0, 1.5),
	float3(0.0, 0.008, 1.0), float3(0.0, 0.006, 1.2), float3(0.0, 0.004, 1.3), float3(0.0, 0.002, 1.5),
	-float3(0.008, 0.0, 1.0), -float3(0.006, 0.0, 1.2), -float3(0.004, 0.0, 1.3), -float3(0.002, 0.0, 1.5),
	-float3(0.0, 0.008, 1.0), -float3(0.0, 0.006, 1.2), -float3(0.0, 0.004, 1.3), -float3(0.0, 0.002, 1.5)
};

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
	MinFilter = Point;
	MagFilter = Point;
	AddressU = clamp;
	AddressV = clamp;
};

texture sourceTexture2 : TEXTURE;
sampler ShadowMapSampler: register(s2) = sampler_state
{
	texture = <sourceTexture2>;
	MinFilter = Point;
	MagFilter = Point;
	MipFilter = None;
	AddressU = clamp;
	AddressV = clamp;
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
texture sourceTexture7;
sampler blockReflectionSampler:register(s7) = sampler_state
{
	Texture = <sourceTexture7>;
	MinFilter = Point;
	MagFilter = Point;
	AddressU = clamp;
	AddressV = clamp;
};
texture sourceTexture6;
sampler blockSkySampler:register(s6) = sampler_state
{
	Texture = <sourceTexture6>;
	MinFilter = Linear;
	MagFilter = Linear;
	AddressU = clamp;
	AddressV = clamp;
};
texture sourceTexture5;
sampler compositeSampler:register(s5) = sampler_state
{
	Texture = <sourceTexture5>;
	MinFilter = Linear;
	MagFilter = Linear;
	AddressU = clamp;
	AddressV = clamp;
};
struct VSOutput
{
	float4 pos			: POSITION;         // Screen space position
	float2 texCoord		: TEXCOORD0;        // texture coordinates
	float3 CameraEye		: TEXCOORD2;      // texture coordinates
};

//All sky shading attributes
struct SkyStruct {
	float3 	albedo;				//Diffuse texture aka "color texture" of the sky
};

// Surface shading properties
struct SurfaceStruct
{
	int category_id;
	float3 	albedo;					// Diffuse texture "color texture" in linear color space (gamma decoded)
	float3 	normal;					// Screen-space surface normals
	float3	cameraSpacePos;
	float3	CameraEye;
	float2	texCoord;
	float 	depth;					// scene depth
	float 	NdotL; 					// dot(normal, lightVector). used for direct lighting calculation
	float 	shadow;
	SkyStruct sky;
	bool mask_sky;
	bool mask_water;
	bool mask_torch;
};

// Surface shading properties
struct SurfaceStruct2
{
	int category_id;
	float3 	color;					// Diffuse texture "color texture" in linear color space (gamma decoded)
	float	sunlightVisibility;
#ifdef FILM_EFFECTS
	float   skyLight;
#endif
	float	torch_light_strength;
	float3 	normal;					// Screen-space surface normals
	float3	cameraSpacePos;
	float3	CameraEye;
	float2	texCoord;
	float 	depth;					// scene depth
	float2 finish;                   // perceptual roughness, metallic
	float 	reflectionConfidence;
	float	specularity;
	bool mask_sky;
	bool mask_water;
	bool mask_metal;
	float3 metalTint;
};

// Lightmaps directly from C++ engine
struct RawLightmapStruct
{
	float torch;				//Light emitted from torches and other emissive blocks
	float sky;					//Light coming from the sky
};

//Lighting information to light the scene. These are untextured colored lightmaps to be multiplied with albedo to get the final lit and textured image.
struct LightmapStruct
{
	float3 sunlight;				//Direct light from the sun
	float3 skylight;				//Ambient light from the sky
	float3 bouncedSunlight;		//Fake bounced light, coming from opposite of sun direction and adding to ambient light
	float3 scatteredSunlight;		//Fake scattered sunlight, coming from same direction as sun and adding to ambient light
	float3 torchlight;			//Light emitted from torches and other emissive blocks
	float3 nolight;				//Base ambient light added to everything. For lighting caves so that the player can barely see even when no lights are present
	float3 sky;					//Color and brightness of the sky itself
};

// Result of shading calculation variables
struct ShadingStruct
{
	float   direct;
	float 	bounced; 			//Fake bounced sunlight
	float 	skylight; 			//Light coming from sky
	float 	scattered; 			//Fake scattered sunlight
	float 	sunlightVisibility; //Shadows
};

//Final textured and lit images sorted by what is illuminating them.
struct FinalStruct {
	float3 sunlight;				//Direct light from the sun
	float3 skylight;				//Ambient light from the sky
	float3 torchlight;			//Light emitted from torches and other emissive blocks
	float3 nolight;				//Base ambient light added to everything. For lighting caves so that the player can barely see even when no lights are present
	float3 sky;					//Color and brightness of the sky itself
	float3 glow_torch;
};

struct PSOut
{
	// HDR color
	float4 Color	: COLOR0;
	// 32bits additional information. 
	half4 Color2	: COLOR1;
};

VSOutput CompositeQuadVS(float3 iPosition:POSITION,
	float2 texCoord : TEXCOORD0)
{
	VSOutput o;
	o.pos = float4(iPosition, 1);
	o.texCoord = texCoord + 0.5 / screenParam;

	// for reconstructing world position from depth value
	float3 outCameraEye = float3(iPosition.x*TanHalfFOV*ViewAspect, iPosition.y*TanHalfFOV, 1);
	o.CameraEye = outCameraEye;

	return o;
}

// Decode a point-sampled MRT byte. Terrain codes are below 128, 255
// is also used by legacy surfaces. Never infer a finish from lit RGB.
bool LayeredFinish(float code)
{
	return code >= 251 && code < 255;
}

float2 SurfaceFinish(float code, int category, float specular)
{
	if (category == 8 || category == 9) return float2(0.14,0);
	if (code >= 128 && code < 248)
	{
		float m = floor((code - 128) / 15.0);
		float r = (code - 128 - m * 15.0) / 14.0;
		return float2(max(0.16,r), m / 7.0);
	}
	if (code == 248) return float2(0.61,0);
	if (code == 249) return float2(0.34,1);
	if (code == 250) return float2(0.26,1);
	if (category == 50) return float2(lerp(0.57,0.19,saturate(specular)),1);
	if (category == 18 || category == 31) return float2(0.66,0);
	return float2(lerp(0.88,0.24,saturate(specular)),0);
}

// Convert sampled diffuse color to linear light.
float3  GetAlbedoLinear(float2 texCoord)
{
	// decode gama correction, so that we work in original linear space
	return pow(tex2D(colorSampler, texCoord).rgb, 2.2f);
}

//Desaturates any color input at night, simulating the rods in the human eye
// @param amount: How much will the new desaturated and tinted image be mixed with the original image
void DoNightEye(inout float3 color, float amount)
{
	float3 rodColor = float3(0.2, 0.5, 1.0); 	//Cyan color that humans percieve when viewing extremely low light levels via rod cells in the eye
	float colorDesat = dot(color, float3(1, 1, 1)); 	//Desaturated color
	color = lerp(color, rodColor*colorDesat, amount);
}

#include "screen_space_reflection.h"

float4 ComputeRayTraceReflection(float3 viewPos, float3 normalVS, bool fromWater, float roughness)
{
	int steps = QualityLevel >= 9 ? 64 : (QualityLevel >= 6 ? 48 : (QualityLevel >= 5 ? 32 : 24));
	float2 uv;
	// Keep the 32-step water trace from ending closer than the 24-step preset.
	float growth = QualityLevel >= 5 ? 1.14f : 1.26f;
	if (fromWater && steps == 32) growth = 1.19f;
	if (!TraceScreenReflection(viewPos, normalVS, fromWater, steps, growth, 7, uv))
		return 0;
	float2 edge = abs((uv - viewportOffset) / viewportScale - 0.5f);
	float confidence = 1.0 - smoothstep(0.36,0.50,max(edge.x,edge.y));
	float3 color = GetAlbedoLinear(uv);
	// Broaden the footprint at the hit, without marching another ray.
	// Other world materials pass zero and compile out these samples.
	if (roughness > 0.0 && QualityLevel >= 5)
	{
		float2 span = roughness * roughness * (viewportScale.y * screenParam.y * 0.018) / screenParam;
		float2 lo = viewportOffset + 0.5 / screenParam;
		float2 hi = viewportOffset + viewportScale - 0.5 / screenParam;
		float2 a = float2(0.92,0.38) * span;
		float2 b = float2(-0.38,0.92) * span;
		color += GetAlbedoLinear(clamp(uv+a,lo,hi)) + GetAlbedoLinear(clamp(uv-a,lo,hi));
		color += GetAlbedoLinear(clamp(uv+b,lo,hi)) + GetAlbedoLinear(clamp(uv-b,lo,hi));
		color *= 0.2;
	}
	return float4(color, confidence);
}

float CalculateSkylight(in SurfaceStruct surface)
{
	if (surface.category_id == 31)
	{
		// grass 
		return 1.0f;
	}
	else
	{
		const float3 upVector = float3(0, 1.0, 0);
		float skylight = dot(surface.normal, upVector);
		skylight = skylight * 0.4f + 0.6f;
		return skylight;
	}
}

//Calculates direct sunlight without visibility check. mainly depends on surface normal. 
float 	CalculateDirectLighting(in SurfaceStruct surface)
{
	if (surface.category_id == 31)
	{
		// grass 
		return 1.0f;
	}
	else if (surface.category_id == 18)
	{
		// leaves
		// if(NdotL > -0.01)
		// 	return max(0, NdotL);
		// else
		// 	return abs(NdotL) * 0.25;
		return 1.0f;
	}
	else if (surface.category_id == 255)
	{
		// Gentle wrap diffuse for characters/models so faces and curved surfaces shade smoothly
		const float wrap = 0.25f;
		return saturate((surface.NdotL + wrap) / (1.0f + wrap));
	}
	else
	{
		// default sun light 
		return max(0, surface.NdotL*0.99 + 0.01);
	}
}

// @return [0,1]: 1 is no shadow(fully visible), 0 is completely in shadow(dark, unvisible)
float 	CalculateSunlightVisibility(inout SurfaceStruct surface, in ShadingStruct shading)
{
	if (RenderOptions.x < 0.99f || rainStrength >= 0.99f) {
		// no shadow when raining
		surface.shadow = 1.0; 
		return 1.0f;
	}
	
	// only apply global sun/moon shadows when there is direct celestial light on the material
	if (shading.direct > 0.0f)
	{
		// reconstruct world space vector
		float4 vWorldPosition = float4(surface.cameraSpacePos, 1);
		vWorldPosition = mul(vWorldPosition, matViewInverse);

		// 3D World-Space Normal-Offset Bias + tight slope depth bias (eliminates wall acne & peter-panning)
		float worldTexel = (ShadowRadius * 2.0f) * ShadowMapSize.y;
		float sinTheta = sqrt(saturate(1.0f - surface.NdotL * surface.NdotL));
		float normalOffsetScale = (surface.category_id == 255) ? (0.18f + 0.35f * sinTheta) : (0.35f + 0.75f * sinTheta);
		float4 biasedWorldPos = float4(vWorldPosition.xyz + surface.normal * (worldTexel * normalOffsetScale), 1.0f);
		float shadowBias = lerp(0.0011f, 0.00032f, saturate(surface.NdotL)) * clamp(2048.0f * ShadowMapSize.y, 0.65f, 1.0f);
		float2 screenPixelPos = surface.texCoord * screenParam;

		surface.shadow = calculatePCSSShadowFactor(
			ShadowMapSampler, biasedWorldPos, surface.depth,
			mShadowMapTex, mShadowMapViewProj,
			ShadowMapSize.x, ShadowMapSize.y, ShadowRadius,
			shadowBias, screenPixelPos, QualityLevel);
		return surface.shadow;
	}
	else
	{
		surface.shadow = 0.0;
		return 0.0f;
	}
}

// Function that retrieves the lightmap of light emitted by emissive blocks like torches
// Apply inverse square law and normalize for natural light falloff
// return value is also [0, 1] but applied inverse square law. 
// Note: the precomputed lightmap is fine. if you want to change lightmap of torch yourself, call 
// ParaTerrain.GetBlockAttributeObject():SetField("UseLinearTorchBrightness", shader_method >=3);
float GetLightmapTorch(float lightmap)
{
	lightmap = 1.0f - lightmap;
	lightmap = pow(lightmap, 2.0f);
	lightmap = 1.0f / pow((lightmap * 6 + 0.2f), 2.0f);
	lightmap -= 0.0260; // = 1.0f / pow((1 * 6 + 0.2f), 2.0f);
	lightmap = max(0.0f, lightmap);
	lightmap *= 0.04f;
	return lightmap;
}

//Function that retrieves the lightmap of light emitted by the sky. This is a raw value from 0 (fully dark) to 1 (fully lit) regardless of time of day
float 	GetLightmapSky(float skylight) {
	return pow(skylight, 4.3f);
}

//Function that retrieves the screen space surface normals. Used for lighting calculations
float4  GetNormal(float2 texCoord) {
	float4 norm = tex2D(normalSampler, texCoord);
	return float4(norm.rgb * 2.0 - 1.0, norm.w);
}

/* linear depth in camera space. [0, cameraFarPlane] */
#include "distant_depth.h"
float4 DistantBand; // w = layer valid in this view
sampler distantDepthSampler:register(s9) = sampler_state {MinFilter=Point;MagFilter=Point;MipFilter=None;};
float farDepthAt(float2 uv) {
#ifdef PARA_FL_9_3
	return DistantBand.w>0.5 ? tex2D(distantDepthSampler,uv).r : 0;
#else
	return DistantBand.w>0.5 ? tex2Dlod(distantDepthSampler,float4(uv,0,0)).r : 0;
#endif
}
bool farAt(float2 uv,float nearZ) {
	return distantWins(farDepthAt(uv),nearZ,uv*screenParam,DistantBand);
}
float visibleDepth(float2 uv) {
#ifdef PARA_FL_9_3
	float n=tex2D(depthSampler,uv).r;
#else
	float n=tex2Dlod(depthSampler,float4(uv,0,0)).r;
#endif
	float z=farDepthAt(uv);
	return distantWins(z,n,uv*screenParam,DistantBand) ? z : n;
}
float  GetDepth(float2 texCoord) {
	return tex2D(depthSampler, texCoord).x;
}

float GetSunlightVisibility(float2 coord)
{
	return tex2D(ShadowMapSampler, coord).g;
}

// @param vec2Seed: normally this is texture coordinate.
float noise(float offset, float2 vec2Seed)
{
	float2 coord = vec2Seed + offset.xx;
	float noise = clamp(frac(sin(dot(coord, float2(12.9898f, 78.233f))) * 43758.5453f), 0.0f, 1.0f)*2.0f - 1.0f;
	return noise;
}

//Calculates direct sunlight without visibility check
void CalculateNdotL(inout SurfaceStruct surface)
{
	surface.NdotL = dot(sunDirection, surface.normal);
}

//Mask
void 	CalculateMasks(inout SurfaceStruct surface)
{
	surface.mask_sky = surface.depth < 0.01;
	surface.mask_water = (surface.category_id == 8 || surface.category_id == 9);
	surface.mask_torch = (surface.category_id == 5);
}

#include "atmosphere.h"

float2 ClampViewUV(float2 coord)
{
	float2 border = 0.5 / screenParam;
	return clamp(coord, viewportOffset + border, viewportOffset + viewportScale - border);
}

float3 ViewPosition(float2 coord, float depth)
{
	float2 ndc = (coord - viewportOffset) / viewportScale * 2.0f - 1.0f;
	float invP11 = (abs(matProjection._11) > 1e-5f) ? (1.0f / matProjection._11) : (TanHalfFOV * ViewAspect);
	float invP22 = (abs(matProjection._22) > 1e-5f) ? (1.0f / matProjection._22) : TanHalfFOV;
	float p32 = (abs(matProjection._22) > 1e-5f) ? matProjection._32 : 0.0f;
	return float3((ndc.x - matProjection._31) * invP11, (-ndc.y - p32) * invP22, 1.0f) * depth;
}

#ifdef FILM_EFFECTS
// Adjacent waves must agree on the value at a shared corner. At large world
// coordinates, folding (cell + 1) * 0.1031 into a multiply-add can change
// the hash. Wrap first and use exact binary fractions for each lattice point.
float WaveCellHash(float2 cell)
{
	float2 p = frac(cell / 2048.0);
	p = frac(p * float2(211.0, 233.0));
	p += dot(p, p + 45.32);
	return frac(p.x * p.y);
}

float WaveNoise(float2 p)
{
	float2 cell = floor(p);
	float2 u = frac(p);
	u = u * u * (3.0 - 2.0 * u);
	return lerp(lerp(WaveCellHash(cell), WaveCellHash(cell + float2(1,0)), u.x),
		lerp(WaveCellHash(cell + float2(0,1)), WaveCellHash(cell + 1.0), u.x), u.y);
}

// Shared linear-light palette for dome, haze and rays that leave the screen.
// Keep the actual sky texture for cloud detail, stars and the solar disc.
float3 FilmSky(float3 ray)
{
	// Keep the opposite shore cool. Use the same bearing for sky, fog and water.
	float towardSun = saturate(dot(ray, sunDirection));
	float3 horizon = FilmHorizon.rgb + FilmSunTint.rgb * (towardSun * towardSun);
	float3 sky = lerp(FilmZenith.rgb, horizon, exp(-max(ray.y,0.0) * FilmHorizon.w));
	float glow = pow(towardSun, 14.0) * FilmZenith.w;
	return sky + float3(1.2,0.45,0.14) * glow;
}
#endif

float3 DecodeSurfaceAlbedo(float3 rawLinear)
{
#ifdef FILM_EFFECTS
	// Retain texture detail while softening the contrast of saturated paints.
	float3 pigment = pow(max(rawLinear, 0.0), 0.94);
	return lerp(pigment, dot(pigment, float3(0.25,0.62,0.13)).xxx, 0.085);
#else
	float3 a = pow(max(rawLinear, 0.0f), 1.16f);
	return lerp(a, dot(a, float1(0.3333f).xxx), 0.021f);
#endif
}

#ifdef BLOCK_SURFACE_EFFECTS
float2 SnapTexelUV(float2 coord, float2 pixelPhase)
{
	float2 clamped = ClampViewUV(coord);
	return ClampViewUV((floor(clamped * screenParam - pixelPhase + 0.5f) + pixelPhase) / screenParam);
}

void GetVoxelFaceBasis(float3 face, out float3 axisU, out float3 axisV)
{
	if (abs(face.y) > 0.5f)
	{
		axisU = float3(1.0f, 0.0f, 0.0f);
		axisV = float3(0.0f, 0.0f, 1.0f);
	}
	else if (abs(face.x) > 0.5f)
	{
		axisU = float3(0.0f, 0.0f, 1.0f);
		axisV = float3(0.0f, 1.0f, 0.0f);
	}
	else
	{
		axisU = float3(1.0f, 0.0f, 0.0f);
		axisV = float3(0.0f, 1.0f, 0.0f);
	}
}

float3 GetCardinalFaceNormal(float3 n)
{
	float3 an = abs(n);
	if (an.y >= an.x && an.y >= an.z)
		return float3(0.0f, (n.y >= 0.0f) ? 1.0f : -1.0f, 0.0f);
	if (an.x >= an.z)
		return float3((n.x >= 0.0f) ? 1.0f : -1.0f, 0.0f, 0.0f);
	return float3(0.0f, 0.0f, (n.z >= 0.0f) ? 1.0f : -1.0f);
}

// 8-block periodic scalloped/tufted contour in [0, 1] matching 8-block snapped volume origins so walking never pops.
float ZigZagTuftProfile(float alongCoord, float seamLine, float axisSeed)
{
	float alongMod = alongCoord - floor(alongCoord / 8.0f) * 8.0f;
	float lineMod = seamLine - floor(seamLine / 8.0f) * 8.0f;
	float seed = frac(sin(lineMod * 37.17f + axisSeed * 91.73f) * 43758.5453f);
	float triPrimary = 1.0f - abs(frac(alongMod * 3.0f + seed) * 2.0f - 1.0f);
	float triDetail = 1.0f - abs(frac(alongMod * 5.0f + seed * 2.71f) * 2.0f - 1.0f);
	float sway = 0.5f + 0.5f * sin(alongMod * 6.2831853f + seed * 6.2831853f);
	float raw = saturate(triPrimary * 0.58f + triDetail * 0.27f + sway * 0.20f);
	return 0.16f + 0.84f * smoothstep(0.08f, 0.92f, raw);
}

float4 SampleZigZagVoxel(float3 voxIdx)
{
	float3 idx = floor(voxIdx + 0.5f);
	if (any(idx < 0.0f) || any(idx > 31.0f))
		return float4(0.0f, 0.0f, 0.0f, 0.0f);
	float tileX = fmod(idx.y, 8.0f) * 32.0f;
	float tileY = floor(idx.y / 8.0f + 0.001f) * 32.0f;
	float2 uv = float2(tileX + idx.x + 0.5f, tileY + idx.z + 0.5f) / 256.0f;
	return tex2Dlod(blockReflectionSampler, float4(uv, 0.0f, 0.0f));
}

float3 SampleZigZagAtlasSRGB(float slotIdx, float fu, float fv)
{
	float s = clamp(floor(slotIdx + 0.5f), 1.0f, 31.0f);
	float slotX = fmod(s, 8.0f) * 32.0f;
	float slotY = 128.0f + floor(s / 8.0f + 0.001f) * 32.0f;
	float2 tilePx = clamp(floor(float2(fu, fv) * 32.0f) + 0.5f, 0.5f, 31.5f);
	float2 uv = (float2(slotX, slotY) + tilePx) / 256.0f;
	return tex2Dlod(blockReflectionSampler, float4(uv, 0.0f, 0.0f)).rgb;
}

bool IsVoxelFaceExposed(float maskByte, float faceBitVal)
{
	return fmod(floor(maskByte / faceBitVal + 0.01f), 2.0f) >= 0.9f;
}

// World-space voxel + block-atlas zig-zag seam blending on upward-facing terrain surfaces (100% stable under camera rotation).
void ApplyTerrainZigZagBlend(inout SurfaceStruct surface, float3 rawColorSRGB, float selfCode)
{
	float3 rawFace = surface.normal;
	[branch] if (ZigZagEnabled < 0.5f || BlockGridOrigin.w <= 0.0f || surface.depth <= 0.01f || surface.depth >= 15.5f ||
		surface.mask_sky || surface.mask_water || surface.category_id != 0 || selfCode < 0.5f || selfCode > 127.5f || rawFace.y < 0.95f)
		return;

	// Snap 8-bit UNORM normal (where 0 decodes to +/-0.00392) to exact cardinal unit axis so floor(voxelPos) never shifts by 2mm
	float3 face = GetCardinalFaceNormal(rawFace);
	float3 axisU, axisV;
	GetVoxelFaceBasis(face, axisU, axisV);
	float3 axisW = abs(face);

	float3 exactPosVS = ViewPosition(surface.texCoord, surface.depth);
	float3 worldRel = mul(float4(exactPosVS, 1.0f), matViewInverse).xyz;
	float3 voxelPos = (worldRel - BlockGridOrigin.xyz) * BlockGridOrigin.w;

	float u = dot(voxelPos, axisU);
	float v = dot(voxelPos, axisV);
	float w = dot(voxelPos, axisW) - ((dot(face, axisW) > 0.0f) ? 0.5f : -0.5f);
	float iu = floor(u);
	float iv = floor(v);
	float iw = floor(w);
	float fu = u - iu;
	float fv = v - iv;
	float du = (fu < 0.5f) ? fu : (1.0f - fu);
	float dv = (fv < 0.5f) ? fv : (1.0f - fv);
	float su = (fu < 0.5f) ? -1.0f : 1.0f;
	float sv = (fv < 0.5f) ? -1.0f : 1.0f;
	float3 selfVoxel = axisU * iu + axisV * iv + axisW * iw;

	// Smoothly fade inside the [1..30]^3 interior of the 32^3 near-camera volume
	float3 edgeMargin = min(selfVoxel - 0.5f, 30.5f - selfVoxel);
	float volFade = saturate(min(edgeMargin.x, min(edgeMargin.y, edgeMargin.z)) * 0.5f);
	float fade = (1.0f - smoothstep(9.5f, 15.0f, surface.depth)) * volFade;
	if (fade <= 0.001f)
		return;

	float maxAmp = 0.16f * fade;
	if (min(du, dv) >= maxAmp + 0.06f)
		return;

	float isSideFace = (abs(face.y) < 0.5f) ? 1.0f : 0.0f;
	float faceBitVal = (face.y > 0.5f) ? 1.0f : ((face.y < -0.5f) ? 2.0f :
		((face.x > 0.5f) ? 4.0f : ((face.x < -0.5f) ? 8.0f : ((face.z > 0.5f) ? 16.0f : 32.0f))));

	float4 selfVox = SampleZigZagVoxel(selfVoxel);
	float selfVoxCode = floor(selfVox.r * 255.0f + 0.5f);

	// Resolve sub-millimeter depth-vs-rasterizer ties right on block seams so pixel ownership always matches _BlockInfoRT
	if (abs(selfVoxCode - selfCode) > 0.5f)
	{
		if (du < 0.03f)
		{
			float4 candU = SampleZigZagVoxel(selfVoxel + axisU * su);
			if (abs(floor(candU.r * 255.0f + 0.5f) - selfCode) < 0.5f)
			{
				iu += su;
				fu = (su > 0.0f) ? 0.0001f : 0.9999f;
				du = 0.0001f;
				su = -su;
				selfVoxel = axisU * iu + axisV * iv + axisW * iw;
				selfVox = candU;
				selfVoxCode = selfCode;
			}
		}
		if (abs(selfVoxCode - selfCode) > 0.5f && dv < 0.03f)
		{
			float4 candV = SampleZigZagVoxel(selfVoxel + axisV * sv);
			if (abs(floor(candV.r * 255.0f + 0.5f) - selfCode) < 0.5f)
			{
				iv += sv;
				fv = (sv > 0.0f) ? 0.0001f : 0.9999f;
				dv = 0.0001f;
				sv = -sv;
				selfVoxel = axisU * iu + axisV * iv + axisW * iw;
				selfVox = candV;
				selfVoxCode = selfCode;
			}
		}
	}

	float selfMask = floor(selfVox.b * 255.0f + 0.5f);
	if (!IsVoxelFaceExposed(selfMask, faceBitVal))
		return;

	// Preserve smooth vertex AO baked into _ColorRT when replacing albedo with un-shaded block atlas texels
	float selfSlot = floor((isSideFace > 0.5f ? selfVox.a : selfVox.g) * 255.0f + 0.5f);
	float vertexAO = 1.0f;
	if (selfSlot > 0.5f)
	{
		float3 selfTexSRGB = SampleZigZagAtlasSRGB(selfSlot, fu, fv);
		float selfLum = dot(selfTexSRGB, float3(0.299f, 0.587f, 0.114f));
		float rtLum = dot(rawColorSRGB, float3(0.299f, 0.587f, 0.114f));
		if (selfLum > 0.04f)
			vertexAO = clamp(rtLum / selfLum, 0.45f, 1.0f);
	}

	// Exact analytical perspective-foreshortened pixel footprint on the block plane (no ddx/ddy in branches)
	float3 eyeToHit = worldRel - matViewInverse[3].xyz;
	float rayDist = max(length(eyeToHit), 0.1f);
	float3 rayDirWS = eyeToHit / rayDist;
	float pixelAngle = (2.0f * TanHalfFOV) / max(screenParam.y, 1.0f);
	float denom = dot(rayDirWS, face);
	float safeDenom = (abs(denom) > 0.10f) ? denom : ((denom >= 0.0f) ? 0.10f : -0.10f);

	float selfTier = floor(selfCode / 16.0f + 0.001f);

	float blendU = 0.0f, codeU = 0.0f, tierU = 0.0f, slotU = 0.0f, lipU = 0.0f;
	float maskU = 0.0f;
	if (du < maxAmp + 0.06f)
	{
		float3 dirU = axisU * su;
		float4 voxU = SampleZigZagVoxel(selfVoxel + dirU);
		codeU = floor(voxU.r * 255.0f + 0.5f);
		maskU = floor(voxU.b * 255.0f + 0.5f);
		slotU = floor((isSideFace > 0.5f ? voxU.a : voxU.g) * 255.0f + 0.5f);
		if (codeU > 0.5f && abs(codeU - selfCode) > 0.5f && slotU > 0.5f && IsVoxelFaceExposed(maskU, faceBitVal))
		{
			tierU = floor(codeU / 16.0f + 0.001f);
			float toothU = ZigZagTuftProfile(v, floor(u + 0.5f), 1.0f);
			float reachU = (tierU > selfTier + 0.5f) ? (toothU * maxAmp)
				: ((abs(tierU - selfTier) < 0.5f) ? max(0.0f, ((codeU > selfCode) ? (toothU - 0.54f) : (0.62f - toothU)) * 1.35f * maxAmp) : 0.0f);
			if (reachU > 0.001f)
			{
				float3 gradU = dirU - face * (dot(rayDirWS, dirU) / safeDenom);
				gradU -= rayDirWS * dot(gradU, rayDirWS);
				float pxU = clamp(length(gradU) * rayDist * pixelAngle * BlockGridOrigin.w, 0.004f, 0.075f);
				blendU = saturate((reachU - du) / pxU + 0.5f);
				if (tierU > selfTier + 0.5f && du > reachU && du < reachU + 0.025f)
					lipU = saturate(1.0f - (du - reachU) / 0.025f) * (1.0f - blendU);
			}
		}
	}

	float blendV = 0.0f, codeV = 0.0f, tierV = 0.0f, slotV = 0.0f, lipV = 0.0f;
	float maskV = 0.0f;
	if (dv < maxAmp + 0.06f)
	{
		float3 dirV = axisV * sv;
		float4 voxV = SampleZigZagVoxel(selfVoxel + dirV);
		codeV = floor(voxV.r * 255.0f + 0.5f);
		maskV = floor(voxV.b * 255.0f + 0.5f);
		slotV = floor((isSideFace > 0.5f ? voxV.a : voxV.g) * 255.0f + 0.5f);
		if (codeV > 0.5f && abs(codeV - selfCode) > 0.5f && slotV > 0.5f && IsVoxelFaceExposed(maskV, faceBitVal))
		{
			tierV = floor(codeV / 16.0f + 0.001f);
			float toothV = ZigZagTuftProfile(u, floor(v + 0.5f), 2.0f);
			float reachV = (tierV > selfTier + 0.5f) ? (toothV * maxAmp)
				: ((abs(tierV - selfTier) < 0.5f) ? max(0.0f, ((codeV > selfCode) ? (toothV - 0.54f) : (0.62f - toothV)) * 1.35f * maxAmp) : 0.0f);
			if (reachV > 0.001f)
			{
				float3 gradV = dirV - face * (dot(rayDirWS, dirV) / safeDenom);
				gradV -= rayDirWS * dot(gradV, rayDirWS);
				float pxV = clamp(length(gradV) * rayDist * pixelAngle * BlockGridOrigin.w, 0.004f, 0.075f);
				blendV = saturate((reachV - dv) / pxV + 0.5f);
				if (tierV > selfTier + 0.5f && dv > reachV && dv < reachV + 0.025f)
					lipV = saturate(1.0f - (dv - reachV) / 0.025f) * (1.0f - blendV);
			}
		}
	}

	if (blendU > 0.005f || blendV > 0.005f)
	{
		if (blendU > 0.005f && blendV > 0.005f && abs(codeU - codeV) < 0.5f)
		{
			float unionBlend = 1.0f - (1.0f - blendU) * (1.0f - blendV);
			float3 donorSRGB = SampleZigZagAtlasSRGB(slotU, fu, fv) * vertexAO;
			surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(donorSRGB, 0.0f), 2.2f)), unionBlend);
		}
		else if (tierU <= tierV)
		{
			if (blendU > 0.005f)
			{
				float3 srgbU = SampleZigZagAtlasSRGB(slotU, fu, fv) * vertexAO;
				surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(srgbU, 0.0f), 2.2f)), blendU);
			}
			if (blendV > 0.005f)
			{
				float3 srgbV = SampleZigZagAtlasSRGB(slotV, fu, fv) * vertexAO;
				surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(srgbV, 0.0f), 2.2f)), blendV);
			}
		}
		else
		{
			if (blendV > 0.005f)
			{
				float3 srgbV = SampleZigZagAtlasSRGB(slotV, fu, fv) * vertexAO;
				surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(srgbV, 0.0f), 2.2f)), blendV);
			}
			if (blendU > 0.005f)
			{
				float3 srgbU = SampleZigZagAtlasSRGB(slotU, fu, fv) * vertexAO;
				surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(srgbU, 0.0f), 2.2f)), blendU);
			}
		}
		return;
	}

	// Diagonal outer-corner tuft (only at true outer corners like T-junctions/crossroads where neither U nor V is already higher-tier)
	if (tierU <= selfTier + 0.5f && tierV <= selfTier + 0.5f &&
		du < maxAmp * 0.75f && dv < maxAmp * 0.75f && IsVoxelFaceExposed(maskU, faceBitVal) && IsVoxelFaceExposed(maskV, faceBitVal))
	{
		float3 dirDiag = axisU * su + axisV * sv;
		float4 voxD = SampleZigZagVoxel(selfVoxel + dirDiag);
		float codeD = floor(voxD.r * 255.0f + 0.5f);
		float maskD = floor(voxD.b * 255.0f + 0.5f);
		float slotD = floor((isSideFace > 0.5f ? voxD.a : voxD.g) * 255.0f + 0.5f);
		float tierD = floor(codeD / 16.0f + 0.001f);
		if (codeD > 0.5f && tierD > selfTier + 0.5f && slotD > 0.5f && IsVoxelFaceExposed(maskD, faceBitVal))
		{
			float cLineU = floor(u + 0.5f) - floor(floor(u + 0.5f) / 8.0f) * 8.0f;
			float cLineV = floor(v + 0.5f) - floor(floor(v + 0.5f) / 8.0f) * 8.0f;
			float cSeed = frac(sin(cLineU * 23.17f + cLineV * 59.41f) * 43758.5453f);
			float reachD = maxAmp * (0.44f + 0.22f * cSeed);
			float radialDist = length(float2(du, dv));
			float3 dirNorm = normalize(dirDiag);
			float3 gradD = dirNorm - face * (dot(rayDirWS, dirNorm) / safeDenom);
			gradD -= rayDirWS * dot(gradD, rayDirWS);
			float pxD = clamp(length(gradD) * rayDist * pixelAngle * BlockGridOrigin.w, 0.004f, 0.075f);
			float blendD = saturate((reachD - radialDist) / pxD + 0.5f);
			if (blendD > 0.005f)
			{
				float3 srgbD = SampleZigZagAtlasSRGB(slotD, fu, fv) * vertexAO;
				surface.albedo = lerp(surface.albedo, DecodeSurfaceAlbedo(pow(max(srgbD, 0.0f), 2.2f)), blendD);
				return;
			}
		}
	}

	float lip = max(lipU, lipV);
	if (lip > 0.001f)
		surface.albedo *= (1.0f - 0.075f * fade * lip);
}

float GetCardinalFaceBitVal(float3 dir)
{
	if (dir.y > 0.5f) return 1.0f;
	if (dir.y < -0.5f) return 2.0f;
	if (dir.x > 0.5f) return 4.0f;
	if (dir.x < -0.5f) return 8.0f;
	if (dir.z > 0.5f) return 16.0f;
	return 32.0f;
}

float SafeInvScalar(float v)
{
	return 1.0f / ((abs(v) > 1e-6f) ? v : ((v >= 0.0f) ? 1e-6f : -1e-6f));
}

bool GetCardinalExposure(float3 dir, bool expNX, bool expPX, bool expNY, bool expPY, bool expNZ, bool expPZ)
{
	if (dir.x < -0.5f) return expNX;
	if (dir.x > 0.5f)  return expPX;
	if (dir.y < -0.5f) return expNY;
	if (dir.y > 0.5f)  return expPY;
	if (dir.z < -0.5f) return expNZ;
	return expPZ;
}

void ClearCardinalExposure(float3 dir, inout bool expNX, inout bool expPX, inout bool expNY, inout bool expPY, inout bool expNZ, inout bool expPZ)
{
	if (dir.x < -0.5f) expNX = false;
	else if (dir.x > 0.5f) expPX = false;
	else if (dir.y < -0.5f) expNY = false;
	else if (dir.y > 0.5f) expPY = false;
	else if (dir.z < -0.5f) expNZ = false;
	else expPZ = false;
}

// 3D Round-Box ray-intersected bevels & silhouettes using true world-space voxel topology (view-consistent at all camera angles).
float ApplyRoundedBlockBorders(inout SurfaceStruct surface, inout float sun_light_strength, inout float torch_light_strength, float2 pixelPhase)
{
	float3 rawFace = surface.normal;
	float major = max(abs(rawFace.x), max(abs(rawFace.y), abs(rawFace.z)));
	[branch] if (BevelEnabled < 0.5f || surface.depth <= 0.01f || surface.depth >= 16.0f || surface.mask_sky || surface.mask_water ||
		surface.category_id == 255 || surface.category_id == 18 || surface.category_id == 31 || major < 0.99f)
		return 1.0f;

	float3 face = GetCardinalFaceNormal(rawFace);
	float fade = 1.0f - smoothstep(9.5f, 15.5f, surface.depth);
	float3 faceVS = mul(face, (float3x3)matView);
	float3 bend = float3(0.0f, 0.0f, 0.0f);
	float creaseAO = 1.0f;
	float convexRim = 0.0f;
	bool handledByVoxelGrid = false;

	[branch] if (BlockGridOrigin.w > 0.0f)
	{
		float blockSize = 1.0f / BlockGridOrigin.w;
		float2 origTexCoord = surface.texCoord;
		float3 rayVS1 = ViewPosition(origTexCoord, 1.0f);
		float3 exactPosVS = rayVS1 * surface.depth;
		float3 worldRel = mul(float4(exactPosVS, 1.0f), matViewInverse).xyz;
		float3 voxelPos = (worldRel - BlockGridOrigin.xyz) * BlockGridOrigin.w;

		float3 axisU, axisV;
		GetVoxelFaceBasis(face, axisU, axisV);
		float3 axisW = abs(face);

		float u = dot(voxelPos, axisU);
		float v = dot(voxelPos, axisV);
		float w = dot(voxelPos - face * 0.5f, axisW);
		float iu = floor(u);
		float iv = floor(v);
		float iw = floor(w);
		float fu = u - iu;
		float fv = v - iv;
		float du = (fu < 0.5f) ? fu : (1.0f - fu);
		float dv = (fv < 0.5f) ? fv : (1.0f - fv);
		float su = (fu < 0.5f) ? -1.0f : 1.0f;
		float sv = (fv < 0.5f) ? -1.0f : 1.0f;
		float3 selfVoxel = axisU * iu + axisV * iv + axisW * iw;

		float3 edgeMargin = min(selfVoxel - 0.5f, 30.5f - selfVoxel);
		float volFade = saturate(min(edgeMargin.x, min(edgeMargin.y, edgeMargin.z)) * 0.5f);
		float voxFade = fade * volFade;

		if (voxFade > 0.005f)
		{
			float faceBitVal = GetCardinalFaceBitVal(face);
			float selfMask = floor(SampleZigZagVoxel(selfVoxel).b * 255.0f + 0.5f);
			bool validSelf = (selfMask >= 63.5f) && IsVoxelFaceExposed(selfMask, faceBitVal);

			// Snap depth-reconstruction jitter on steep grazing seams & corner tips to the owning solid voxel
			if (!validSelf)
			{
				if (du < 0.16f)
				{
					float3 cand = selfVoxel + axisU * su;
					float candMask = floor(SampleZigZagVoxel(cand).b * 255.0f + 0.5f);
					if (candMask >= 63.5f && IsVoxelFaceExposed(candMask, faceBitVal))
					{
						selfVoxel = cand;
						selfMask = candMask;
						validSelf = true;
					}
				}
				if (!validSelf && dv < 0.16f)
				{
					float3 cand = selfVoxel + axisV * sv;
					float candMask = floor(SampleZigZagVoxel(cand).b * 255.0f + 0.5f);
					if (candMask >= 63.5f && IsVoxelFaceExposed(candMask, faceBitVal))
					{
						selfVoxel = cand;
						selfMask = candMask;
						validSelf = true;
					}
				}
				if (!validSelf && du < 0.16f && dv < 0.16f)
				{
					float3 cand = selfVoxel + axisU * su + axisV * sv;
					float candMask = floor(SampleZigZagVoxel(cand).b * 255.0f + 0.5f);
					if (candMask >= 63.5f && IsVoxelFaceExposed(candMask, faceBitVal))
					{
						selfVoxel = cand;
						selfMask = candMask;
						validSelf = true;
					}
				}
			}

			if (validSelf)
			{
				handledByVoxelGrid = true;
				// Coplanar faces share a surface. Only exposed edges and concave
				// corners below should affect lighting; grout belongs to the material.

				// Transform the view origin just like worldRel. Indexing row 3 reads
				// the transposed axis on WebGL and shifts the bevel across the face.
				float3 eyeWS = mul(float4(0.0f, 0.0f, 0.0f, 1.0f), matViewInverse).xyz;
				float3 eyeLocal = (eyeWS - BlockGridOrigin.xyz) * BlockGridOrigin.w - selfVoxel;
				float3 rayStepWS = mul(rayVS1, (float3x3)matViewInverse);
				float3 rayDirWS = normalize(rayStepWS);
				float3 invDir = float3(SafeInvScalar(rayDirWS.x), SafeInvScalar(rayDirWS.y), SafeInvScalar(rayDirWS.z));

				float3 t0Box = (float3(0.0f, 0.0f, 0.0f) - eyeLocal) * invDir;
				float3 t1Box = (float3(1.0f, 1.0f, 1.0f) - eyeLocal) * invDir;
				float3 tMin3 = min(t0Box, t1Box);
				float3 tMax3 = max(t0Box, t1Box);
				float tmin = max(max(tMin3.x, max(tMin3.y, tMin3.z)), 0.0f);
				float tmax = min(tMax3.x, min(tMax3.y, tMax3.z));
				if (tmin > tmax)
				{
					float3 pMid = eyeLocal + rayDirWS * (0.5f * (tmin + tmax));
					float3 boxGap = max(max(-pMid, pMid - 1.0f), 0.0f);
					if (dot(boxGap, boxGap) > 0.05f * 0.05f)
						return 1.0f;
					tmax = tmin;
				}

				float3 p0 = clamp(eyeLocal + rayDirWS * tmin, 0.0f, 1.0f);
				float trel = tmax - tmin;
				float pu = dot(p0, axisU);
				float pv = dot(p0, axisV);
				du = (pu < 0.5f) ? pu : (1.0f - pu);
				dv = (pv < 0.5f) ? pv : (1.0f - pv);
				su = (pu < 0.5f) ? -1.0f : 1.0f;
				sv = (pv < 0.5f) ? -1.0f : 1.0f;

#ifdef FILM_EFFECTS
				float R = FilmSettings.w * voxFade;
#else
				float R = 0.115f * voxFade;
#endif
				float wAO = 0.16f * voxFade;
				if (min(du, dv) >= wAO)
					return 1.0f;

				bool expNX = IsVoxelFaceExposed(selfMask, 8.0f);
				bool expPX = IsVoxelFaceExposed(selfMask, 4.0f);
				bool expNY = IsVoxelFaceExposed(selfMask, 2.0f);
				bool expPY = IsVoxelFaceExposed(selfMask, 1.0f);
				bool expNZ = IsVoxelFaceExposed(selfMask, 32.0f);
				bool expPZ = IsVoxelFaceExposed(selfMask, 16.0f);

				float3 dirU = axisU * su;
				float3 dirV = axisV * sv;

				// 1) Concave inner crease AO & suppression of convex rounding into adjacent rising walls
				if (du < wAO)
				{
					float upMaskU = floor(SampleZigZagVoxel(selfVoxel + dirU + face).b * 255.0f + 0.5f);
					if (upMaskU >= 63.5f)
					{
						ClearCardinalExposure(dirU, expNX, expPX, expNY, expPY, expNZ, expPZ);
						float cw = saturate(1.0f - du / max(wAO, 0.001f));
						creaseAO = min(creaseAO, 1.0f - 0.11f * cw * cw);
					}
				}
				if (dv < wAO)
				{
					float upMaskV = floor(SampleZigZagVoxel(selfVoxel + dirV + face).b * 255.0f + 0.5f);
					if (upMaskV >= 63.5f)
					{
						ClearCardinalExposure(dirV, expNX, expPX, expNY, expPY, expNZ, expPZ);
						float cw = saturate(1.0f - dv / max(wAO, 0.001f));
						creaseAO = min(creaseAO, 1.0f - 0.11f * cw * cw);
					}
				}

				if (min(du, dv) >= R)
					return creaseAO;

				bool expU = GetCardinalExposure(dirU, expNX, expPX, expNY, expPY, expNZ, expPZ);
				bool expV = GetCardinalExposure(dirV, expNX, expPX, expNY, expPY, expNZ, expPZ);
				if (!expU && !expV)
					return creaseAO;

				// 2) Smoothly taper fillet radius to 0 where a convex lip meets a coplanar L-wall / staircase / window frame
				float rU = R;
				float rV = R;
				if (du < R && dv < R)
				{
					float bitU = GetCardinalFaceBitVal(dirU);
					float bitV = GetCardinalFaceBitVal(dirV);
					if (expU && !expV)
					{
						float nvMask = floor(SampleZigZagVoxel(selfVoxel + dirV).b * 255.0f + 0.5f);
						if (nvMask >= 63.5f && IsVoxelFaceExposed(nvMask, faceBitVal) && !IsVoxelFaceExposed(nvMask, bitU))
							rU = R * smoothstep(0.0f, R, dv);
					}
					if (expV && !expU)
					{
						float nuMask = floor(SampleZigZagVoxel(selfVoxel + dirU).b * 255.0f + 0.5f);
						if (nuMask >= 63.5f && IsVoxelFaceExposed(nuMask, faceBitVal) && !IsVoxelFaceExposed(nuMask, bitV))
							rV = R * smoothstep(0.0f, R, du);
					}
				}
				float rLocal = min(rU, rV);
				if (rLocal <= 0.001f)
					return creaseAO;

				// 3) Exact 3D Round-Box ray intersection inside [0, 1]^3
				float3 bmin = float3(
					expNX ? rLocal : -rLocal,
					expNY ? rLocal : -rLocal,
					expNZ ? rLocal : -rLocal);
				float3 bmax = float3(
					expPX ? (1.0f - rLocal) : (1.0f + rLocal),
					expPY ? (1.0f - rLocal) : (1.0f + rLocal),
					expPZ ? (1.0f - rLocal) : (1.0f + rLocal));

				float3 s0 = p0 - clamp(p0, bmin, bmax);
				float sdf0 = length(s0) - rLocal;
				float minSdf = sdf0;
				float tHit = 0.0f;

				if (sdf0 > 0.0f)
				{
					float3 tcA = (bmin - p0) * invDir;
					float3 tcB = (bmax - p0) * invDir;
					float3 tcMin3 = min(tcA, tcB);
					float3 tcMax3 = max(tcA, tcB);
					float tc0 = max(tcMin3.x, max(tcMin3.y, tcMin3.z));
					float tc1 = min(tcMax3.x, min(tcMax3.y, tcMax3.z));

					float tc = 0.0f;
					if (tc1 >= max(tc0, 0.0f) && tc0 <= trel)
					{
						tc = max(tc0, 0.0f);
						minSdf = -rLocal;
					}
					else if (dot(s0, rayDirWS) >= 0.0f)
					{
						tc = 0.0f;
						minSdf = sdf0;
					}
					else
					{
						float3 pEnd = p0 + rayDirWS * trel;
						float3 sEnd = pEnd - clamp(pEnd, bmin, bmax);
						if (dot(sEnd, rayDirWS) <= 0.0f)
						{
							tc = trel;
							minSdf = length(sEnd) - rLocal;
						}
						else
						{
							float lo = 0.0f;
							float hi = trel;
							float t = 0.5f * trel;
							[loop] for (int k = 0; k < 5; ++k)
							{
								float3 pt = p0 + rayDirWS * t;
								float3 st = pt - clamp(pt, bmin, bmax);
								float gp = dot(st, rayDirWS);
								if (gp < 0.0f) lo = t;
								else hi = t;
								float gpp = ((abs(st.x) > 1e-6f) ? (rayDirWS.x * rayDirWS.x) : 0.0f)
									+ ((abs(st.y) > 1e-6f) ? (rayDirWS.y * rayDirWS.y) : 0.0f)
									+ ((abs(st.z) > 1e-6f) ? (rayDirWS.z * rayDirWS.z) : 0.0f);
								float tn = (gpp > 1e-6f) ? (t - gp / gpp) : (0.5f * (lo + hi));
								t = (tn > lo && tn < hi) ? tn : (0.5f * (lo + hi));
							}
							tc = t;
							float3 sClose = (p0 + rayDirWS * tc) - clamp(p0 + rayDirWS * tc, bmin, bmax);
							minSdf = length(sClose) - rLocal;
						}
					}

					if (minSdf > 0.0f)
					{
						tHit = tc;
					}
					else
					{
						float rlo = 0.0f;
						float rhi = tc;
						float rt = 0.5f * tc;
						float r2 = rLocal * rLocal;
						[loop] for (int rStep = 0; rStep < 6; ++rStep)
						{
							float3 pt = p0 + rayDirWS * rt;
							float3 st = pt - clamp(pt, bmin, bmax);
							float val = dot(st, st) - r2;
							if (val > 0.0f) rlo = rt;
							else rhi = rt;
							float deriv = 2.0f * dot(st, rayDirWS);
							float rn = (deriv < -1e-6f) ? (rt - val / deriv) : (0.5f * (rlo + rhi));
							rt = (rn > rlo && rn < rhi) ? rn : (0.5f * (rlo + rhi));
						}
						tHit = rt;
					}
				}

				float3 pHit = p0 + rayDirWS * tHit;
				float3 sHit = pHit - clamp(pHit, bmin, bmax);
				float sLen = length(sHit);
				float3 nRB = (sLen > 1e-5f) ? (sHit / sLen) : face;

				// 4) Silhouette miss: coarse-to-fine 2D screen march from origTexCoord to the exact first texel outside selfVoxel
				if (minSdf > 0.0f)
				{
					float pxBlock = clamp(surface.depth * TanHalfFOV * 2.0f / max(screenParam.y, 1.0f), 0.0005f, 0.025f);
					float3 pExit = p0 + rayDirWS * trel;
					float3 nOut = nRB;
					if (!expNY && pExit.y < 0.002f && abs(nRB.y) < 0.05f)
					{
						// Protruding vertical cylinder base meeting a solid floor: step down-outward onto the floor
						nOut = normalize(nRB + float3(0.0f, -1.0f, 0.0f));
					}
					else if (!expPY && pExit.y > 0.998f && abs(nRB.y) < 0.05f)
					{
						nOut = normalize(nRB + float3(0.0f, 1.0f, 0.0f));
					}
					float3 nHoriz3D = nOut - rayDirWS * dot(nOut, rayDirWS);
					float nHorizLen = length(nHoriz3D);
					nHoriz3D = (nHorizLen > 1e-4f) ? (nHoriz3D / nHorizLen) : nOut;

					float2 originSS = convertCameraSpaceToScreenSpace(exactPosVS);
					float3 nudgedVS = mul(float4(worldRel + nHoriz3D * (0.05f * blockSize), 1.0f), matView).xyz;
					float2 deltaPx = (convertCameraSpaceToScreenSpace(nudgedVS) - originSS) * screenParam;
					float deltaLen = length(deltaPx);
					float2 stepDirUV = (deltaLen > 1e-4f) ? ((deltaPx / deltaLen) / screenParam) : float2(0.0f, -1.0f / screenParam.y);
					float fgTol = max(0.03f, pxBlock * 2.0f * blockSize);
					float maxMarchPx = clamp(deltaLen * 20.0f * (1.45f * rLocal) + 6.0f, 16.0f, 180.0f);

					float loPx = 0.0f;
					float hiPx = -1.0f;
					bool foundBg = false;
					float2 bestBgUV = origTexCoord;
					float bestBgDepth = 0.0f;
					float3 bestBgPosWS = float3(0.0f, 0.0f, 0.0f);

					[loop] for (int cIdx = 0; cIdx < 8; ++cIdx)
					{
						float curPx = (cIdx == 0) ? 1.0f :
							((cIdx == 1) ? 3.0f :
							((cIdx == 2) ? 6.0f :
							((cIdx == 3) ? 11.0f :
							((cIdx == 4) ? max(18.0f, floor(maxMarchPx * 0.28f + 0.5f)) :
							((cIdx == 5) ? max(28.0f, floor(maxMarchPx * 0.48f + 0.5f)) :
							((cIdx == 6) ? max(42.0f, floor(maxMarchPx * 0.72f + 0.5f)) :
								max(60.0f, floor(maxMarchPx + 0.5f))))))));
						float2 candUV = SnapTexelUV(origTexCoord + stepDirUV * curPx, pixelPhase);
						float candDepth = tex2Dlod(depthSampler, float4(candUV, 0, 0)).r;
						if (candDepth >= 0.01f && candDepth < surface.depth - fgTol)
						{
							// Hit a foreground occluder: bracket [loPx, curPx] in case a narrow gap precedes it
							hiPx = curPx;
							break;
						}
						bool isBg = (candDepth < 0.01f);
						float3 candPosWS = float3(0.0f, 0.0f, 0.0f);
						if (!isBg)
						{
							candPosWS = mul(float4(ViewPosition(candUV, candDepth), 1.0f), matViewInverse).xyz;
							float3 candLocal = (candPosWS - BlockGridOrigin.xyz) * BlockGridOrigin.w - selfVoxel;
							isBg = any(candLocal < -0.015f) || any(candLocal > 1.015f);
						}
						if (isBg)
						{
							hiPx = curPx;
							foundBg = true;
							bestBgUV = candUV;
							bestBgDepth = candDepth;
							bestBgPosWS = candPosWS;
							break;
						}
						loPx = curPx;
						if (curPx >= maxMarchPx)
							break;
					}

					if (hiPx > 0.0f)
					{
						[loop] for (int bIdx = 0; bIdx < 5; ++bIdx)
						{
							if (hiPx - loPx <= 1.1f)
								break;
							float midPx = floor(0.5f * (loPx + hiPx) + 0.5f);
							float2 candUV = SnapTexelUV(origTexCoord + stepDirUV * midPx, pixelPhase);
							float candDepth = tex2Dlod(depthSampler, float4(candUV, 0, 0)).r;
							if (candDepth >= 0.01f && candDepth < surface.depth - fgTol)
							{
								hiPx = midPx;
								continue;
							}
							bool isBg = (candDepth < 0.01f);
							float3 candPosWS = float3(0.0f, 0.0f, 0.0f);
							if (!isBg)
							{
								candPosWS = mul(float4(ViewPosition(candUV, candDepth), 1.0f), matViewInverse).xyz;
								float3 candLocal = (candPosWS - BlockGridOrigin.xyz) * BlockGridOrigin.w - selfVoxel;
								isBg = any(candLocal < -0.015f) || any(candLocal > 1.015f);
							}
							if (isBg)
							{
								hiPx = midPx;
								foundBg = true;
								bestBgUV = candUV;
								bestBgDepth = candDepth;
								bestBgPosWS = candPosWS;
							}
							else
							{
								loPx = midPx;
							}
						}
					}

					if (foundBg)
					{
						float3 bgColorSRGB = tex2Dlod(colorSampler, float4(bestBgUV, 0, 0)).rgb;
						float3 bgLinear = pow(max(bgColorSRGB, 0.0f), 2.2f);
						float4 bgInfo = tex2Dlod(matInfoSampler, float4(bestBgUV, 0, 0));
						float3 bgNorm = tex2Dlod(normalSampler, float4(bestBgUV, 0, 0)).rgb * 2.0f - 1.0f;

						surface.sky.albedo = bgLinear;
						surface.albedo = DecodeSurfaceAlbedo(bgLinear);
						surface.normal = bgNorm;
						surface.category_id = (int)(bgInfo.r * 255.0f + 0.4f);
						sun_light_strength = bgInfo.g;
						torch_light_strength = bgInfo.b;

						if (bestBgDepth < 0.01f)
						{
							surface.depth = bestBgDepth;
							surface.cameraSpacePos = rayVS1 * bestBgDepth;
						}
						else
						{
							float denomBg = dot(rayStepWS, bgNorm);
							float zPlane = (abs(denomBg) > 0.15f) ? (dot(bestBgPosWS - eyeWS, bgNorm) / denomBg) : bestBgDepth;
							if (abs(denomBg) > 0.15f && abs(zPlane - bestBgDepth) < 0.35f && zPlane >= surface.depth - 0.02f)
							{
								surface.depth = zPlane;
								surface.cameraSpacePos = rayVS1 * zPlane;
								surface.texCoord = origTexCoord;
							}
							else
							{
								surface.depth = bestBgDepth;
								surface.cameraSpacePos = ViewPosition(bestBgUV, bestBgDepth);
								surface.texCoord = bestBgUV;
							}
							CalculateMasks(surface);
							float bgBlendCode = floor(bgInfo.a * 255.0f + 0.5f);
							ApplyTerrainZigZagBlend(surface, bgColorSRGB, bgBlendCode);
						}
						return 1.0f;
					}
				}

				surface.normal = nRB;
				float rimAmount = saturate(1.0f - dot(nRB, face));
				float upBias = saturate(nRB.y * 0.5f + 0.5f);
				float bevelSheen = 1.0f + rimAmount * voxFade * (0.06f + 0.05f * upBias);
				return creaseAO * bevelSheen;
			}
		}
	}

	// Screen-space fallback for non-grid convex steps (e.g. stairs/slabs at half-block offsets)
	if (!handledByVoxelGrid)
	{
		float subWidth = 0.06f * fade;
		float2 radius = min(10.0f / screenParam, viewportScale * float2(1.0f / ViewAspect, 1.0f)
			* subWidth / max(2.0f * surface.depth * TanHalfFOV, 0.01f));
		[loop] for (int i = 0; i < 4; ++i)
		{
			float2 axis = i < 2 ? float2(1, 0) : float2(0, 1);
			float2 uv = ClampViewUV(surface.texCoord + axis * ((i == 0 || i == 2) ? radius : -radius));
			float depth = tex2Dlod(depthSampler, float4(uv, 0, 0)).r;
			float3 other = tex2Dlod(normalSampler, float4(uv, 0, 0)).rgb * 2.0f - 1.0f;
			float3 delta = ViewPosition(uv, depth) - surface.cameraSpacePos;
			float across = dot(mul(other, (float3x3)matView), delta);
			if (depth > 0.01f && dot(delta, delta) < 0.04f && dot(delta, faceVS) < 0.0f && across > 0.0f &&
				abs(dot(face, other)) < 0.12f)
			{
				float sw = saturate(1.0f - across / max(subWidth, 0.001f));
				bend += other * sw;
				convexRim = max(convexRim, sw * 0.5f);
			}
		}
		if (dot(bend, bend) > 0.0001f)
		{
			surface.normal = normalize(face + bend);
			float upBias = saturate(surface.normal.y * 0.5f + 0.5f);
			float bevelSheen = 1.0f + convexRim * fade * (0.05f + 0.04f * upBias);
			return bevelSheen;
		}
	}

	return 1.0f;
}

#endif

// Fixed golden-angle disk shared by AO, indirect light and depth of field.
// Literal indices let the shader compiler evaluate the trigonometry once.
#define DISK_TAP(i) (float2(cos((i) * 2.399963f), sin((i) * 2.399963f)) * sqrt(((i) + 0.5f) / 32.0f))
static const float2 Disk32[32] = {
	DISK_TAP(0), DISK_TAP(1), DISK_TAP(2), DISK_TAP(3), DISK_TAP(4), DISK_TAP(5), DISK_TAP(6), DISK_TAP(7),
	DISK_TAP(8), DISK_TAP(9), DISK_TAP(10), DISK_TAP(11), DISK_TAP(12), DISK_TAP(13), DISK_TAP(14), DISK_TAP(15),
	DISK_TAP(16), DISK_TAP(17), DISK_TAP(18), DISK_TAP(19), DISK_TAP(20), DISK_TAP(21), DISK_TAP(22), DISK_TAP(23),
	DISK_TAP(24), DISK_TAP(25), DISK_TAP(26), DISK_TAP(27), DISK_TAP(28), DISK_TAP(29), DISK_TAP(30), DISK_TAP(31)
};
#undef DISK_TAP

float AmbientOcclusionTap(float2 coord, float3 origin, float3 normal, float bias)
{
	float depth = tex2Dlod(depthSampler, float4(coord, 0, 0)).r;
	float3 delta = ViewPosition(coord, depth) - origin;
	float d2 = dot(delta,delta);
	float weight = saturate(dot(normal,delta) * rsqrt(max(d2,0.0001)) - 0.10) * saturate(1.0 - d2 / 1.44);
	return all(coord == ClampViewUV(coord)) && depth > 0.01 && d2 > bias*bias ? weight : 0.0;
}

float AmbientVisibility(SurfaceStruct surface)
{
	if (surface.mask_sky || surface.mask_water) return 1.0;
	float3 normal = normalize(mul(surface.normal, (float3x3)matView));
	// Limit the projected radius as a fraction of the viewport so contact
	// shading at the same camera distance is stable across resolutions.
	float projected = min(0.039, 0.42 / max(surface.depth * TanHalfFOV, 0.1));
	float2 radius = float2(projected / ViewAspect, projected) * viewportScale;
	float total = 0;
	int count = QualityLevel >= 6 ? 12 : 8;
	radius *= sqrt(32.0f / count);
	float bias = max(0.012, surface.depth * 0.0015);
	// Constant disk indices let the GPU overlap the independent depth
	// fetches. Keep taps outside this viewport at zero in split views.
#define AO_TAP(i) total += AmbientOcclusionTap(surface.texCoord + Disk32[i] * radius, surface.cameraSpacePos, normal, bias)
	AO_TAP(0); AO_TAP(1); AO_TAP(2); AO_TAP(3);
	AO_TAP(4); AO_TAP(5); AO_TAP(6); AO_TAP(7);
	if (count == 12)
	{
		AO_TAP(8); AO_TAP(9); AO_TAP(10); AO_TAP(11);
	}
#undef AO_TAP
	return saturate(1.0 - total * 1.92 * LightingStrength.x / count);
}

float ContactVisibility(SurfaceStruct surface)
{
	if (surface.mask_sky || surface.mask_water || surface.category_id == 255 || surface.NdotL <= 0) return 1.0;
	float3 direction = normalize(mul(sunDirection, (float3x3)matView));
	float count = (QualityLevel >= 6) ? 12.0 : ((QualityLevel >= 5) ? 8.0 : 4.0);
	float ign = InterleavedGradientNoise(surface.texCoord * screenParam);
	float minThickness = max(0.02, surface.depth * 0.005);
	float maxThickness = 0.12 + surface.depth * 0.008;
	[loop] for (int stepIndex = 0; stepIndex < 12; stepIndex++)
	{
		if (stepIndex >= count) break;
		float t = ((float)stepIndex + ign) / count;
		float3 position = surface.cameraSpacePos + direction * (0.04 + t * 0.85);
		if (position.z <= 0.01) break;
		float2 coord = convertCameraSpaceToScreenSpace(position);
		if (any(coord <= viewportOffset) || any(coord >= viewportOffset + viewportScale)) break;
		float depth = tex2Dlod(depthSampler, float4(coord, 0, 0)).r;
		float difference = position.z - depth;
		if (depth > 0.01 && difference > minThickness && difference < maxThickness)
			return saturate(1.0 - 0.60 * LightingStrength.y * (1.0 - t));
	}
	return 1.0;
}

// do basic surface color calculation here (without reflection)
// x = probe lighting, y = participating media, z = auto exposure, w = diagnostic view.
float4 Cinema;
float4 ReprojectX;
float4 ReprojectY;
float4 ReprojectW;
float4 HistoryOptions;
float4 VolumeSize;
texture volumeTexture;
sampler volumeSampler:register(s11) = sampler_state
{
	Texture = <volumeTexture>;
	MinFilter = Point;
	MagFilter = Point;
	AddressU = clamp;
	AddressV = clamp;
};

// Opaque pass only. Slot 5 becomes the opaque water depth in the next pass.
float4 ProbeLighting(SurfaceStruct surface)
{
	if (surface.mask_sky || BlockSkyVolume.w <= 0) return 0;
	float3 world = mul(float4(surface.cameraSpacePos,1), matViewInverse).xyz;
	float3 p = (world - BlockSkyVolume.xyz) * BlockSkyVolume.w + surface.normal * 0.51;
	float3 delta = abs((world - matViewInverse[3].xyz) * BlockSkyVolume.w);
	float fade = 1 - smoothstep(8.0,14.0,max(delta.x,max(delta.y,delta.z)));
	if (fade <= 0 || any(p < 0) || any(p >= 32)) return 0;
	float3 grid = clamp(p - 0.5, 0, 31);
	float3 base = floor(grid);
	float3 fraction = frac(grid);
	float4 total = 0;
	[unroll] for (int i=0; i<8; ++i)
	{
		float3 side = float3(i%2, (i/2)%2, i/4);
		float3 cell = min(base + side, 31);
		float2 tile = float2(fmod(cell.y,8),floor(cell.y/8));
		float2 uv = (tile*32 + cell.xz + 0.5)/float2(256,128);
		float4 probe = tex2Dlod(compositeSampler,float4(uv,0,0));
		float3 w = lerp(1-fraction,fraction,side);
		float front = saturate(1 + dot(cell-grid,surface.normal)*1.9);
		float weight = w.x*w.y*w.z*front*smoothstep(0.01,0.55,probe.a);
		total += float4(probe.rgb,1)*weight;
	}
	fade *= saturate(total.a * 4);
	return float4(total.rgb * (fade/max(total.a,0.001)),fade);
}

float BlockSkyOpenness(SurfaceStruct surface)
{
	if (BlockSkyVolume.w <= 0.0f || surface.mask_sky)
		return 1.0f;
	float3 world = mul(float4(surface.cameraSpacePos, 1.0f), matViewInverse).xyz;
	float3 p = (world - BlockSkyVolume.xyz) * BlockSkyVolume.w + surface.normal * 0.51f;
	float3 eye = (matViewInverse[3].xyz - BlockSkyVolume.xyz) * BlockSkyVolume.w;
	float3 distance = abs(p - eye);
	float weight = 1.0f - smoothstep(8.0f, 14.0f, max(distance.x, max(distance.y, distance.z)));
	if (any(p < 0.0f) || any(p >= 32.0f))
		return 1.0f;
	if (weight <= 0.0f)
		return 1.0f;
	float2 inTile = clamp(p.xz, 0.5f, 31.5f);
	float y = clamp(p.y - 0.5f, 0.0f, 31.0f);
	float lo = floor(y);
	float hi = min(lo + 1.0f, 31.0f);
	float2 tile0 = float2(fmod(lo, 8.0f), floor(lo / 8.0f));
	float2 tile1 = float2(fmod(hi, 8.0f), floor(hi / 8.0f));
	float a = tex2Dlod(blockSkySampler, float4((tile0 * 32.0f + inTile) / float2(256,128), 0, 0)).r;
	float b = tex2Dlod(blockSkySampler, float4((tile1 * 32.0f + inTile) / float2(256,128), 0, 0)).r;
	return lerp(1.0f, lerp(a, b, frac(y)), weight);
}


// Up to three trapezoidal openings in camera space. Origin/axis/rise describe
// the sill center, horizontal unit vector and sill-to-header displacement.
// Origin.w and Rise.w are the lower and upper half widths in world units.
float4 WindowOrigin0;
float4 WindowOrigin1;
float4 WindowOrigin2;
float4 WindowAxis0;
float4 WindowAxis1;
float4 WindowAxis2;
float4 WindowRise0;
float4 WindowRise1;
float4 WindowRise2;
float4 WindowLight0;
float4 WindowLight1;
float4 WindowLight2;
// Rain amount, signed lateral wind, elapsed simulation seconds, local light range.
float4 WindowWeather;

float3 OpeningLight(float3 pos, float3 normal, float3 viewDir,
                    float4 sill, float4 rise, float3 light, float3 albedo)
{
    float3 offset = sill.xyz + 0.55 * rise.xyz - pos;
    float d2 = max(dot(offset, offset), 0.002);
    float3 direction = offset * rsqrt(d2);
    float area = (sill.w + rise.w) * length(rise.xyz);
    float solidAngle = area / max(area + 1.8 * d2, 0.001);
    float incidence = saturate(dot(normal, direction) * 0.78 + 0.22);
    float highlight = saturate(dot(reflect(-viewDir, normal), direction));
    float fresnel = 0.028 + 0.16 * pow(1.0 - saturate(dot(normal, viewDir)), 5.0);
    return light * solidAngle * (albedo * (0.17 + 3.6 * incidence)
                                + fresnel * pow(highlight, 10.0));
}

#include "composite_fl93.h"

#ifndef PARA_FL_9_3
#include "surface_lighting.h"
// See DeferredPointGrid. w is zero when the legacy stencil path owns points.
float4 DeferredPointGrid;
sampler pointDataSampler:register(s12) = sampler_state
{
	MinFilter = Point;
	MagFilter = Point;
	MipFilter = None;
	AddressU = clamp;
	AddressV = clamp;
};
float4 PointData(float index)
{
	float row = floor(index*(1.0/256.0));
	float2 uv = (float2(index-row*256.0,row)+.5)*float2(1.0/256.0,DeferredPointGrid.w);
	return tex2Dlod(pointDataSampler,float4(uv,0,0));
}

float3 DeferredPoints(float2 uv, float3 world, float3 n, float3 v, float3 base, float2 rm, float3 layers)
{
	float first = 0;
	int count = int(DeferredPointGrid.z);
	[branch] if (DeferredPointGrid.x > 0)
	{
		float2 coord = (uv-viewportOffset)/viewportScale;
		// OpenGL samples the render target bottom-up.
		if (matProjection._22 < 0) coord.y = 1-coord.y;
		float2 tile = min(floor(saturate(coord)*DeferredPointGrid.xy),DeferredPointGrid.xy-1);
		float4 header = PointData(1+3*DeferredPointGrid.z+tile.y*DeferredPointGrid.x+tile.x);
		first = header.x;
		count = int(header.y);
	}
	float3 total = 0;
	[loop] for (int i=0; i<count; ++i)
	{
		float id = float(i);
		if (first > 0)
		{
			float address = first + id;
			float texel = floor(address*.25);
			id = PointData(texel)[int(address-texel*4)];
		}
		float offset = 1+3*id;
		float4 sphere = PointData(offset);
		float3 delta = sphere.xyz-world;
		float d2 = dot(delta,delta);
		[branch] if (d2 < sphere.w*sphere.w)
		{
			float d = sqrt(d2);
			float4 energy = PointData(offset+1);
			float fade = 1-d/sphere.w;
			float a = fade*fade;
			if (energy.w > .5)
			{
				// Original CLightObject coefficients and soft range cutoff.
				float3 coeff = PointData(offset+2).xyz;
				a = saturate((sphere.w-d)/min(1.0,.2*sphere.w))/max(.0001,dot(coeff,float3(1,d,d2)));
			}
			total += ShapeLight(n,v,delta/max(.0001,d),base,rm,layers)*energy.rgb*a;
		}
	}
	return total;
}
#endif

PSOut ShadeOpaque(VSOutput input, bool windowLighting)
{
#ifdef PARA_FL_9_3
	// Keep both MRT outputs and their light-mask channels. Opening lights
	// and indirect lighting are omitted on the low-end path.
	float2 uv = input.texCoord;
	float depth = GetDepth(uv);
	float sky = max(depth, farDepthAt(uv)) < 0.01 ? 1 : 0;
	float light = tex2D(matInfoSampler, uv).g;
	PSOut result;
	float3 lit = LightScene93(uv, 1 - timeMidnight).rgb;
	result.Color = float4(farAt(uv, depth) ? tex2D(colorSampler, uv).rgb : lit, 1);
	result.Color2 = float4(sky, light, light, 0);
	return result;
#else
	//Initialize surface properties required for lighting calculation for any surface that is not part of the sky
	SurfaceStruct surface = (SurfaceStruct)0;
	float2 texCoord = input.texCoord;
	surface.texCoord = texCoord;
	float4 rawColor = tex2D(colorSampler, texCoord);
	float3 rawColorSRGB = rawColor.rgb;
	surface.depth = GetDepth(texCoord);
	if (farAt(texCoord,surface.depth)) {
		PSOut farResult;
		farResult.Color=float4(rawColorSRGB,1);
		farResult.Color2=float4(0,0,0,1);
		return farResult;
	}
	// Sky is already shaded. Keep it out of material, PCSS, AO and probe work.
	[branch] if (surface.depth < 0.01)
	{
		PSOut sky;
		sky.Color = float4(rawColorSRGB,1);
#ifdef FILM_EFFECTS
		if (UseSceneFog < 0.5 && TransparentSky < 0.5)
		{
			float3 ray = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
			float3 original = pow(max(rawColorSRGB,0.0), 2.2);
			float3 tint = FilmSky(ray);
			float3 dome = tint * (0.66 + original.g * 0.66) + original * 0.15;
			float disc = smoothstep(0.70, 1.0, min(original.r,original.g));
			dome += original * disc * 0.48;
			sky.Color.rgb = pow(lerp(dome, original, saturate(rainStrength + CloudThickness)), 1.0/2.2);
		}
#endif
		sky.Color2 = float4(1,1,1,0);
		if (SkyVisibilityView > 0.5) sky.Color = float4(0.15,0.15,0.15,1);
		else if (Cinema.w == 1) sky.Color = float4(1,1,1,1);
		else if (Cinema.w == 2 && Cinema.x > 0) sky.Color = float4(0,0,0,1);
		return sky;
	}
	surface.albedo = pow(max(rawColorSRGB, 0.0f), 2.2f);
	surface.sky.albedo = surface.albedo;
	surface.albedo = DecodeSurfaceAlbedo(surface.albedo);
	float4 normalData = GetNormal(texCoord);
	surface.normal = normalData.xyz;
	surface.CameraEye = input.CameraEye;
	surface.cameraSpacePos = input.CameraEye * surface.depth;
	// r:category id,  g: sun light value, b: torch light value, a: terrain blend or finish code
	float4 block_info = tex2D(matInfoSampler, texCoord);
	surface.category_id = (int)(block_info.r * 255.0 + 0.4);
	float sun_light_strength = block_info.g;
	float torch_light_strength = block_info.b;
	CalculateMasks(surface);
	float code = floor(block_info.a * 255.0 + 0.5);
	bool physical = surface.category_id == 255 && LayeredFinish(code);
	float3 localLight = 0;
	float3 lit = rawColorSRGB * rawColorSRGB * 8.0;
	float sunShare = block_info.b;
	[branch] if (DeferredPointGrid.w > 0)
	{
		float3 world = mul(float4(ViewPosition(texCoord,surface.depth),1),matViewInverse).xyz;
		float3 v = normalize(matViewInverse[3].xyz-world);
		float3 n = normalize(surface.normal);
		float3 base = surface.albedo;
		float2 rm = SurfaceFinish(code,surface.category_id,1-normalData.w);
		float3 layers = float3(0,1,0);
		float3 sun = 0;
		float layeredId = (code - 251) * 256 + floor(rawColor.a * 255 + .5);
		// Slot 1023 (code=254, color.a=1.0) marks pre-lit Scene3D surfaces already shaded in scene3d.fx.
		bool sharedPhysical = physical && layeredId < 1022.5;
		[branch] if (sharedPhysical)
		{
			float index = 1 + 3*DeferredPointGrid.z + DeferredPointGrid.x*DeferredPointGrid.y
				+ 4*layeredId;
			float4 finish = PointData(index);
			float4 emission = PointData(index+1);
			rm = finish.xy;
			layers = float3(finish.zw,emission.w);
			base = surface.sky.albedo;
			lit = LayeredSurface(n,v,base,float4(rm,block_info.gb),layers,
				PointData(index+3).rgb,PointData(index+2).rgb,PointData(0),sun);
			lit += sun + emission.rgb;
		}
		if (DeferredPointGrid.z > 0 && !(physical && !sharedPhysical))
			localLight = DeferredPoints(texCoord,world,n,v,base,rm,layers);
		if (sharedPhysical)
		{
			lit += localLight;
			float3 weights = float3(.2126,.7152,.0722);
			sunShare = dot(weights,sun)/max(.0001,dot(weights,lit));
			lit = min(lit,8.0);
		}
	}
	// Only the direct solar fraction is shadowed. Emission and local lights
	// keep their intensity behind occluders in the world shadow map.
	[branch] if (physical)
	{
		CalculateNdotL(surface);
		ShadingStruct directLight = (ShadingStruct)0;
		directLight.direct = sunShare;
		float visibility = CalculateSunlightVisibility(surface,directLight);
		float ao = 1.0;
		if (QualityLevel >= 5 && LightingStrength.x > 0) ao = AmbientVisibility(surface);
		float sun = visibility * (1.0-rainStrength) * (1.0-CloudThickness);
		lit *= lerp(1.0,sun,sunShare) * ao;
		PSOut result;
		result.Color = float4(pow(max(lit,0.0),1.0/2.2),1.0);
		result.Color2 = float4(0,visibility,block_info.g,0);
		if (Cinema.w == 1) result.Color = float4(ao.xxx,1);
		return result;
	}
#ifdef BLOCK_SURFACE_EFFECTS
	float selfBlendCode = floor(block_info.a * 255.0 + 0.5);
	float2 pixelPhase = frac(texCoord * screenParam);

	ApplyTerrainZigZagBlend(surface, rawColorSRGB, selfBlendCode);
	float borderCreaseAO = ApplyRoundedBlockBorders(surface, sun_light_strength, torch_light_strength, pixelPhase);
	CalculateMasks(surface);
	surface.albedo *= borderCreaseAO;
#endif
	float skyOpenness = 1.0;
	[branch] if (QualityLevel >= 10)
		skyOpenness = BlockSkyOpenness(surface);
	if (SkyVisibilityView > 0.5f)
	{
		// Preserve the opaque measurement in MRT1 across the subsequent alpha pass.
		// Use display gray directly so a given visibility always has the same value.
		float gray = surface.mask_sky ? 0.15f : skyOpenness;
		PSOut measured;
		measured.Color = float4(gray, gray, gray, 1.0f);
		measured.Color2 = measured.Color;
		return measured;
	}

	//Remove the sky from surface albedo, because sky will be handled separately
	surface.albedo *= 1.0f - float(surface.mask_sky);
	//Initialize sky surface properties (solar disc + corona by day, textured moon + halo by night)
	surface.sky.albedo = surface.sky.albedo * float(surface.mask_sky);

	//Initialize original Lightmap values
	RawLightmapStruct rawLightmap;
	rawLightmap.torch = GetLightmapTorch(torch_light_strength);
	rawLightmap.sky = GetLightmapSky(sun_light_strength);

	//Calculate surface shading
	ShadingStruct shading;
	CalculateNdotL(surface);
	float directSunShading = CalculateDirectLighting(surface); //Calculate direct sunlight without visibility check (shadows)
	shading.direct = lerp(CloudThickness, 1.0, directSunShading);
	shading.sunlightVisibility = CalculateSunlightVisibility(surface, shading);
	// A contact ray cannot make a fully shadowed receiver darker.
	[branch] if (QualityLevel >= 4 && LightingStrength.y > 0 && RenderOptions.x >= 0.5 && rainStrength < 0.99)
	{
		if (shading.sunlightVisibility > 0.0)
			shading.sunlightVisibility = min(shading.sunlightVisibility, ContactVisibility(surface));
	}
	// Keep sunlight occlusion independent of lamps. Their energy is added below.
	if (QualityLevel < 5)
		shading.sunlightVisibility = lerp(shading.sunlightVisibility, 1.0f, smoothstep(0.0f, 1.0f, torch_light_strength));
	if (surface.category_id == 255) {
		// Soften cast shadows on character faces/bodies so shadowed skin stays clean and readable
		shading.sunlightVisibility = lerp(0.50f, 1.0f, shading.sunlightVisibility);
	}
	shading.direct *= lerp(CloudThickness, 1.0, shading.sunlightVisibility);
	shading.direct *= 1.0f - rainStrength;
	shading.direct *= 1.0f - CloudThickness;
	shading.direct *= pow(rawLightmap.sky, 0.1f);
	shading.skylight = CalculateSkylight(surface);

	// Golden-hour warm transmittance by day + silvery directional moonlight by night
	float horizonWarmth = (1.0f - smoothstep(0.04f, 0.40f, saturate(sunDirection.y))) * saturate(1.0f - timeMidnight * 2.0f);
	float3 warmSunColor = SunColor.rgb * lerp(float3(1.0f, 1.0f, 1.0f), float3(1.20f, 0.84f, 0.58f), horizonWarmth);
	float moonLightStrength = smoothstep(0.08f, 0.55f, timeMidnight) * (1.0f - rainStrength) * (1.0f - CloudThickness);
	float3 moonDirectColor = float3(0.14f, 0.22f, 0.38f) * moonLightStrength;
#ifdef FILM_EFFECTS
	{
		float warmth = 1.0 - smoothstep(0.05,0.75,timeNoon);
		float3 key = lerp(float3(1.04,0.86,0.70), float3(1.23,0.55,0.24), warmth);
		warmSunColor = key * smoothstep(0.0,0.18,timeNoon);
	}
#endif
	float3 activeCelestialColor = warmSunColor + moonDirectColor;

	//Colorize surface shading and store in lightmaps
	LightmapStruct lightmap = (LightmapStruct)0;
	lightmap.sunlight = activeCelestialColor * shading.direct;
	lightmap.skylight = rawLightmap.sky;
	lightmap.skylight *= shading.skylight;
	// Keep the uniform gates outside the texture loops. A per-pixel
	// select can flatten the gather even when the preset disables it.
	float ambientAO = 1.0;
	[branch] if (QualityLevel >= 5 && LightingStrength.x > 0)
	{
		if (rawLightmap.sky + rawLightmap.torch > 0.0001 || Cinema.w == 1)
			ambientAO = AmbientVisibility(surface);
	}
	float4 gi = 0;
	[branch] if (Cinema.x >= 0.5)
		gi = ProbeLighting(surface);
	lightmap.skylight *= min(ambientAO, lerp(0.40f, 1.0f, skyOpenness));
	float3 hemi = lerp(float3(1.08,0.88,0.74),float3(0.82,0.96,1.19),saturate(surface.normal.y*0.5+0.5));
	lightmap.skylight *= lerp(hemi,1.0,timeMidnight);
	//give some ambient sunlight plus some base ambient at night. 
	lightmap.skylight *= (SunColor.rgb*(1.0f - CloudThickness)*2.0 + lerp(1.0, 0.14f, pow(timeMidnight, 0.6)));
	// Subtle cool sky-dome chromaticity in daytime shadows for natural warm/cool sun-shadow separation
	float shadowCoolness = (1.0f - shading.sunlightVisibility) * saturate(1.0f - timeMidnight * 1.5f) * (1.0f - rainStrength) * 0.32f;
	lightmap.skylight *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.84f, 0.94f, 1.15f), shadowCoolness);

	// Warm ground-bounce GI on undersides & opposite-sun faces
	float bounceGeom = saturate(-surface.NdotL * 0.5f + 0.5f) * 0.65f + saturate(-surface.normal.y) * 0.35f;
	lightmap.bouncedSunlight = rawLightmap.sky * bounceGeom * warmSunColor * (0.065f * (1.0f - rainStrength) * (1.0f - CloudThickness));

#ifdef FILM_EFFECTS
	{
		// Hemispherical sky and warm ground bounce, still occluded by roofs and AO.
		float night = smoothstep(0.0,0.32,timeMidnight);
		float3 fill = lerp(float3(0.138,0.105,0.134), FilmAmbient.rgb,
			saturate(surface.normal.y * 0.5 + 0.5));
		// A world-space side fill separates adjacent walls even in shadow.
		// Zero on horizontal faces, continuous around bevels, independent of the camera.
		float side = dot(surface.normal.xz, float2(-0.6, 0.8));
		fill += float3(0.064,0.044,0.018) * side * FilmAmbient.w;
		fill *= lerp(float3(1,1,1), float3(0.19,0.22,0.38), night);
		float cover = sqrt(rawLightmap.sky) * ambientAO * (1.0 - 0.45 * rainStrength);
		lightmap.skylight = fill * (FilmSettings.x * cover / 0.068);
	}
#endif

	// also give torch light some fake shading to make custom model look more dimentional at night. 
	float fakeTorchShading = 1.0;
	if (surface.category_id == 255) {
		fakeTorchShading = (directSunShading * 0.6 + 0.4);
		// Keep character ambient skylight soft and clean so shadowed faces don't turn muddy
		lightmap.skylight *= (directSunShading * 0.2 + 0.8);
	}
	lightmap.torchlight = (rawLightmap.torch * fakeTorchShading) * TorchLightColor;
	lightmap.torchlight *= lerp(1.0,ambientAO,0.50);

	//Apply lightmaps to albedo and generate final shaded surface
	FinalStruct final = (FinalStruct)0;
	float3 diffuse = surface.albedo;
	if (QualityLevel >= 5)
	{
		float metallic = SurfaceFinish(floor(block_info.a * 255.0 + 0.5),surface.category_id,0).y;
		diffuse *= lerp(0.96,0.18,metallic);
	}
	final.sunlight = diffuse * (lightmap.sunlight + lightmap.bouncedSunlight * (1 - gi.a));
	if (QualityLevel >= 6 && (surface.category_id == 18 || surface.category_id == 31))
	{
		float3 view = normalize(mul(surface.CameraEye,(float3x3)matViewInverse));
		float through = pow(saturate(dot(view,sunDirection)),4) * saturate(-surface.NdotL);
		final.sunlight *= 0.74 + 0.26 * saturate(surface.NdotL);
		final.sunlight += surface.albedo * warmSunColor * through * rawLightmap.sky * (1-rainStrength) * 0.46;
	}
	final.skylight = diffuse * lightmap.skylight;
	final.torchlight = surface.albedo * lightmap.torchlight;
	final.glow_torch = surface.albedo * (float(surface.mask_torch) * TorchLightColor);

#ifdef NIGHT_EYE_EFFECT
#ifdef FILM_EFFECTS
	float nightEyeAmount = timeMidnight * 0.12;
#else
	float nightEyeAmount = timeMidnight*0.8;
#endif
	DoNightEye(final.sunlight, nightEyeAmount);
	DoNightEye(final.skylight, nightEyeAmount);
#endif

	// Let emissive textures keep their detail, even in bright daylight.
	float torchGain = QualityLevel >= 5 ? lerp(1.06,1.36,timeMidnight) : 1.65;
	float lampGain = QualityLevel >= 5 ? 1.45 : 2.5;
#ifdef FILM_EFFECTS
	final.torchlight *= float3(1.0,0.66,0.40);
	final.glow_torch *= float3(1.85,1.17,0.64);
#endif
	float3 finalComposite;
	finalComposite = final.sunlight	    * 1.0f					//Add direct sunlight/moonlight + bounce GI
		+ final.skylight     * 0.068f					//Add ambient skylight
		+ final.torchlight   * torchGain					//Add light coming from emissive blocks
		+ final.glow_torch   * lampGain					// add torch, lamp, lava glow
		;
    if (windowLighting && !surface.mask_sky && surface.depth > 0.01 && surface.depth < WindowWeather.w) {
        float3 pos = surface.cameraSpacePos;
        float3 n = normalize(mul(surface.normal,(float3x3)matView));
        float3 v = normalize(-pos);
        float falloff = 1.0 - smoothstep(0.72 * WindowWeather.w, WindowWeather.w, length(pos));
        finalComposite += falloff * (
            OpeningLight(pos,n,v,WindowOrigin0,WindowRise0,WindowLight0.rgb,surface.albedo) +
            OpeningLight(pos,n,v,WindowOrigin1,WindowRise1,WindowLight1.rgb,surface.albedo) +
            OpeningLight(pos,n,v,WindowOrigin2,WindowRise2,WindowLight2.rgb,surface.albedo));
    }
	float3 indirect = gi.rgb * diffuse * lerp(1.0,0.52,saturate(CloudThickness + rainStrength));
	finalComposite += indirect + localLight;
	if (Cinema.w == 1 || (Cinema.w == 2 && Cinema.x > 0))
	{
		PSOut debugOut;
		debugOut.Color = float4(Cinema.w == 1 ? ambientAO.xxx : sqrt(saturate(indirect*6)),1);
		debugOut.Color2 = debugOut.Color;
		return debugOut;
	}
	//Apply sky to final composite
	finalComposite += surface.sky.albedo;


	// Convert final image back into gamma 0.45 space
	finalComposite.rgb = pow(finalComposite.rgb, (1.0f / 2.2f));

	PSOut o;
	o.Color = float4(finalComposite.rgb, 1.0);
	// r: sky occlusion mask (for god rays), g: sunlight visibility (for specular), b: raw sky lightmap
	o.Color2 = float4(float(surface.mask_sky), surface.shadow * pow(rawLightmap.sky, 0.2f), rawLightmap.sky, gi.a);
	return o;
#endif
}

PSOut CompositePS0(VSOutput input) { return ShadeOpaque(input, false); }
PSOut WindowLightingPS(VSOutput input) { return ShadeOpaque(input, true); }

float4 ComputeFakeSkyReflection(inout SurfaceStruct2 surface)
{
	float3 fogLinear = pow(max(g_FogColor.rgb, 0.0f), 2.2f);
	float3 skyTint = fogLinear * lerp(0.85f, 0.25f, timeMidnight);
	return float4(skyTint, 1.0f);
}

void ApplyRainSurface(inout SurfaceStruct2 surface)
{
	if (RainGridOrigin.w <= 0 || surface.depth <= 0.01f || surface.normal.y < 0.7f ||
		surface.category_id == 255 || surface.category_id == 31 || surface.category_id == 18 ||
		surface.category_id == 5 || surface.category_id == 8 || surface.category_id == 9)
		return;

	float3 viewPos = ViewPosition(surface.texCoord, surface.depth);
	float3 renderPos = mul(float4(viewPos, 1.0f), matViewInverse).xyz;
	float3 grid = (renderPos - RainGridOrigin.xyz) * RainGridOrigin.w;
	float2 column = floor(grid.xz);
	if (any(column < 0.0f) || any(column >= 64.0f)) return;
	float2 bytes = floor(tex2Dlod(blockSkySampler, float4((column + 0.5f) / 64.0f, 0, 0)).rg * 255.0f + 0.5f);
	// Top faces sit on the boundary of the air cell. Step just inside the solid.
	if (floor(grid.y - 0.02f) != bytes.x + bytes.y * 256.0f) return;

	float distanceFade = 1.0f - smoothstep(20.0f, 27.0f, length(viewPos) * RainGridOrigin.w);
	float wet = RainSurfaceStrength.x * distanceFade;
	surface.finish.x = lerp(surface.finish.x, min(surface.finish.x,0.22), saturate(wet));
	surface.color *= 1.0f - wet * (0.34f - 0.16f * surface.specularity);
	if (RainSurfaceStrength.y * distanceFade <= 0.001f || surface.normal.y < 0.97f) return;

	// World-locked irregular pools. The waterline expands as rain strengthens.
	float2 p = (WaterView.zw + mul(viewPos, (float3x3)matViewInverse).xz) * RainGridOrigin.w;
	float basin = sin(p.x * 1.27f + sin(p.y * 1.72f)) + cos(p.y * 1.38f + p.x * 0.47f)
		+ 0.36f * sin(p.x * 3.05f - p.y * 2.41f);
	basin += 0.12f * sin(p.x * 6.7f + sin(p.y * 8.3f)) + 0.06f * cos(p.y * 11.2f);
	float pool = smoothstep(1.5f, 2.0f, basin + 1.15f * RainSurfaceStrength.y)
		* RainSurfaceStrength.y * distanceFade;
	if (pool <= 0.001f) return;
	// Trace the flat water surface. A high-frequency normal bends adjacent rays
	// across different parts of the same reflected silhouette.
	float3 normalVS = normalize(mul(float3(0, 1, 0), (float3x3)matView));
	// Limit the sky fallback in the HDR pass so the stone texture stays visible.
	float3 sky = ComputeFakeSkyReflection(surface).rgb;
	float luminance = dot(surface.color, float3(0.2126f, 0.7152f, 0.0722f));
	float skyLuminance = max(dot(sky, float3(0.2126f, 0.7152f, 0.0722f)), 0.0001f);
	float3 reflected = sky * min(1.0f, (3.2f * luminance + 0.002f) / skyLuminance);
	if (RenderOptions.y > 0.5f)
	{
		float4 hit = ComputeRayTraceReflection(viewPos, normalVS, false, 0.0);
		reflected = lerp(reflected, hit.rgb, hit.a);
	}
	// Ripples modulate the glint while the reflected silhouette stays anchored.
	float t = WaterView.y;
	float2 ripple = float2(sin(p.x * 8.0f + p.y * 3.0f + t * 4.0f), cos(p.y * 7.0f - t * 3.4f));
	float3 rippleVS = mul(float3(ripple.x, 0, ripple.y), (float3x3)matView);
	float grazing = 1.0f - saturate(dot(-normalize(viewPos), normalize(normalVS + rippleVS * (0.018f * rainStrength))));
	surface.color = lerp(surface.color * (1.0f - 0.28f * pool), reflected,
		pool * (0.08f + 0.56f * grazing * grazing));
}

#ifdef FILM_EFFECTS
// Crossed wave trains anchored to the world, with shorter waves filtered
// at grazing angles. Wakes and rain are applied on top by ApplyWaterRipples.
void ApplyFilmWater(inout SurfaceStruct2 surface, float skyLight, float waterPath)
{
	float3 ray = mul(surface.cameraSpacePos, (float3x3)matViewInverse);
	float footprint = 2.0 * TanHalfFOV * surface.depth /
		(max(screenParam.y * viewportScale.y, 1.0) * max(abs(normalize(ray).y), 0.08));
	float2 p = (WaterView.zw + ray.xz) * float2(2.6,0.85);
	float t = WaterView.y * (0.83 * FilmSettings.z);
	float fade = FilmSettings.y * (1.0 - smoothstep(0.14,0.72,footprint));
	float a = 0.0, b = 0.0;
	// Skip only bands whose filter has reached zero. The footprint varies
	// smoothly over the plane, so distant pixels take the same path.
	[branch] if (fade > 0.0)
	{
		a = WaveNoise(p + float2(t,-t)) - 0.5;
		b = WaveNoise(p + float2(-t,2.0*t)) - 0.5;
		[branch] if (footprint < 0.23)
			a += 0.47 * (WaveNoise(p * 2.75 - t) - 0.5) * (1.0 - smoothstep(0.04,0.23,footprint));
		[branch] if (footprint < 0.10)
			a += 0.23 * (WaveNoise(p * 6.0 + float2(t,0)) - 0.5) * (1.0 - smoothstep(0.02,0.10,footprint));
	}
	float3 slope = float3(0.21*b,0,0.14*a) * fade;
	surface.normal = normalize(lerp(float3(0,1,0),surface.normal,0.15) + slope);
	// Reuse the bed path from transmission, not distance to a fixed shore.
	float3 body = lerp(FilmShallow.rgb, FilmDeep.rgb, smoothstep(1.0,11.0,waterPath));
	float energy = saturate(skyLight) * (1.0 - 0.6 * rainStrength);
	body *= (0.95 + 0.46*a*fade) * energy;
	surface.color = lerp(surface.color, body, 0.86 * smoothstep(0.0,4.0,waterPath) * energy);
}
#endif

void ApplyWindWaves(inout SurfaceStruct2 surface, float skyLight)
{
	float3 ray = mul(surface.cameraSpacePos, (float3x3)matViewInverse);
	float2 p = WaterView.zw + ray.xz;
	float t = WaterView.y;
	float footprint = 2.0f * TanHalfFOV * surface.depth /
		(max(screenParam.y * viewportScale.y, 1.0f) * max(abs(normalize(ray).y), 0.08f));
	float swell = 1.0f - smoothstep(0.35f, 1.6f, footprint);
	float chop = 1.0f - smoothstep(0.055f, 0.30f, footprint);
	float2 carrier = sin(float2(dot(p, float2(0.62f, 0.45f)), dot(p, float2(-0.46f, 1.17f))) - t * float2(2.7f, 3.5f));
	float2 slope = float2(0.046f, 0.034f) * carrier.x + float2(-0.020f, 0.052f) * carrier.y;
	// Modulate the short wavelengths by travelling wave groups to avoid a tiled cross-hatch.
	float2 gust = sin(float2(dot(p, float2(0.48f, -0.28f)), dot(p, float2(0.21f, 0.32f))) - t * float2(1.3f, 0.88f));
	float2 q = p + 0.65f * gust;
	float2 waves = sin(float2(dot(q, float2(1.65f, 3.28f)), dot(q, float2(4.63f, -1.61f))) +
		carrier.yx * 1.75f - t * float2(6.0f, 6.9f));
	slope += float2(0.027f, 0.054f) * waves.x + float2(0.038f, -0.013f) * waves.y;
	float2 ripples = sin(float2(dot(q, float2(-5.87f, 10.3f)), dot(q, float2(8.6f, 14.2f))) +
		waves * 2.2f + carrier - t * float2(10.8f, 12.8f));
	slope = slope * swell + (float2(-0.024f, 0.042f) * ripples.x + float2(0.018f, 0.030f) * ripples.y) * chop;
	slope *= 1.10f + 0.26f * gust.y;
	surface.normal = normalize(surface.normal + float3(slope.x, 0, slope.y) * WaterWind);

	// Retain the transmitted lakebed. Looking along the swells catches the
	// brighter sky, while the sun-facing slopes scatter blue-green light.
	float facing = saturate(dot(-normalize(ray), surface.normal));
	float grazing = 1.0f - facing;
	float daylight = saturate(skyLight * (1.0f - timeMidnight));
	float3 sky = lerp(float3(0.025f, 0.17f, 0.29f), float3(0.30f, 0.60f, 0.84f), grazing * grazing);
	float3 water = surface.color * float3(0.21f, 0.47f, 0.39f);
	water += float3(0.004f, 0.24f, 0.22f) * saturate(dot(slope, sunDirection.xz) + 0.02f) * daylight;
	water = lerp(water, sky, (0.012f + 0.42f * pow(grazing, 5.0f)) * daylight);
	surface.color = lerp(surface.color, water, WaterWind);
}

#ifdef FILM_EFFECTS
// Water in the optional block styles: a folded blue sheet or poured resin.
void ApplyStyleWater(inout SurfaceStruct2 surface, float skyLight, float waterPath)
{
	float3 ray = mul(surface.cameraSpacePos, (float3x3)matViewInverse);
	float2 p = WaterView.zw + ray.xz;
	float t = WaterView.y;
	float energy = saturate(skyLight) * (1.0 - 0.5 * rainStrength) * lerp(1.0, 0.12, timeMidnight);
	float footprint = 2.0 * TanHalfFOV * surface.depth /
		(max(screenParam.y * viewportScale.y, 1.0) * max(abs(normalize(ray).y), 0.08));
	float depthTone = smoothstep(0.3, 7.0, waterPath);
	[branch] if (BlockLook < 1.5)
	{
		// Skew the plane into triangles. Each one keeps a single tone.
		const float size = 2.3;
		// Bend the rows a little so the folds do not read as a grid.
		float2 q = (p + float2(0.9 * sin(p.y * 0.31), 0.8 * sin(p.x * 0.23 + 1.3))) / size;
		q.x += q.y * 0.5;
		float2 cell = floor(q), f = frac(q);
		float upper = step(1.0, f.x + f.y);
		float2 center = cell + (upper > 0.5 ? 0.67 : 0.33);
		float tone = 0.5 + 0.28 * sin(center.x * 1.9 + center.y * 0.7 + t * 0.35)
			+ 0.22 * sin(dot(center, float2(12.99, 78.23)));
		float edge = min(min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)), abs(f.x + f.y - 1.0) * 0.71) * size;
		float crease = (1.0 - smoothstep(0.02, 0.03 + 1.5 * footprint, edge)) * saturate(0.09 / (footprint + 0.03));
		float3 sheet = lerp(float3(0.16, 0.45, 0.56), float3(0.035, 0.17, 0.36), depthTone);
		sheet = lerp(sheet, float3(0.62, 0.78, 0.78), 1.0 - smoothstep(0.15, 0.5, waterPath));
		sheet = sheet * (0.45 + 1.10 * tone) + crease * 0.075 * tone;
		surface.color = lerp(surface.color, sheet * energy, 0.80);
	}
	else
	{
		// Clear at the rim, deep in the middle, with slow cast swirls.
		float swirl = 0.5 + 0.5 * sin(p.x * 0.55 + 1.7 * sin(p.y * 0.37 + t * 0.05) + 0.6 * sin(p.x * 0.23));
		float3 resin = lerp(float3(0.13, 0.42, 0.40), float3(0.012, 0.11, 0.17), depthTone);
		resin *= 0.86 + 0.30 * swirl;
		surface.color = lerp(surface.color, resin * energy, 0.28 + 0.34 * depthTone);
	}
}
#endif

void CalculateSpecularReflections(inout SurfaceStruct2 surface)
{
	int category_id = surface.category_id;

	surface.mask_sky = surface.depth < 0.01;
	surface.mask_water = (category_id == 8 || category_id == 9);
	surface.mask_metal = (category_id == 50);
	surface.metalTint = float3(1, 1, 1);
	if (surface.mask_metal)
		surface.metalTint = lerp(tex2D(colorSampler, surface.texCoord).rgb, float3(1, 1, 1), 0.28f);

	if (RenderOptions.y > 0.5 && (surface.mask_water || surface.mask_metal))
	{
		// water is 1 (full), metal has a weak reflective color. 
		float specularity = lerp(1.0, surface.specularity, surface.mask_metal);
		if (QualityLevel >= 5 && surface.mask_metal)
			specularity = (1.0 - 0.88 * surface.finish.x * surface.finish.x) *
				lerp(surface.finish.y,1.0,saturate(surface.specularity));
		// Smooth water reflection normal so adjacent pixels trace coherent reflections instead of speckling.
		bool globalOcean = UseSceneFog > 0.5f && category_id == 8 && WaterView.x <= 0.0f;
		float3 reflectionNormal = surface.normal;
		if (globalOcean)
			reflectionNormal = normalize(lerp(float3(0, 1, 0), surface.normal, 0.15f));
		else if (category_id == 8 && surface.normal.y > 0.65f)
			reflectionNormal = normalize(lerp(float3(0, 1, 0), surface.normal, lerp(0.28f, 0.53f, WaterWind)));
		float3 cameraSpaceNormal = normalize(mul(reflectionNormal, (float3x3)matView));
		float4 hit = float4(0,0,0,0);
		float3 tracedColor = surface.color.rgb;
		if (QualityLevel >= 10 && BlockReflectionEnabled > 0.5f)
		{
			hit = tex2D(blockReflectionSampler, surface.texCoord);
			surface.reflectionConfidence = hit.a;
			if (hit.a > 0.0f)
			{
				float facing = saturate(dot(-normalize(surface.cameraSpacePos), normalize(cameraSpaceNormal)));
				float fresnel = pow(1.0f - facing, 3.0f);
				float strength = surface.mask_water ? lerp(0.36f, 0.92f, fresnel)
					: lerp(0.42f, 0.70f, fresnel) * saturate(specularity);
				tracedColor = lerp(surface.color.rgb, pow(hit.rgb, 2.2f) * surface.metalTint, strength);
				if (hit.a >= 1.0f)
				{
					surface.color.rgb = tracedColor;
					return;
				}
			}
		}
		float4 reflection = ComputeRayTraceReflection(surface.cameraSpacePos, cameraSpaceNormal, surface.category_id == 8, 0.0);
		surface.reflectionConfidence = max(surface.reflectionConfidence, reflection.a);
		float4 fakeSkyReflection = ComputeFakeSkyReflection(surface);
		if (QualityLevel >= 5 && surface.mask_water && !globalOcean)
		{
			float3 ray = reflect(normalize(surface.cameraSpacePos),cameraSpaceNormal);
			float elevation = saturate(mul(ray,(float3x3)matViewInverse).y);
			float clearSky = (1.0 - rainStrength) * (1.0 - CloudThickness) * (1.0 - timeMidnight);
			fakeSkyReflection.rgb *= lerp(float3(1,1,1),float3(0.36,0.63,1.0),elevation * clearSky);
		}

		// When SSR misses off-screen sky on water, blend subtle horizon sky reflection
		float3 reflectedColor = lerp(fakeSkyReflection.rgb, reflection.rgb, reflection.a);
		float reflectBlend = max(reflection.a, surface.mask_water ? 0.28f : 0.0f) * specularity;
		if (QualityLevel >= 5 && surface.mask_water && !globalOcean)
			reflectBlend = lerp(0.48,1.0,reflection.a);

#define USE_WATER_REFLECTION_FRESNEL_EFFECT
#ifdef USE_WATER_REFLECTION_FRESNEL_EFFECT
		float3 cameraSpaceViewDir = -normalize(surface.cameraSpacePos);
		const float fresnelPower = 3.0;
		float fresnel = pow(saturate(1.0 - dot(cameraSpaceViewDir, cameraSpaceNormal)), fresnelPower) * 0.98 + 0.02;
		if (globalOcean)
			fresnel = lerp(fresnel, lerp(0.36f, 0.92f, 1.0f - saturate(dot(cameraSpaceViewDir, cameraSpaceNormal))), reflection.a);
		reflectBlend *= surface.mask_metal ? lerp(0.42f, 0.78f, fresnel) : fresnel;
		reflectedColor *= surface.metalTint;
#endif
#ifdef FILM_EFFECTS
		if (category_id == 8 && surface.normal.y > 0.65 && WaterView.x <= 0.0)
		{
			float3 ray = mul(reflect(-cameraSpaceViewDir,cameraSpaceNormal),(float3x3)matViewInverse);
			float3 sky = lerp(FilmSky(ray),fakeSkyReflection.rgb,saturate(rainStrength + CloudThickness));
			reflectedColor = lerp(sky * surface.skyLight,reflection.rgb,reflection.a);
			// Reveal the bed face-on and keep the reflected skyline at grazing angles.
			float grazing = saturate(1.0 - dot(cameraSpaceViewDir,cameraSpaceNormal));
			reflectBlend = min(0.95, FilmShallow.w + FilmDeep.w * grazing * grazing * grazing);
		}
#endif
		float3 fallback = lerp(surface.color.xyz, reflectedColor, reflectBlend);
		surface.color.xyz = lerp(fallback, tracedColor, hit.a);
	}
}


void CalculateSpecularHighlight(inout SurfaceStruct2 surface)
{
	if (!surface.mask_sky)
	{
		float3 cameraSpaceViewDir = -normalize(surface.cameraSpacePos);
		float3 cameraSpaceNormal = normalize(mul(surface.normal, (float3x3)matView));
		float3 bodyDirection = AtmosphereBodyDirection(sunDirection, timeMidnight > 0.0 ? -sunDirection.y : sunDirection.y);
		float3 celestialDirVS = normalize(mul(bodyDirection, (float3x3)matView).xyz);
		float3 halfVector = normalize(celestialDirVS + cameraSpaceViewDir);
		float HdotN = saturate(dot(halfVector, cameraSpaceNormal));

		float moonSpecFactor = smoothstep(0.08f, 0.55f, timeMidnight) * (1.0f - CloudThickness);
		float3 celestialSpecColor = SunColor + float3(0.22f, 0.34f, 0.58f) * moonSpecFactor;

		if (surface.mask_water)
		{
			// Shimmering sun & moon path on water, masked by real-time PCSS shadows
			float waterFresnel = pow(saturate(1.0f - dot(cameraSpaceViewDir, cameraSpaceNormal)), 4.0f) * 0.85f + 0.15f;
			float glitterPower = 220.0f;
			if (surface.category_id == 8 && abs(surface.normal.y) > 0.7f)
			{
				// Project one pixel onto the mean water plane. Grazing views cover more ripples.
				float viewHeight = max(screenParam.y * viewportScale.y, 1.0f);
				float rayY = mul(cameraSpaceViewDir, (float3x3)matViewInverse).y;
				float footprint = (2.0f * TanHalfFOV * surface.depth) / (viewHeight * max(abs(rayY), 0.08f));
				float unresolved = smoothstep(0.05f, 0.25f, footprint);
				glitterPower = lerp(220.0f, 48.0f, unresolved);
			}
			// Keep the integral of the cosine-power lobe constant as its peak widens.
			float tightGlitter = pow(HdotN, glitterPower) * (2.4f * (glitterPower + 1.0f) / 221.0f);
			float wideShimmer  = pow(HdotN, 28.0f) * 0.20f;
			float waterVis = surface.sunlightVisibility * (1.0f - rainStrength) * (1.0f - CloudThickness * 0.85f);
#ifdef FILM_EFFECTS
			float sun = saturate(dot(reflect(-cameraSpaceViewDir,cameraSpaceNormal),celestialDirVS));
			float sparkle = 2.0 * pow(sun,350.0) + 16.0 * pow(sun,1700.0);
			surface.color += sparkle * float3(1,0.62,0.28) * waterVis * smoothstep(0.0,0.12,timeNoon);
#endif
			surface.color.xyz += (tightGlitter + wideShimmer) * waterFresnel * waterVis * celestialSpecColor;
		}
		else
		{
			if (QualityLevel >= 5)
			{
				float rough = surface.finish.x;
				float nl = saturate(dot(cameraSpaceNormal,celestialDirVS));
				float nv = max(0.05,saturate(dot(cameraSpaceNormal,cameraSpaceViewDir)));
				float vh = saturate(dot(cameraSpaceViewDir,halfVector));
				float a2 = rough*rough*rough*rough;
				float d = HdotN*HdotN*(a2-1)+1;
				float D = a2 / max(0.00001,3.141593*d*d);
				float k = (rough+1)*(rough+1)*0.125;
				float vis = 0.25 / (lerp(nl,1,k)*lerp(nv,1,k));
				float dielectric = 0.04 + 0.04 * saturate(surface.specularity);
				float3 f0 = lerp(dielectric.xxx,surface.metalTint*0.76,surface.finish.y);
				float3 F = f0 + (1-f0)*pow(1-vh,5);
				float3 spec = min(4.0,D*vis*F*nl);
				surface.color += spec * celestialSpecColor * surface.sunlightVisibility * (1-rainStrength);
				return;
			}
			float3 specularHighlight;
			if (surface.mask_metal)
			{
				float polish = saturate(surface.specularity);
				float lobe = pow(HdotN, lerp(20.0f, 96.0f, polish));
				specularHighlight = surface.metalTint * celestialSpecColor * lobe * (0.30f + 0.70f * polish)
					* saturate(dot(cameraSpaceNormal, celestialDirVS)) * surface.sunlightVisibility * (1.0f - rainStrength);
			}
			else
			{
				// everything has some specular light, surface.mask_metal has more
				float gloss = surface.specularity + 0.02; // 0.02 is base specular for all blocks.
				const float fresnelPower = 6.0;
				float fresnel = pow(saturate(1.0 - dot(cameraSpaceViewDir, cameraSpaceNormal)), fresnelPower) * 0.98 + 0.02;
				float spec = pow(HdotN, gloss * 30);
				spec *= fresnel * gloss * surface.sunlightVisibility * (1.0 - rainStrength);
				specularHighlight = spec * celestialSpecColor;
			}

			// For fake torch specular light, we will assume torch light and eye are on the same point, so half vector is actually viewDir.
			if (surface.mask_metal || surface.specularity > 0.01)
			{
				float spec = pow(saturate(dot(cameraSpaceViewDir, cameraSpaceNormal)), 60.0);
				specularHighlight += (TorchLightColor.rgb*pow(surface.torch_light_strength*spec, 3.0));
			}
			surface.color.xyz += specularHighlight;
		}
	}
}

// Screen-space crepuscular sun & moon shafts (god rays) occluded by trees, terrain, and structures
void CalculateCrepuscularLightShafts(inout SurfaceStruct2 surface)
{
	float clearSky = (1.0f - rainStrength) * (1.0f - CloudThickness * 0.9f);
	if (clearSky <= 0.02f || LightingStrength.z <= 0) return;

	float3 bodyDirection = AtmosphereBodyDirection(sunDirection, timeMidnight > 0.0 ? -sunDirection.y : sunDirection.y);
	float3 sunDirVS = normalize(mul(bodyDirection, (float3x3)matView).xyz);
	if (sunDirVS.z <= 0.10f) return;

	float3 viewRayVS = normalize(surface.CameraEye);
	float cosTheta = saturate(dot(viewRayVS, sunDirVS));
	float directionalPhase = pow(cosTheta, 5.0f);
	if (directionalPhase <= 0.002f) return;

	float2 sunScreenUV = convertCameraSpaceToScreenSpace(sunDirVS * 100.0f);
	float2 deltaUV = sunScreenUV - surface.texCoord;
	float distUV = length(deltaUV);
	deltaUV *= min(1.0f, 0.42f / max(distUV, 0.0001f));

	int shaftSteps = QualityLevel >= 9 ? 24 : (QualityLevel >= 5 ? 12 : 8);
	float fSteps = (float)shaftSteps;
	float ign = InterleavedGradientNoise(surface.texCoord * screenParam);

	// Clip the ray to this viewport once. Keep the original spacing and normalization:
	// samples beyond the viewport still count as zero light.
	float2 fromMin = surface.texCoord - viewportOffset;
	float2 fromMax = viewportOffset + viewportScale - surface.texCoord;
	float2 towardMax = step(0.0f, deltaUV);
	float2 invTravel = 1.0f / max(abs(deltaUV), 1e-8f);
	float2 exitT = lerp(fromMin, fromMax, towardMax) * invTravel;
	int endStep = (int)ceil(saturate(min(exitT.x, exitT.y)) * fSteps - ign);
	int firstStep = 0;
	// Include only strictly interior samples when a half-texel offset puts the
	// starting pixel on or beyond the edge of a split viewport.
	[branch] if (any(fromMin <= 0.0f) || any(fromMax <= 0.0f))
	{
		if ((deltaUV.x == 0.0f && (fromMin.x <= 0.0f || fromMax.x <= 0.0f)) ||
			(deltaUV.y == 0.0f && (fromMin.y <= 0.0f || fromMax.y <= 0.0f))) return;
		float2 enterT = -lerp(fromMax, fromMin, towardMax) * invTravel;
		firstStep = (int)clamp(floor(max(enterT.x, enterT.y) * fSteps - ign) + 1.0f, 0.0f, fSteps);
	}
	float occlusionSum = 0.0f;
	[loop] for (int s = firstStep; s < endStep; s++)
	{
		float t = ((float)s + ign) / fSteps;
		float2 sampleUV = surface.texCoord + deltaUV * t;
		float isSky = tex2Dlod(ShadowMapSampler, float4(sampleUV, 0.0f, 0.0f)).r;
		occlusionSum += isSky * (1.0f - t * 0.35f);
	}
	float shaftFactor = (occlusionSum / fSteps) * directionalPhase * clearSky;
	// Stronger shafts across foreground geometry, subtle atmospheric haze on open sky
	shaftFactor *= surface.mask_sky ? 0.20f : 1.0f;

	float horizonBoost = 1.0f - smoothstep(0.05f, 0.45f, saturate(sunDirection.y));
	float3 dayShaftColor = SunColor * lerp(float3(1.0f, 0.95f, 0.85f), float3(1.30f, 0.75f, 0.40f), horizonBoost) * (0.20f + 0.25f * horizonBoost) * saturate(1.0f - timeMidnight * 1.5f);
	float3 nightShaftColor = float3(0.16f, 0.28f, 0.50f) * (0.14f * smoothstep(0.08f, 0.55f, timeMidnight));

	surface.color.xyz += shaftFactor * LightingStrength.z * (dayShaftColor + nightShaftColor);
}

// Project each disk position once. Reject out-of-range or back-facing
// samples before fetching either of the two more expensive color targets.
float3 BounceTap(float2 uv, float3 origin, float3 normal)
{
	float depth = tex2Dlod(depthSampler, float4(uv,0,0)).r;
	float3 delta = ViewPosition(uv,depth) - origin;
	float d2 = dot(delta,delta);
	float cosine = dot(normal,delta);
	if (depth <= 0.01 || d2 < 0.0004 || d2 > 4.0 || cosine <= 0.0 || any(uv != ClampViewUV(uv))) return 0;
	float3 dir = delta * rsqrt(d2);
	float receiver = saturate(dot(normal,dir));
	float3 emitter = tex2Dlod(normalSampler, float4(uv,0,0)).rgb * 2.0 - 1.0;
	float weight = receiver * saturate(dot(mul(emitter,(float3x3)matView),-dir));
	if (receiver <= 0.001 || weight <= 0.001) return 0;
	float3 radiance = pow(max(tex2Dlod(colorSampler,float4(uv,0,0)).rgb,0),2.2);
	float2 edge = abs((uv - viewportOffset) / viewportScale - 0.5);
	float confidence = 1 - smoothstep(0.41,0.5,max(edge.x,edge.y));
	return min(radiance,3.0) * weight * confidence * (1.0-d2*0.25)/(1+d2*0.35);
}

// Gather outgoing radiance from nearby, mutually facing surfaces in the lit opaque buffer.
float3 DiffuseBounce(SurfaceStruct2 surface)
{
	if (surface.mask_sky || surface.mask_water || surface.depth > 35.0) return 0;
	float3 normal = normalize(mul(surface.normal, (float3x3)matView));
	float2 radius = viewportScale * float2(1.0 / ViewAspect, 1.0) * (0.85 / max(surface.depth * TanHalfFOV, 0.05));
	int count = QualityLevel >= 9 ? 16 : 8;
	float3 irradiance = 0;
	radius *= sqrt(32.0f / count);
	// Literal offsets avoid dynamic indexing on Metal and WebGL and let
	// the compiler schedule the independent depth reads together.
#define BOUNCE_TAP(i) irradiance += BounceTap(surface.texCoord + radius*Disk32[i],surface.cameraSpacePos,normal)
	BOUNCE_TAP(0); BOUNCE_TAP(1); BOUNCE_TAP(2); BOUNCE_TAP(3);
	BOUNCE_TAP(4); BOUNCE_TAP(5); BOUNCE_TAP(6); BOUNCE_TAP(7);
	if (count == 16)
	{
		BOUNCE_TAP(8); BOUNCE_TAP(9); BOUNCE_TAP(10); BOUNCE_TAP(11);
		BOUNCE_TAP(12); BOUNCE_TAP(13); BOUNCE_TAP(14); BOUNCE_TAP(15);
	}
#undef BOUNCE_TAP
	return irradiance * (3.2 / count) * (1.0 - smoothstep(24.0, 35.0, surface.depth));
}

// Normal alpha stores five bits of reflection strength and three of roughness.
float2 ShapeReflection(float specularity)
{
	float ssr = floor(specularity * 255.0 + 0.5);
	float amount = floor(ssr / 8.0);
	return float2(amount / 31.0, (ssr - 8.0 * amount) / 7.0);
}

float3 ReflectShape(SurfaceStruct2 surface, float2 finish, float3 color)
{
	float3 normalVS = normalize(mul(surface.normal,(float3x3)matView));
	float4 reflected = ComputeRayTraceReflection(surface.cameraSpacePos,normalVS,false,finish.y);
	float facing = saturate(dot(-normalize(surface.cameraSpacePos),normalVS));
	float strength = finish.x * (1.0-finish.y*finish.y) * lerp(0.38,1.0,pow(1.0-facing,3.0));
	return lerp(color,reflected.rgb,reflected.a*strength);
}

#ifdef FILM_EFFECTS
// Film 9 uses slot 7 while the block reflection cache (preset 10) is inactive.
// Keep fine detail and the primary light at the original resolution.
float4 IndirectSize = float4(0,0,0,0);
bool BroadReflection(float2 finish)
{
	return RenderOptions.y > 0.5 && finish.x > 0 && finish.x < 0.25 && finish.y >= 0.4;
}

float4 IndirectPS(VSOutput input) : COLOR
{
#ifdef PARA_FL_9_3
	return 0;
#else
	// Select a real full-resolution sample, never an interpolated silhouette.
	float2 uv = (floor(input.texCoord * screenParam) + 0.5) / screenParam;
	SurfaceStruct2 surface = (SurfaceStruct2)0;
	surface.texCoord = uv;
	surface.depth = GetDepth(uv);
	if (surface.depth <= 0.01 || farAt(uv,surface.depth)) return 0;
	float4 info = tex2D(matInfoSampler,uv);
	int category = (int)(info.r * 255.0 + 0.4);
	if (category == 8 || category == 9) return 0;
	float4 normal = GetNormal(uv);
	surface.normal = normal.xyz;
	surface.cameraSpacePos = ViewPosition(uv,surface.depth);
	float3 indirect = DiffuseBounce(surface);
	float2 finish = ShapeReflection(1.0-normal.w);
	// Negative depth distinguishes the combined broad reflection and diffuse
	// contribution from plain irradiance. Glossy surfaces always trace per pixel.
	if (category == 255 && LayeredFinish(floor(info.a*255.0+0.5)) && BroadReflection(finish))
	{
		float3 color = GetAlbedoLinear(uv);
		float3 lit = color + indirect * sqrt(saturate(color+0.045));
		return float4(ReflectShape(surface,finish,lit)-color,-surface.depth);
	}
	return float4(indirect,min(surface.depth,60000.0));
#endif
}

float4 ReconstructIndirect(float2 uv,float depth)
{
	float2 p = uv * IndirectSize.xy - 0.5;
	float2 base = floor(p);
	float2 f = frac(p);
	float4 sum = 0;
	[unroll] for (int i=0; i<4; ++i)
	{
		float2 side = float2(i%2,i/2);
		float2 coord = (base+side+0.5)*IndirectSize.zw;
		float4 tap = tex2Dlod(blockReflectionSampler,float4(ClampViewUV(coord),0,0));
		float2 w = lerp(1-f,f,side);
		// Opposite signs, empty sky and depth discontinuities get zero weight.
		float tolerance = max(0.045,abs(depth)*0.009);
		float weight = w.x*w.y*saturate(1.0-abs(tap.a-depth)/tolerance);
		sum += float4(tap.rgb,1)*weight;
	}
	return sum;
}
#endif

#include "water_transmission.h"

// Intersecting wave fronts focus sunlight into moving lines on nearby submerged faces.
float WaterCaustics(float2 p, float t)
{
	float2 bend = float2(sin(p.y * 1.7f + t * 0.71f), cos(p.x * 1.4f - t * 0.58f));
	float a = sin(p.x * 3.1f + p.y * 1.2f + bend.x + t * 0.83f);
	float b = cos(p.y * 3.6f - p.x * 0.9f + bend.y - t * 0.62f);
	return 1.0f - smoothstep(0.025f, 0.24f, abs(a + 0.72f * b));
}

void ShadeSubmergedView(inout SurfaceStruct2 surface, float skyLight)
{
	float3 ray = mul(normalize(surface.CameraEye), (float3x3)matViewInverse);
	float hitDistance = surface.depth > 0.01f ? length(surface.cameraSpacePos) : 80.0f;
	float waterPath = SubmergedRayLength(hitDistance, WaterView.x, ray.y);
	float3 offset = ray * waterPath;
	float belowSurface = max(0.0f, WaterView.x - offset.y);
	float daylight = saturate(1.0f - timeMidnight * 1.6f) * (1.0f - 0.7f * CloudThickness);
	float direct = daylight * saturate(sunDirection.y * 3.0f) * (1.0f - rainStrength);
	float2 sunSlope = sunDirection.xz / max(0.32f, sunDirection.y);
	float2 hitXZ = WaterView.zw + offset.xz;
	if (surface.depth > 0.01f && hitDistance <= waterPath + 0.05f && surface.category_id != 8)
	{
		float footprint = saturate(surface.normal.y * 0.8f + 0.2f);
		float caustic = WaterCaustics(hitXZ + sunSlope * belowSurface, WaterView.y);
		surface.color *= 1.0f + float3(0.52f, 0.78f, 0.68f) * caustic * footprint
			* direct * surface.sunlightVisibility * exp(-0.32f * belowSurface);
	}
	float light = daylight * skyLight * exp(-0.13f * WaterView.x);
	surface.color = WaterTransmission(surface.color, waterPath, light);

	// Sample the light field along the view ray. Its footprint shifts with sun direction.
	float shafts = 0.0f;
	[unroll] for (int i = 0; i < 3; ++i)
	{
		float3 sampleOffset = offset * ((i + 0.5f) / 3.0f);
		float sampleDepth = max(WaterView.x - sampleOffset.y, 0.0f);
		float2 lightXZ = WaterView.zw + sampleOffset.xz + sunSlope * sampleDepth;
		shafts += WaterCaustics(lightXZ * 0.29f, WaterView.y * 0.37f) * exp(-0.38f * sampleDepth);
	}
	surface.color += float3(0.021f, 0.065f, 0.073f) * (shafts / 3.0f) * direct * skyLight
		* (1.0f - exp(-0.4f * waterPath)) * (0.3f + 0.7f * saturate(dot(ray, sunDirection)));
}

// The impact atlas is anchored to block coordinates. Sample texel centers so that
// banks, separate water levels and neighboring events keep independent waves.
float4 RippleGrid;
texture rippleTexture;
sampler rippleSampler:register(s8) = sampler_state
{
	Texture = <rippleTexture>;
	MinFilter = Point;
	MagFilter = Point;
	AddressU = clamp;
	AddressV = clamp;
};

float4 ReadImpact(float2 cell)
{
	return floor(tex2Dlod(rippleSampler, float4((cell + 0.5f) / float2(32, 33), 0, 0)) * 255.0f + 0.5f);
}

float2 ImpactOffset(float subcell)
{
	return (float2(fmod(subcell, 16.0f), floor(subcell / 16.0f)) + 0.5f) / 16.0f;
}

float3 WaveCrest(float2 offset, float remaining, float reach, float width)
{
	float d = length(offset);
	float age = 1.0f - remaining;
	float front = (d - (0.045f + reach * age)) / width;
	float first = saturate(1.0f - abs(front));
	float second = saturate(1.0f - abs(front + 2.5f));
	float slope = first * clamp(front * 2.5f, -1.0f, 1.0f) + 0.35f * second * clamp((front + 2.5f) * 2.5f, -1.0f, 1.0f);
	float envelope = remaining * smoothstep(0.0f, 0.09f, age);
	return float3(offset / max(d, 0.001f) * slope, first * first + second * second * 0.35f) * envelope;
}

void ApplyWaterRipples(inout SurfaceStruct2 surface)
{
	if (RippleGrid.w <= 0 || surface.category_id != 8 || surface.normal.y < 0.55f) return;
	float3 renderPos = mul(float4(surface.cameraSpacePos, 1), matViewInverse).xyz;
	float3 p = (renderPos - RippleGrid.xyz) * RippleGrid.w;
	if (any(p.xz < 0) || any(p.xz >= 32)) return;
	float2 cell = floor(p.xz);
	float layer = floor(p.y - 0.02f);
	float3 wave = 0;
	// A raindrop never travels half a block, so only the four nearest columns can contribute.
	float2 side = step(0.5f, frac(p.xz)) * 2.0f - 1.0f;
	[unroll] for (int z = 0; z < 2; ++z)
	{
		[unroll] for (int x = 0; x < 2; ++x)
		{
			float2 c = cell + float2(x, z) * side;
			float4 hit = ReadImpact(c);
			if (all(c >= 0) && all(c < 32) && hit.a > 0 && hit.g == layer)
				wave += WaveCrest(p.xz - c - ImpactOffset(hit.r), hit.a / 255.0f, 0.42f, 0.046f);
		}
	}
	[loop] for (int i = 0; i < 6; ++i)
	{
		float4 hit = ReadImpact(float2(i * 2, 32));
		if (hit.a <= 0) continue;
		float4 detail = ReadImpact(float2(i * 2 + 1, 32));
		if (detail.g != layer) continue;
		float2 offset = p.xz - hit.rg - ImpactOffset(detail.r);
		float3 crest = WaveCrest(offset, hit.a / 255.0f, detail.a > 0 ? 1.8f : 1.2f, detail.a > 0 ? 0.10f : 0.065f);
		if (detail.a > 0)
		{
			float angle = ((detail.a - 1.0f) / 254.0f - 0.5f) * 6.2831853f;
			float facing = dot(offset / max(length(offset), 0.001f), float2(cos(angle), sin(angle)));
			// Paired oblique crests spread behind the swimmer's shoulders.
			crest *= 0.15f + 0.85f * saturate(1.0f - abs(facing + 0.25f) * 1.35f);
		}
		wave += crest;
	}
	// Perturb local glints after tracing the reflection so a passing crest preserves the silhouette.
	if (wave.z <= 0.0001f) return;
	float2 slopeVS = mul(float3(wave.x, 0, wave.y), (float3x3)matView).xy;
	float2 warped = ClampViewUV(surface.texCoord + slopeVS * float2(3, -3) / screenParam);
	if ((int)(tex2Dlod(matInfoSampler, float4(warped, 0, 0)).r * 255.0f + 0.4f) == 8)
	{
		float3 bedDelta = GetAlbedoLinear(warped) - GetAlbedoLinear(surface.texCoord);
		surface.color = max(0.0f, surface.color + bedDelta * 0.45f);
	}
	surface.normal = normalize(surface.normal + float3(wave.x, 0, wave.y) * 0.23f);
	float light = 0.25f + 0.75f * saturate(surface.sunlightVisibility + surface.torch_light_strength);
	surface.color *= 1.0f + clamp(dot(wave.xy, float2(0.65f, 0.45f)), -0.8f, 0.8f) * 0.32f;
	surface.color += float3(0.085f, 0.135f, 0.15f) * min(wave.z, 1.4f) * light;
}

// do water reflection, specular & crepuscular shafts here
// Quarter-resolution single scattering along the visible ray. Store depth
// alongside radiance for bilateral reconstruction at foreground silhouettes.
float4 ScatterPS(VSOutput input) : COLOR
{
#ifdef PARA_FL_9_3
	// Approximate the in-scattering with a single depth sample.
	float z = visibleDepth(input.texCoord);
	float path = min(z > 0.01 ? z : ShadowRadius, ShadowRadius);
	float3 dir = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
	float phase = 0.08 + 0.92 * pow(saturate(dot(dir, sunDirection)), 6);
	float amount = (1 - exp(-path * 0.036)) * phase * LightingStrength.z;
	return float4(SunColor * amount * 0.26, min(z, 60000.0));
#else
	float2 uv = ClampViewUV(input.texCoord);
	float z = visibleDepth(uv);
	float endZ = min(z > 0.01 ? z : ShadowRadius, ShadowRadius);
	float3 v = ViewPosition(uv,1);
	float3 dir = mul(v,(float3x3)matViewInverse);
	float3 eye = matViewInverse[3].xyz;
	float phase = 0.08 + 0.92 * pow(saturate(dot(normalize(dir),sunDirection)),6);
	float lit = 0;
	int count = QualityLevel >= 9 ? 16 : 8;
	float4 start = mul(float4(eye,1),mShadowMapTex);
	float4 span = mul(float4(dir*endZ,0),mShadowMapTex);
	[loop] for (int i=0; i<count; ++i)
	{
		float t = (i+0.5)/count;
		float4 sc = start + span*t;
		float2 coord = sc.xy / max(sc.w,0.0001);
		if (any(coord <= 0) || any(coord >= 1) || sc.z <= 0 || sc.z >= 1) continue;
		float shadowZ = tex2Dlod(ShadowMapSampler,float4(coord,0,0)).r;
		lit += step(sc.z-0.0006,shadowZ) * exp(-t*1.25);
	}
	float amount = lit/count * (1-exp(-length(dir)*endZ*0.036)) * phase;
	amount *= LightingStrength.z * (1-CloudThickness)*(1-rainStrength);
	return float4(SunColor * amount * 0.26, min(z,60000.0));
#endif
}

float3 SampleScattering(float2 uv, float z)
{
	float2 p = uv * VolumeSize.xy - 0.5;
	float2 f = frac(p);
	float4 sum = 0;
	[unroll] for (int i=0; i<4; ++i)
	{
		float2 side = float2(i%2,i/2);
		float2 coord = (floor(p)+side+0.5)*VolumeSize.zw;
		float4 sampleValue = tex2Dlod(volumeSampler,float4(ClampViewUV(coord),0,0));
		float2 w = lerp(1-f,f,side);
		float weight = w.x*w.y / (1+abs(sampleValue.a-z)*6/max(0.25,0.04*z));
		sum += float4(sampleValue.rgb,1)*weight;
	}
	return sum.rgb/max(0.05,sum.a);
}

// History is scene-linear before bloom, focus, grading and interface drawing.
// Store previous view-space Z in alpha. A negative value rejects moving actors.
float4 TemporalPS(VSOutput input) : COLOR
{
#ifdef PARA_FL_9_3
	// No reprojection. Keep the current linear color and depth for the resolve.
	float z = visibleDepth(input.texCoord);
	return float4(tex2D(colorSampler, input.texCoord).rgb, z < 0.01 ? -1 : z);
#else
	float2 uv = ClampViewUV(input.texCoord);
	float3 now = tex2D(colorSampler,uv).rgb;
	float z = GetDepth(uv);
	int category = (int)(tex2D(matInfoSampler,uv).r*255+0.4);
	if (z < 0.01 || z > 2048 || category == 255 || farAt(uv,z)) return float4(now,-1);
	if (HistoryOptions.x <= 0) return float4(now,z);
	float4 world = mul(float4(ViewPosition(uv,z),1),matViewInverse);
	float prevZ = dot(world,ReprojectW);
	if (prevZ <= 0.01) return float4(now,z);
	float2 ndc = float2(dot(world,ReprojectX),dot(world,ReprojectY))/prevZ;
	float2 prevUV = viewportOffset + (float2(0.5,-0.5)*ndc + 0.5)*viewportScale;
	if (any(prevUV != ClampViewUV(prevUV))) return float4(now,z);
	float4 history = tex2Dlod(compositeSampler,float4(prevUV,0,0));
	if (abs(history.a-prevZ) > max(0.045,prevZ*0.009)) return float4(now,z);
	float3 lo = now, hi = now;
	[unroll] for (int i=0; i<4; ++i)
	{
		float2 side = float2(i%2,i/2)*2-1;
		float2 offset = float2(side.x+side.y,side.x-side.y)*0.5/screenParam;
		float3 neighbor = tex2Dlod(colorSampler,float4(ClampViewUV(uv+offset),0,0)).rgb;
		lo = min(lo,neighbor);
		hi = max(hi,neighbor);
	}
	float3 bounded = clamp(history.rgb,lo,hi);
	float delta = length(bounded-now)/max(0.05,length(now));
	float trust = (category == 8 || category == 9 || category == 50) ? 0.36 : 0.72;
	trust *= 1-smoothstep(0.08,0.48,delta);
	return float4(lerp(now,bounded,trust),z);
#endif
}

// One pixel, alternating targets. Robust log average suppresses isolated lamps.
float4 MeterPS(VSOutput input) : COLOR
{
	float mean = 0;
#ifdef PARA_FL_9_3
	[unroll] for (int i=0; i<4; ++i)
	{
		float2 uv = (float2(i%2,i/2)+0.5)/2;
		float3 c = tex2D(colorSampler,viewportOffset+uv*viewportScale).rgb;
		mean += 16 * log2(clamp(dot(c,float3(0.2126,0.7152,0.0722)),0.008,2.5));
	}
#else
	[loop] for (int i=0; i<64; ++i)
	{
		float2 uv = (float2(i%8,i/8)+0.5)/8;
		float3 c = tex2Dlod(colorSampler,float4(viewportOffset+uv*viewportScale,0,0)).rgb;
		mean += log2(clamp(dot(c,float3(0.2126,0.7152,0.0722)),0.008,2.5));
	}
#endif
	float goal = clamp(pow(0.15/exp2(mean/64),0.46),0.65,2.25);
	float old = HistoryOptions.y > 0 ? tex2D(compositeSampler,float2(0.5,0.5)).r : 1;
	float adapted = lerp(old,goal,1-exp(-HistoryOptions.z*(goal < old ? 3.2 : 1.35)));
	return float4(adapted,0,0,1);
}

float4 CompositePS1(VSOutput input) :COLOR
{
#ifdef PARA_FL_9_3
	// Pass zero is display-referred. Bloom and the final resolve expect linear RGB.
	return float4(GetAlbedoLinear(input.texCoord), 1);
#else
	SurfaceStruct2 surface = (SurfaceStruct2)0;
	float2 texCoord = input.texCoord;
	surface.texCoord = texCoord;
	surface.color = GetAlbedoLinear(texCoord);
	surface.sunlightVisibility = GetSunlightVisibility(texCoord);
	// get world space normal
	float4 normal_ = GetNormal(texCoord);
	surface.normal = normal_.xyz;
	surface.specularity = 1.0 - normal_.w;
	surface.depth = GetDepth(texCoord);
	if (farAt(texCoord,surface.depth))
    {
        if (WaterView.x<=0) return float4(surface.color,1);
        surface.depth = farDepthAt(texCoord);
        surface.CameraEye = input.CameraEye;
        surface.cameraSpacePos = input.CameraEye * surface.depth;
        ShadeSubmergedView(surface,1.0);
        return float4(surface.color,1);
    }
	surface.CameraEye = input.CameraEye;
	surface.cameraSpacePos = input.CameraEye * surface.depth;
	// r:category id,  g: sun light value, b: torch light value
	float4 block_info = tex2D(matInfoSampler, texCoord);
	surface.category_id = (int)(block_info.r * 255.0 + 0.4);
#ifdef FILM_EFFECTS
	// Resolve the common physical-material case before the water, terrain
	// and weather work. Only return when the same bilateral gather succeeds.
	// Unmatched samples, sharp reflections and debug views use the full path.
	[branch] if (IndirectSize.x > 0 && Cinema.x == 0 && Cinema.y > 0.5 && Cinema.w == 0 &&
		WaterView.x <= 0 && BounceEnabled >= 0.5 && surface.depth >= 0.01 &&
		surface.category_id == 255 && LayeredFinish(floor(block_info.a * 255.0 + 0.5)))
	{
		float2 layer = ShapeReflection(surface.specularity);
		bool broad = BroadReflection(layer);
		[branch] if (broad || layer.x <= 0 || RenderOptions.y <= 0.5)
		{
			float4 light = ReconstructIndirect(texCoord, broad ? -surface.depth : surface.depth);
			[branch] if (light.a > 0.01)
			{
				float3 delta = light.rgb / light.a;
				if (!broad) delta *= sqrt(saturate(surface.color + 0.045));
				return float4(surface.color + delta + SampleScattering(texCoord,surface.depth),1);
			}
		}
	}
#endif
	surface.torch_light_strength = block_info.b;
	surface.finish = SurfaceFinish(floor(block_info.a * 255.0 + 0.5),surface.category_id,surface.specularity);

#ifdef FILM_EFFECTS
	surface.skyLight = block_info.g;
	float waterPath = 80.0;
#endif
	float shoreCoverage = 1.0f;
	float surfaceCoverage = 1.0f;
	float shoreFoam = 0.0f;
	if (QualityLevel >= 3 && surface.category_id == 8 && WaterView.x <= 0 && HasWaterDepth > 0.5f)
	{
		// Sample at a texel center to avoid mixing sky depth into a bank silhouette.
		float2 uv = (floor(texCoord * screenParam) + 0.5f) / screenParam;
		float bedDepth = tex2D(compositeSampler, uv).r;
		if (bedDepth<0.01) bedDepth=farDepthAt(uv);
		float path = bedDepth > 0.01f ? max(0.0f, bedDepth - surface.depth) * length(input.CameraEye) : 80.0f;
#ifdef FILM_EFFECTS
		waterPath = path;
#endif
		float3 worldRay = mul(input.CameraEye, (float3x3)matViewInverse);
		float waterDepth = bedDepth > 0.01f ? max(0.0f, bedDepth - surface.depth) * abs(worldRay.y) : 80.0f;
		if (UseSceneFog > 0.5f)
		{
			if (bedDepth > 0.01f)
			{
				shoreCoverage = smoothstep(0.0f, 2.0f, waterDepth);
				surfaceCoverage = smoothstep(0.0f, 0.15f, waterDepth);
			}
		}
		else
			surface.color = WaterTransmission(surface.color, min(path, 80.0f), block_info.g * (1.0f - timeMidnight));

		// Only the global ocean has surf. Block banks also give near-zero depth along the view ray.
		if (UseSceneFog > 0.5f && bedDepth > 0.01f && surface.normal.y > 0.55f && waterDepth < 1.25f)
		{
			float viewDist = length(surface.cameraSpacePos);
			float foamDistFade = saturate(1.0f - (viewDist - 35.0f) / 135.0f);
			if (foamDistFade > 0.01f)
			{
				float2 wp = WaterView.zw + mul(surface.cameraSpacePos, (float3x3)matViewInverse).xz;
				float t = WaterView.y;
				float lap = sin(waterDepth * 9.5f - t * 2.4f + sin(wp.x * 0.55f + wp.y * 0.43f) * 1.4f) * 0.5f + 0.5f;
				float grain = sin(wp.x * 2.7f + t * 0.7f) * cos(wp.y * 2.9f - t * 0.6f) * 0.5f + 0.5f;
				float grain2 = sin((wp.x + wp.y) * 5.3f - t * 1.1f) * 0.5f + 0.5f;
				float organic = lerp(grain, grain2, 0.45f);
				float contactEdge = (1.0f - smoothstep(0.02f, 0.36f, waterDepth)) * (0.58f + 0.42f * organic);
				float lapBand = (1.0f - smoothstep(0.15f, 1.15f, waterDepth)) * smoothstep(0.45f, 0.92f, lap * (0.65f + 0.35f * organic)) * 0.52f;
				shoreFoam = saturate(contactEdge + lapBand) * foamDistFade * 0.62f;
			}
		}
	}
	float3 transmittedColor = surface.color;
	// Shore depth controls transmitted color. Light reflected at the air/water
	// interface does not travel down to the bed and back.
	if (UseSceneFog > 0.5f && surface.category_id == 8 && WaterView.x <= 0.0f)
		surface.color *= lerp(float3(1, 1, 1), pow(max(sunAmbient, 0.0f), 2.2f), shoreCoverage);
	// Smoothly filter sub-pixel wave normal aliasing at distance so coastal water stays crisp and silky
	if (surface.category_id == 8 && surface.normal.y > 0.65f)
	{
		float waterDist = length(surface.cameraSpacePos);
		float distSmooth = saturate((waterDist - 12.0f) / 44.0f);
		float keepBump = lerp(0.50f, 0.06f, distSmooth);
		surface.normal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), surface.normal, keepBump));
#ifdef FILM_EFFECTS
		if (WaterView.x <= 0.0)
		{
			ApplyFilmWater(surface, block_info.g, waterPath);
			// Paper and resin lie almost flat.
			[branch] if (BlockLook > 0.5)
				surface.normal = normalize(lerp(float3(0,1,0), surface.normal, 0.22));
		}
#endif
		if (WaterWind > 0.0f && WaterView.x <= 0.0f && UseSceneFog < 0.5f)
			ApplyWindWaves(surface, block_info.g);
	}
	ApplyWaterRipples(surface);
	CalculateSpecularReflections(surface);
#ifdef FILM_EFFECTS
	[branch] if (BlockLook > 0.5 && WaterView.x <= 0.0 && surface.category_id == 8 && surface.normal.y > 0.65)
		ApplyStyleWater(surface, block_info.g, waterPath);
#endif
	ApplyRainSurface(surface);
	// Near-field probes replace the screen gather in the interior of the volume.
	float residual = Cinema.x > 0.5 ? 1 - tex2D(ShadowMapSampler,texCoord).a : 1.0;
	bool physical = surface.category_id == 255 && LayeredFinish(floor(block_info.a * 255.0 + 0.5));
	float2 finish = ShapeReflection(surface.specularity);
	bool combined = false;
	float3 bounce = 0;
	[branch] if (BounceEnabled >= 0.5 && residual > 0.0)
	{
		float4 gathered = 0;
#ifdef FILM_EFFECTS
		if (IndirectSize.x > 0 && !surface.mask_water && !surface.mask_sky)
		{
			bool broad = physical && BroadReflection(finish);
			gathered = ReconstructIndirect(texCoord, broad ? -surface.depth : surface.depth);
			combined = broad && gathered.a > 0.01;
		}
#endif
		// Thin objects can have no matching low-resolution samples. Retain
		// the full gather for those pixels and for the other quality levels.
		float3 indirect;
		[branch] if (gathered.a > 0.01) indirect = gathered.rgb / gathered.a;
		else indirect = DiffuseBounce(surface);
		bounce = combined ? indirect : indirect * (sqrt(saturate(surface.color + 0.045)) * residual);
	}
	if (Cinema.w == 2) return float4(sqrt(saturate(bounce*6)),1);
	if (Cinema.w == 3) return float4(surface.finish.x.xxx,1);
	if (Cinema.w == 4) return float4(surface.reflectionConfidence.xxx,1);
	surface.color += bounce;
	// Only explicitly reflective physical finishes trace the scene.
	if (physical)
	{
		if (!combined && RenderOptions.y > 0.5 && finish.x > 0)
			surface.color = ReflectShape(surface,finish,surface.color);
	}
	else CalculateSpecularHighlight(surface);
	surface.color = lerp(transmittedColor, surface.color, surfaceCoverage);
	if (shoreFoam > 0.001f)
	{
		float foamLit = 0.32f + 0.68f * saturate(block_info.g * (1.0f - timeMidnight) + surface.torch_light_strength);
		float3 foamColor = float3(0.84f, 0.93f, 0.96f) * foamLit;
		surface.color = lerp(surface.color, foamColor, shoreFoam);
	}
	if (WaterView.x > 0.0f)
		ShadeSubmergedView(surface, surface.mask_sky ? 1.0f : block_info.g);
	else if (Cinema.y > 0.5)
		surface.color += SampleScattering(texCoord,surface.depth);
	else
		CalculateCrepuscularLightShafts(surface);

	return float4(surface.color.rgb, 1.0);
#endif
}

// Crop only the unused border of the atlas. The tile pitch, filter radius
// and gutter widths remain in original screen pixels, including odd sizes.
#ifdef FILM_EFFECTS
float4 BloomScale = float4(1,1,1,1);
#else
static const float4 BloomScale = float4(1,1,1,1);
#endif

// Five disjoint tiles in the existing HDR scratch target, with a gutter for
// bilinear reconstruction. Resolve the scale once per pixel, before filtering.
static const float3 BloomQuarter = float3(0,0,4);
static const float3 BloomEighth = float3(0,0.3125,8);
static const float3 Bloom16 = float3(0.1875,0.3125,16);
static const float3 Bloom32 = float3(0.3125,0,32);
static const float3 Bloom64 = float3(0.3125,0.09375,64);

float3 BloomTap(float2 uv)
{
	float3 color = tex2Dlod(colorSampler, float4(uv,0,0)).rgb;
	float peak = max(color.r, max(color.g, color.b));
	float knee = saturate(peak - 0.5);
	float contribution = max(peak - 1.0, 0.5*knee*knee);
	return color * (contribution / max(peak,0.0001));
}

float4 CompositePS2(VSOutput input) : COLOR
{
#ifdef PARA_FL_9_3
	// Only the quarter-resolution tile is consumed by FinalPS.
	float2 uv = input.texCoord * BloomQuarter.z;
	float3 color = tex2D(colorSampler, uv).rgb;
	float peak = max(color.r, max(color.g, color.b));
	float knee = saturate(peak - 0.5);
	float weight = max(peak - 1, 0.5 * knee * knee) / max(peak, 0.0001);
	return float4(color * weight * step(max(uv.x, uv.y), 1), 1);
#else
	float2 uv = input.texCoord * BloomScale.xy;
	[branch] if (uv.x > 0.4 || uv.y > 0.5) return 0;
	float3 tile = uv.y > 0.28125 ? (uv.x < 0.15625 ? BloomEighth : Bloom16)
		: (uv.x < 0.28125 ? BloomQuarter : (uv.y < 0.0625 ? Bloom32 : Bloom64));
	float2 center = (uv - tile.xy) * tile.z;
	float2 stepUV = tile.z / screenParam;
	[branch] if (any(abs(center - 0.5) > 0.5 + 1.5*stepUV)) return 0;

	// Normalized 13-tap tent. The four inner samples bridge gaps between
	// the outer grid samples and suppress pulsing on thin emissive blocks.
	float2 x = float2(1.4*stepUV.x,0);
	float2 y = float2(0,1.4*stepUV.y);
	float2 a = x+y;
	float2 b = x-y;
	float3 inner = BloomTap(center) + BloomTap(center + 0.5*a) + BloomTap(center - 0.5*a)
		+ BloomTap(center + 0.5*b) + BloomTap(center - 0.5*b);
	float3 axial = BloomTap(center + x) + BloomTap(center - x) + BloomTap(center + y) + BloomTap(center - y);
	float3 outer = BloomTap(center + a) + BloomTap(center - a) + BloomTap(center + b) + BloomTap(center - b);
	return float4(inner*0.125 + axial*0.0625 + outer*0.03125, 1);
#endif
}

/* the final composition step to tonemap to monitor resolution.
*/
struct VSOutputFinal
{
	float4 pos			: POSITION;         // Screen space position
	float2 texCoord		: TEXCOORD0;        // texture coordinates
};

// down size to 1/4 of original size. Calculate average color.
float4 GlowDownsizePS(VSOutputFinal input) :COLOR
{
	float2 texcoord = input.texCoord;
	float2 texStep = float2(1.0, 1.0) / screenParam;
	float3 bloom = float3(0.0, 0.0, 0.0);
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			float2 coord = float2(i, j) * texStep;
			float2 finalCoord = (texcoord.xy + coord.xy);
			bloom += tex2D(colorSampler, finalCoord).rgb;
		}
	}
	return float4(bloom.rgb / 16.0, 1.0f);
}

VSOutputFinal FinalQuadVS(float3 iPosition:POSITION,
	float2 texCoord : TEXCOORD0)
{
	VSOutputFinal o;
	o.pos = float4(iPosition, 1);
	o.texCoord = texCoord + 0.5 / screenParam;
	return o;
}

// get and convert to linear color space (decode gamma)
float3 	GetColorTexture(float2 coord)
{
	return tex2D(compositeSampler, coord).rgb;
}

float3 DepthOfField(float2 pos)
{
	float cursorDepth = centerDepthSmooth;
	if (cursorDepth == 0.0)
		cursorDepth = visibleDepth(viewportOffset + viewportScale * 0.5);
	float depth = visibleDepth(pos);
	if (depth < 0.01) depth = cameraFarPlane;
	if (cursorDepth < 0.01) cursorDepth = cameraFarPlane;
	float factor = (depth - cursorDepth) / (QualityLevel >= 6 ? max(depth,0.1) : cameraFarPlane);
	float blur = min(abs(factor) * DepthOfViewFactor, MaxDOFBlur);
	float2 radius = float2(1.0, ViewAspect) * viewportScale * blur * (QualityLevel >= 6 ? 1.5 : 0.6);
	float2 pixels = radius * screenParam;
	float extent = max(pixels.x,pixels.y);
	float3 center = GetColorTexture(pos);
	[branch] if (extent <= 0.35) return center;

	// The default aperture is about one pixel at 1080p. Match tap density
	// to the circle of confusion and keep the full disk for manual focus.
	int count = extent < 2.0 ? 8 : (extent < 4.0 ? 16 : 32);
	float2 diskScale = radius * sqrt(32.0 / count);
	float invDepthRange = 1.0 / max(0.25, depth*0.05);
	float3 sum = center;
	float total = 1.0;
	[loop] for (int i = 0; i < count; ++i)
	{
		float2 uv = ClampViewUV(pos + Disk32[i]*diskScale);
		float neighborDepth = visibleDepth(uv);
		if (neighborDepth < 0.01) neighborDepth = cameraFarPlane;
		float weight = exp(-abs(neighborDepth - depth)*invDepthRange);
		sum += tex2Dlod(compositeSampler,float4(uv,0,0)).rgb * weight;
		total += weight;
	}
	return lerp(center, sum/total, smoothstep(0.35,1.05,extent));
}

float3 GetBloom(float2 uv)
{
	// Favor nearby diffusion. Very broad halos wash out the center of the image.
	return tex2D(colorSampler, (uv / BloomQuarter.z + BloomQuarter.xy) * BloomScale.zw).rgb * 2.8
		+ tex2D(colorSampler, (uv / BloomEighth.z + BloomEighth.xy) * BloomScale.zw).rgb * 2.2
		+ tex2D(colorSampler, (uv / Bloom16.z + Bloom16.xy) * BloomScale.zw).rgb * 1.6
		+ tex2D(colorSampler, (uv / Bloom32.z + Bloom32.xy) * BloomScale.zw).rgb * 1.1
		+ tex2D(colorSampler, (uv / Bloom64.z + Bloom64.xy) * BloomScale.zw).rgb * 0.7;
}

float3 TonemapReinhard_Good(float3 color)
{
	if (QualityLevel >= 5) {
		float3 exposed = pow(max(color, 0.0), max(EyeContrast * 2.0, 0.01)) * EyeBrightness * lerp(7.0,9.4,timeMidnight);
#ifdef FILM_EFFECTS
		exposed *= 0.73;
#endif
		// Preserve highlight hue and compress the last stop smoothly.
		float3 mapped = (exposed * (2.51 * exposed + 0.03)) / (exposed * (2.43 * exposed + 0.59) + 0.14);
		float peak = max(exposed.r,max(exposed.g,exposed.b));
		float3 hue = exposed * (max(mapped.r,max(mapped.g,mapped.b))/max(peak,0.001));
		mapped = lerp(mapped,hue,0.19*smoothstep(0.32,2.5,peak));
		float3 excess = max(mapped-0.82,0);
		mapped = min(mapped,0.82) + 0.18*excess/(0.18+excess);
		return pow(mapped, 1.0 / 2.2);
	}
	const float gamma = 2.2f;

	float3 value = pow(color.rgb, EyeContrast.x * 2);

	// exposure tone mapping
	// mapping brightness region 0-1 to exposure region 0-10
	float exposure = EyeBrightness.x * 10;
	value = 1.0f - exp(-max(value,0) * exposure * 0.94);

	// reinhard tone mapping
	//value = value / (value + 1.0f);

	// gamma correction
	color.rgb = pow(value, (1.0f / gamma));

	return color;
}

void Vignette(inout float3 color, float2 pos)
{
	float dist = distance(pos, float2(0.5, 0.5)) * 2.0f / 1.5142;
	dist = pow(dist, 1.1f);
	color.rgb *= 1.0 - dist;
}

// A finite low cloud bank, independent of the high clouds painted on the dome.
// Integrate only the part of the camera ray in front of the visible surface.
float4 CloudLayer;  // base, thickness and density in block space, wrapped wind offset
float4 CloudOrigin; // render origin relative to block Y=0, inverse block size
sampler cloudSampler : register(s10) = sampler_state
{
	MinFilter = Linear; MagFilter = Linear; MipFilter = Linear;
	AddressU = Wrap; AddressV = Wrap;
};
float3 ApplyDistantClouds(float3 color, float3 cameraEye, float viewZ)
{
	float3 eye = (CloudOrigin.xyz + cameraPosition) * CloudOrigin.w;
	float3 ray = mul(normalize(cameraEye), (float3x3)matViewInverse);
	float limit = viewZ > 0.01 ? viewZ * length(cameraEye) * CloudOrigin.w : 4096.0;
	float slope = abs(ray.y) > 0.00001 ? ray.y : (ray.y < 0 ? -0.00001 : 0.00001);
	float2 ends = (CloudLayer.x + float2(0, CloudLayer.y) - eye.y) / slope;
	float entry = max(0.0, min(ends.x, ends.y));
	float exitZ = min(max(ends.x, ends.y), 4096.0);
	[branch] if (entry >= min(exitZ, limit)) return color;

	// Bound grazing rays and keep sample positions stable as the silhouette moves.
	float stepSize = min(exitZ - entry, 12.0 * CloudLayer.y) * 0.25;
	// A grazing ray covers more of the atlas per sample. Filter the detail
	// instead of drawing narrow, flickering bands near the horizon.
	float lod = clamp(log2(max(1.0, stepSize * 0.12)), 1.0, 3.0);
	float mass = 0.0;
	float light = 0.0;
	[unroll] for (int j = 0; j < 4; ++j)
	{
		float start = entry + j * stepSize;
		float3 pointWS = eye + ray * (start + stepSize * 0.5);
		float h = saturate((pointWS.y - CloudLayer.x) / CloudLayer.y);
		float2 uv = pointWS.xz / 512.0 + float2(CloudLayer.w, 0.0);
		float coarse = tex2Dlod(cloudSampler, float4(uv, 0, lod)).r;
		float detail = tex2Dlod(cloudSampler, float4(uv * 4.0 + h * 0.07, 0, lod + 1.0)).r;
		float cover = smoothstep(0.23, 0.72, coarse * 0.75 + detail * 0.25);
		float weight = cover * (4.0 * h * (1.0 - h)) * clamp(limit - start, 0.0, stepSize);
		mass += weight;
		light += weight * (0.70 + 0.36 * h - 0.15 * cover);
	}
	float opacity = 1.0 - exp(-mass * CloudLayer.z / CloudLayer.y);
	opacity *= 1.0 - smoothstep(2048.0, 4096.0, entry);
	float solar = timeMidnight > 0.0 ? -sunDirection.y : sunDirection.y;
	float3 horizon = AtmosphereHorizon(g_FogColor, ray, sunDirection, solar, sqrt(saturate(CloudThickness)));
	float3 cloud = lerp(horizon, float3(0.93, 0.96, 1.0), 0.5 * smoothstep(-0.18, 0.2, solar));
	return lerp(color, pow(max(cloud, 0.0), 2.2) * light / max(0.0001, mass), opacity);
}

float4 FinalPS(VSOutput input) :COLOR
{
#ifdef PARA_FL_9_3
	float2 uv = input.texCoord;
	float3 color = GetColorTexture(uv);
	float3 bloom = tex2D(colorSampler, uv / BloomQuarter.z).rgb;
	color += bloom * BloomEnabled * LightingStrength.w * 0.05;
	float alpha = TransparentSky > 0.5 && visibleDepth(uv) < 0.01 ? 0 : 1;
	return float4(pow(saturate(color), 1.0 / 2.2), alpha);
#else
	float2 texCoord = input.texCoord;
	if (WaterView.x > 0.0f)
	{
		float3 dir = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
		float t = WaterView.y;
		float2 ripple = float2(sin(dir.z * 19.0f + dir.y * 12.0f + t * 1.3f),
			cos(dir.x * 16.0f - dir.y * 13.0f - t * 1.1f));
		texCoord = ClampViewUV(texCoord + ripple * (1.5f * saturate(WaterView.x * 3.0f)) / screenParam);
	}
	if (Cinema.w > 0) return float4(GetColorTexture(texCoord),1);
	float3 color;
	if (RenderOptions.z >= 2)
		color = DepthOfField(texCoord);
	else
		color = GetColorTexture(texCoord);

	// add bloom 
	float3 bloom = 0;
	if (BloomEnabled > 0.5f)
	{
		bloom = GetBloom(texCoord);
#ifdef FILM_EFFECTS
		color += bloom * (0.022f * LightingStrength.w);
#else
		color += bloom * (0.0048f * LightingStrength.w);
#endif
	}

	float depth = GetDepth(texCoord);
	float farZ = farDepthAt(texCoord);
	bool useFar = distantWins(farZ, depth, texCoord * screenParam, DistantBand);
	if (depth >= 0.01f && !useFar && FogStart < FogEnd && WaterView.x <= 0.0f)
	{
		if (UseSceneFog > 0.5f)
		{
			float haze = saturate((depth - FogStart) / (FogEnd - FogStart));
			if (haze > 0.0001f)
				color = lerp(color, pow(max(g_FogColor, 0.0f), 2.2f), haze);
		}
		else
		{
			float distanceToEye = length(input.CameraEye) * depth;
			float haze = smoothstep(FogStart, FogEnd, distanceToEye);
			float3 viewWorld = mul(input.CameraEye,(float3x3)matViewInverse);
			float heightFalloff = QualityLevel >= 7 ? exp(clamp(-viewWorld.y*depth*0.018,-1.5,1.25)) : 1;
			float density = (0.055 + 0.16*rainStrength + 0.11*HistoryOptions.w) * heightFalloff;
#ifdef FILM_EFFECTS
			// Keep nearby textures clear. Combine both extinction terms before exp.
			float opticalDepth = max(distanceToEye - FilmSunTint.w, 0.0) * 0.0045;
			haze = 1.0 - (1.0-haze)*exp(-density*distanceToEye/max(FogEnd,1) - opticalDepth*opticalDepth);
#else
			haze = 1 - (1-haze)*exp(-density*distanceToEye/max(FogEnd,1));
#endif
			if (haze > 0.0001f)
			{
				haze = lerp(haze, haze * (2.0f - haze), saturate(rainStrength));
				float3 ray = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
				float solarHeight = timeMidnight > 0.0f ? -sunDirection.y : sunDirection.y;
				float3 horizon = AtmosphereHorizon(g_FogColor, ray, sunDirection, solarHeight, sqrt(saturate(CloudThickness)));
#ifdef FILM_EFFECTS
				float3 fog = pow(max(horizon, 0.0f), 2.2f);
				fog = lerp(FilmSky(float3(ray.x,0,ray.z)),fog,saturate(rainStrength + CloudThickness));
				color = lerp(color, fog, haze);
#else
				color = lerp(color, pow(max(horizon, 0.0f), 2.2f), haze);
#endif
			}
		}
	}

	[branch] if (CloudLayer.z > 0 && WaterView.x <= 0)
		color = ApplyDistantClouds(color, input.CameraEye, useFar ? farZ : depth);

	// vignette effect: darken edges
	//Vignette(color, texCoord);

#ifdef SHOW_DEBUG_VIEW
	color = lerp(lerp(bloom.rgb, color, float(texCoord.y<0.5)), lerp(tex2D(compositeSampler, texCoord).rgb, tex2D(colorSampler, texCoord).rgb, float(texCoord.y<0.5)), float(texCoord.x<0.5)); // DEBUG: show bloom texture and result
#endif

	if (Cinema.z > 0.5) color *= tex2D(ShadowMapSampler,float2(0.5,0.5)).r;
	// The authored sky already has a display-referred gradient. Blend away
	// the daylight shoulder towards the zenith while matching horizon fog.
	float3 mappedColor = TonemapReinhard_Good(max(color,0));
	if (QualityLevel >= 5 && depth < 0.01 && !useFar && WaterView.x <= 0 && UseSceneFog <= 0.5)
	{
		float3 view = mul(normalize(input.CameraEye), (float3x3)matViewInverse);
		float daylight = (1.0 - timeMidnight) * smoothstep(-0.06,0.32,view.y);
		float3 sky = pow(saturate(color * EyeBrightness * 4.5),1.0 / 2.2);
		mappedColor = lerp(mappedColor, sky, daylight * 0.72);
	}
	color = mappedColor;
	if (any(PhotoGrade != 0.0f))
	{
		float luma = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
		color = lerp(luma.xxx, color, 1.0f + PhotoGrade.y);
		float midtones = 4.0f * saturate(luma) * (1.0f - saturate(luma));
		color += midtones * PhotoGrade.x * float3(0.14f, 0.025f, -0.16f);
		float3 tone = lerp(float3(-0.14f, 0.045f, 0.12f), float3(0.16f, 0.035f, -0.13f), smoothstep(0.2f, 0.8f, luma));
		color += midtones * PhotoGrade.w * tone;
		color = saturate(color * (1.0f - 0.18f * PhotoGrade.z) + 0.13f * PhotoGrade.z);
	}

	float outAlpha = (TransparentSky > 0.5f && depth < 0.01f && farZ < 0.01f) ? 0.0f : 1.0f;
	return float4(color, outAlpha);
#endif
}

float4 CompositeFXAA(VSOutput input) :COLOR
{
#ifdef PARA_FL_9_3
	float4 filtered = FilterEdges93(input.texCoord);
	return TransparentSky > 0.5 && visibleDepth(input.texCoord) < 0.01 ? 0 : filtered;
#else
	if (TransparentSky > 0.5f && visibleDepth(input.texCoord) < 0.01f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	float4 filtered = FxaaPixelShader(
	input.texCoord,							// FxaaFloat2 pos,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsolePosPos,
		colorSampler,							// FxaaTex tex,
		colorSampler,							// FxaaTex fxaaConsole360TexExpBiasNegOne,
		colorSampler,							// FxaaTex fxaaConsole360TexExpBiasNegTwo,
		1.0 / screenParam,							// FxaaFloat2 fxaaQualityRcpFrame,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsoleRcpFrameOpt,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsoleRcpFrameOpt2,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f),		// FxaaFloat4 fxaaConsole360RcpFrameOpt2,
		0.75f,									// FxaaFloat fxaaQualitySubpix,
		0.166f,									// FxaaFloat fxaaQualityEdgeThreshold,
		0.0833f,								// FxaaFloat fxaaQualityEdgeThresholdMin,
		0.0f,									// FxaaFloat fxaaConsoleEdgeSharpness,
		0.0f,									// FxaaFloat fxaaConsoleEdgeThreshold,
		0.0f,									// FxaaFloat fxaaConsoleEdgeThresholdMin,
		FxaaFloat4(0.0f, 0.0f, 0.0f, 0.0f)		// FxaaFloat fxaaConsole360ConstDir,
		);
	// FXAA returns edge luminance in alpha. The final scene is opaque.
	return float4(filtered.rgb, 1.0f);
#endif
}


// Find where the pixel ray crosses one finite pane. Depth excludes opaque
// objects between the eye and the glass, including the mirror and pillars.
void IntersectWindow(float3 ray, float4 sill, float4 rise, float4 axis,
                     inout float nearest, inout float3 pane, inout float4 tangentFrame)
{
    float3 lateral = axis.xyz;
    float3 up = rise.xyz - lateral * dot(rise.xyz, lateral);
    float3 n = cross(lateral, up);
    float denom = dot(ray, n);
    if (abs(denom) > 0.0001) {
        float t = dot(sill.xyz, n) / denom;
        float3 delta = t * ray - sill.xyz;
        float h = dot(delta, up) / max(dot(up, up), 0.0001);
        float u = dot(delta - h * rise.xyz, lateral);
        if (t > 0 && t < nearest && h > 0.015 && h < 0.988 &&
            abs(u) < lerp(sill.w, rise.w, h) - 0.012) {
            nearest = t;
            pane = float3(u, h * length(up), axis.w);
            // Local cap curvature must rotate with the pane at a side glance.
            float3 vertical = normalize(up);
            tangentFrame = float4(lateral.x, -lateral.y, vertical.x, -vertical.y);
        }
    }
}

float BeadHash(float2 cell)
{
    float3 p = frac(float3(cell.x, cell.y, cell.x) * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

// xy gives the local curvature of a bead and z its footprint.
// Fixed seeds keep small droplets pinned to each pane as the camera turns.
float3 BeadLayer(float2 metric, float density, float amplitude, float seed)
{
    float2 grid = metric * density;
    float2 cell = floor(grid);
    float h = BeadHash(cell + seed);
    float2 center = 0.22 + 0.56 * float2(h, BeadHash(cell.yx + seed + 5.1));
    float radius = lerp(0.055, 0.19, h * h) * amplitude;
    float2 q = (frac(grid) - center) * float2(1.08, 0.9) / max(radius, 0.001);
    float r2 = dot(q,q);
    float mask = 1.0 - smoothstep(0.56, 1.0, r2);
    return float3(q * mask, mask);
}

float4 WindowGlassPS(VSOutput input) :COLOR
{
#ifdef PARA_FL_9_3
    return CompositeFXAA(input);
#else
    float4 base = CompositeFXAA(input);
    float depth = GetDepth(input.texCoord);
    float nearest = depth > 0.01 ? depth + 0.004 : 10000.0;
    float3 pane = float3(0, -1, 0);
    float4 tangentFrame = 0;
    IntersectWindow(input.CameraEye,WindowOrigin0,WindowRise0,WindowAxis0,nearest,pane,tangentFrame);
    IntersectWindow(input.CameraEye,WindowOrigin1,WindowRise1,WindowAxis1,nearest,pane,tangentFrame);
    IntersectWindow(input.CameraEye,WindowOrigin2,WindowRise2,WindowAxis2,nearest,pane,tangentFrame);
    if (pane.y < 0) return base;
    float t = WindowWeather.z;
    float incidence = 1.0 - 0.23 * pane.z * clamp(WindowWeather.y / 6.0,-1.0,1.0);
    float exposure = saturate(WindowWeather.x * incidence);
    float along = pane.z < -0.5 ? WindowLight1.w : (pane.z > 0.5 ? WindowLight2.w : WindowLight0.w);
    float2 uv = pane.xy + float2(2.17,5.13) * pane.z;
    float3 bead = BeadLayer(uv, 33.0, exposure, 3.7);
    bead += 0.53 * BeadLayer(uv + 0.46, 62.0, exposure, 8.1);
    // Irregular, slowly sliding drops follow separate tracks. Small beads
    // remain still while runners elongate downhill and drift with the wind.
    float drift = clamp(along * 0.027, -0.38, 0.38);
    float2 lane = float2((uv.x - drift * uv.y) * 24.0, uv.y * 11.0);
    float hash = BeadHash(float2(floor(lane.x), pane.z + 11.0));
    lane.y += t * (0.23 + 0.24 * hash) + 3.0 * hash;
    float2 q = frac(lane) - float2(0.27 + 0.46 * hash, 0.38);
    q.x += 0.025 * sin(lane.y * 4.5 + hash);
    float active = smoothstep(0.30,0.80,hash) * exposure;
    float2 cap = q * float2(8.0, 9.0);
    float runner = (1.0-smoothstep(0.45,1.0,dot(cap,cap))) * active;
    float tail = (1.0-smoothstep(0.006,0.028,abs(q.x))) *
                 smoothstep(0.01,0.10,q.y) * (1.0-smoothstep(0.12,0.51,q.y)) * active;
    bead.xy += cap * runner;
    float mask = saturate(bead.z + runner + 0.38 * tail);
    if (mask < 0.01) return base;
    float2 pixel = 1.0 / screenParam;
    float2 slope = tangentFrame.xy * bead.x + tangentFrame.zw * bead.y;
    float2 offset = (slope * 8.0 + float2(0.0,2.0*tail))
                    * pixel * (screenParam.y / 720.0);
    float3 through = tex2Dlod(colorSampler,float4(saturate(input.texCoord+offset),0,0)).rgb;
    float rim = saturate(-0.7 * slope.y - 0.38 * slope.x + 0.1);
    float3 sky = tex2Dlod(colorSampler,float4(saturate(input.texCoord+float2(0,-0.12)),0,0)).rgb;
    float3 lens = through * (1.0 - 0.14 * mask) + (0.13 + 0.57 * sky) * rim + 0.035 * tail;
    return float4(lerp(base.rgb,lens,mask),base.a);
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
		PixelShader = compile ps_3_0 CompositePS0();
	}
	pass P1
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 CompositePS1();
	}
	pass P2
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 CompositePS2();
	}
	pass P3
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 FinalPS();
	}
	pass P4
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		VertexShader = compile vs_3_0 FinalQuadVS();
		PixelShader = compile ps_3_0 GlowDownsizePS();
	}
	pass P5
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 CompositeFXAA();
	}
	pass P6
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 WindowGlassPS();
	}
	pass P7
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 WindowLightingPS();
	}
	pass P8
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 ScatterPS();
	}
	pass P9
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 TemporalPS();
	}
	pass P10
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 MeterPS();
	}
#ifdef FILM_EFFECTS
	pass P11
	{
		cullmode = none;
		ZEnable = false;
		ZWriteEnable = false;
		FogEnable = False;
		AlphaBlendEnable = false;
		VertexShader = compile vs_3_0 CompositeQuadVS();
		PixelShader = compile ps_3_0 IndirectPS();
	}
#endif
}
