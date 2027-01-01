float2 ReflectionUV(float4 clipSpace)
{
	float2 NDCSpace = clipSpace.xy / clipSpace.w;
	float2 ScreenPos = 0.5 * NDCSpace + 0.5;
	return float2(ScreenPos.x, 1 - ScreenPos.y) * viewportScale + viewportOffset;
}


float2 convertCameraSpaceToScreenSpace(float3 cameraSpace)
{
	return ReflectionUV(mul(float4(cameraSpace,1),matProjection));
}

float ReflectionDepth(float2 uv, float rayZ, bool fromWater)
{
	// Interpolating foreground and background depths creates false intersections at silhouettes.
	float2 center = (floor(uv * screenParam) + 0.5f) / screenParam;
	float depth = tex2Dlod(depthSampler, float4(center, 0, 0)).r;
	// At grazing angles several steps can still sample the source water texel.
	// Treat water as empty during both marching and refinement so the ray reaches the bank.
	if (fromWater && depth > 0.01f && rayZ >= depth)
	{
		if ((int)(tex2Dlod(matInfoSampler, float4(center, 0, 0)).r * 255.0f + 0.4f) == 8)
			return 0;
	}
	return depth;
}

bool TraceScreenReflection(float3 viewPos, float3 normalVS, bool fromWater, int steps, float growth, int refinements, out float2 hitUV)
{
	hitUV = 0;
	float3 direction = reflect(normalize(viewPos), normalize(normalVS));
	// Project the origin and direction once. Homogeneous coordinates
	// interpolate linearly along the ray, including off-axis projections.
	float4 startClip = mul(float4(viewPos,1),matProjection);
	float4 stepClip = mul(float4(direction,0),matProjection);
	float stride = 0.10f;
	float travel = stride;
	float2 viewEnd = viewportOffset + viewportScale;

	[loop] for (int i = 0; i < steps; ++i)
	{
		float3 rayPos = viewPos + direction * travel;
		if (rayPos.z <= 0.01f) break;
		float2 uv = ReflectionUV(startClip + stepClip * travel);
		if (any(uv <= viewportOffset) || any(uv >= viewEnd)) break;
		float sceneDepth = ReflectionDepth(uv, rayPos.z, fromWater);
		float gap = rayPos.z - sceneDepth;
		const float thickness = 0.30f;
		if (sceneDepth > 0.01f && gap >= 0 && gap <= stride + thickness)
		{
			// Locate the first crossing within the stride before looking up the reflected color.
			float lo = travel - stride;
			float hi = travel;
			// The upper bracket is always a sampled point. Retain its
			// coordinates and depth instead of projecting and reading it twice.
			float2 candidateUV = uv;
			float hitDepth = sceneDepth;
			[loop] for (int j = 0; j < refinements; ++j)
			{
				float mid = (lo + hi) * 0.5f;
				float3 probe = viewPos + direction * mid;
				float2 probeUV = ReflectionUV(startClip + stepClip * mid);
				float depth = ReflectionDepth(probeUV, probe.z, fromWater);
				if (depth > 0.01f && probe.z >= depth)
				{
					hi = mid;
					hitDepth = depth;
					candidateUV = probeUV;
				}
				else lo = mid;
			}
			float3 hit = viewPos + direction * hi;
			// A discontinuity can bracket empty space. Continue tracing after a rejected hit.
			if (hitDepth > 0.01f && hit.z - hitDepth <= max(thickness, hitDepth * 0.01f))
			{
				hitUV = candidateUV;
				return true;
			}
		}
		stride *= growth;
		travel += stride;
	}
	return false;
}
