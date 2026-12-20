// Compute storage texture output: write RGBA into a UAV and a structured value
// alongside it.
RWTexture2D<float4> outputTexture : register(u0);
RWStructuredBuffer<uint> values : register(u1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DISPATCHTHREADID) {
    const float t = id.x / 63.0;
    outputTexture[uint2(id.x, 0)] = float4(t, 0.5, 0.25, 1.0);
    values[id.x] = id.x * 3 + 1;
}
