// Public compute contract test: writes a deterministic pattern to a
// structured buffer through the RenderGraph Phase 4 compute path.
RWStructuredBuffer<uint> values : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DISPATCHTHREADID) {
    values[id.x] = id.x * 2u + 1u;
}
