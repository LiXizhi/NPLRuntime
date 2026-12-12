// One probe per cell. Four interleaved strata converge in four updates.
// RGB holds linear diffuse lighting. Alpha measures local free space.
RaytracingAccelerationStructure scene : register(t0);
RWByteAddressBuffer atlas : register(u0);
cbuffer Lighting : register(b0) { float4 sun; uint phase; };

static const float3 faceNormals[6] = {
    float3(0,0,-1),float3(0,0,1),float3(-1,0,0),
    float3(1,0,0),float3(0,-1,0),float3(0,1,0)
};

float Unoccluded(float3 origin, float3 direction)
{
    RayDesc ray = {origin, 0.015, direction, 12.0};
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, 255, ray);
    while (q.Proceed()) {}
    return q.CommittedStatus() == COMMITTED_NOTHING ? 1 : 0;
}

[RootSignature("SRV(t0), UAV(u0), RootConstants(num32BitConstants=5, b0)")]
[numthreads(4,4,4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint2 pixel = cell.xz + 32 * uint2(cell.y % 8, cell.y / 8);
    uint address = (pixel.x + 256 * pixel.y) * 8;
    float3 center = float3(cell) + 0.5;
    float4 sum = 0;
    for (uint i = 0; i < 12; ++i)
    {
        uint k = i * 4 + phase;
        float y = (k + 0.5) / 24.0 - 1;
        float a = k * 2.39996323;
        float3 dir = float3(cos(a), 0, sin(a)) * sqrt(1-y*y) + float3(0,y,0);
        RayDesc ray = {center, 0.01, dir, 9.0};
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, 255, ray);
        while (q.Proceed()) {}
        if (q.CommittedStatus() == COMMITTED_NOTHING) { sum.a += 1; continue; }
        float3 n = faceNormals[q.CommittedPrimitiveIndex()/2];
        // Back faces are exits from a solid span containing this cell.
        if (dot(n,dir) > 0) { sum = 0; break; }
        float t = q.CommittedRayT();
        float3 hit = center + t*dir + n*0.025;
        uint rgb = q.CommittedInstanceID();
        float3 albedo = pow(float3(rgb>>16, (rgb>>8)&255, rgb&255)/255.0, 2.2);
        float emission = saturate(q.CommittedInstanceContributionToHitGroupIndex()/15.0);
        float direct = saturate(dot(n,sun.xyz)) * sun.w;
        if (direct > 0) direct *= Unoccluded(hit, sun.xyz);
        float sky = Unoccluded(hit, normalize(float3(0.11,1,0.17)+0.6*n)) * sun.w;
        float3 source = direct*float3(1,0.93,0.8) + sky*float3(0.09,0.12,0.18)
            + emission*emission*float3(1.6,1.13,0.72);
        sum.rgb += albedo * source * (0.56 / (1 + 0.095*t*t));
        sum.a += saturate(t*0.65);
    }
    sum /= 12;
    if (phase != 0)
    {
        uint2 old = atlas.Load2(address);
        float4 prev = f16tof32(uint4(old.x, old.x>>16, old.y, old.y>>16));
        sum = lerp(prev, sum, 1.0/(phase+1));
    }
    uint4 bits = f32tof16(sum);
    atlas.Store2(address, bits.xz | (bits.yw << 16));
}
