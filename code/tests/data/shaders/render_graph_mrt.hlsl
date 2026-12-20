// MRT variant used by the public RenderGraph shader-program test.
struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D sceneColor : register(t0);
SamplerState sceneSampler : register(s0);
cbuffer Parameters : register(b0) {
    float4 tint;
};

struct PSOutput {
    float4 target0 : SV_TARGET0;
    float4 target1 : SV_TARGET1;
};

PSOutput ps_main(VSOutput input) {
    PSOutput output;
    output.target0 = sceneColor.Sample(sceneSampler, input.uv) * tint;
    output.target1 = float4(1.0, 0.0, 0.0, 1.0);
    return output;
}
