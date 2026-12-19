// Compute texture-sampling contract: sample a 64x1 RGBA8 ramp and write the
// red channel into a structured buffer.
Texture2D<float4> source : register(t0);
SamplerState sourceSampler : register(s0);
RWStructuredBuffer<uint> values : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DISPATCHTHREADID) {
    float4 color = source.SampleLevel(sourceSampler, float2((id.x + 0.5) / 64.0, 0.5), 0);
    values[id.x] = (uint)round(color.r * 255.0);
}
