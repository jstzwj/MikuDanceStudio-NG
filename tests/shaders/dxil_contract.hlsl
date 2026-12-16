// DXIL compute contract fixture: a minimal cs_6_0 program whose registers follow
// the RHI slot rule. ctest compiles it with dxc at build time; the contract test
// then exercises the DXIL-only path (no D3DReflect), where the read-only hint
// decides between the SRV and UAV namespace.
//   slot 0 -> t0 read-only storage buffer
//   slot 1 -> u1 writable storage buffer
//   slot 2 -> b2 constant buffer
cbuffer Params : register(b2) {
    uint addend;
    uint count;
    uint2 reserved;
};
StructuredBuffer<uint> inputValues : register(t0);
RWStructuredBuffer<uint> outputValues : register(u1);
[numthreads(4, 1, 1)]
void DxilCS(uint3 id : SV_DispatchThreadID) {
    if (id.x < count)
        outputValues[id.x] = inputValues[id.x] + addend;
}
