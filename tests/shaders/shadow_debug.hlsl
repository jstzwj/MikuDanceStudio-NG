Texture2D<float> ShadowMap : register(t0);
SamplerState ShadowSampler : register(s0);

cbuffer Parameters : register(b0)
{
    float4 tint;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

float4 ps_main(VSOutput input) : SV_TARGET
{
    const float value = ShadowMap.Sample(ShadowSampler, input.uv);
    return float4(value.xxx, 1.0) * tint;
}
