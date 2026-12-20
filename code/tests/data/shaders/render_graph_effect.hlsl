// Public RenderGraph generic-program test shader. The C++ test provides the
// SPIR-V binaries compiled from these entry points; HLSL is also kept in the
// ProgramDesc for DX11/DX12/Null.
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

Texture2D sceneColor : register(t0);
SamplerState sceneSampler : register(s0);
cbuffer Parameters : register(b0) {
    float4 tint;
};

float4 ps_main(VSOutput input) : SV_TARGET {
    return sceneColor.Sample(sceneSampler, input.uv) * tint;
}
