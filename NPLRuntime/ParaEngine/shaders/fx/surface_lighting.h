// Linear-light GGX highlight with a finite source width for small shapes.
// A second dielectric lobe represents the clear top layer. The broad
// grazing response remains independently adjustable for fabric/feathers.
float ShapeLobe(float nh, float roughness)
{
    float a = max(0.035, roughness * roughness);
    float a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / max(0.00001, 3.141593 * d * d);
}
float3 ShapeLight(float3 n, float3 v, float3 l, float3 base, float2 rm, float3 coat)
{
    float3 h = (l + v) * rsqrt(max(1e-6,dot(l + v,l + v)));
    float nl = dot(n,l);
    float nv = max(0.06,saturate(dot(n,v)));
    float nh = saturate(dot(n,h));
    float vh = saturate(dot(v,h));
    float k = (rm.x+1.0)*(rm.x+1.0)*0.125;
    float visibility = 0.25*saturate(nl)/(lerp(saturate(nl),1.0,k)*lerp(nv,1.0,k));
    float3 f0 = lerp(float3(0.04,0.04,0.04),base,rm.y);
    float grazing = 1.0-vh;
    float g2 = grazing*grazing;
    float f = g2*g2*grazing;
    float3 spec = lerp(f0,float3(1,1,1),f)*ShapeLobe(nh,rm.x);
    spec += coat.x * (0.04+0.96*f) * ShapeLobe(nh,coat.y);
    float wrap = 0.05 + coat.z*0.48;
    float diffuse = saturate((nl+wrap)/(1.0+wrap));
    return base * (1.0-rm.y) * diffuse + min(5.0,spec*visibility);
}
float3 LayeredSurface(float3 n, float3 v, float3 base, float4 surface, float3 layer,
                      float3 groundColor, float3 skyColor, float4 sunLight, out float3 sun)
{
    float nv = saturate(dot(n,v));
    float3 reflection = reflect(-v,n);
    float rough = surface.x;
    float metal = surface.y;
    float sky = surface.z;
    float3 fill = lerp(groundColor,skyColor,n.y*.5+.5);
    float3 ambient = base * (1.0-metal) * (fill * sky + surface.w * float3(1,.65,.36));
    float3 env = lerp(groundColor,skyColor,smoothstep(-.28,.26,reflection.y));
    float3 f0 = lerp(float3(.04,.04,.04),base,metal);
    float edge = (1.0-nv)*(1.0-nv);
    float rim = edge*edge;
    float3 fresnel = f0 + (1.0-f0) * rim;
    ambient += env * (fresnel*(1.0-.85*rough)+layer.x*(.04+.48*rim)*(1.0-layer.y)) * sky;
    ambient += sqrt(base) * (layer.z * edge) * fill * sky;
    sun = ShapeLight(n,v,sunLight.xyz,base,surface.xy,layer.xyz);
    sun *= float3(1.12,1.01,.92) * (sunLight.w*sky);
    return ambient;
}
