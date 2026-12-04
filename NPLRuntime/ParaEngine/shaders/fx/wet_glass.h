// Scalar water coverage (0..1) from rain droplets and oblique drip tracks on glass panes.
float WetGlassRandom(float2 cell)
{
    float3 p = frac(float3(cell.x, cell.y, cell.x) * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float WetGlassCoverage(float2 uv, float3 normal, float wind, float seconds, float rain)
{
    float3 windDir = float3(wind, -8.0, 3.0) * rsqrt(wind * wind + 73.0);
    float exposure = 0.28 + 0.72 * abs(dot(windDir, normalize(normal)));

    float2 pane = uv * float2(60.0, 32.0);
    float2 cell = floor(pane);
    float seed = WetGlassRandom(cell);
    float2 center = float2(0.21 + 0.58 * seed, 0.20 + 0.60 * WetGlassRandom(cell + 18.0));
    float2 local = (frac(pane) - center) * float2(1.1, 0.89);
    float radius = 0.045 + 0.135 * seed * seed;
    float innerRadius = radius * 0.78;
    float mask = 1.0 - smoothstep(innerRadius * innerRadius, radius * radius, dot(local, local));

    // Larger drops travel on continuous oblique tracks. Drift is in pane coordinates.
    float2 path = uv * float2(20.0, 8.0);
    path.x -= wind * 0.016 * path.y;
    float lane = floor(path.x);
    float phase = seconds * (0.17 + 0.11 * WetGlassRandom(float2(lane, 2.0)));
    path.y += phase + 0.11 * sin(phase * 3.0 + lane);
    float track = 0.24 + 0.47 * WetGlassRandom(float2(lane, 5.0));
    float2 q = float2(frac(path.x) - track, frac(path.y) - 0.35);
    q.x += 0.024 * sin(path.y * 6.28 + lane);
    float active = smoothstep(0.57, 0.79, WetGlassRandom(floor(path)));
    float2 qScaled = q * float2(1.6, 1.1);
    float bead = active * (1.0 - smoothstep(0.071 * 0.071, 0.095 * 0.095, dot(qScaled, qScaled)));
    float trail = active * (1.0 - smoothstep(0.002, 0.014, abs(q.x)))
        * smoothstep(0.02, 0.12, q.y) * (1.0 - smoothstep(0.13, 0.59, q.y));

    return max(mask, bead + trail * 0.27) * (rain * exposure);
}

// Stable vertex-stage projection for glass on arbitrary BMAX faces, including horizontal canopies.
float2 WetGlassPaneUVFromNormal(float3 position, float3 localNormal)
{
    float3 face = abs(localNormal);
    if (face.y >= face.x && face.y >= face.z) return position.xz;
    return face.x > face.z ? position.zy : position.xy;
}
