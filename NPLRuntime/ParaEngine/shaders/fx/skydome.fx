// Author: LiXizhi
// Desc: Unified cross-platform SkyDome shader (D3D11/D3D12/Vulkan/Metal/OpenGL/WebGPU)
#define NODISTORTION_FOG

float4x4 mWorldViewProj : worldviewprojection;
float4 sunvector : sunvector; // normalized sun direction (.xyz)

float4 g_fogParam : fogparameters;
float4 g_fogColor : fogColor;
float4 g_skycolorfactor : ConstVector0;
bool g_bEnableFog : fogenable;

float skyDomeHeight : skyDomeHeight = 16.0;
float3 lightSkyColor : lightSkyColor = float3(0.627, 0.831, 1.0);
float3 darkSkyColor : darkSkyColor = float3(0.0, 0.25, 0.45);
float3 sunColor : sunColor = float3(1.0, 1.0, 0.6);
float3 cloudColor : cloudColor = float3(1.0, 1.0, 1.0);
float2 cloudOffset : cloudOffset = float2(0.0, 0.0);
float cloudBlendWeight : cloudBlendWeight = 0.0;
float2 sunIntensity : sunIntensity = float2(1.0, 0.3);
float2 sunSize : sunSize = float2(500.0, 12.0);
float2 moonSize : moonSize = float2(500.0, 100.0);
float cloudThickness : cloudThickness = 1.0;
float sunsetGlowWeight : sunsetGlowWeight = 0.0;

texture tex0 : TEXTURE;
sampler tex0Sampler : register(s0) = sampler_state
{
	texture = <tex0>;
	MinFilter = Linear;
	MipFilter = Linear;
	MagFilter = Linear;
	AddressU = clamp;
	AddressV = clamp;
};

texture tex1 : TEXTURE;
sampler tex1Sampler : register(s1) = sampler_state
{
	texture = <tex1>;
	MinFilter = Linear;
	MipFilter = Linear;
	MagFilter = Linear;
	AddressU = wrap;
	AddressV = wrap;
};

struct SkyDomeVSIn
{
	float4 Pos : POSITION;
	float2 texCoord : TEXCOORD0;
};

struct SkyDomeVSOut
{
	float4 Pos : POSITION;
	float4 uv : TEXCOORD0;
	float3 normal : TEXCOORD1;
	float4 cloud_uv : TEXCOORD2;
};

SkyDomeVSOut Transform(SkyDomeVSIn v)
{
	SkyDomeVSOut o = (SkyDomeVSOut)0;
	o.Pos = mul(v.Pos, mWorldViewProj).xyww;
	o.uv.xy = v.texCoord;
	o.uv.z = v.Pos.y / max(skyDomeHeight, 0.001);
	o.normal = v.Pos.xyz;
	o.cloud_uv.xy = v.texCoord + cloudOffset * 4.0;
	o.cloud_uv.zw = v.texCoord + cloudOffset;
	return o;
}

float CalcFogFactor(float d)
{
	return saturate(d * 2.0);
}

float4 DaytimeSkyPs(SkyDomeVSOut i) : COLOR0
{
	float3 normal = normalize(i.normal);
	float dotSunAngle = dot(sunvector.xyz, normal);
	float dotSunAnglePos = saturate(dotSunAngle);
	float sunHighlight = pow(max(dotSunAnglePos, 0.0001), sunSize.x) * sunIntensity.x;
	float sunHalo = pow(max(dotSunAnglePos, 0.0001), sunSize.y) * sunIntensity.y;

	float normalizedVertexHeight = i.uv.z;
	float3 skyColor = lerp(lightSkyColor, darkSkyColor, normalizedVertexHeight);

	float2 sunsetGlowTexCoord = float2((1.0 - dotSunAngle) * 0.5, normalizedVertexHeight);
	float3 sunsetGlowColor = tex2D(tex0Sampler, sunsetGlowTexCoord).rgb;

	float cloud0 = tex2D(tex1Sampler, i.cloud_uv.xy).x;
	float cloud1 = tex2D(tex1Sampler, i.cloud_uv.zw).x;
	float cloud = saturate(lerp(cloud0, cloud1, cloudBlendWeight)) * cloudThickness;

	skyColor = lerp(skyColor, cloudColor, cloud);
	skyColor = lerp(skyColor, skyColor * sunsetGlowColor, sunsetGlowWeight);

	float3 color = skyColor + sunColor * (sunHalo + sunHighlight);
	float fog = CalcFogFactor(normalizedVertexHeight);
	return float4(color, fog);
}

float4 NightSkyPS(SkyDomeVSOut i) : COLOR0
{
	float3 normal = normalize(i.normal);
	float3 mirrorSunVector = float3(sunvector.x, -sunvector.y, sunvector.z);
	float normalizedVertexHeight = i.uv.z;
	float3 skyColor = lerp(lightSkyColor, darkSkyColor, normalizedVertexHeight);

	float dotSunAngle = dot(mirrorSunVector, normal);
	float dotSunAnglePos = saturate(dotSunAngle);
	float2 sunsetGlowTexCoord = float2((1.0 - dotSunAngle) * 0.5, normalizedVertexHeight);
	float3 sunsetGlowColor = tex2D(tex0Sampler, sunsetGlowTexCoord).rgb;

	float cloud0 = tex2D(tex1Sampler, i.cloud_uv.xy).x;
	float cloud1 = tex2D(tex1Sampler, i.cloud_uv.zw).x;
	float cloud = saturate(lerp(cloud0, cloud1, cloudBlendWeight));

	float star = tex2D(tex1Sampler, i.uv.xy * 6.0).y * 2.0;
	skyColor += star;

	skyColor = lerp(skyColor, cloudColor, cloud);
	skyColor = lerp(skyColor, skyColor * sunsetGlowColor, sunsetGlowWeight);

	float sunHighlight = pow(max(dotSunAnglePos, 0.0001), sunSize.x) * sunIntensity.x;
	float sunHalo = pow(max(dotSunAnglePos, 0.0001), sunSize.y) * sunIntensity.y;
	skyColor += sunColor * (sunHalo + sunHighlight);

	float3 moonVector = float3(-sunvector.x, sunvector.y, -sunvector.z);
	float dotMoonAngle = dot(moonVector, normal);
	float dotMoonAnglePos = saturate(dotMoonAngle);

	float moonSizeDot = dotMoonAnglePos - (1.0 - 1.25 / max(moonSize.x, 0.001));
	float moonHighlight = 0.0;
	if (moonSizeDot > 0.0)
		moonHighlight = clamp(pow(moonSizeDot * 300.0, 0.5), 0.0, 1.0);

	float moonHalo = pow(max(dotMoonAnglePos, 0.0001), moonSize.y) * sunIntensity.y;
	skyColor += float3(1.0, 1.0, 0.6) * (moonHalo + moonHighlight);

	float fog = CalcFogFactor(normalizedVertexHeight);
	return float4(skyColor, fog);
}


#include "atmosphere.h"
float solarHeight;
float3 horizonFog;

float4 AdvancedSkyPS(SkyDomeVSOut i) : COLOR0
{
    float3 ray = normalize(i.normal);
    float3 light = normalize(sunvector.xyz);
    float daylight = smoothstep(-0.18, 0.14, solarHeight);
    float3 horizon = AtmosphereHorizon(horizonFog, ray, light, solarHeight, cloudThickness);
    if (ray.y <= 0.0)
        return float4(horizon, 1.0);
    float3 zenith = lerp(float3(0.037, 0.066, 0.13), float3(0.20, 0.47, 0.76), daylight);
    float3 sky = lerp(horizon, zenith, smoothstep(0.0, 0.74, ray.y));

    // The green channel of the existing cloud atlas contains mip-filtered stars.
    float twilight = 1.0 - smoothstep(-0.28, -0.045, solarHeight);
    if (twilight > 0.0)
    {
        float star = tex2D(tex1Sampler, i.uv.xy * 6.0).g;
        sky += float3(0.78, 0.84, 1.0) * star * twilight * smoothstep(0.02, 0.24, ray.y);
    }

    float3 bodyDirection = AtmosphereBodyDirection(light, solarHeight);
    float3 delta = ray - bodyDirection;
    float separation = length(delta);
    float solar = smoothstep(0.0, 0.055, solarHeight);
    float lunar = 1.0 - smoothstep(-0.13, -0.02, solarHeight);
    float radius = sqrt(0.32 / max(1.0, lerp(moonSize.x, sunSize.x, solar)));
    float edge = max(0.0003, fwidth(separation));
    float disc = 1.0 - smoothstep(radius - edge, radius + edge, separation);
    float3 moon = float3(0.72, 0.79, 0.89);
    float3 sun = lerp(float3(1.0,0.67,0.41), float3(1.0,0.97,0.89), smoothstep(0.0,0.45,solarHeight)) * sunColor;
    float halo = pow(saturate(dot(ray,bodyDirection)), max(2.0, lerp(moonSize.y,sunSize.y,solar) * 3.0));
    sky += (sun * solar + moon * lunar) * halo * sunIntensity.y;
    // Add sunlight to the scattered sky so the disc stays brighter than its halo.
    float solarDistance = separation / radius;
    float innerGlow = exp2(-solarDistance * solarDistance);
    sky += sun * solar * (sunIntensity.x * disc + sunIntensity.y * innerGlow);
    if (lunar * disc > 0.0)
    {
        // Tangent basis continuous through zenith for an upper-hemisphere light.
        float tangentScale = bodyDirection.x / (1.0 + bodyDirection.y);
        float3 right = float3(1.0 - bodyDirection.x * tangentScale, -bodyDirection.x, -bodyDirection.z * tangentScale);
        float2 lunarUV = float2(dot(delta, right), dot(delta, cross(bodyDirection, right))) / radius;
        float maria = 0.85 + 0.11 * sin(lunarUV.x * 5.4 + sin(lunarUV.y * 3.1)) * cos(lunarUV.y * 4.3);
        sky = lerp(sky, moon * maria, disc * lunar);
    }

    if (cloudThickness > 0.001 && ray.y > 0.0)
    {
        float2 baseUV = i.uv.xy * 1.8 + cloudOffset;
        float coarse = tex2D(tex1Sampler, baseUV).r;
        float detail = tex2D(tex1Sampler, i.uv.xy * 5.0 + cloudOffset * 2.0).r;
        float density = coarse * 0.76 + detail * 0.24;
        float threshold = lerp(0.92, 0.18, saturate(cloudThickness));
        float opacity = smoothstep(threshold - 0.12, threshold + 0.15, density)
            * smoothstep(0.0, 0.10, cloudThickness) * smoothstep(0.0, 0.08, ray.y);
        float neighbour = tex2D(tex1Sampler, baseUV + light.xz * 0.035).r;
        float rim = saturate(0.35 + (coarse - neighbour) * 4.0) * (1.0 - opacity);
        float3 cloud = lerp(float3(0.09,0.13,0.19), float3(0.74,0.79,0.83), daylight);
        cloud = cloud * (1.0 - 0.22 * density) + rim * (moon * (0.12 * lunar) + sun * daylight * 0.30);
        float sunset = (1.0 - smoothstep(0.02, 0.38, abs(solarHeight))) * saturate(dot(ray, light));
        cloud *= lerp(float3(1.0, 1.0, 1.0), float3(1.12, 0.79, 0.61), sunset);
        sky = lerp(sky, cloud * cloudColor, opacity);
    }
    // Fade celestial highlights into the same directional fog as distant terrain.
    sky = lerp(horizon, sky, smoothstep(0.0, 0.055, ray.y));
    return float4(sky, 1.0);
}

technique SimpleMesh_vs20_ps20
{
	pass P0
	{
		VertexShader = compile vs_2_0 Transform();
		PixelShader = compile ps_2_0 DaytimeSkyPs();
		FogEnable = false;
	}
	pass P1
	{
		VertexShader = compile vs_2_0 Transform();
		PixelShader = compile ps_2_0 NightSkyPS();
		FogEnable = false;
	}
	pass P2
	{
		VertexShader = compile vs_2_0 Transform();
		PixelShader = compile ps_2_0 AdvancedSkyPS();
		FogEnable = false;
	}
}
