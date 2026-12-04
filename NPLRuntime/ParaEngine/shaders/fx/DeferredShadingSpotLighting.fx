// Spot light

float ViewAspect;
float TanHalfFOV;
float2 screenParam;
float2 viewportOffset;
float2 viewportScale;

float4x4 matWorld;
float4x4 matView;
float4x4 matProj;


float4 light_diffuse;
float4 light_specular;
float4 light_ambient;

float3 light_position;
float3 light_direction;

float light_range;
float light_falloff;

float light_attenuation0;
float light_attenuation1;
float light_attenuation2;

float light_theta;
float light_phi;


texture tex0 : TEXTURE;
sampler diffuseSampler : register(s0) = sampler_state
{
	Texture = <tex0>;
	MinFilter = Linear;
	MagFilter = Linear;
	MipFilter = None;
	AddressU = clamp;
	AddressV = clamp;
};

texture tex1 : TEXTURE;
sampler depthSampler : register(s1) = sampler_state
{
	Texture = <tex1>;
	MinFilter = Linear;
	MagFilter = Linear;
	MipFilter = None;
	AddressU = clamp;
	AddressV = clamp;
};

texture tex2 : TEXTURE;
sampler normalSampler : register(s2) = sampler_state
{
	Texture = <tex2>;
	MinFilter = Linear;
	MagFilter = Linear;
	MipFilter = None;
	AddressU = clamp;
	AddressV = clamp;
};

struct VSInput
{
    float4 pos : POSITION;
};

struct VSOut
{
    float4 pos : POSITION;
    float2 texCoord : TEXCOORD0;
    float3 cameraEye : TEXCOORD1;
};

struct PSOut
{
    float4 color : COLOR0;
	// r is category id, g is sun light, b is block light
	float4 BlockInfo : COLOR1;
};

VSOut MainVS(VSInput input)
{
    VSOut output;

    float4 local_pos = input.pos;
    float4x4 matWorldViewProj = mul(mul(matWorld, matView), matProj);
    float4 proj_pos = mul(local_pos, matWorldViewProj);

    output.pos = proj_pos;

    float4 norm_proj_pos = proj_pos / proj_pos.w;
    output.cameraEye = float3(norm_proj_pos.x * TanHalfFOV * ViewAspect, norm_proj_pos.y * TanHalfFOV, 1);

    // -0.5, because the tex coord and proj screen coord are opposite
    // 0.5 / screenParam
    float2 texCoord = (proj_pos.xy * float2(0.5, -0.5) + float2(0.5, 0.5) * proj_pos.w) / proj_pos.w + 0.5 / screenParam;
    // 纠正由于代码方块/电影方块面板打开，导致 viewport 缩小而 sample 不正确的问题
    output.texCoord = texCoord * viewportScale;

    return output;
}

float dist_factor(float3 object_pos)
{
	float4 light_pos = mul(float4(light_position, 1.0f), matView);
	float dist = distance(object_pos, light_pos.xyz / light_pos.w);
	if (dist >= light_range)
		return 0.0f;

	float denom = max(light_attenuation0 + light_attenuation1 * dist + light_attenuation2 * dist * dist, 1e-4f);
	float dist_att = 1.0f / denom;
	float fastFalloffRange = clamp(light_range * 0.22f, 0.5f, 8.0f);
	float fastFalloffDist = dist - (light_range - fastFalloffRange);
	if (fastFalloffDist > 0.0f)
	{
		float fade = 1.0f - saturate(fastFalloffDist / fastFalloffRange);
		dist_att *= fade * fade;
	}
	return dist_att;
}

// Analytical inverse of composite.fx GetLightmapTorch(b) so _BlockInfoRT.b decodes back to linear spotlight intensity.
float EncodeTorchLightmap(float linearIntensity)
{
	float I = saturate(linearIntensity);
	if (I <= 1e-5f)
		return 0.0f;
	float u2 = saturate((rsqrt(25.0f * I + 0.0260f) - 0.2f) / 6.0f);
	return 1.0f - sqrt(u2);
}

void compute_spot_terms(float3 normal, float gloss, float3 position, out float outDiff, out float outSpec)
{
	outDiff = 0.0f;
	outSpec = 0.0f;

	float att = dist_factor(position);
	if (att <= 1e-5f)
		return;

	float cos_half_theta = cos(light_theta * 0.5f);
	float cos_half_phi = cos(light_phi * 0.5f);

	// Transform light direction from world into camera space
	float4 light_dir = mul(float4(light_direction, 0.0f), matView);
	float3 norm_light_dir = normalize(light_dir.xyz);

	float4 light_pos = mul(float4(light_position, 1.0f), matView);
	float3 l = normalize(light_pos.xyz / light_pos.w - position);

	// alpha is the angle between light direction vector and light-to-object vector
	float cos_alpha = dot(norm_light_dir, -l);
	float spotlight_factor = 0.0f;
	if (cos_alpha > cos_half_theta)
	{
		spotlight_factor = 1.0f;
	}
	else if (cos_alpha > cos_half_phi)
	{
		float cone_denom = max(cos_half_theta - cos_half_phi, 1e-4f);
		float p = saturate((cos_alpha - cos_half_phi) / cone_denom);
		spotlight_factor = pow(max(p, 1e-5f), max(light_falloff, 0.01f));
	}
	else
	{
		return;
	}

	att *= spotlight_factor;

	float3 n = normalize(normal);
	float3 v = normalize(-position);
	float ndotl = saturate(dot(l, n));
	if (ndotl <= 0.0f)
		return;

	// Micro-roughness / retroreflective road incidence so low grazing headlight beams illuminate
	// downrange asphalt and lane markings cleanly without exceeding 1.0 on perpendicular surfaces.
	float roughDiff = saturate(ndotl * 0.52f + 0.48f * pow(ndotl, 0.34f));
	float3 h = normalize(l + v);
	float shininess = lerp(18.0f, 64.0f, gloss);
	float spec = (0.06f + 0.42f * gloss) * saturate(ndotl * 4.0f) * pow(saturate(dot(h, n)), shininess);

	outDiff = att * roughDiff;
	outSpec = att * spec;
}

PSOut SpotColorPS(VSOut input)
{
	PSOut output;
	output.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
	output.BlockInfo = float4(0.0f, 0.0f, 0.0f, 0.0f);

	float2 texCoord = input.texCoord;
	float depth = tex2D(depthSampler, texCoord).x;
	if (depth <= 0.01f)
		return output;

	float4 norm = tex2D(normalSampler, texCoord);
	float4 normal_in_camera = mul(float4(norm.rgb * 2.0f - 1.0f, 0.0f), matView);
	float gloss = saturate(1.0f - norm.a);
	float3 position = input.cameraEye * depth;

	float diffTerm, specTerm;
	compute_spot_terms(normal_in_camera.xyz, gloss, position, diffTerm, specTerm);

	float light_lum = max(light_diffuse.r, max(light_diffuse.g, light_diffuse.b));
	if (light_lum <= 1e-4f)
		return output;

	float3 light_tint = saturate(light_diffuse.rgb / max(light_lum, 1.0f));
	float I = saturate(diffTerm * light_lum);
	float3 specGlow = light_tint * saturate(specTerm * light_lum);
	float3 colorLift = saturate(light_tint * (0.24f * I) + specGlow);

	output.color = float4(colorLift, 0.0f);
	return output;
}

PSOut SpotTorchPS(VSOut input)
{
	PSOut output;
	output.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
	output.BlockInfo = float4(0.0f, 0.0f, 0.0f, 0.0f);

	float2 texCoord = input.texCoord;
	float depth = tex2D(depthSampler, texCoord).x;
	if (depth <= 0.01f)
		return output;

	float4 norm = tex2D(normalSampler, texCoord);
	float4 normal_in_camera = mul(float4(norm.rgb * 2.0f - 1.0f, 0.0f), matView);
	float gloss = saturate(1.0f - norm.a);
	float3 position = input.cameraEye * depth;

	float diffTerm, specTerm;
	compute_spot_terms(normal_in_camera.xyz, gloss, position, diffTerm, specTerm);

	float light_lum = max(light_diffuse.r, max(light_diffuse.g, light_diffuse.b));
	float I = saturate((diffTerm + 0.35f * specTerm) * light_lum * 0.90f);

	output.BlockInfo = float4(0.0f, 0.0f, EncodeTorchLightmap(I), 0.0f);
	return output;
}


struct VS1_IN
{
    float4 pos : POSITION;
};

struct VS1_OUT
{
	float4 pos : POSITION;
};

struct PS1_OUT
{
	float4 Color : COLOR0;
};

VS1_OUT VS1(VS1_IN input)
{
	VS1_OUT output;

    float4 p = input.pos;

    float4x4 matWorldViewProj = mul(mul(matWorld, matView), matProj);
    p = mul(p, matWorldViewProj);

    output.pos = p;

	return output;
}


PS1_OUT PS1(VS1_OUT input)
{
	PS1_OUT output;
    output.Color = float4(1, 0, 0, 1);

	return output;
}

technique LightVolumeMask
{
    pass FrontFace
    {
        VertexShader = compile vs_3_0 VS1();
        PixelShader = compile ps_3_0 PS1();

        ColorWriteEnable = 0;
        ZWriteEnable = 0;
        ZFunc = LESS;
        StencilEnable = true;
        StencilFunc = ALWAYS;
        StencilZFail = REPLACE;
        StencilPass = KEEP;
        StencilRef = 1;
        StencilMask = 0xFFFFFFFF;
        CullMode = CCW;
    }
    pass BackFaceColor
    {
        VertexShader = compile vs_3_0 MainVS();
        PixelShader = compile ps_3_0 SpotColorPS();

        ColorWriteEnable = 0xFFFFFFFF;
        ZWriteEnable = 0;
        ZFunc = GREATEREQUAL;
        StencilEnable = true;
        StencilFunc = EQUAL;
        StencilPass = KEEP;
        StencilRef = 0;
        StencilMask = 0xFFFFFFFF;
        CullMode = CW;
    }
    pass BackFaceTorch
    {
        VertexShader = compile vs_3_0 MainVS();
        PixelShader = compile ps_3_0 SpotTorchPS();

        ColorWriteEnable = 0xFFFFFFFF;
        ZWriteEnable = 0;
        ZFunc = GREATEREQUAL;
        StencilEnable = true;
        StencilFunc = EQUAL;
        StencilPass = KEEP;
        StencilRef = 0;
        StencilMask = 0xFFFFFFFF;
        CullMode = CW;
    }
}
