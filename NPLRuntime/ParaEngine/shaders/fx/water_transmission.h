// Linear-light absorption and in-scattering along the portion of the view ray in water.
float3 WaterTransmission(float3 incident, float distanceInWater, float daylight)
{
	float3 transmission = exp(-distanceInWater * float3(0.67f, 0.32f, 0.22f));
	float3 scattered = lerp(float3(0.0018f, 0.007f, 0.014f),
		float3(0.009f, 0.090f, 0.126f), saturate(daylight));
	return incident * transmission + scattered * (1.0f - transmission);
}

float SubmergedRayLength(float hitDistance, float eyeDepth, float rayY)
{
	float path = min(hitDistance, 80.0f);
	return rayY > 0.001f ? min(path, eyeDepth / rayY) : path;
}
