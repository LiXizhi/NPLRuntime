// One probe per cell. Four interleaved strata converge in four updates.
// RGB holds linear diffuse lighting. Alpha measures local free space.
RaytracingAccelerationStructure scene : register(t0);
#ifdef REALWORLD_DETAIL
ByteAddressBuffer blockSurfaces : register(t27);
#endif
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

#ifdef REALWORLD_DETAIL
[RootSignature("SRV(t0), UAV(u0), RootConstants(num32BitConstants=5, b0), SRV(t27)")]
#else
[RootSignature("SRV(t0), UAV(u0), RootConstants(num32BitConstants=5, b0)")]
#endif
[numthreads(4,4,4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint2 pixel = cell.xz + 32 * uint2(cell.y % 8, cell.y / 8);
    uint address = (pixel.x + 256 * pixel.y) * 8;
    float3 center = float3(cell) + 0.5;
    float4 sum = 0;
    // Even the first update covers the sphere. Taking every fourth ray
    // from a golden-angle sequence aliases into near-parallel bands.
    const uint rayCount = 20;
    for (uint i = 0; i < rayCount; ++i)
    {
        float y = (i + (phase + 0.5) * 0.25) * (2.0 / rayCount) - 1;
        float a = i * 2.39996323 + phase * 1.57079633;
        float3 dir = float3(cos(a), 0, sin(a)) * sqrt(1-y*y) + float3(0,y,0);
        RayDesc ray = {center, 0.01, dir, 9.0};
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, 255, ray);
        while (q.Proceed()) {}
        if (q.CommittedStatus() == COMMITTED_NOTHING) { sum.a += 1; continue; }
#ifdef REALWORLD_DETAIL
        uint tag = q.CommittedInstanceContributionToHitGroupIndex();
        uint quad = q.CommittedPrimitiveIndex()/2;
        uint surface = 0;
        [branch] if (tag == 16) surface = blockSurfaces.Load(quad * 4);
        float3 n = faceNormals[tag == 16 ? surface >> 24 : quad];
#else
        float3 n = faceNormals[q.CommittedPrimitiveIndex()/2];
#endif
        // Back faces are exits from a solid span containing this cell.
        if (dot(n,dir) > 0) { sum = 0; break; }
        float t = q.CommittedRayT();
        float3 hit = center + t*dir + n*0.025;
        uint rgb = q.CommittedInstanceID();
#ifdef REALWORLD_DETAIL
        if (tag == 16) rgb = surface & 0xffffff;
#endif
        float3 albedo = pow(float3(rgb>>16, (rgb>>8)&255, rgb&255)/255.0, 2.2);
#ifdef REALWORLD_DETAIL
        float emission = saturate((tag & 15)/15.0);
#else
        float emission = saturate(q.CommittedInstanceContributionToHitGroupIndex()/15.0);
#endif
        float direct = saturate(dot(n,sun.xyz)) * sun.w;
        if (direct > 0) direct *= Unoccluded(hit, sun.xyz);
        // Vary the sky connection across the strata. Keep it above the
        // hit plane so a ceiling cannot collect sky through its own roof.
        float sky = 0;
        if (n.y >= 0 && sun.w > 0)
        {
            float3 lateral = float3(dir.z,0,-dir.x);
            float3 skyDir = normalize(float3(0,1,0) + 0.75*n + 0.7*lateral);
            sky = Unoccluded(hit,skyDir) * sun.w;
        }
        float3 source = direct*float3(1.35,1.25,1.07) + sky*float3(0.32,0.38,0.48)
            + emission*emission*float3(1.45,1.05,0.68);
        // The subtended solid angle already accounts for distance.
        // Taper only far hits to bound the influence of the volume edge.
        sum.rgb += albedo * source * (0.78 * (1 - smoothstep(3.0,9.0,t)));
        sum.a += saturate(t*0.65);
    }
    sum /= rayCount;
    if (phase != 0)
    {
        uint2 old = atlas.Load2(address);
        float4 prev = f16tof32(uint4(old.x, old.x>>16, old.y, old.y>>16));
        sum = lerp(prev, sum, 1.0/(phase+1));
    }
    uint4 bits = f32tof16(sum);
    atlas.Store2(address, bits.xz | (bits.yw << 16));
}
