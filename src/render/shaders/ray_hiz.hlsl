// Conservative current-view depth prepass. A tile only gets a depth when all
// four corners, expanded by one physical pixel, lie inside a solid triangle.
#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#else
#define BIND(n)
#endif
BIND(0) StructuredBuffer<float4> geometry : register(t0);
BIND(1) RWStructuredBuffer<uint> hidden : register(u0);
BIND(2) cbuffer DispatchParams : register(b0) {
    uint triangles, boxes, dispatchWidth, unused0;
    uint unused1, dispatchHeight, unused2, unused3;
};

// Six levels from 32x32 to 1x1. All reductions use the farthest covered
// depth, so one uncovered texel keeps the parent visible.
groupshared float depth[1365];

bool Inside(float2 p, float2 q, float2 opposite, float2 center, float2 halfSize) {
    float2 normal = float2(p.y - q.y, q.x - p.x);
    if (dot(normal, opposite - p) < 0)
        normal = -normal;
    return dot(normal, center - p) > dot(abs(normal), halfSize) + 1e-6;
}

[numthreads(128, 1, 1)]
void HiZCS(uint lane : SV_GroupIndex) {
    float2 halfSize = 1.0 / 32 + geometry[0].xy;
    for (uint tile = lane; tile < 1024; tile += 128) {
        float2 center = (float2(tile % 32, tile / 32) + 0.5) / 16 - 1;
        float farthest = 1;
        for (uint j = 0; j < triangles; ++j) {
            float3 a = geometry[1 + 3*j].xyz;
            float3 b = geometry[2 + 3*j].xyz;
            float3 c = geometry[3 + 3*j].xyz;
            if (Inside(a.xy,b.xy,c.xy,center,halfSize) &&
                Inside(b.xy,c.xy,a.xy,center,halfSize) &&
                Inside(c.xy,a.xy,b.xy,center,halfSize))
                farthest = min(farthest, max(a.z, max(b.z, c.z)));
        }
        depth[tile] = farthest;
    }
    GroupMemoryBarrierWithGroupSync();
    uint offset = 0;
    [unroll]
    for (uint side = 32; side > 1; side /= 2) {
        uint next = offset + side * side;
        for (uint i = lane; i < side * side / 4; i += 128) {
            uint child = offset + 2 * ((i / (side / 2)) * side + i % (side / 2));
            depth[next + i] = max(max(depth[child], depth[child + 1]),
                                  max(depth[child + side], depth[child + side + 1]));
        }
        GroupMemoryBarrierWithGroupSync();
        offset = next;
    }
    for (uint id = lane; id < boxes; id += 128) {
        uint row = 1 + 3 * triangles + 2 * id;
        float4 bounds = geometry[row];
        float nearest = geometry[row + 1].x;
        uint4 cells = min(uint4(saturate(bounds * 0.5 + 0.5) * 32), 31u);
        uint base = 0, stride = 32;
        while (cells.z - cells.x > 1 || cells.w - cells.y > 1) {
            base += stride * stride;
            stride /= 2;
            cells >>= 1;
        }
        uint y0 = base + cells.y * stride, y1 = base + cells.w * stride;
        float z = max(max(depth[y0 + cells.x], depth[y0 + cells.z]),
                      max(depth[y1 + cells.x], depth[y1 + cells.z]));
        hidden[id] = z + 1e-4 < nearest ? 1 : 0;
    }
}
