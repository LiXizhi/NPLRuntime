float2 texel;
float4 sampleBounds;
texture maskTexture : TEXTURE;
sampler maskSampler : register(s0) = sampler_state {
    Texture = <maskTexture>;
    MinFilter = Point;
    MagFilter = Point;
    MipFilter = None;
};

struct Vertex {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
};

Vertex screenVertex(float4 pos : POSITION, float2 uv : TEXCOORD0)
{
    Vertex output;
    output.pos = float4(pos.xyz, 1);
    output.uv = uv;
    return output;
}

float4 clearMask(Vertex input) : COLOR { return float4(0,0,0,0); }

// Empty pixels are black. Encode depth as distance from the far plane so
// a max reduction can select the nearest covered neighbour.
float neighbourDepth(float2 uv)
{
    float3 encoded = tex2D(maskSampler, clamp(uv, sampleBounds.xy, sampleBounds.zw)).rgb;
    return dot(encoded, float3(1, 1.0/256.0, 1.0/65536.0));
}

void outline(Vertex input, out float4 color : COLOR0, out float depth : DEPTH)
{
    float2 uv = input.uv;
    clip(0.5 - tex2D(maskSampler, uv).a);
    float2 dx = float2(texel.x, 0);
    float2 dy = float2(0, texel.y);
    float axial = max(max(neighbourDepth(uv + dx), neighbourDepth(uv - dx)),
                      max(neighbourDepth(uv + dy), neighbourDepth(uv - dy)));
    float diagonal = max(max(neighbourDepth(uv + dx + dy), neighbourDepth(uv + dx - dy)),
                         max(neighbourDepth(uv - dx + dy), neighbourDepth(uv - dx - dy)));
    float outer = max(max(neighbourDepth(uv + 2*dx), neighbourDepth(uv - 2*dx)),
                      max(neighbourDepth(uv + 2*dy), neighbourDepth(uv - 2*dy)));
    float nearest = max(axial, max(diagonal, outer));
    clip(nearest - 0.5/16711680.0);
    depth = 1 - nearest;
    color = float4(1, 1, 0, 1);
}

technique Selection {
    pass Clear {
        CullMode = None; ZEnable = false; ZWriteEnable = false; AlphaBlendEnable = false;
        VertexShader = compile vs_3_0 screenVertex();
        PixelShader = compile ps_3_0 clearMask();
    }
    pass Outline {
        CullMode = None; ZEnable = true; ZFunc = LessEqual; ZWriteEnable = false;
        AlphaBlendEnable = true; SrcBlend = SrcAlpha; DestBlend = InvSrcAlpha;
        VertexShader = compile vs_3_0 screenVertex();
        PixelShader = compile ps_3_0 outline();
    }
}
