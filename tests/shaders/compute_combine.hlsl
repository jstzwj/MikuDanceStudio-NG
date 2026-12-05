// Multi-resource compute contract: two storage buffers plus a constant buffer.
RWStructuredBuffer<uint> inputValues : register(u0);
RWStructuredBuffer<uint> outputValues : register(u1);
cbuffer Params : register(b0) {
    uint addend;
    uint count;
};

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DISPATCHTHREADID) {
    if (id.x < count)
        outputValues[id.x] = inputValues[id.x] + addend;
}
