// Runtime shapes with Three.js-grade PBR, textures, 8 scene lights, lines, and billboards.
// All application-facing shader positions (x.w/y.w/z.w, wp, i.worldU.xyz, shapesEye.xyz, lights,
// clip planes) stay in Scene3D's fixed Three.js-style origin-relative space (meters = sceneLocal * shapesTime.w).
// Internally, vertex projection shifts by shapesRenderShift (= renderOrigin - sceneOrigin) before
// applying shapesRenderView / shapesRenderVP to preserve full camera floating-origin precision at huge distances.
float4x4 shapesVP;
float4x4 shapesView;
float4x4 shapesRenderVP;   // internal camera floating-origin VP (view * proj)
float4x4 shapesRenderView; // internal camera floating-origin view matrix
float4 shapesRenderShift;  // xyz = renderOrigin - sceneOrigin (internal floating-origin shift)
float4 shapesSun;
float4 shapesEye;      // xyz = eye (scene-origin-relative), w = fogEnd
float4 shapesSky;      // rgb = sky, w = fogStart
float4 shapesGround;   // rgb = ground, w = fogEnabled
float4 shapesFogColor; // rgb = fog color
float4 shapesTexFlags; // x = colorMap, y = normalMap, z = ormMap, w = emissiveMap
float4 shapesTime;     // x = clock seconds, y = sin(clock), z = cos(clock), w = unit scale
float4 shapesOrigin;   // xyz = scene anchor in ParaEngine world space, w = 1.0 / unit
float4 shapesClipPlane0;
float4 shapesClipPlane1;
float4 shapesClipPlane2;
float4 shapesClipPlane3;

float4 shapesLightPos0;
float4 shapesLightColor0;
float4 shapesLightDir0;
float4 shapesLightPos1;
float4 shapesLightColor1;
float4 shapesLightDir1;
float4 shapesLightPos2;
float4 shapesLightColor2;
float4 shapesLightDir2;
float4 shapesLightPos3;
float4 shapesLightColor3;
float4 shapesLightDir3;
float4 shapesLightPos4;
float4 shapesLightColor4;
float4 shapesLightDir4;
float4 shapesLightPos5;
float4 shapesLightColor5;
float4 shapesLightDir5;
float4 shapesLightPos6;
float4 shapesLightColor6;
float4 shapesLightDir6;
float4 shapesLightPos7;
float4 shapesLightColor7;
float4 shapesLightDir7;

texture tex0 : TEXTURE;
sampler colorSampler : register(s0) = sampler_state
{
    Texture = <tex0>;
    AddressU = Wrap;
    AddressV = Wrap;
    MinFilter = Linear;
    MagFilter = Linear;
    MipFilter = Linear;
};
texture tex1 : TEXTURE;
sampler normalSampler : register(s1) = sampler_state
{
    Texture = <tex1>;
    AddressU = Wrap;
    AddressV = Wrap;
    MinFilter = Linear;
    MagFilter = Linear;
    MipFilter = Linear;
};
texture tex2 : TEXTURE;
sampler ormSampler : register(s2) = sampler_state
{
    Texture = <tex2>;
    AddressU = Wrap;
    AddressV = Wrap;
    MinFilter = Linear;
    MagFilter = Linear;
    MipFilter = Linear;
};
texture tex3 : TEXTURE;
sampler emissiveSampler : register(s3) = sampler_state
{
    Texture = <tex3>;
    AddressU = Wrap;
    AddressV = Wrap;
    MinFilter = Linear;
    MagFilter = Linear;
    MipFilter = Linear;
};

float4 ShapesWorldToClip(float3 scenePos)
{
    return mul(float4(scenePos - shapesRenderShift.xyz, 1.0), shapesRenderVP);
}

float ShapesWorldToViewZ(float3 scenePos)
{
    return mul(float4(scenePos - shapesRenderShift.xyz, 1.0), shapesRenderView).z;
}

// #HOOK_PARS

struct ShapeOut {
    float4 pos : POSITION;
    float4 normalDepth : TEXCOORD0; // xyz = world normal, w = view depth
    float4 color : TEXCOORD1;       // rgba tint
    float4 surface : TEXCOORD2;     // roughness, metalness, sky, torch
    float4 worldU : TEXCOORD3;      // xyz = world pos, w = uv.x
    float4 radianceV : TEXCOORD4;   // xyz = linear emissive, w = uv.y
    float4 layer : TEXCOORD5;       // clearcoat, clearcoatRough, sheen, reflection
#ifdef PARA_FL_9_3
    float4 pbrA : TEXCOORD6;        // x = ior, y = alphaTest, z = transmission, w = mode (0/1/2)
#else
    float4 pbrA : TEXCOORD6;        // ior, alphaTest, iridescence, sheenRough
    float4 pbrB : TEXCOORD7;        // transmission, normalScale, mode (0=light,1=phys,2=unlit), packedSheenRGB
#endif
// #HOOK_STRUCT
};

ShapeOut ShapeVS(float3 p : POSITION, float3 n : NORMAL, float2 uv : TEXCOORD0, float4 vColor : BINORMAL,
    float4 x : TEXCOORD1, float4 y : TEXCOORD2, float4 z : TEXCOORD3,
    float4 tint : TEXCOORD4, float4 surface : BLENDWEIGHT, float4 finish : BLENDINDICES,
    float4 uvTransform : TEXCOORD5, float4 extra : TANGENT)
{
    ShapeOut o;
    float3 localPos = p;
    float3 localNorm = n;
    float2 localUV = uv;
    float4 localVColor = vColor;
    // #HOOK_VS_BEGIN
    float pe = max(0.0, extra.z);
    float bIridescence = (pe - 32.0 * floor(pe / 32.0)) / 31.0;
    float pe1 = floor(pe / 32.0);
    float bSheenRough = (pe1 - 32.0 * floor(pe1 / 32.0)) / 31.0;
    float pe2 = floor(pe1 / 32.0);
    float bTrans = (pe2 - 32.0 * floor(pe2 / 32.0)) / 31.0;
    float pe3 = floor(pe2 / 32.0);
    float bNormScale = (pe3 - 32.0 * floor(pe3 / 32.0)) / 15.5;
    float pe4 = floor(pe3 / 32.0);
    float rawMode = pe4 - 4.0 * floor(pe4 / 4.0);
    float pe5 = floor(pe4 / 4.0);
    float rawBill = pe5 - 4.0 * floor(pe5 / 4.0);
    float bBillboard = rawBill > 2.5 ? 0.0 : rawBill;
    float bShaderMode = rawBill > 2.5 ? (4.0 + rawMode) : rawMode;
    if (pe < 0.5)
    {
        bSheenRough = 0.5;
        bNormScale = 1.0;
    }

    float4 wp;
    float4 rp;
    float3 normal;
    if (bBillboard > 0.5)
    {
        // Camera-facing billboard using view matrix right and up axes
        float3 center = float3(x.w, y.w, z.w);
        float sx = length(float3(x.x, y.x, z.x));
        float sy = length(float3(x.y, y.y, z.y));
        float3 right = mul(shapesRenderView, float4(1.0, 0.0, 0.0, 0.0)).xyz;
        float3 up = bBillboard > 1.5 ? float3(0.0, 1.0, 0.0) : mul(shapesRenderView, float4(0.0, 1.0, 0.0, 0.0)).xyz;
        float3 fwd = normalize(shapesEye.xyz - center);
        if (bBillboard > 1.5)
            right = normalize(cross(up, fwd));
        float3 billOffset = right * (localPos.x * sx) + up * (localPos.y * sy);
        wp = float4(center + billOffset, 1.0);
        rp = float4((center - shapesRenderShift.xyz) + billOffset, 1.0);
        normal = fwd;
    }
    else
    {
        float3 instOrigin = float3(x.w, y.w, z.w);
        float3 localWorld = float3(dot(x.xyz, localPos), dot(y.xyz, localPos), dot(z.xyz, localPos));
        wp = float4(instOrigin + localWorld, 1.0);
        // Subtract floating-origin shift from instOrigin before adding localWorld so small mesh
        // details retain full float32 precision even 100+ km from Scene3D's fixed origin.
        rp = float4((instOrigin - shapesRenderShift.xyz) + localWorld, 1.0);
        // Cofactors give the inverse transpose, including nonuniform parent scales.
        float3 nx = cross(y.xyz, z.xyz);
        float3 ny = cross(z.xyz, x.xyz);
        float3 nz = cross(x.xyz, y.xyz);
        normal = normalize(float3(dot(localNorm, nx), dot(localNorm, ny), dot(localNorm, nz)));
        if (dot(x.xyz, nx) < 0.0)
            normal = -normal;
    }

    o.pos = mul(rp, shapesRenderVP);
    o.normalDepth = float4(normal, mul(rp, shapesRenderView).z);
    // Preserve deferred material slot encoding in tint.a (> 1.0) while applying vertex color.
    float outAlpha = tint.a > 1.001 ? tint.a : (tint.a * localVColor.a);
    o.color = float4(tint.rgb * localVColor.rgb, outAlpha);
    o.surface = surface;
    float2 tuv = localUV * uvTransform.xy + uvTransform.zw;
    o.worldU = float4(wp.xyz, tuv.x);
    o.radianceV = float4(finish.xyz, tuv.y);

    float4 fields = floor(max(0.0, finish.w - 1.0) / float4(1.0, 32.0, 1024.0, 32768.0));
    o.layer = (fields - 32.0 * floor(fields / 32.0)) / 31.0;

    float mode = bShaderMode > 0.5 ? (bShaderMode + 1.0) : (finish.w > 0.5 ? 1.0 : 0.0);
#ifdef PARA_FL_9_3
    o.pbrA = float4(max(1.0, extra.x), extra.y, bTrans, mode);
#else
    o.pbrA = float4(max(1.0, extra.x), extra.y, bIridescence, max(0.04, bSheenRough));
    o.pbrB = float4(bTrans, bNormScale, mode, extra.w);
#endif
    // #HOOK_VS_END
    return o;
}

void ApplyClipPlanes(float3 wp)
{
    float d0 = dot(wp, shapesClipPlane0.xyz) + shapesClipPlane0.w;
    float d1 = dot(wp, shapesClipPlane1.xyz) + shapesClipPlane1.w;
#ifdef PARA_FL_9_3
    if (shapesFogColor.w < 0.0)
        clip(max(d0, d1));
    else
    {
        clip(d0);
        clip(d1);
    }
#else
    float d2 = dot(wp, shapesClipPlane2.xyz) + shapesClipPlane2.w;
    float d3 = dot(wp, shapesClipPlane3.xyz) + shapesClipPlane3.w;
    if (shapesFogColor.w < 0.0)
        clip(max(max(d0, d1), max(d2, d3)));
    else
    {
        clip(d0);
        clip(d1);
        clip(d2);
        clip(d3);
    }
#endif
}

float3 PerturbNormal(float3 n, float3 worldPos, float2 uv, float normalScale)
{
#ifdef PARA_FL_9_3
    return n;
#else
    if (shapesTexFlags.y < 0.5)
        return n;
    float3 mapN = tex2D(normalSampler, uv).xyz * 2.0 - 1.0;
    mapN.xy *= normalScale;
    float3 dp1 = ddx(worldPos);
    float3 dp2 = ddy(worldPos);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, n);
    float3 dp1perp = cross(n, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invMax = rsqrt(max(1e-8, max(dot(T, T), dot(B, B))));
    return normalize(T * (mapN.x * invMax) + B * (mapN.y * invMax) + n * mapN.z);
#endif
}

float3 IridescenceFresnel(float3 f0, float cosTheta, float strength)
{
#ifdef PARA_FL_9_3
    return f0;
#else
    if (strength <= 0.001)
        return f0;
    float phase = 6.283185 * (1.0 - cosTheta) * 1.6;
    float3 rainbow = 0.5 + 0.5 * cos(phase + float3(0.0, 2.094, 4.188));
    return lerp(f0, max(f0, rainbow * 0.92), strength);
#endif
}

float3 LampSimple(float3 worldPos, float3 n)
{
    if (shapesLightColor0.w <= 0.0)
        return float3(0.0, 0.0, 0.0);
    if (shapesLightPos0.w < 0.0)
        return shapesLightColor0.xyz * saturate(dot(normalize(shapesLightPos0.xyz), n));
    float3 delta = shapesLightPos0.xyz - worldPos;
    float a = saturate(1.0 - length(delta) * shapesLightPos0.w);
    return shapesLightColor0.xyz * a * a * saturate(dot(normalize(delta), n));
}

float ShapeLobe(float nh, float roughness)
{
    float a = max(0.035, roughness * roughness);
    float a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / max(0.00001, 3.141593 * d * d);
}

float CharlieLobe(float nh, float roughness)
{
    float invR = 1.0 / max(0.07, roughness * roughness);
    float sin2h = max(1e-4, 1.0 - nh * nh);
    return (2.0 + invR) * pow(sin2h, invR * 0.5) / 6.283185;
}

float3 ShapeLight(float3 n, float3 v, float3 l, float3 base, float2 rm, float3 coat,
                  float3 f0Base, float3 sheenCol, float sheenRough)
{
    float3 h = (l + v) * rsqrt(max(1e-6, dot(l + v, l + v)));
    float nl = dot(n, l);
    float nv = max(0.06, saturate(dot(n, v)));
    float nh = saturate(dot(n, h));
    float vh = saturate(dot(v, h));
    float k = (rm.x + 1.0) * (rm.x + 1.0) * 0.125;
    float visibility = 0.25 * saturate(nl) / (lerp(saturate(nl), 1.0, k) * lerp(nv, 1.0, k));
    float grazing = 1.0 - vh;
    float g2 = grazing * grazing;
    float f = g2 * g2 * grazing;
    float3 spec = lerp(f0Base, float3(1.0, 1.0, 1.0), f) * ShapeLobe(nh, rm.x);
    float coatF = 0.04 + 0.96 * f;
    float coatSpec = coat.x * coatF * ShapeLobe(nh, coat.y);
    float coatAtten = 1.0 - coat.x * coatF;
    float wrap = 0.05 + coat.z * 0.48;
    float diffuse = saturate((nl + wrap) / (1.0 + wrap));
#ifdef PARA_FL_9_3
    return (base * (1.0 - rm.y) * diffuse + min(5.0, spec * visibility)) * coatAtten + min(5.0, coatSpec * visibility);
#else
    float3 sheenTerm = sheenCol * (coat.z * CharlieLobe(nh, sheenRough) * saturate(nl) * 0.25);
    return (base * (1.0 - rm.y) * diffuse + min(5.0, spec * visibility) + sheenTerm) * coatAtten + min(5.0, coatSpec * visibility);
#endif
}

float3 EvalSceneLight(float3 worldPos, float3 n, float3 v, float3 base, float2 rm, float3 coat,
                      float3 f0Base, float3 sheenCol, float sheenRough,
                      float4 lightPos, float4 lightColor, float4 lightDir)
{
    if (lightColor.w <= 0.0)
        return float3(0.0, 0.0, 0.0);
    float3 l;
    float atten = 1.0;
    if (lightPos.w < -1.5)
    {
#ifdef PARA_FL_9_3
        float3 delta = lightPos.xyz - worldPos;
        float dist = length(delta);
        float fade = saturate(1.0 - dist * max(0.001, lightDir.w));
        if (fade <= 0.0)
            return float3(0.0, 0.0, 0.0);
        l = delta / max(dist, 0.0001);
        atten = fade * fade;
#else
        // RectAreaLight representative-point diffuse & reflection-ray specular approximation
        float halfW = max(0.05, -lightPos.w - 2.0);
        float halfH = max(0.05, length(lightDir.xyz));
        float3 rectN = lightDir.xyz / halfH;
        float3 toP = worldPos - lightPos.xyz;
        float sideDot = dot(toP, rectN);
        if (sideDot <= 0.001)
            return float3(0.0, 0.0, 0.0);
        float3 upRef = abs(rectN.y) < 0.98 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 rectR = normalize(cross(upRef, rectN));
        float3 rectU = cross(rectN, rectR);
        // Closest point on rectangle to shading point (diffuse) blended with reflection-plane hit (specular)
        float3 refl = reflect(-v, n);
        float rDotN = dot(refl, rectN);
        float3 target = toP;
        if (rDotN < -0.001)
        {
            float tHit = -sideDot / rDotN;
            if (tHit > 0.0)
                target = lerp(toP, toP + refl * min(tHit, 40.0), saturate(1.0 - rm.x * 0.85));
        }
        float cu = clamp(dot(target, rectR), -halfW, halfW);
        float cv = clamp(dot(target, rectU), -halfH, halfH);
        float3 repPos = lightPos.xyz + rectR * cu + rectU * cv;
        float3 delta = repPos - worldPos;
        float dist = length(delta);
        float fade = saturate(1.0 - dist * max(0.001, lightDir.w));
        if (fade <= 0.0)
            return float3(0.0, 0.0, 0.0);
        l = delta / max(dist, 0.0001);
        float facing = saturate(dot(-l, rectN));
        float areaBoost = clamp((halfW * halfH) * 0.45, 0.35, 2.2);
        atten = fade * fade * (0.25 + 0.75 * facing) * areaBoost;
#endif
    }
    else if (lightPos.w < 0.0)
    {
        l = normalize(lightPos.xyz);
    }
    else
    {
        float3 delta = lightPos.xyz - worldPos;
        float dist = length(delta);
        float fade = saturate(1.0 - dist * lightPos.w);
        if (fade <= 0.0)
            return float3(0.0, 0.0, 0.0);
        l = delta / max(dist, 0.0001);
        atten = fade * fade;
        if (lightDir.w > -1.5)
        {
            float invDelta = length(lightDir.xyz);
            float3 sd = lightDir.xyz / max(invDelta, 0.0001);
            float cone = saturate((dot(-l, sd) - lightDir.w) * invDelta);
            atten *= cone * cone * (3.0 - 2.0 * cone);
            if (atten <= 0.0)
                return float3(0.0, 0.0, 0.0);
        }
    }
    return ShapeLight(n, v, l, base, rm, coat, f0Base, sheenCol, sheenRough) * lightColor.rgb * atten;
}

float3 DecodeSheenColor(float packedVal, float3 base)
{
#ifdef PARA_FL_9_3
    return sqrt(base);
#else
    if (packedVal < 0.5)
        return sqrt(base);
    float c = floor(packedVal - 0.5);
    float r = (c - 32.0 * floor(c / 32.0)) / 31.0;
    float c1 = floor(c / 32.0);
    float g = (c1 - 32.0 * floor(c1 / 32.0)) / 31.0;
    float c2 = floor(c1 / 32.0);
    float b = (c2 - 32.0 * floor(c2 / 32.0)) / 31.0;
    return pow(max(float3(r, g, b), 1e-7), 2.2);
#endif
}

// xyz is the combined linear radiance. w estimates the direct sun fraction so the
// world shadow map attenuates sun light without extinguishing local lights.
float4 PhysicalRadiance(ShapeOut i, float3 n, float3 base, float2 rm, float aoMap, float3 emissive, float4 coat)
{
    float3 worldPos = i.worldU.xyz;
    float3 v = normalize(shapesEye.xyz - worldPos);
    float nv = saturate(dot(n, v));
    float3 reflection = reflect(-v, n);
    float rough = rm.x;
    float metal = rm.y;
    float sky = i.surface.z;

    float ior = i.pbrA.x;
    float dielectricF0 = (ior - 1.0) / (ior + 1.0);
    dielectricF0 = dielectricF0 * dielectricF0;
    float3 f0 = lerp(float3(dielectricF0, dielectricF0, dielectricF0), base, metal);
#ifdef PARA_FL_9_3
    float3 sheenCol = sqrt(base);
    float sheenRough = 0.5;
#else
    f0 = IridescenceFresnel(f0, nv, i.pbrA.z);
    float3 sheenCol = DecodeSheenColor(i.pbrB.w, base);
    float sheenRough = i.pbrA.w;
#endif

    float3 fill = lerp(shapesGround.rgb, shapesSky.rgb, n.y * 0.5 + 0.5);
    float3 ambient = base * (1.0 - metal) * (fill * sky + i.surface.w * float3(1.0, 0.65, 0.36)) * aoMap;
    float3 env = lerp(shapesGround.rgb, shapesSky.rgb, smoothstep(-0.28, 0.26, reflection.y));
    float edge = (1.0 - nv) * (1.0 - nv);
    float rim = edge * edge;
    float3 fresnel = f0 + (1.0 - f0) * rim;
    float coatAtten = 1.0 - coat.x * (0.04 + 0.96 * rim);
    ambient += env * (fresnel * (1.0 - 0.85 * rough) * coatAtten + coat.x * (0.04 + 0.48 * rim) * (1.0 - coat.y)) * sky * aoMap;
    ambient += sheenCol * (coat.z * edge) * fill * sky * aoMap;

    float3 sun = ShapeLight(n, v, shapesSun.xyz, base, rm, coat.xyz, f0, sheenCol, sheenRough);
    sun *= float3(1.12, 1.01, 0.92) * (shapesSun.w * sky);

    float3 light = float3(0.0, 0.0, 0.0);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos0, shapesLightColor0, shapesLightDir0);
#ifndef PARA_FL_9_3
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos1, shapesLightColor1, shapesLightDir1);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos2, shapesLightColor2, shapesLightDir2);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos3, shapesLightColor3, shapesLightDir3);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos4, shapesLightColor4, shapesLightDir4);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos5, shapesLightColor5, shapesLightDir5);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos6, shapesLightColor6, shapesLightDir6);
    light += EvalSceneLight(worldPos, n, v, base, rm, coat.xyz, f0, sheenCol, sheenRough, shapesLightPos7, shapesLightColor7, shapesLightDir7);
#endif

    // #HOOK_LIGHTING
    float3 total = ambient + sun + light + emissive;
    float3 weights = float3(0.2126, 0.7152, 0.0722);
    return float4(total, dot(weights, sun) / max(0.0001, dot(weights, total)));
}

float3 ApplyFog(float3 srgbCol, float viewDepth)
{
    if (shapesGround.w < 0.5)
        return srgbCol;
    float span = max(0.001, shapesEye.w - shapesSky.w);
    float f = saturate((viewDepth - shapesSky.w) / span);
    return lerp(srgbCol, shapesFogColor.rgb, f);
}

float3 EvalToon(float3 worldPos, float3 n, float3 srgbBase, float sky, float3 emissive)
{
    float ndl = saturate(dot(n, shapesSun.xyz));
#ifdef PARA_FL_9_3
    float band = floor(ndl * 3.0 + 0.5) * 0.25 + 0.25;
    return srgbBase * (band * (0.35 + 0.65 * sky * shapesSun.w)) + pow(max(emissive, 1e-7), 1.0 / 2.2);
#else
    float band = ndl > 0.72 ? 1.0 : (ndl > 0.36 ? 0.68 : (ndl > 0.12 ? 0.42 : 0.24));
    float3 v = normalize(shapesEye.xyz - worldPos);
    float3 h = normalize(shapesSun.xyz + v);
    float rim = step(0.74, 1.0 - saturate(dot(n, v))) * 0.22;
    float spec = step(0.94, saturate(dot(n, h))) * 0.45;
    float3 lampAdd = LampSimple(worldPos, n);
    float lampBand = (lampAdd.r + lampAdd.g + lampAdd.b) > 0.45 ? 0.35 : 0.0;
    return srgbBase * (band * (0.35 + 0.65 * sky * shapesSun.w) + lampBand + rim) + spec + pow(max(emissive, 1e-7), 1.0 / 2.2);
#endif
}

float3 EvalMatCap(float3 n, float3 worldPos, float3 tintRGB)
{
#ifdef PARA_FL_9_3
    float3 v = normalize(shapesEye.xyz - worldPos);
    float3 upRef = abs(v.y) < 0.98 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 right = normalize(cross(upRef, v));
    float3 up = cross(v, right);
    float2 muv = float2(dot(n, right) * 0.49 + 0.5, 0.5 - dot(n, up) * 0.49);
#else
    float3 vn = normalize(mul(float4(n, 0.0), shapesView).xyz);
    float2 muv = float2(vn.x * 0.49 + 0.5, 0.5 - vn.y * 0.49);
#endif
    return (shapesTexFlags.x > 0.5 ? tex2D(colorSampler, muv).rgb : float3(muv.x, muv.y, 0.65)) * tintRGB;
}

float3 SkySunDir()
{
    if (shapesLightColor0.w > 0.0 && shapesLightPos0.w < -0.5 && shapesLightPos0.w > -1.5)
        return normalize(shapesLightPos0.xyz);
    return normalize(shapesSun.xyz);
}

float3 EvalSkyDir(float3 d, float3 sunDir)
{
    float h = saturate(d.y);
    float sunElev = saturate(sunDir.y * 1.8 + 0.08);
    // Preetham-inspired Rayleigh gradient: rich cerulean zenith -> luminous warm/sky horizon
    float3 zenith = lerp(float3(0.05, 0.14, 0.38), float3(0.11, 0.34, 0.78), sunElev);
    float3 midSky = lerp(float3(0.32, 0.42, 0.64), float3(0.42, 0.66, 0.94), sunElev);
    float3 horizon = lerp(float3(0.98, 0.62, 0.36), float3(0.76, 0.88, 0.97), sunElev);
    float3 sky = lerp(midSky, zenith, pow(max(h, 1e-4), 0.52));
    float haze = exp(-h * 7.5);
    sky = lerp(sky, horizon, haze);
    // Subtle dark reflection below horizon
    float below = saturate(-d.y * 4.0);
    sky = lerp(sky, lerp(horizon * 0.42, float3(0.05, 0.08, 0.14), below), below);
    // Tight realistic Mie solar halo + crisp solar disc (never washes out the sky dome)
    float cosS = saturate(dot(d, sunDir));
    float mie = pow(max(cosS, 1e-5), 48.0) * lerp(0.55, 0.24, sunElev) + pow(max(cosS, 1e-5), 240.0) * 0.85;
    float disc = smoothstep(0.9991, 0.99975, cosS) * 3.5;
    float3 sunCol = lerp(float3(1.0, 0.68, 0.38), float3(1.0, 0.97, 0.90), sunElev);
    return saturate(sky + sunCol * (mie + disc));
}

float3 EvalSky(float3 worldPos, float3 tintRGB)
{
    float3 d = normalize(worldPos - shapesEye.xyz);
#ifdef PARA_FL_9_3
    float3 sky = lerp(shapesFogColor.rgb, shapesSky.rgb * 1.5, sqrt(saturate(d.y)));
    float cosS = saturate(dot(d, shapesSun.xyz));
    float c4 = cosS * cosS; c4 = c4 * c4; c4 = c4 * c4;
    return saturate((sky + c4 * c4 * 0.5) * tintRGB);
#else
    return EvalSkyDir(d, SkySunDir()) * tintRGB;
#endif
}

float3 EvalWater(float3 worldPos, float3 n, float2 uv, float3 tintRGB, float normScale)
{
    float3 toEye = shapesEye.xyz - worldPos;
    float dist = length(toEye);
    float3 v = toEye / max(dist, 1e-4);
#ifdef PARA_FL_9_3
    float2 w = (abs(frac(worldPos.xz * 0.25 + uv) - 0.5) - 0.25) * 0.25;
    float3 wn = normalize(float3(n.x + w.x, max(0.35, n.y), n.z + w.y));
    float f = 1.0 - saturate(dot(wn, v));
    float3 water = lerp(tintRGB * 0.25, shapesSky.rgb, 0.04 + 0.75 * f * f);
    float nh = saturate(dot(wn, normalize(shapesSun.xyz + v)));
    float s = nh * nh; s = s * s; s = s * s;
    return saturate(water + s * s);
#else
    float3 sunDir = SkySunDir();
    float2 p = worldPos.xz;
    float2 flow = uv;
    float2 slope;
    if (shapesTexFlags.y > 0.5)
    {
        // Authentic Three.js Water.js 4-tap non-harmonic counter-scrolling normal map sampling in world XZ
        float2 n0 = tex2D(normalSampler, p * 0.071 + float2( flow.x * 0.14,  flow.y * 0.09)).xy * 2.0 - 1.0;
        float2 n1 = tex2D(normalSampler, p * 0.123 + float2(-flow.x * 0.11,  flow.y * 0.16)).xy * 2.0 - 1.0;
        float2 n2 = tex2D(normalSampler, p * 0.257 + float2( flow.x * 0.19, -flow.y * 0.13)).xy * 2.0 - 1.0;
        float2 n3 = tex2D(normalSampler, p * 0.521 + float2(-flow.x * 0.15, -flow.y * 0.18)).xy * 2.0 - 1.0;
        slope = (n0 * 0.42 + n1 * 0.34 + n2 * 0.22 + n3 * 0.14) * (0.48 * normScale);
    }
    else
    {
        // Fallback rotated non-grid multi-octave ripples if no normalMap bound
        float a1 = dot(p, float2( 0.86,  0.51)) * 1.4 + flow.x * 2.1;
        float a2 = dot(p, float2(-0.42,  0.91)) * 2.3 - flow.y * 2.6;
        float a3 = dot(p, float2( 0.31, -0.95)) * 4.1 + flow.x * 3.4;
        slope = float2(cos(a1) * 0.86 - cos(a2) * 0.42 + cos(a3) * 0.31,
                       cos(a1) * 0.51 + cos(a2) * 0.91 - cos(a3) * 0.95) * (0.07 * normScale);
    }
    // Attenuate distant high-frequency slopes to eliminate horizon shimmering
    float distFade = saturate(1.0 / (1.0 + dist * 0.016));
    slope *= (0.25 + 0.75 * distFade);
    float3 wn = normalize(float3(n.x + slope.x, max(0.35, n.y), n.z + slope.y));
    float theta = max(dot(wn, v), 0.0);
    float rf0 = 0.03;
    float fres = rf0 + (1.0 - rf0) * pow(max(1.0 - theta, 1e-5), 5.0);
    float3 refl = reflect(-v, wn);
    float3 reflCol = EvalSkyDir(normalize(float3(refl.x, max(0.015, refl.y), refl.z)), sunDir);
    float sunElev = saturate(sunDir.y * 1.8 + 0.08);
    float3 sunCol = lerp(float3(1.0, 0.72, 0.42), float3(1.0, 0.97, 0.90), sunElev);
    float3 deepCol = tintRGB * lerp(float3(0.03, 0.14, 0.22), float3(0.07, 0.26, 0.36), saturate(dot(wn, sunDir) * 0.5 + 0.5));
    float3 scatter = saturate(dot(wn, v)) * tintRGB * float3(0.04, 0.15, 0.20);
    float3 water = lerp(deepCol + scatter, reflCol * 0.94, saturate(fres * 1.08 + 0.08));
    // Crisp specular sun glitter path across wave facets
    float rDotS = saturate(dot(refl, sunDir));
    float spec = pow(max(rDotS, 1e-5), 320.0) * 3.4 + pow(max(rDotS, 1e-5), 36.0) * 0.32;
    return saturate(water + sunCol * spec);
#endif
}

float4 ForwardPS(ShapeOut i) : COLOR0
{
    ApplyClipPlanes(i.worldU.xyz);
    float2 uv = float2(i.worldU.w, i.radianceV.w);
#ifdef PARA_FL_9_3
    float mode = i.pbrA.w;
    float trans = i.pbrA.z;
    float normScale = 1.0;
#else
    float mode = i.pbrB.z;
    float trans = i.pbrB.x;
    float normScale = i.pbrB.y;
#endif
    bool isMatCap = (mode > 4.5 && mode < 5.5);
    float4 texC = (!isMatCap && shapesTexFlags.x > 0.5) ? tex2D(colorSampler, uv) : float4(1.0, 1.0, 1.0, 1.0);
    float alpha = i.color.a * texC.a;
    float3 srgbBase = i.color.rgb * texC.rgb;
    float3 emissive = i.radianceV.xyz;
    if (shapesTexFlags.w > 0.5)
        emissive *= pow(max(saturate(tex2D(emissiveSampler, uv).rgb), 1e-7), 2.2);

    float3 geoN = normalize(i.normalDepth.xyz);
    // #HOOK_COLOR
    if (i.pbrA.y > 0.001)
        clip(alpha - i.pbrA.y);

    float3 n = mode > 6.5 ? geoN : PerturbNormal(geoN, i.worldU.xyz, uv, normScale);
    // #HOOK_NORMAL
    float2 rm = i.surface.xy;
    float aoMap = 1.0;
    if (shapesTexFlags.z > 0.5)
    {
        float3 orm = tex2D(ormSampler, uv).rgb;
        aoMap = orm.r;
        rm.x = saturate(rm.x * orm.g);
        rm.y = saturate(rm.y * orm.b);
    }
    float4 coat = i.layer;
    // #HOOK_ROUGHNESS
    // #HOOK_FORWARD_FRAGMENT
    if (mode > 1.5 && mode < 2.5)
    {
        float3 col = srgbBase + pow(max(emissive, 1e-7), 1.0 / 2.2);
        return float4(ApplyFog(col, i.normalDepth.w), alpha);
    }
    if (mode > 7.5)
    {
        float3 wc = EvalWater(i.worldU.xyz, geoN, uv, srgbBase, normScale);
        return float4(ApplyFog(wc, i.normalDepth.w), alpha);
    }
    if (mode > 6.5)
    {
        float3 sc = EvalSky(i.worldU.xyz, i.color.rgb);
        return float4(sc, alpha);
    }
    if (mode > 5.5)
    {
        float d = saturate(1.0 - i.normalDepth.w * 0.055);
        return float4(ApplyFog(float3(d, d, d), i.normalDepth.w), alpha);
    }
    if (mode > 4.5)
    {
        float3 mc = EvalMatCap(n, i.worldU.xyz, srgbBase);
        return float4(ApplyFog(mc, i.normalDepth.w), alpha);
    }
    if (mode > 2.5 && mode < 3.5)
    {
        float3 nc = n * 0.5 + 0.5;
        return float4(ApplyFog(nc, i.normalDepth.w), alpha);
    }
    if (mode > 3.5)
    {
        float3 tc = EvalToon(i.worldU.xyz, n, srgbBase, i.surface.z, emissive);
        return float4(ApplyFog(tc, i.normalDepth.w), alpha);
    }

    if (mode > 0.5)
    {
        float3 baseLin = pow(max(saturate(srgbBase), 1e-7), 2.2);
        float3 outLin = PhysicalRadiance(i, n, baseLin, rm, aoMap, emissive, coat).rgb;
        // #HOOK_RADIANCE
        if (trans > 0.001)
        {
            float3 v = normalize(shapesEye.xyz - i.worldU.xyz);
            float fres = pow(max(1.0 - saturate(dot(n, v)), 1e-7), 4.0);
            alpha = saturate(lerp(alpha, 0.14 + 0.86 * fres, trans));
        }
        float3 srgb = pow(max(outLin, 1e-7), 1.0 / 2.2);
        return float4(ApplyFog(srgb, i.normalDepth.w), alpha);
    }

    float3 l = shapesSun.xyz;
    float3 h = normalize(l + normalize(shapesEye.xyz - i.worldU.xyz));
    float rough = rm.x;
    float metal = rm.y;
    float lit = i.surface.z * shapesSun.w;
    float3 diffuse = srgbBase * (0.25 + 0.16 * n.y + 0.76 * saturate(dot(n, l)) * lit + i.surface.w * 0.5 + LampSimple(i.worldU.xyz, n)) * aoMap;
    float3 spec = lerp(float3(0.22, 0.22, 0.22), srgbBase, metal);
    spec *= pow(max(saturate(dot(n, h)), 1e-7), lerp(140.0, 6.0, rough)) * lit * (1.0 - rough);
    return float4(ApplyFog(diffuse + spec, i.normalDepth.w), alpha);
}

struct ShapeMRT {
    float4 color : COLOR0;
    float4 depth : COLOR1;
    float4 info : COLOR2;
    float4 normal : COLOR3;
};

ShapeMRT DeferredPS(ShapeOut i)
{
    ApplyClipPlanes(i.worldU.xyz);
    ShapeMRT o;
    o.depth = float4(i.normalDepth.w, 0.0, 0.0, 1.0);
    if (i.color.a > 2.5)
    {
        // Opaque deferred layered material resolved by composite.fx tiled point lights.
        float id = floor(i.color.a - 2.5);
        float page = floor(id / 256.0);
        o.color = float4(i.color.rgb, (id - 256.0 * page) / 255.0);
        o.info = float4(1.0, i.surface.z, i.surface.w, (251.0 + page) / 255.0);
        float ssr = floor(i.layer.w * 31.0 + 0.5) * 8.0 + floor(i.surface.x * 7.0 + 0.5);
        o.normal = float4(normalize(i.normalDepth.xyz) * 0.5 + 0.5, 1.0 - ssr / 255.0);
        return o;
    }

    float2 uv = float2(i.worldU.w, i.radianceV.w);
#ifdef PARA_FL_9_3
    float mode = i.pbrA.w;
    float normScale = 1.0;
#else
    float mode = i.pbrB.z;
    float normScale = i.pbrB.y;
#endif
    bool isMatCap = (mode > 4.5 && mode < 5.5);
    float4 texC = (!isMatCap && shapesTexFlags.x > 0.5) ? tex2D(colorSampler, uv) : float4(1.0, 1.0, 1.0, 1.0);
    float alpha = i.color.a * texC.a;
    float3 srgbBase = i.color.rgb * texC.rgb;
    float3 emissive = i.radianceV.xyz;
    if (shapesTexFlags.w > 0.5)
        emissive *= pow(max(saturate(tex2D(emissiveSampler, uv).rgb), 1e-7), 2.2);

    float3 geoN = normalize(i.normalDepth.xyz);
    // #HOOK_COLOR
    if (i.pbrA.y > 0.001)
        clip(alpha - i.pbrA.y);
    float3 n = mode > 6.5 ? geoN : PerturbNormal(geoN, i.worldU.xyz, uv, normScale);
    // #HOOK_NORMAL
    float2 rm = i.surface.xy;
    float aoMap = 1.0;
    if (shapesTexFlags.z > 0.5)
    {
        float3 orm = tex2D(ormSampler, uv).rgb;
        aoMap = orm.r;
        rm.x = saturate(rm.x * orm.g);
        rm.y = saturate(rm.y * orm.b);
    }
    float4 coat = i.layer;
    // #HOOK_ROUGHNESS
    // #HOOK_DEFERRED_FRAGMENT

    if (i.color.a < 1.5 && mode > 1.5)
    {
        float3 srgbOut;
#ifndef PARA_FL_9_3
        if (mode > 7.5)
            srgbOut = EvalWater(i.worldU.xyz, geoN, uv, srgbBase, normScale);
        else if (mode > 6.5)
            srgbOut = EvalSky(i.worldU.xyz, i.color.rgb);
        else
#endif
        if (mode > 5.5)
        {
            float d = saturate(1.0 - i.normalDepth.w * 0.055);
            srgbOut = float3(d, d, d);
        }
        else if (mode > 4.5)
            srgbOut = EvalMatCap(n, i.worldU.xyz, srgbBase);
        else if (mode > 3.5)
            srgbOut = EvalToon(i.worldU.xyz, n, srgbBase, i.surface.z, emissive);
        else if (mode > 2.5)
            srgbOut = n * 0.5 + 0.5;
        else
            srgbOut = srgbBase;
#ifndef PARA_FL_9_3
        if (shapesGround.w > 1.5 && (mode < 6.5 || mode > 7.5))
            srgbOut = ApplyFog(srgbOut, i.normalDepth.w);
#endif
        float3 outLin = pow(max(saturate(srgbOut), 1e-7), 2.2) + (mode < 2.5 ? emissive : float3(0.0, 0.0, 0.0));
        // Sentinel slot 1023 (code=254, color.a=1.0): pre-lit in scene3d.fx, bypasses composite PointData lookup.
        o.color = float4(sqrt(saturate(outLin * 0.125)), 1.0);
        o.info = float4(1.0, 1.0, 0.0, 254.0 / 255.0);
        o.normal = float4(n * 0.5 + 0.5, 1.0);
        return o;
    }

    if (i.color.a < 1.5 && mode > 0.5)
    {
        float3 baseLin = pow(max(saturate(srgbBase), 1e-7), 2.2);
        float4 lighting = PhysicalRadiance(i, n, baseLin, rm, aoMap, emissive, coat);
        float3 outLin = lighting.rgb;
        // #HOOK_RADIANCE
#ifndef PARA_FL_9_3
        if (shapesGround.w > 1.5)
        {
            float3 srgbFogged = ApplyFog(pow(max(saturate(outLin), 1e-7), 1.0 / 2.2), i.normalDepth.w);
            outLin = pow(max(saturate(srgbFogged), 1e-7), 2.2);
        }
#endif
        o.color = float4(sqrt(saturate(outLin * 0.125)), 1.0);
        o.info = float4(1.0, i.surface.z, lighting.w, 254.0 / 255.0);
        float ssr = floor(coat.w * 31.0 + 0.5) * 8.0 + floor(rm.x * 7.0 + 0.5);
        o.normal = float4(n * 0.5 + 0.5, 1.0 - ssr / 255.0);
        return o;
    }

    float code = 128.0 + floor(rm.y * 7.0 + 0.5) * 15.0 + floor(rm.x * 14.0 + 0.5);
    float3 baseCol = i.color.a > 1.5 ? srgbBase * aoMap : srgbBase * (1.0 + LampSimple(i.worldU.xyz, n)) * aoMap;
#ifndef PARA_FL_9_3
    if (shapesGround.w > 1.5)
        baseCol = ApplyFog(baseCol, i.normalDepth.w);
#endif
    o.color = float4(baseCol, 1.0);
    o.info = float4(1.0, i.surface.z, i.surface.w, code / 255.0);
    o.normal = float4(n * 0.5 + 0.5, 1.0);
    return o;
}

struct ShadowOut {
    float4 pos : POSITION;
    float4 depthWp : TEXCOORD0; // x = depth, yzw = worldPos
};
float4 ShadowPS(ShadowOut i) : COLOR0
{
    ApplyClipPlanes(i.depthWp.yzw);
    return float4(i.depthWp.x, 0.0, 0.0, 1.0);
}
ShadowOut ShadowVS(float3 p : POSITION,
    float4 x : TEXCOORD1, float4 y : TEXCOORD2, float4 z : TEXCOORD3)
{
    ShadowOut o;
    float3 instOrigin = float3(x.w, y.w, z.w);
    float3 localWorld = float3(dot(x.xyz, p), dot(y.xyz, p), dot(z.xyz, p));
    float4 wp = float4(instOrigin + localWorld, 1.0);
    float4 rp = float4((instOrigin - shapesRenderShift.xyz) + localWorld, 1.0);
    o.pos = mul(rp, shapesRenderVP);
    o.depthWp = float4(o.pos.z, wp.xyz);
    return o;
}

struct ShadowCutoutOut {
    float4 pos : POSITION;
    float4 depthUvAlpha : TEXCOORD0; // x = depth, yz = uv, w = alphaTest
    float4 wpAlpha : TEXCOORD1;      // xyz = worldPos, w = alphaMul
};
ShadowCutoutOut ShadowCutoutVS(float3 p : POSITION, float2 uv : TEXCOORD0,
    float4 x : TEXCOORD1, float4 y : TEXCOORD2, float4 z : TEXCOORD3,
    float4 tint : TEXCOORD4, float4 uvTransform : TEXCOORD5, float4 extra : TANGENT)
{
    ShadowCutoutOut o;
    float3 instOrigin = float3(x.w, y.w, z.w);
    float3 localWorld = float3(dot(x.xyz, p), dot(y.xyz, p), dot(z.xyz, p));
    float4 wp = float4(instOrigin + localWorld, 1.0);
    float4 rp = float4((instOrigin - shapesRenderShift.xyz) + localWorld, 1.0);
    o.pos = mul(rp, shapesRenderVP);
    float2 tuv = uv * uvTransform.xy + uvTransform.zw;
    o.depthUvAlpha = float4(o.pos.z, tuv.x, tuv.y, extra.y);
    o.wpAlpha = float4(wp.xyz, tint.a);
    return o;
}
float4 ShadowCutoutPS(ShadowCutoutOut i) : COLOR0
{
    ApplyClipPlanes(i.wpAlpha.xyz);
    float alpha = i.wpAlpha.w;
    if (shapesTexFlags.x > 0.5)
        alpha *= tex2D(colorSampler, i.depthUvAlpha.yz).a;
    clip(alpha - i.depthUvAlpha.w);
    return float4(i.depthUvAlpha.x, 0.0, 0.0, 1.0);
}

struct LineOut {
    float4 pos : POSITION;
    float4 color : TEXCOORD0;
    float4 worldDepth : TEXCOORD1; // xyz = worldPos, w = view depth
    float4 dashInfo : TEXCOORD2;   // x = lineDist, y = dashSize, z = gapSize, w = 0
};
LineOut LineVS(float3 p : POSITION, float2 uv : TEXCOORD0, float4 vColor : BINORMAL,
    float4 x : TEXCOORD1, float4 y : TEXCOORD2, float4 z : TEXCOORD3,
    float4 tint : TEXCOORD4, float4 finish : BLENDINDICES, float4 uvTransform : TEXCOORD5)
{
    LineOut o;
    float3 instOrigin = float3(x.w, y.w, z.w);
    float3 localWorld = float3(dot(x.xyz, p), dot(y.xyz, p), dot(z.xyz, p));
    float4 wp = float4(instOrigin + localWorld, 1.0);
    float4 rp = float4((instOrigin - shapesRenderShift.xyz) + localWorld, 1.0);
    o.pos = mul(rp, shapesRenderVP);
    float3 emissive = finish.w > 0.5 ? pow(max(finish.xyz, 1e-7), 1.0 / 2.2) : float3(0.0, 0.0, 0.0);
    o.color = float4(tint.rgb * vColor.rgb + emissive, tint.a * vColor.a);
    o.worldDepth = float4(wp.xyz, mul(rp, shapesRenderView).z);
    float dashScale = uvTransform.z > 0.0001 ? uvTransform.z : 1.0;
    float isDashed = uvTransform.w > 0.5 ? 1.0 : 0.0;
    o.dashInfo = float4(uv.x * dashScale, uvTransform.x * isDashed, uvTransform.y * isDashed, 0.0);
    return o;
}
float4 LinePS(LineOut i) : COLOR0
{
    ApplyClipPlanes(i.worldDepth.xyz);
    float total = i.dashInfo.y + i.dashInfo.z;
    if (total > 0.0001)
    {
        float m = i.dashInfo.x - total * floor(i.dashInfo.x / total);
        clip(i.dashInfo.y - m);
    }
    return float4(ApplyFog(i.color.rgb, i.worldDepth.w), i.color.a);
}

technique Shapes
{
    pass forward {
        VertexShader = compile vs_3_0 ShapeVS();
        PixelShader = compile ps_3_0 ForwardPS();
    }
    pass deferred {
        VertexShader = compile vs_3_0 ShapeVS();
        PixelShader = compile ps_3_0 DeferredPS();
    }
    pass shadow {
        VertexShader = compile vs_3_0 ShadowVS();
        PixelShader = compile ps_3_0 ShadowPS();
    }
    pass shadow_cutout {
        VertexShader = compile vs_3_0 ShadowCutoutVS();
        PixelShader = compile ps_3_0 ShadowCutoutPS();
    }
    pass line_pass {
        VertexShader = compile vs_3_0 LineVS();
        PixelShader = compile ps_3_0 LinePS();
    }
}
