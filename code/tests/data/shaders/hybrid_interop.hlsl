// RenderGraph hybrid graphics <-> compute interoperability test shaders.
// Shared by DX11/DX12 (HLSL) and Vulkan (DXC SPIR-V).
#ifdef __spirv__
#define VK_BIND(slot) [[vk::binding(slot, 0)]]
#else
#define VK_BIND(slot)
#endif

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    output.position = float4(input.position, 1.0);
    output.uv = input.uv;
    return output;
}

float4 ps_gbuffer(VSOutput input) : SV_TARGET0 {
    // Deliberately write HDR R = 2.0 > 1.0 to prove Rgba16Float precision
    // survives graphics -> compute -> graphics without LDR clamping.
    return float4(2.0, 0.4, 0.2, 1.0);
}

Texture2D hybridTex : register(t0);
Texture2D gbufferTex : register(t1);
SamplerState samp0 : register(s0);

float4 ps_compose(VSOutput input) : SV_TARGET0 {
    float4 hybrid = hybridTex.Sample(samp0, input.uv);
    float4 gb = gbufferTex.Sample(samp0, input.uv);
    float hdrBonus = gb.r > 1.5 ? 0.25 : 0.0;
    return float4(saturate(hybrid.r), saturate(hybrid.g), saturate(hybrid.b + hdrBonus), 1.0);
}

VK_BIND(0) Texture2D<float4> csSrc : register(t0);
VK_BIND(1) RWTexture2D<float4> csDst : register(u1);

[numthreads(8, 8, 1)]
void cs_stage_a(uint3 id : SV_DISPATCHTHREADID) {
    uint width, height;
    csDst.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
        return;
    float4 v = csSrc.Load(int3(id.xy, 0));
    // Output HDR R = 1.5 > 1.0 into stageA (Rgba16Float).
    csDst[id.xy] = float4(v.r * 0.75, v.g * 0.5, v.b + 0.1, 1.0);
}

[numthreads(8, 8, 1)]
void cs_stage_b(uint3 id : SV_DISPATCHTHREADID) {
    uint width, height;
    csDst.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
        return;
    float4 v = csSrc.Load(int3(id.xy, 0));
    // Transform HDR (1.5, 0.2, 0.3) -> (0.75, 0.40, 0.60) in stageB (Rgba16Float).
    csDst[id.xy] = float4(v.r * 0.5, v.g * 2.0, v.b * 2.0, 1.0);
}
