// Fixed-cost fallbacks for feature level 9_3. Level 9 pixel shaders have no
// explicit-LOD sampling and cannot run the FXAA search or the shadow loops.
#ifdef PARA_FL_9_3
float4 FilterEdges93(float2 uv)
{
    float2 dx = float2(1.0 / screenParam.x, 0);
    float2 dy = float2(0, 1.0 / screenParam.y);
    float4 center = tex2D(colorSampler, uv);
    float3 horizontal = tex2D(colorSampler, uv - dx).rgb + tex2D(colorSampler, uv + dx).rgb;
    float3 vertical = tex2D(colorSampler, uv - dy).rgb + tex2D(colorSampler, uv + dy).rgb;
    float3 luma = float3(0.299, 0.587, 0.114);
    float h = abs(dot(horizontal - 2 * center.rgb, luma));
    float v = abs(dot(vertical - 2 * center.rgb, luma));
    float3 alongEdge = h < v ? horizontal : vertical;
    return float4(lerp(center.rgb, alongEdge * 0.5, saturate(max(h,v) * 4) * 0.5), center.a);
}

// Preserve the pre-shaded sky. G and B of the material target carry the
// skylight and torch intensities even when shadow maps are disabled.
float4 LightScene93(float2 uv, float daylight)
{
    float4 base = tex2D(colorSampler, uv);
    float2 light = tex2D(matInfoSampler, uv).gb;
    float3 normal = tex2D(normalSampler, uv).rgb * 2 - 1;
    float diffuse = 0.65 + 0.35 * saturate(dot(normal, sunDirection));
    // The HDR path fades SunColor to zero after sunset. Keep a small sky
    // contribution outdoors without lighting unexposed surfaces underground.
    float3 sky = max(SunColor * daylight * diffuse, float3(0.08, 0.10, 0.15));
    float3 lit = sky * light.x + TorchLightColor * light.y;
    float z = tex2D(depthSampler, uv).r;
    float fog = FogStart < FogEnd ? saturate((z - FogStart) / max(FogEnd - FogStart, 0.001)) : 0;
    float3 scene = lerp(base.rgb * lit, g_FogColor, fog);
    return float4(z > 0.01 ? scene : base.rgb, base.a);
}
#endif
