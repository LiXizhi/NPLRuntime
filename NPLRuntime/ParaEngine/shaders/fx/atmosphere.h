// Display-space horizon shared by the sky dome and deferred distance fog.
float3 AtmosphereHorizon(float3 fog, float3 viewRay, float3 lightDir, float solarHeight, float overcast)
{
    float daylight = smoothstep(-0.18, 0.14, solarHeight);
    float dusk = 1.0 - smoothstep(0.02, 0.40, abs(solarHeight));
    float forwardLight = pow(saturate(0.5 + 0.5 * dot(viewRay, lightDir)), 4.0);
    float3 horizon = fog * lerp(float3(0.78, 0.85, 0.98), float3(1.0, 1.0, 1.0), daylight);
    return horizon * lerp(float3(1.0, 1.0, 1.0), float3(2.12, 1.23, 0.78),
        dusk * forwardLight * (1.0 - saturate(overcast)));
}

// The scene light folds the solar orbit above the ground. Across sunset the
// visible moon rises on the opposite horizon.
float3 AtmosphereBodyDirection(float3 light, float solarHeight)
{
    return solarHeight < 0.0 ? float3(-light.x, light.y, -light.z) : light;
}
