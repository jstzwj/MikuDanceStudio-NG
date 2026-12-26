// MikuDanceStudio-NG Hybrid Real-Time SurfelGI + GI SVGF Shaders
// (HLSL SM5.0/SM6.0/SM6.5 / SPIR-V 1.3)
// Five compute entry points with disjoint slots strictly within D3D11/D3D12/Vulkan
// limits (b0, u<=7, t<=15):
//   1. MDS_SURFEL_ALLOCATE      -> RayHybridSurfelAllocateCS
//   2. MDS_SURFEL_TRACE         -> RayHybridSurfelTraceCS (+ optional MDS_RAY_QUERY=1)
//   3. MDS_SURFEL_SAMPLE        -> RayHybridSurfelSampleCS
//   4. MDS_GI_SVGF_TEMPORAL     -> RayHybridGiSvgfTemporalCS
//   5. MDS_GI_SVGF_ATROUS       -> RayHybridGiSvgfAtrousCS

#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(fmt) [[vk::image_format(fmt)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(fmt)
#endif

static const float SURFEL_PI = 3.14159265359f;
static const float SURFEL_INV_PI = 0.31830988618f;
static const float SURFEL_TWO_PI = 6.28318530718f;
static const uint SURFEL_HASH_CELLS = 8192u;
static const uint SURFEL_SLOTS_PER_CELL = 4u;
static const uint SURFEL_TOTAL_SLOTS = 32768u;
static const uint SURFEL_MAX_AGE = 16u;

// The first two planes contain last-visible stamps and allocation votes.
// Only the owning trace lane writes statistics. Other lanes read the stamp
// plane and the previous radiance pool, never an in-flight history.
uint StatisticsIndex(uint slot) {
    return 2u * SURFEL_TOTAL_SLOTS + 4u * slot;
}

// Last completed ray batch, independent of the temporally filtered pool.
static const uint SURFEL_RAW = 6u * SURFEL_TOTAL_SLOTS;
uint RawIrradianceIndex(uint slot) {
    return SURFEL_RAW + 2u * slot;
}

// A slot's birth stamp remains unchanged across refreshes and time slices.
static const uint SURFEL_BIRTH = SURFEL_RAW + 2u * SURFEL_TOTAL_SLOTS;
static const uint SURFEL_REQUESTS = SURFEL_BIRTH + SURFEL_TOTAL_SLOTS;
static const uint SURFEL_GROUPS = SURFEL_REQUESTS + SURFEL_TOTAL_SLOTS;
static const uint SURFEL_GROUP_COUNT = SURFEL_TOTAL_SLOTS / 64u;
static const uint SURFEL_TOTAL_RAYS = SURFEL_GROUPS + SURFEL_GROUP_COUNT;

uint GuideIndex(uint slot) {
    return SURFEL_TOTAL_RAYS + 1u + 18u * slot;
}

struct SurfelData {
    float4 posRadius;    // xyz = world position, w = surfel radius (0 = inactive)
    float4 normalWeight; // xyz = unit world normal, w = accumulated EMA sample weight
    float4 radianceAge;  // rgb = diffuse irradiance (E / PI), w = last updated frame stamp
};

struct SurfelMaterialGpu {
    float4 albedoOpacity; // linear albedo, opacity (roughness for glass)
    float4 emissionFlags; // linear emission, atlas/cutout flags
    float4 atlasRect;
    float4 glass;         // Glass: absorption, IOR. Opaque: metal, smoothness, IOR, zero.
};

struct HybridGiHistory {
    uint rgbRG;
    uint rgbBCov;
    float mean;
    float secondMoment;
    float historyLen;
    float linearDepth;
    uint packedWorldNormal;
    uint reserved;
};

float3 DecodeGbufferNormal(float3 enc) {
    float nz = floor(enc.z * 255.0f);
    enc.xy += float2(floor(nz / 16.0f), fmod(nz, 16.0f)) / 16.0f / 255.0f;
    float2 fenc = enc.xy * 4.0f - 2.0f;
    float f = dot(fenc, fenc);
    float g = sqrt(max(1.0f - f / 4.0f, 0.0f));
    float3 normal;
    normal.xy = fenc * g;
    normal.z = f / 2.0f - 1.0f;
    return normalize(normal);
}

float2 OctWrap(float2 v) {
    return (1.0f - abs(v.yx)) * float2(v.x >= 0.0f ? 1.0f : -1.0f, v.y >= 0.0f ? 1.0f : -1.0f);
}

float2 EncodeOctahedral(float3 n) {
    float l1 = abs(n.x) + abs(n.y) + abs(n.z);
    float2 p = n.xy / max(l1, 1e-6f);
    return (n.z >= 0.0f) ? p : OctWrap(p);
}

float3 DecodeOctahedral(float2 e) {
    float3 n = float3(e.x, e.y, 1.0f - abs(e.x) - abs(e.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0f ? -t : t, n.y >= 0.0f ? -t : t);
    return normalize(n);
}

uint PackHalf2(float2 v) {
    return f32tof16(v.x) | (f32tof16(v.y) << 16u);
}

float2 UnpackHalf2(uint bits) {
    return float2(f16tof32(bits & 0xffffu), f16tof32(bits >> 16u));
}

float Luminance(float3 rgb) {
    return dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 TransformPointRowMajor(float3 p, float4 r0, float4 r1, float4 r2, float4 r3) {
    return p.x * r0.xyz + p.y * r1.xyz + p.z * r2.xyz + r3.xyz;
}

float4 TransformPointRowMajor4(float3 p, float4 r0, float4 r1, float4 r2, float4 r3) {
    return p.x * r0 + p.y * r1 + p.z * r2 + r3;
}

float3 TransformDirRowMajor(float3 d, float4 r0, float4 r1, float4 r2) {
    return d.x * r0.xyz + d.y * r1.xyz + d.z * r2.xyz;
}

float3 ReconstructViewPos(int2 pixel, uint2 size, float linearDepth, float2 tanHalfFov) {
    float2 uv = (float2(pixel) + 0.5f) / float2(size);
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    return float3(ndc.x * tanHalfFov.x, ndc.y * tanHalfFov.y, 1.0f) * linearDepth;
}

uint PcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float NextFloat01(inout uint state) {
    state = PcgHash(state);
    return float(state >> 8u) * (1.0f / 16777216.0f);
}

void BuildOrthonormalBasis(float3 n, out float3 t, out float3 b) {
    float3 up = (abs(n.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 SampleCosineHemisphere(float3 normal, float u1, float u2) {
    float r = sqrt(saturate(u1));
    float phi = SURFEL_TWO_PI * u2;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(1.0f - u1, 0.0f));
    float3 t, b;
    BuildOrthonormalBasis(normal, t, b);
    return normalize(t * x + b * y + normal * z);
}

uint ComputeSurfelCascade(float dist, float cascadeStart) {
    float ratio = dist / cascadeStart;
    if (ratio <= 1.0f)
        return 0u;
    return min(uint(floor(log2(ratio))), 4u);
}

// Curvature and glass contact need finer support than distance alone.
// Both levels share the existing hash and slot budget with the base grids.
static const uint DETAIL_LEVEL = 5u;
static const uint LENS_LEVEL = 6u;

float CascadeCellSize(float baseCellSize, uint cascade) {
    if (cascade == LENS_LEVEL)
        return 0.3f * baseCellSize;
    return baseCellSize * (cascade == DETAIL_LEVEL ? 0.5f : exp2(float(cascade)));
}

// The allocator owns exactly one level. Blend *estimates* within one
// fine cell either side of a split so different point densities don't
// control the brightness. Outside that band there is no extra lookup.
float AdjacentCascade(float distanceToCamera, float start, float baseCellSize, uint level,
                      out uint other) {
    if (level >= DETAIL_LEVEL) {
        other = 0u;
        return 0.0f;
    }
    float nearSplit = start * exp2(float(level));
    float cell = CascadeCellSize(baseCellSize, level);
    other = level;
    if (level > 0u && distanceToCamera < nearSplit + 0.5f * cell) {
        other = level - 1u;
        return 1.0f - smoothstep(nearSplit - 0.5f * cell, nearSplit + 0.5f * cell, distanceToCamera);
    }
    float farSplit = 2.0f * nearSplit;
    if (level < 4u && distanceToCamera > farSplit - cell) {
        other = level + 1u;
        return smoothstep(farSplit - cell, farSplit + cell, distanceToCamera);
    }
    return 0.0f;
}

float BlendWeight(float support, float adjacentSupport, float blend) {
    float w = adjacentSupport * blend;
    return w / max((1.0f - blend) * support + w, 1e-8f);
}

uint HashSurfelCell(int3 coord, uint cascade) {
    uint h = (uint(coord.x) * 73856093u) ^ (uint(coord.y) * 19349663u) ^
             (uint(coord.z) * 83492791u) ^ (cascade * 2654435761u);
    return PcgHash(h) & (SURFEL_HASH_CELLS - 1u);
}

// Adjacent grids have disjoint radius bands (even the 0.30 and 0.50
// detail grids). A hash collision must match both the grid and its cell.
bool OwnsSurfel(SurfelData s, int3 cell, float cellSize) {
    return s.posRadius.w >= 0.60f * cellSize && s.posRadius.w <= 0.95f * cellSize &&
           all(int3(floor(s.posRadius.xyz / cellSize)) == cell);
}

uint StoredCascade(float radius, float baseCellSize) {
    float scale = radius / baseCellSize;
    if (scale < 0.295f)
        return LENS_LEVEL;
    if (scale < 0.55f)
        return DETAIL_LEVEL;
    return min(4u, uint(ceil(log2(max(scale, 1.0f)))));
}

static const float CACHE_PLANE_RADIUS = 0.15f;

// Share along a common tangent plane. Filling a coverage gap has no center
// sample to anchor it, so require tighter agreement than cache denoising.
float CacheNeighborWeight(float3 pos, float3 normal, SurfelData neighbor, float cellSize,
                          bool repair) {
    float3 delta = (pos - neighbor.posRadius.xyz) / cellSize;
    float3 otherNormal = neighbor.normalWeight.xyz;
    // On a smooth arc, the two tangent offsets cancel at the midpoint.
    // Bound either offset separately so nearby sheets remain isolated.
    float a = dot(normal, delta);
    float b = dot(otherNormal, delta);
    float plane = 0.5f * max(abs(a + b), max(abs(a), abs(b)));
    float alignment = dot(normal, otherNormal);
    float normalW = repair ? smoothstep(0.97f, 0.999f, alignment)
                           : smoothstep(0.90f, 0.99f, alignment);
    float planeW = repair ? 1.0f - smoothstep(0.005f, 0.03f, plane)
                          : 1.0f - smoothstep(0.03f, CACHE_PLANE_RADIUS, plane);
    float spatialW = saturate(1.0f - dot(delta, delta) * 0.25f);
    return normalW * planeW * spatialW * spatialW;
}

// Keep warm world anchors for return visits but reduce their authority
// ahead of retirement. All visible layers have identical full weight.
float Residency(uint missed) {
    return 1.0f - smoothstep(2.0f, 12.0f, float(missed));
}

float SurfelWeight(float3 queryPos, float3 queryNormal, SurfelData s) {
    float radius = s.posRadius.w;
    if (radius <= 0.0f)
        return 0.0f;
    float nDot = dot(queryNormal, s.normalWeight.xyz);
    if (nDot <= 0.15f)
        return 0.0f;
    float3 diff = queryPos - s.posRadius.xyz;
    float distSq = dot(diff, diff);
    float maxDist = radius;
    if (distSq >= maxDist * maxDist)
        return 0.0f;
    // Reject surfels on opposite/offset planes to prevent light leaking through walls.
    float planeDist = abs(dot(diff, s.normalWeight.xyz));
    float midpoint = abs(dot(diff, 0.5f * (s.normalWeight.xyz + queryNormal)));
    planeDist = lerp(planeDist, midpoint, smoothstep(0.90f, 0.99f, nDot));
    float pu = saturate(1.0f - planeDist / max(radius * 0.50f, 1e-3f));
    float planeW = pu * pu * (3.0f - 2.0f * pu);
    if (planeW <= 1e-4f)
        return 0.0f;
    // C1 smooth cubic window reaching exact zero at maxDist (< 1 cell size),
    // eliminating cell-boundary discontinuities with 3x3x3 neighbor lookup.
    // Squared distance gives nearby surfels comparable influence without
    // extending support past the owning cell's 3x3x3 neighborhood.
    float u = saturate(1.0f - distSq / (maxDist * maxDist));
    float spatialW = u * u * (3.0f - 2.0f * u);
    float normalW = pow(saturate(nDot), 3.0f);
    return spatialW * normalW * planeW;
}

// A grazing pixel spans more of the surface. Keep the allocation
// decision and the support for new observations in the same range.
float GrazingFootprint(float cosine) {
    return 1.0f - smoothstep(0.25f, 0.55f, abs(cosine));
}

#if defined(MDS_SURFEL_ALLOCATE) || defined(MDS_SURFEL_SAMPLE)
BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);

// The GI-only pass binds the resolved GI texture instead of the glass mask.
BIND(7) Texture2D<float4> gGlassOrResolvedGi : register(t7);

// Look a fraction of a cell above the receiver. The mask carries the
// depth of the glass itself, while the opaque G-buffer sees through it.
// A depth gate keeps distant walls on their ordinary allocation grid.
bool NearGlass(uint2 size, float3 pos, float3 normal, float2 tanHalfFov,
               float cellSize) {
    float3 probe = pos + normal * (0.6f * cellSize);
    if (probe.z <= 0.0f)
        return false;
    float2 uv = 0.5f + float2(0.5f, -0.5f) * probe.xy / (probe.z * tanHalfFov);
    int2 p = int2(floor(uv * float2(size)));
    if (any(p < 0) || any(p >= int2(size)))
        return false;
    float4 mask = gGlassOrResolvedGi.Load(int3(p, 0));
    return mask.a > 0.5f && abs(mask.x - probe.z) < 1.5f * cellSize;
}

// A planar receiver can still have high-frequency lighting where another
// surface closes over it. Probe along the projected normal in world units.
// The same decision must be made when voting, resolving and gathering.
float ContactSupport(int2 pixel, uint2 size, float3 pos, float3 normal,
                     float2 tanHalfFov, float cellSize) {
    float2 axis = normal.xy - normal.z * pos.xy / pos.z;
    float2 offset = axis * float2(0.5f, -0.5f) * float2(size) / tanHalfFov;
    int2 q = pixel + int2(round(offset * (0.32f * cellSize / pos.z)));
    if (any(q < 0) || any(q >= int2(size)) || all(q == pixel))
        return 0.0f;
    float depth = gGBuffer4.Load(int3(q, 0)).x;
    if (depth <= 0.0f)
        return 0.0f;
    float3 n = DecodeGbufferNormal(gGBuffer2.Load(int3(q, 0)).xyz);
    float3 dp = (ReconstructViewPos(q, size, depth, tanHalfFov) - pos) / cellSize;
    float facing = smoothstep(0.1f, 0.55f, -dot(normal, n));
    return facing * smoothstep(0.0f, 0.2f, dot(normal, dp)) *
           (1.0f - smoothstep(1.3f, 2.0f, length(dp)));
}

// Distance alone can put most of a curved object into a four-slot cell.
// Estimate normal variation over one cell using full-resolution
// G-buffer samples. Shift the distance by at most one
// level, preserving the existing cascade cross-fade and flat-surface density.
uint SurfaceCascade(int2 pixel, uint2 size, float3 viewPos, float3 viewN, float2 tanHalfFov,
                    float cellSize, float cascadeStart, bool glass, out float contact,
                    out uint other, out float blend) {
    other = 0u;
    blend = 0.0f;
    contact = ContactSupport(pixel, size, viewPos, viewN, tanHalfFov, cellSize);
    float dist = length(viewPos);

    if (glass && dist < 4.0f * cascadeStart &&
        NearGlass(size, viewPos, viewN, tanHalfFov, cellSize))
        return LENS_LEVEL;

    // A close-up can exhaust the four slots of a base cell even on a plane.
    // Cross the 56 px threshold over a band, just like the distance splits.
    float projected = cellSize * float(size.y) / (2.0f * viewPos.z * tanHalfFov.y);
    if (projected >= 62.0f)
        return DETAIL_LEVEL;

    // Near the camera the depth and normal changes across a pixel can
    // be as small as the G-buffer quantization step. Use a two-pixel
    // baseline there so isolated pixels do not switch allocation grids.
    int stride = dist < 2.0f * cascadeStart ? 2 : 1;
    float curvatureSq = 0.0f;
    [unroll]
    for (int axis = 0; axis < 2; ++axis) {
        int2 q = pixel ^ (axis == 0 ? int2(stride, 0) : int2(0, stride));
        if (any(q >= int2(size)))
            continue;
        float depth = gGBuffer4.Load(int3(q, 0)).x;
        if (depth <= 0.0f)
            continue;
        float3 n = DecodeGbufferNormal(gGBuffer2.Load(int3(q, 0)).xyz);
        if (dot(viewN, n) < 0.8f)
            continue;
        float3 dp = ReconstructViewPos(q, size, depth, tanHalfFov) - viewPos;
        float3 dn = n - viewN;
        curvatureSq = max(curvatureSq, dot(dn, dn) / max(dot(dp, dp), 1e-8f));
    }
    // Refine a base cell if the normal changes by over 0.6 across it.
    if (dist < 2.0f * cascadeStart && curvatureSq * cellSize * cellSize > 0.36f)
        return DETAIL_LEVEL;

    // Continuous cell span avoids a feedback jump at the original split.
    // Fade from 0.6 to 1.2 normal units of variation across this span.
    float span = cellSize * dist / cascadeStart;
    float refine = smoothstep(0.36f, 1.44f, curvatureSq * span * span);
    // A grazing pixel covers an elongated patch. Keep the finer grid
    // across that patch so one projected blocker tap crossing a silhouette
    // cannot switch a whole strip of the receiver between cascades.
    float grazing = GrazingFootprint(dot(viewN, viewPos) / dist);
    dist *= 1.0f - 0.5f * max(refine, max(grazing, contact));
    uint level = ComputeSurfelCascade(dist, cascadeStart);
    if (level == 0u && projected > 50.0f) {
        other = DETAIL_LEVEL;
        blend = smoothstep(50.0f, 62.0f, projected);
    } else {
        blend = AdjacentCascade(dist, cascadeStart, cellSize, level, other);
    }
    return level;
}
#endif

// ============================================================================
// Kernel 1: Tile-Based World-Space Surfel Allocation & LRU Recycling
// ============================================================================
#if defined(MDS_SURFEL_ALLOCATE)

BIND(0) cbuffer SurfelAllocateParams : register(b0) {
    float4 gViewInvRow0;
    float4 gViewInvRow1;
    float4 gViewInvRow2;
    float4 gViewInvRow3;
    float4 gCamPosCellSize; // xyz = camera world pos, w = base cell size
    float4 gCameraFov;      // xy = tanHalfFov, z = cascade start, w = emitter and glass mask
    uint4 gDimsFrame;       // xy = size, z = frame, w = tile size, 0 resolve, 1 schedule
    uint4 gSampling;        // base rays, slices, warmup, flags (1 guide, 2 relight)
};

BIND(3) RWStructuredBuffer<SurfelData> gSurfelPool : register(u3);
BIND(4) RWStructuredBuffer<uint> gSurfelStamp : register(u4);

// Order votes by missing coverage, then by a reversible shuffle of the pixel.
// 14 bits per axis cover a 16384 x 16384 G-buffer. Three nonzero priority
// bits leave zero for no vote and bit 31 for refresh / crease reclamation.
static const uint SURFEL_REFRESH = 0x80000000u;
static const uint PIXEL_MASK = 0x3fffu;

uint EncodeCandidate(uint2 pixel, uint frame, float coverage, float2 uv) {
    uint x = pixel.x, y = pixel.y;
    x ^= PcgHash(y ^ frame) & PIXEL_MASK;
    y ^= PcgHash(x + frame) & PIXEL_MASK;
    x ^= PcgHash(y + 17u * frame) & PIXEL_MASK;
    // Prefer the interior of a quadrant on an empty patch. The random
    // low bits avoid locking the winners to a regular screen lattice.
    float2 offset = frac(2.0f * uv) - 0.5f;
    uint priority = coverage == 0.0f ? (dot(offset, offset) < 0.09f ? 7u : 6u)
                                     : 5u - min(4u, uint(coverage * 10.0f));
    return (priority << 28u) | (x << 14u) | y;
}

int2 DecodeCandidate(uint vote, uint frame) {
    uint x = (vote >> 14u) & PIXEL_MASK, y = vote & PIXEL_MASK;
    x ^= PcgHash(y + 17u * frame) & PIXEL_MASK;
    y ^= PcgHash(x + frame) & PIXEL_MASK;
    x ^= PcgHash(y ^ frame) & PIXEL_MASK;
    return int2(x, y);
}

// A 26 px support radius is converted to world units at the actual view
// depth, then bounded by the current grid's lookup footprint.
float ProjectedRadius(float depth, float cellSize) {
    float worldPerPixel = 2.0f * depth * gCameraFov.y / float(gDimsFrame.y);
    return clamp(26.0f * worldPerPixel, 0.60f * cellSize, 0.95f * cellSize);
}

uint ReadSurfelSurface(int2 p, float depth, out float3 worldPos, out float3 worldN,
                       out float contact, out uint adjacent, out float adjacentWeight) {
    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(p, 0)).xyz);
    float3 viewPos = ReconstructViewPos(p, gDimsFrame.xy, depth, gCameraFov.xy);
    worldPos = TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2,
                                      gViewInvRow3);
    worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));
    uint other;
    float blend;
    uint level = SurfaceCascade(p, gDimsFrame.xy, viewPos, viewN, gCameraFov.xy,
                                gCamPosCellSize.w, gCameraFov.z, gCameraFov.w > 0.5f,
                                contact, other, blend);
    adjacent = other;
    adjacentWeight = blend;
    if (blend <= 0.0f)
        return level;
    // Stagger ownership by fine world cell. Use the same threshold on both
    // sides of a split, independent of frame, pixel, and the voting lane.
    float a = CascadeCellSize(gCamPosCellSize.w, level);
    float b = CascadeCellSize(gCamPosCellSize.w, other);
    uint fine = a < b ? level : other;
    uint coarse = a < b ? other : level;
    int3 cell = int3(floor(worldPos / min(a, b)));
    float threshold = (float(PcgHash(HashSurfelCell(cell, fine)) & 65535u) + 0.5f) / 65536.0f;
    uint selected = threshold < (level == fine ? blend : 1.0f - blend) ? coarse : fine;
    if (selected == other) {
        adjacent = level;
        adjacentWeight = 1.0f - blend;
    }
    return selected;
}

void ClearSurfelLighting(uint slot) {
    [unroll]
    for (uint i = 0u; i < 4u; ++i)
        gSurfelStamp[StatisticsIndex(slot) + i] = 0u;
    gSurfelStamp[RawIrradianceIndex(slot)] = 0u;
    gSurfelStamp[RawIrradianceIndex(slot) + 1u] = 0u;
    if ((gSampling.w & 1u) != 0u) {
        [unroll]
        for (uint j = 0u; j < 18u; ++j)
            gSurfelStamp[GuideIndex(slot) + j] = 0u;
    }
}

void ResolveSurfel(uint slot, uint frameStamp) {
    if (slot >= SURFEL_TOTAL_SLOTS)
        return;
    uint vote = gSurfelStamp[SURFEL_TOTAL_SLOTS + slot];
    // Preserve geometry and identity across a lighting cut, including for
    // retained slots. Unscheduled rays must never expose the old light.
    if ((gSampling.w & 2u) != 0u && gSurfelStamp[slot] != 0u &&
        (vote == 0u || vote == SURFEL_REFRESH)) {
        gSurfelPool[slot].normalWeight.w = 0.0f;
        gSurfelPool[slot].radianceAge = 0.0f;
        ClearSurfelLighting(slot);
    }
    if (vote == 0u) {
        // Keep missed anchors available for reprojection. Spread final
        // retirement over five frames, always within the reset horizon.
        uint stamp = gSurfelStamp[slot];
        uint lifetime = SURFEL_MAX_AGE - (PcgHash(slot) % 5u);
        if (stamp != 0u && frameStamp - stamp > lifetime)
            gSurfelStamp[slot] = 0u;
        return;
    }
    gSurfelStamp[SURFEL_TOTAL_SLOTS + slot] = 0u;
    if (vote == SURFEL_REFRESH) {
        // Resize in place. Preserve the world anchor, moments, guide and lighting.
        SurfelData resident = gSurfelPool[slot];
        uint level = StoredCascade(resident.posRadius.w, gCamPosCellSize.w);
        float depth = dot(resident.posRadius.xyz - gCamPosCellSize.xyz, gViewInvRow2.xyz);
        gSurfelPool[slot].posRadius.w =
            ProjectedRadius(depth, CascadeCellSize(gCamPosCellSize.w, level));
    } else {
        int2 p = DecodeCandidate(vote, frameStamp);
        float3 worldPos, worldN;
        float contact;
        float depth = gGBuffer4.Load(int3(p, 0)).x;
        uint adjacent;
        float adjacentWeight;
        uint cascade = ReadSurfelSurface(p, depth, worldPos, worldN, contact, adjacent, adjacentWeight);
        SurfelData s;
        float cellSize = CascadeCellSize(gCamPosCellSize.w, cascade);
        s.posRadius = float4(worldPos, ProjectedRadius(depth, cellSize));
        s.normalWeight = float4(worldN, 0.0f);
        s.radianceAge = float4(0.0f, 0.0f, 0.0f, float(frameStamp));
        gSurfelStamp[SURFEL_BIRTH + slot] = frameStamp;
        ClearSurfelLighting(slot);
        gSurfelPool[slot] = s;
    }
    gSurfelStamp[slot] = frameStamp;
}

// Count real donors, including disks across cell boundaries. The compact
// kernel fits in one cell in each direction. Stop once this pixel has
// enough support. Adjacent cells may own the same quantized surface.
float PixelCoverage(float3 pos, float3 normal, uint level, float size, int3 home,
                    uint frame, float contact, bool refresh) {
    float3 coord = pos / size;
    float support = 0.0f, best = 0.0f, detail = 0.0f;
    float strongest = 0.0f;
    // Test the current G-buffer footprint even when the old cached radius
    // came from another zoom. A cluster of weak tails cannot hide a hole.
    float depth = dot(pos - gCamPosCellSize.xyz, gViewInvRow2.xyz);
    float footprint = 26.0f * 2.0f * depth * gCameraFov.y / float(gDimsFrame.y);
    uint matched = SURFEL_TOTAL_SLOTS;
    float target = 0.5f * (1.0f + contact);
    [loop]
    for (uint k = 0u; k < 27u; ++k) {
        // Visit the owning bucket first. Swap the center with corner zero.
        uint n = k == 0u ? 13u : (k == 13u ? 0u : k);
        int3 cell = home + int3(n % 3u, (n / 3u) % 3u, n / 9u) - 1;
        float3 delta = float3(cell) + 0.5f - coord;
        float3 nearest = max(0.0f, abs(delta) - 0.5f);
        if (dot(nearest, nearest) >= 0.95f * 0.95f)
            continue;
        uint base = HashSurfelCell(cell, level) * SURFEL_SLOTS_PER_CELL;
        [unroll]
        for (uint i = 0u; i < SURFEL_SLOTS_PER_CELL; ++i) {
            uint slot = base + i;
            uint stamp = gSurfelStamp[slot];
            if (stamp == 0u || frame - stamp > SURFEL_MAX_AGE)
                continue;
            SurfelData s = gSurfelPool[slot];
            if (!OwnsSurfel(s, cell, size))
                continue;
            s.posRadius.w = min(footprint, 0.95f * size);
            float w = SurfelWeight(pos, normal, s);
            // Old coverage is only a bridge. It must not suppress replacement
            // indefinitely or keep the outgoing grid alive by refreshing it.
            if (!refresh)
                w *= 1.0f - smoothstep(1.0f, 5.0f, float(frame - stamp));
            strongest = max(strongest, w);
            support += w;
            if (k == 0u)
                detail = max(detail, 1.0f - dot(normal, s.normalWeight.xyz));
            // Half-precision depth can place a static plane on either side
            // of a hash boundary. Renew a close, coplanar donor even if the
            // pixel's owning cell changed. Never renew across a crease.
            if (w > best && (k == 0u ||
                (dot(normal, s.normalWeight.xyz) > 0.97f &&
                 abs(dot(pos - s.posRadius.xyz, normal)) <= min(0.10f * size, depth * 0.0015f)))) {
                matched = slot;
                best = w;
            }
        }
        if (k == 0u)
            target *= 1.0f + 0.6f * smoothstep(0.015f, 0.134f, detail);
        if (support >= target && strongest >= 0.5f * target)
            break;
    }
    if (refresh && matched != SURFEL_TOTAL_SLOTS)
        InterlockedMax(gSurfelStamp[SURFEL_TOTAL_SLOTS + matched], SURFEL_REFRESH);
    return 0.5f * min(support, 2.0f * strongest) / target;
}

// Each slot requests rays from the previous batch's temporal uncertainty.
// New receivers bypass time slicing but still participate in the global cap.
uint RequestRays(uint slot, uint frame) {
    uint stamp = gSurfelStamp[slot];
    if (!stamp || frame - stamp > 3u)
        return 0u;
    float history = gSurfelPool[slot].normalWeight.w;
    uint base = gSampling.x;
    if (history < float(gSampling.z))
        return min(32u, history < 2.0f ? 2u * base : base);
    uint slices = gSampling.y;
    if (slices > 1u && slot % slices != frame % slices)
        return 0u;
    uint index = StatisticsIndex(slot);
    float mean = asfloat(gSurfelStamp[index]);
    float variance = asfloat(gSurfelStamp[index + 2u]);
    float change = f16tof32(gSurfelStamp[index + 3u] >> 16u);
    float noise = sqrt(variance) / (0.05f + mean);
    float demand = 0.5f + 1.25f * saturate(noise) + 0.75f * saturate(change);
    return clamp(uint(float(base) * demand + 0.5f), 1u, 32u);
}

// Inclusive scan, independent of subgroup width (including D3D11).
groupshared uint gPrefix[64];
uint ScanRequests(uint lane, uint request) {
    gPrefix[lane] = request;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint offset = 1u; offset < 64u; offset *= 2u) {
        uint extra = lane >= offset ? gPrefix[max(lane, offset) - offset] : 0u;
        GroupMemoryBarrierWithGroupSync();
        gPrefix[lane] += extra;
        GroupMemoryBarrierWithGroupSync();
    }
    return gPrefix[lane];
}

void ScheduleGroups(uint lane) {
    const uint groupsPerLane = SURFEL_GROUP_COUNT / 64u;
    uint begin = lane * groupsPerLane;
    uint sums[groupsPerLane];
    uint total = 0u;
    [unroll]
    for (uint i = 0u; i < groupsPerLane; ++i) {
        sums[i] = total;
        total += gSurfelStamp[SURFEL_GROUPS + begin + i];
    }
    uint end = ScanRequests(lane, total);
    [unroll]
    for (uint j = 0u; j < groupsPerLane; ++j)
        gSurfelStamp[SURFEL_GROUPS + begin + j] = end - total + sums[j];
    if (lane == 63u)
        gSurfelStamp[SURFEL_TOTAL_RAYS] = end;
}

uint TileSeed(uint2 tile, uint frame) {
    return PcgHash(tile.x ^ PcgHash(tile.y ^ PcgHash(frame)));
}

// Matérn type II thinning. A cold 4x4 tile's winning pixel is known from
// its tie-break seed. Compare jittered proposals across group boundaries
// without a screen buffer. Missing neighbors can cost one opportunity,
// never an existing anchor. Subsequent frames use independent proposals.
bool BlueNoiseSeed(uint2 pixel, uint frame, float spacing) {
    int2 tile = int2(pixel >> 2u);
    uint priority = TileSeed(tile, frame);
    int reach = int(ceil(spacing * 0.25f));
    [loop]
    for (int y = -reach; y <= reach; ++y) {
        [loop]
        for (int x = -reach; x <= reach; ++x) {
            int2 q = tile + int2(x, y);
            if (any(q < 0))
                continue;
            uint seed = TileSeed(q, frame);
            if (seed >= priority)
                continue;
            int2 candidate = q * 4 + int2(seed & 3u, (seed >> 2u) & 3u);
            float2 d = float2(candidate - int2(pixel));
            if (all(candidate < int2(gDimsFrame.xy)) && dot(d, d) < spacing * spacing)
                return false;
        }
    }
    return true;
}

// Four 4x4 screen tiles share an 8x8 workgroup.
groupshared uint gTileWinner[4];
groupshared uint gDeficientPixels[4];

[numthreads(8, 8, 1)]
void RayHybridSurfelAllocateCS(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    uint frameStamp = max(gDimsFrame.z, 1u);
    uint tileSize = gDimsFrame.w;
    if (tileSize == 1u) {
        ScheduleGroups(lane);
        return;
    }
    if (tileSize == 0u) {
        uint slot = tid.y * 8u + tid.x;
        ResolveSurfel(slot, frameStamp);
        uint request = RequestRays(slot, frameStamp);
        uint end = ScanRequests(lane, request);
        gSurfelStamp[SURFEL_REQUESTS + slot] = ((end - request) << 6u) | request;
        if (lane == 63u)
            gSurfelStamp[SURFEL_GROUPS + slot / 64u] = end;
        return;
    }
    // Four 4x4 tiles. The fixed layout also reserves four tie-break bits.
    uint2 local = tid.xy & 7u;
    uint tile = (local.y >> 2u) * 2u + (local.x >> 2u);
    uint index = (local.y & 3u) * 4u + (local.x & 3u);
    if (index == 0u) {
        gTileWinner[tile] = 0xffffffffu;
        gDeficientPixels[tile] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    // Every valid G-buffer pixel competes. Keep padded lanes at both
    // barriers even for the partial tiles on the right and bottom edges.
    float lowestCov = 1.0f;
    int3 bestCell = 0;
    float3 bestNormal = 0.0f, worldPos = 0.0f;
    float bestSize = 1.0f;
    uint cascade = 0u;
    if (all(tid.xy < gDimsFrame.xy)) {
        int2 p = int2(tid.xy);
        float depth = gGBuffer4.Load(int3(p, 0)).x;
        if (depth > 0.0f) {
            float contact;
            uint adjacent;
            float adjacentWeight;
            cascade = ReadSurfelSurface(p, depth, worldPos, bestNormal, contact, adjacent, adjacentWeight);
            bestSize = CascadeCellSize(gCamPosCellSize.w, cascade);
            bestCell = int3(floor(worldPos / bestSize));
            lowestCov = PixelCoverage(worldPos, bestNormal, cascade, bestSize, bestCell,
                                      frameStamp, contact, true);
            if (adjacentWeight > 0.0f && lowestCov < 0.5f) {
                float size = CascadeCellSize(gCamPosCellSize.w, adjacent);
                float other = PixelCoverage(worldPos, bestNormal, adjacent, size,
                                            int3(floor(worldPos / size)), frameStamp, contact, false);
                // Share the coverage budget. Suppress close pairs first, but
                // let the new layer fill holes as the old contribution recedes.
                lowestCov += min(other, 1.0f) * smoothstep(0.0f, 0.5f, adjacentWeight);
            }
            if (lowestCov < 0.5f && contact < 0.1f && cascade != LENS_LEVEL)
                InterlockedAdd(gDeficientPixels[tile], 1u);
        }
    }
    // Resolve equal coverage with a different, bijective lane ordering in
    // every tile. Only the four least significant mantissa bits are replaced.
    uint2 tileXY = tid.xy >> 2u;
    uint seed = TileSeed(tileXY, frameStamp);
    uint key = (asuint(lowestCov) & ~15u) | (index ^ (seed & 15u));
    if (lowestCov < 0.5f)
        InterlockedMin(gTileWinner[tile], key);
    GroupMemoryBarrierWithGroupSync();
    if (lowestCov >= 0.5f || key != gTileWinner[tile])
        return;

    // Partial coverage on an incoming grid still creates simultaneous
    // proposals. Thin those too, except for isolated holes and thin edges.
    if (gDeficientPixels[tile] >= 4u && cascade != LENS_LEVEL) {
        float z = dot(worldPos - gCamPosCellSize.xyz, gViewInvRow2.xyz);
        float span = bestSize * float(gDimsFrame.y) / (2.0f * z * gCameraFov.y);
        float spacing = min(0.48f * span, lerp(13.0f, 7.0f, smoothstep(28.0f, 40.0f, span)));
        if (spacing > 2.0f && !BlueNoiseSeed(tid.xy, frameStamp, spacing))
            return;
    }

    uint bestCellIdx = HashSurfelCell(bestCell, cascade);
    uint baseSlot = bestCellIdx * SURFEL_SLOTS_PER_CELL;
    // On a cold surface, spread the four concurrent winners over the
    // quadrants of its dominant plane. The oldest slot still wins on reuse.
    float3 f = frac(worldPos / bestSize);
    float3 axis = abs(bestNormal);
    float2 uv = axis.x > max(axis.y, axis.z) ? f.yz : (axis.y > axis.z ? f.xz : f.xy);
    uint quadrant = uint(uv.x >= 0.5f) + 2u * uint(uv.y >= 0.5f);
    uint startSlot = quadrant ^ (PcgHash(bestCellIdx) & 3u);
    uint victimSlot = 0xFFFFFFFFu;
    uint victimStamp = frameStamp;
    [unroll]
    for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
        uint slot = baseSlot + (startSlot + s) % SURFEL_SLOTS_PER_CELL;
        uint stamp = gSurfelStamp[slot];
        if (stamp < victimStamp) {
            victimSlot = slot;
            victimStamp = stamp;
        }
    }
    // A missed refresh during motion should not immediately destroy history.
    // Keep crease repair below independent of this ordinary LRU grace period.
    if (victimStamp != 0u && frameStamp - victimStamp <= 3u)
        victimSlot = 0xFFFFFFFFu;
    uint vote = EncodeCandidate(tid.xy, frameStamp, lowestCov, uv);
    if (lowestCov == 0.0f && victimStamp != 0u && frameStamp - victimStamp <= SURFEL_MAX_AGE) {
        // At a crease, a whole bucket can be refreshed by just one face.
        // Only reclaim a near-duplicate on the same cell and plane. Never
        // evict an unrelated hash collision or the last sample of a face.
        bool represented = false;
        float bestOverlap = 0.90f;
        uint donor = 0xFFFFFFFFu;
        [unroll]
        for (uint i = 0u; i < SURFEL_SLOTS_PER_CELL; ++i) {
            SurfelData a = gSurfelPool[baseSlot + i];
            if (!OwnsSurfel(a, bestCell, bestSize))
                continue;
            if (dot(a.normalWeight.xyz, bestNormal) > 0.5f)
                represented = true;
            [unroll]
            for (uint j = i + 1u; j < SURFEL_SLOTS_PER_CELL; ++j) {
                SurfelData b = gSurfelPool[baseSlot + j];
                if (!OwnsSurfel(b, bestCell, bestSize))
                    continue;
                float overlap = CacheNeighborWeight(a.posRadius.xyz, a.normalWeight.xyz,
                                                     b, bestSize, true);
                if (overlap > bestOverlap) {
                    bestOverlap = overlap;
                    donor = baseSlot + j;
                }
            }
        }
        if (!represented && donor != 0xFFFFFFFFu) {
            vote |= SURFEL_REFRESH;
            victimSlot = donor;
        }
    }
    if (victimSlot != 0xFFFFFFFFu)
        InterlockedMax(gSurfelStamp[SURFEL_TOTAL_SLOTS + victimSlot], vote);
}

// ============================================================================
// Kernel 2: Budgeted Surfel Ray Tracing (Direct Sun + Emissive + Recursive Multi-Bounce + Sky)
// ============================================================================
#elif defined(MDS_SURFEL_TRACE)
#include "reference_spectrum.hlsli"

BIND(0) cbuffer SurfelTraceParams : register(b0) {
    float4 gCamPosCellSize;  // xyz = camera world pos, w = base cell size
    float4 gSunDirIntensity; // xyz = unit world sun dir, w = sun intensity
    float4 gSunColorBounce;  // rgb = sun color, w = maximum recursive feedback
    float4 gSkyZenithIbl;    // rgb = sky zenith, w = ibl intensity
    float4 gSkyHorizonMax;   // rgb = sky horizon, w = max radiance clamp
    float4 gSkyGroundBias;   // rgb = sky ground, w = ray bias
    uint4 gFrameRayCounts;   // x = frameStamp, y = raysPerSurfel, z = maxHistory, w = materialCount
    uint4 gBvhInfo;          // node count, BVH offset, emitter list offset and count
    uint4 gAtlasInfo;        // x = atlasW, y = atlasH, z = atlasEnabled, w = hasAlphaCutout
    float4 gSkyboxInfo;      // x = skyMaxRange (>0 enabled), y = skyRotation, z = skyExposure, w = cascade start
    uint4 gLightMeta;        // x = activeLightCount, y = time slices, z = warm cache, w = has glass
    float4 gLightPosRange[4];  // xyz = world pos, w = range
    float4 gLightColorType[4]; // rgb = color * intensity, w = type (0=Point,1=Spot,2=Sphere,3=Rect)
    float4 gLightDirOuter[4];  // xyz = unit world dir, w = outerConeCos
    float4 gLightAux[4];       // x = innerConeCos, y = areaRadius, z = castShadow, w = rectHalfHeight
    uint4 gSkyLayout; // environment height, global budget, guiding enabled, warmup
};

BIND(1) RWStructuredBuffer<SurfelData> gSurfelOut : register(u1);
BIND(2) StructuredBuffer<SurfelData> gSurfelIn : register(t2);
BIND(3) RWStructuredBuffer<uint> gSurfelStamp : register(u3);
#if defined(MDS_RAY_QUERY)
BIND(4) RaytracingAccelerationStructure gTlas : register(t4);
#else
BIND(4) StructuredBuffer<float4> gBvh : register(t4);
#endif
BIND(5) StructuredBuffer<float4> gPositions : register(t5); // xyz = pos, w = uv.x
BIND(6) StructuredBuffer<float4> gNormals : register(t6);   // xyz = normal, w = uv.y
BIND(7) StructuredBuffer<uint> gIndices : register(t7);
BIND(8) StructuredBuffer<uint> gTriMaterial : register(t8);
BIND(9) StructuredBuffer<SurfelMaterialGpu> gMaterials : register(t9);
BIND(10) Texture2D<float4> gAlbedoAtlas : register(t10);
BIND(11) Texture2D<float4> gSkyboxTex : register(t11);

struct TraceHit {
    bool hit;
    float t;
    uint primitive;
    float2 bary;
};

float3 SrgbToLinear3(float3 srgb) {
    return float3(srgb.x <= 0.04045f ? srgb.x / 12.92f : pow((srgb.x + 0.055f) / 1.055f, 2.4f),
                  srgb.y <= 0.04045f ? srgb.y / 12.92f : pow((srgb.y + 0.055f) / 1.055f, 2.4f),
                  srgb.z <= 0.04045f ? srgb.z / 12.92f : pow((srgb.z + 0.055f) / 1.055f, 2.4f));
}

float4 LoadAtlasLinear(int2 coord, int2 size) {
    int2 c = clamp(coord, int2(0, 0), size - int2(1, 1));
    float4 s = gAlbedoAtlas.Load(int3(c, 0));
    return float4(SrgbToLinear3(s.rgb), s.a);
}

float4 SampleAtlasLinearRgba(float2 uv) {
    int2 size = int2(max(gAtlasInfo.x, 1u), max(gAtlasInfo.y, 1u));
    float2 p = uv * float2(size) - 0.5f;
    int2 base = int2(floor(p));
    float2 f = frac(p);
    float4 top = lerp(LoadAtlasLinear(base, size), LoadAtlasLinear(base + int2(1, 0), size), f.x);
    float4 bot = lerp(LoadAtlasLinear(base + int2(0, 1), size),
                      LoadAtlasLinear(base + int2(1, 1), size), f.x);
    return lerp(top, bot, f.y);
}

float SampleAtlasAlpha(float2 uv) {
    int2 size = int2(max(gAtlasInfo.x, 1u), max(gAtlasInfo.y, 1u));
    float2 p = uv * float2(size) - 0.5f;
    int2 base = int2(floor(p));
    float2 f = frac(p);
    int2 c00 = clamp(base, int2(0, 0), size - int2(1, 1));
    int2 c10 = clamp(base + int2(1, 0), int2(0, 0), size - int2(1, 1));
    int2 c01 = clamp(base + int2(0, 1), int2(0, 0), size - int2(1, 1));
    int2 c11 = clamp(base + int2(1, 1), int2(0, 0), size - int2(1, 1));
    float top = lerp(gAlbedoAtlas.Load(int3(c00, 0)).a, gAlbedoAtlas.Load(int3(c10, 0)).a, f.x);
    float bot = lerp(gAlbedoAtlas.Load(int3(c01, 0)).a, gAlbedoAtlas.Load(int3(c11, 0)).a, f.x);
    return lerp(top, bot, f.y);
}

bool TestAlphaPass(uint triId, float2 bary) {
    uint matCount = max(gFrameRayCounts.w, 1u);
    uint matIdx = min(gTriMaterial[triId], matCount - 1u);
    SurfelMaterialGpu mat = gMaterials[matIdx];
    uint flags = uint(mat.emissionFlags.w + 0.5f);
    if ((flags & 2u) == 0u)
        return true;
    if (mat.glass.w > 0.0f)
        return true;
    float alpha = mat.albedoOpacity.w;
    if (gAtlasInfo.z != 0u && (flags & 1u) != 0u) {
        uint i0 = gIndices[triId * 3u + 0u];
        uint i1 = gIndices[triId * 3u + 1u];
        uint i2 = gIndices[triId * 3u + 2u];
        float w0 = max(0.0f, 1.0f - bary.x - bary.y);
        float2 uv = float2(gPositions[i0].w, gNormals[i0].w) * w0 +
                    float2(gPositions[i1].w, gNormals[i1].w) * bary.x +
                    float2(gPositions[i2].w, gNormals[i2].w) * bary.y;
        alpha *= SampleAtlasAlpha(mat.atlasRect.xy + frac(uv) * mat.atlasRect.zw);
    }
    // Only an alpha-tested texture uses a binary cutout. Blended surfaces
    // use coverage sampling so thin layers converge at their authored alpha.
    if (mat.albedoOpacity.w < 0.99f) {
        uint seed = PcgHash(triId ^ PcgHash(gFrameRayCounts.x) ^ asuint(bary.x) ^ PcgHash(asuint(bary.y)));
        return NextFloat01(seed) < alpha;
    }
    return alpha >= 0.5f;
}

// Planar panes can integrate signed optical distances in any BVH order.
// Curved glass needs ordered intersections for refracted emitter paths.
struct SegmentFilter {
    float3 opticalDepth;
    float transmission;
    float nearest;
    float farthest;
    bool resolveLenses;
};

bool BlocksSegment(uint triId, float2 bary, float distance, float3 dir, inout SegmentFilter filter) {
    float4 glass = gMaterials[gTriMaterial[triId]].glass;
    bool blocked = false;
    if (gLightMeta.w != 0u && glass.w > 0.0f) {
        // Adjacent triangles sharing an edge can report the same crossing.
        float epsilon = max(1e-5f, distance * 1e-5f);
        bool duplicate = filter.farthest > 0.0f && (abs(distance - filter.nearest) <= epsilon ||
                                                   abs(distance - filter.farthest) <= epsilon);
        if (!duplicate) {
            uint start = 3u * triId;
            float3 a = gNormals[gIndices[start]].xyz;
            float3 b = gNormals[gIndices[start + 1u]].xyz;
            float3 c = gNormals[gIndices[start + 2u]].xyz;
            if (filter.resolveLenses && (dot(a, b) < 0.99999f || dot(a, c) < 0.99999f))
                return true;
            float3 n = a * (1.0f - bary.x - bary.y) + b * bary.x + c * bary.y;
            float cosine = dot(n, dir) * rsqrt(max(dot(n, n), 1e-10f));
            float f0 = (glass.w - 1.0f) / (glass.w + 1.0f);
            filter.transmission *= (1.0f - f0 * f0) * (1.0f - pow(1.0f - saturate(abs(cosine)), 5.0f));
            filter.opticalDepth += sign(cosine) * distance * glass.rgb;
            filter.nearest = min(distance, filter.nearest);
            filter.farthest = max(distance, filter.farthest);
        }
    } else {
        blocked = TestAlphaPass(triId, bary);
    }
    return blocked;
}

#if !defined(MDS_RAY_QUERY)
bool SlabHit(float3 boundsMin, float3 boundsMax, float3 origin, float3 invDir, float tMin,
             float tMax) {
    float3 t0 = (boundsMin - origin) * invDir;
    float3 t1 = (boundsMax - origin) * invDir;
    float3 lo = min(t0, t1);
    float3 hi = max(t0, t1);
    float tNear = max(max(lo.x, lo.y), max(lo.z, tMin));
    float tFar = min(min(hi.x, hi.y), min(hi.z, tMax));
    return tFar >= tNear;
}

bool IntersectTriangle(float3 p0, float3 p1, float3 p2, float3 origin, float3 dir, float tMin,
                       inout float bestT, out float2 bary) {
    float3 e1 = p1 - p0;
    float3 e2 = p2 - p0;
    float3 p = cross(dir, e2);
    float det = dot(e1, p);
    if (abs(det) < 1e-12f) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    float invDet = 1.0f / det;
    float3 s = origin - p0;
    float u = dot(s, p) * invDet;
    if (u < 0.0f || u > 1.0f) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    float3 q = cross(s, e1);
    float v = dot(dir, q) * invDet;
    if (v < 0.0f || u + v > 1.0f) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    float t = dot(e2, q) * invDet;
    if (t < tMin || t > bestT) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    bestT = t;
    bary = float2(u, v);
    return true;
}

TraceHit TraceBvh(float3 origin, float3 direction, float tMin, float tMax, bool anyHit,
                  inout SegmentFilter filter) {
    TraceHit res;
    res.hit = false;
    res.t = tMax;
    res.primitive = 0u;
    res.bary = float2(0.0f, 0.0f);

    float3 safeDir = float3(
        abs(direction.x) < 1e-8f ? (direction.x < 0.0f ? -1e-8f : 1e-8f) : direction.x,
        abs(direction.y) < 1e-8f ? (direction.y < 0.0f ? -1e-8f : 1e-8f) : direction.y,
        abs(direction.z) < 1e-8f ? (direction.z < 0.0f ? -1e-8f : 1e-8f) : direction.z);
    float3 invDir = 1.0f / safeDir;
    float bestT = tMax;
    uint node = 0u;
    [loop]
    while (node < gBvhInfo.x) {
        float4 a = gBvh[node * 2u];
        float4 b = gBvh[node * 2u + 1u];
        uint firstOrEnd = asuint(a.w);
        uint count = asuint(b.w);
        ++node;
        if (!SlabHit(a.xyz, b.xyz, origin, invDir, tMin, bestT)) {
            if (count == 0u)
                node = firstOrEnd;
            continue;
        }
        for (uint i = 0u; i < count; ++i) {
            uint4 triangleRecord = asuint(gBvh[gBvhInfo.y + firstOrEnd + i]);
            uint triId = triangleRecord.x;
            uint i0 = triangleRecord.y;
            uint i1 = triangleRecord.z;
            uint i2 = triangleRecord.w;
            float candT = bestT;
            float2 bary;
            if (IntersectTriangle(gPositions[i0].xyz, gPositions[i1].xyz, gPositions[i2].xyz,
                                  origin, direction, tMin, candT, bary)) {
                if (gAtlasInfo.w != 0u && !BlocksSegment(triId, bary, candT, direction, filter))
                    continue;
                bestT = candT;
                res.hit = true;
                res.t = bestT;
                res.primitive = triId;
                res.bary = bary;
                if (anyHit)
                    return res;
            }
        }
    }
    return res;
}
#endif

TraceHit TraceSegment(float3 origin, float3 direction, float tMin, float tMax, bool anyHit,
                      bool resolveLenses, out SegmentFilter filter) {
    filter = (SegmentFilter)0;
    filter.resolveLenses = resolveLenses;
    filter.transmission = 1.0f;
    filter.nearest = tMax;
#if defined(MDS_RAY_QUERY)
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = tMax;
    TraceHit res;
    if (gAtlasInfo.w == 0u && anyHit) {
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
        q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                         0xFF, ray);
        q.Proceed();
        res = (TraceHit)0;
        res.hit = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
        return res;
    }
    if (gAtlasInfo.w == 0u) {
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE, 0xFF, ray);
        q.Proceed();
        res.hit = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
        res.t = res.hit ? q.CommittedRayT() : 0.0f;
        res.primitive = res.hit ? (q.CommittedInstanceID() + q.CommittedPrimitiveIndex()) : 0u;
        res.bary = res.hit ? q.CommittedTriangleBarycentrics() : float2(0.0f, 0.0f);
        return res;
    }
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(gTlas, RAY_FLAG_NONE, 0xFF, ray);
    [loop]
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            if (BlocksSegment(q.CandidateInstanceID() + q.CandidatePrimitiveIndex(),
                              q.CandidateTriangleBarycentrics(), q.CandidateTriangleRayT(),
                              direction, filter)) {
                q.CommitNonOpaqueTriangleHit();
                if (anyHit)
                    q.Abort();
            }
        }
    }
    res.hit = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
    res.t = res.hit ? q.CommittedRayT() : 0.0f;
    res.primitive = res.hit ? (q.CommittedInstanceID() + q.CommittedPrimitiveIndex()) : 0u;
    res.bary = res.hit ? q.CommittedTriangleBarycentrics() : float2(0.0f, 0.0f);
    return res;
#else
    return TraceBvh(origin, direction, tMin, tMax, anyHit, filter);
#endif
}

float3 SegmentTransmission(SegmentFilter filter) {
    return filter.transmission * saturate(FilterGlassLight(1.0f, abs(filter.opticalDepth)));
}

// Trace a cosine-sampled connection to a finite emitter through smooth
// lenses. Reserve these paths for this estimator: a straight NEE connection
// cannot sample a bent path, so it must neither add light nor reduce its MIS weight.
float InterfaceFresnel(float cosI, float cosT, float eta);

TraceHit TraceDiffuseSegment(inout float3 origin, inout float3 direction, float bias,
                             inout float3 throughput, out bool bent) {
    bool lenses = gLightMeta.w != 0u && gBvhInfo.w != 0u;
    float4 medium = float4(0, 0, 0, 1);
    uint4 stack = 0u;
    float3 depth = 0.0f;
    bent = false;
    [loop]
    for (uint leg = 0u; leg < 9u; ++leg) {
        SegmentFilter filter;
        TraceHit hit = TraceSegment(origin, direction, bias, 10000.0f, false, lenses, filter);
        if (filter.farthest > 0.0f && (!hit.hit || filter.nearest < hit.t)) {
            // Discard any crossings accumulated beyond the closest surface.
            if (hit.hit && filter.farthest >= hit.t) {
                float end = asfloat(asuint(hit.t) - 1u);
                TraceSegment(origin, direction, bias, end, true, lenses, filter);
            }
            depth += abs(filter.opticalDepth);
            throughput *= filter.transmission;
        }
        if (hit.hit)
            depth += medium.rgb * hit.t;
        uint id = hit.hit ? gTriMaterial[hit.primitive] + 1u : 0u;
        if (!lenses || !hit.hit || gMaterials[max(1u, id) - 1u].glass.w == 0.0f) {
            if (any(depth > 0.0f))
                throughput *= saturate(FilterGlassLight(1.0f, depth));
            return hit;
        }
        bent = true;
        origin += direction * hit.t;
        bias = 0.0005f;
        uint start = hit.primitive * 3u;
        float3 n = gNormals[gIndices[start]].xyz * (1.0f - hit.bary.x - hit.bary.y)
                 + gNormals[gIndices[start + 1u]].xyz * hit.bary.x
                 + gNormals[gIndices[start + 2u]].xyz * hit.bary.y;
        n *= rsqrt(max(dot(n, n), 1e-10f));
        if (dot(n, direction) > 0.f)
            n = -n;
        bool exiting = stack.x == id;
        uint4 next = exiting ? uint4(stack.yzw, 0u) : uint4(id, stack.xyz);
        float4 target = float4(0, 0, 0, 1);
        if (next.x != 0u)
            target = gMaterials[next.x - 1u].glass;
        float eta = medium.w / target.w;
        float3 transmitted = refract(direction, n, eta);
        if (dot(transmitted, transmitted) < 1e-6f) {
            direction = reflect(direction, n);
            continue;
        }
        float f = InterfaceFresnel(saturate(-dot(n, direction)), saturate(-dot(n, transmitted)), eta);
        throughput *= (1.0f - f) * eta * eta;
        medium = target;
        stack = next;
        direction = transmitted;
    }
    throughput = 0.0f;
    return (TraceHit)0;
}

float3 LightTransmission(float3 origin, float3 dir, float bias, float tMax, bool lenses = false) {
    SegmentFilter filter;
    TraceHit hit = TraceSegment(origin, dir, bias, tMax, true, lenses, filter);
    return hit.hit ? 0.0f : SegmentTransmission(filter);
}

#include "ray_environment.hlsli"

float3 EvaluateSkyRadiance(float3 dir) {
    if (gSkyboxInfo.x > 0.0f)
        return SampleEquirectHdr(gSkyboxTex, dir, gSkyboxInfo.x, gSkyboxInfo.y, gSkyboxInfo.z, gSkyLayout.x);
    return AnalyticSky(dir.y, gSkyZenithIbl, gSkyHorizonMax.rgb, gSkyGroundBias.rgb);
}

// One resampled HDRI visibility ray per batch. Generate K independent
// cosine directions and select one proportional to its sky luminance.
// Relative to a cosine draw its density on the extended sample space
// (direction and K-1 auxiliary draws) is K * L / sum(L). Balance this
// against the N ordinary rays. Their complementary weights use the
// same K-1 independent auxiliaries, without another visibility query.
static const uint SKY_CANDIDATES = 16u;

float SkyRelativePdf(float luminance, float sum) {
    return sum > 0.0f ? float(SKY_CANDIDATES) * luminance / sum : 0.0f;
}

float3 SampleSky(float3 origin, float3 normal, float bias, uint rayCount, uint seed,
                 out float auxiliary) {
    auxiliary = 0.0f;
    float3 selected = 0.0f, selectedDir = normal;
    float sum = 0.0f;
    [loop]
    for (uint i = 0u; i < SKY_CANDIDATES; ++i) {
        float radial = NextFloat01(seed);
        float angle = NextFloat01(seed);
        float3 dir = SampleCosineHemisphere(normal, radial, angle);
        float3 sky = EvaluateSkyRadiance(dir);
        float weight = Luminance(sky);
        auxiliary = sum;
        sum += weight;
        if (NextFloat01(seed) * sum < weight) {
            selected = sky;
            selectedDir = dir;
        }
    }
    if (sum <= 0.0f)
        return 0.0f;
    float ratio = SkyRelativePdf(Luminance(selected), sum);
    float3 visibility = LightTransmission(origin, selectedDir, bias, 10000.0f, gBvhInfo.w != 0u);
    // The caller divides the combined estimator by rayCount.
    return selected * visibility * (float(rayCount) / (float(rayCount) + ratio));
}

float3 LocalLightTransmission(float3 origin, float3 L, float bias, float dist) {
    return LightTransmission(origin, L, bias, dist);
}

#include "ray_analytic_light.hlsli"

// Ratio of the cosine and area sampling densities in solid angle, including
// the number of samples of each technique. The cross product includes twice
// the area and the absolute cosine matches the two-sided emission at a hit.
float CosineToLightPdf(float3 normal, float3 dir, float3 areaVector, float distanceSq,
                       uint rayCount) {
    float projectedArea = 0.5f * abs(dot(areaVector, dir));
    return float(rayCount) * saturate(dot(normal, dir)) * SURFEL_INV_PI *
           float(gBvhInfo.w) * projectedArea / max(distanceSq, 1e-8f);
}

float3 BoundedEmission(SurfelMaterialGpu material) {
    float3 rgb = max(material.emissionFlags.rgb, 0.0f);
    return rgb * min(1.0f, max(gSkyHorizonMax.w, 1.0f) / max(Luminance(rgb), 1e-6f));
}

float3 SampleEmitter(float3 origin, float3 normal, float bias, uint rayCount, uint seed, float phase) {
    if (gBvhInfo.w == 0u)
        return 0.0f;
    // Stratify triangle selection and both barycentric coordinates over
    // scheduled updates. The per-slot rotation decorrelates adjacent cells.
    float3 shift;
    shift.x = NextFloat01(seed);
    shift.y = NextFloat01(seed);
    shift.z = NextFloat01(seed);
    float3 xi = frac(shift + phase * float3(0.81917251f, 0.67104361f, 0.54970048f));
    uint index = min(uint(xi.x * float(gBvhInfo.w)), gBvhInfo.w - 1u);
    uint tri = gTriMaterial[gBvhInfo.z + index];
    float3 a = gPositions[gIndices[tri * 3u]].xyz;
    float3 ab = gPositions[gIndices[tri * 3u + 1u]].xyz - a;
    float3 ac = gPositions[gIndices[tri * 3u + 2u]].xyz - a;
    float u = sqrt(xi.y);
    float v = xi.z;
    float2 bary = u * float2(1.0f - v, v);
    float3 delta = a + ab * bary.x + ac * bary.y - origin;
    float d2 = dot(delta, delta);
    if (d2 <= 4.0f * bias * bias || dot(delta, normal) <= 0.0f)
        return 0.0f;
    float distance = sqrt(d2);
    float3 dir = delta / distance;
    float ratio = CosineToLightPdf(normal, dir, cross(ab, ac), d2, rayCount);
    if (ratio <= 0.0f || (gAtlasInfo.w != 0u && !TestAlphaPass(tri, bary)))
        return 0.0f;
    float3 visibility = LightTransmission(origin, dir, bias, distance * (1.0f - 1e-4f), true);
    // The accumulator is divided by rayCount after both MIS contributions.
    float3 emission = BoundedEmission(gMaterials[gTriMaterial[tri]]);
    return visibility * emission * (ratio / (1.0f + ratio * ratio));
}

float3 LookupSurfelGrid(float3 worldPos, float3 worldN, uint cascade, uint frameStamp,
                        uint excludedSlot, out float confidence, out float variance) {
    bool filterCache = excludedSlot < SURFEL_TOTAL_SLOTS;
    float secondMoment = 0.0f;
    float cellSize = CascadeCellSize(gCamPosCellSize.w, cascade);
    // For a secondary hit visit the eight nearest cell centers. The spatial
    // filter still needs a symmetric neighborhood around the center surfel.
    float3 coord = worldPos / cellSize;
    int3 baseCell = int3(floor(coord - (filterCache ? 0.0f : 0.5f)));
    float planeLimit = 2.0f * CACHE_PLANE_RADIUS + 0.5f * dot(abs(worldN), float3(1, 1, 1));
    int firstOffset = filterCache ? -1 : 0;
    float3 irradSum = float3(0.0f, 0.0f, 0.0f);
    float wSum = 0.0f;
    [loop]
    for (int oz = firstOffset; oz <= 1; ++oz) {
        [loop]
        for (int oy = firstOffset; oy <= 1; ++oy) {
            [loop]
            for (int ox = firstOffset; ox <= 1; ++ox) {
                int3 cell = baseCell + int3(ox, oy, oz);
                // The cache filter vanishes beyond 0.30 cell from the
                // query plane. Reject the entire bucket using the support
                // function of its unit cube before any random global loads.
                if (filterCache && abs(dot(worldN, float3(cell) + 0.5f - coord)) > planeLimit)
                    continue;
                uint cellIdx = HashSurfelCell(cell, cascade);
                uint baseSlot = cellIdx * SURFEL_SLOTS_PER_CELL;
                [unroll]
                for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
                    uint slot = baseSlot + s;
                    uint stamp = gSurfelStamp[slot];
                    if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE)
                        continue;
                    SurfelData sd = gSurfelIn[slot];
                    if (sd.normalWeight.w <= 0.5f || !OwnsSurfel(sd, cell, cellSize))
                        continue;
                    if (slot == excludedSlot)
                        continue;
                    float w = filterCache ? CacheNeighborWeight(worldPos, worldN, sd, cellSize, false)
                                          : SurfelWeight(worldPos, worldN, sd);
                    w *= Residency(frameStamp - stamp);
                    if (w > 0.0f) {
                        irradSum += w * sd.radianceAge.rgb;
                        wSum += w;
                        if (filterCache) {
                            float luma = Luminance(sd.radianceAge.rgb);
                            secondMoment += w * luma * luma;
                        }
                    }
                }
            }
        }
    }
    confidence = wSum > 1e-4f ? saturate(wSum * 0.5f) : 0.0f;
    float invWeight = (wSum > 1e-4f) ? rcp(wSum) : 0.0f;
    float3 mean = irradSum * invWeight;
    float meanLuma = Luminance(mean);
    variance = max(0.0f, secondMoment * invWeight - meanLuma * meanLuma);
    return mean;
}

float3 LookupBounce(float3 pos, float3 normal, uint frameStamp, out float support) {
    float dist = length(pos - gCamPosCellSize.xyz);
    uint level = ComputeSurfelCascade(dist, gSkyboxInfo.w);
    uint other;
    float blend = AdjacentCascade(dist, gSkyboxInfo.w, gCamPosCellSize.w, level, other);
    float unused;
    float3 value = LookupSurfelGrid(pos, normal, level, frameStamp, SURFEL_TOTAL_SLOTS, support, unused);
    if (blend > 0.0f) {
        float adjacentSupport;
        float3 adjacent = LookupSurfelGrid(pos, normal, other, frameStamp, SURFEL_TOTAL_SLOTS,
                                           adjacentSupport, unused);
        float t = BlendWeight(support, adjacentSupport, blend);
        value = lerp(value, adjacent, t);
        support = max(support, adjacentSupport);
    }
    // A secondary ray has no screen-space normal derivatives. Recover
    // a missing curved receiver from the one finer level it can occupy.
    if (support == 0.0f && level > 0u && (blend == 0.0f || other != level - 1u))
        value = LookupSurfelGrid(pos, normal, level - 1u, frameStamp, SURFEL_TOTAL_SLOTS,
                                 support, unused);
    if (support == 0.0f && level == 0u)
        value = LookupSurfelGrid(pos, normal, DETAIL_LEVEL, frameStamp, SURFEL_TOTAL_SLOTS,
                                 support, unused);
    if (support == 0.0f && level <= 1u && gLightMeta.w != 0u && gBvhInfo.w != 0u)
        value = LookupSurfelGrid(pos, normal, LENS_LEVEL, frameStamp, SURFEL_TOTAL_SLOTS,
                                 support, unused);
    return value;
}

// Equal-area cells on the cosine disk (r^2, azimuth). Freeze the proposal
// for a whole stratified batch while training the next one in device memory.
struct Guide {
    uint pairs[18];
    float total;
};

Guide LoadGuide(uint slot, float history) {
    Guide guide = (Guide)0;
    if (gSkyLayout.z == 0u || history < 4.0f)
        return guide;
    float prior = max(1e-4f, asfloat(gSurfelStamp[StatisticsIndex(slot)]));
    [unroll]
    for (uint i = 0u; i < 18u; ++i) {
        float2 pair = UnpackHalf2(gSurfelStamp[GuideIndex(slot) + i]);
        pair.x = pair.x > 0.0f ? pair.x : prior;
        pair.y = pair.y > 0.0f ? pair.y : prior;
        guide.pairs[i] = PackHalf2(pair);
        pair = UnpackHalf2(guide.pairs[i]);
        guide.total += pair.x + pair.y;
    }
    return guide;
}

float GuideDirection(Guide guide, inout float u, inout float v, out uint bin) {
    if (guide.total <= 0.0f) {
        bin = min(5u, uint(u * 6.0f)) * 6u + min(5u, uint(v * 6.0f));
        return 1.0f;
    }
    // Invert a 70% guided / 30% cosine mixture. The remaining interval is
    // a uniform within-bin variate. All directions retain nonzero support.
    float target = u * 36.0f;
    float density = 1.0f;
    [loop]
    for (bin = 0u; bin < 36u; ++bin) {
        uint pair = guide.pairs[bin >> 1u];
        float energy = f16tof32(pair >> (16u * (bin & 1u)));
        density = 0.3f + (0.7f * 36.0f) * energy / guide.total;
        if (target < density || bin == 35u)
            break;
        target -= density;
    }
    u = (float(bin / 6u) + saturate(target / density)) / 6.0f;
    v = (float(bin % 6u) + v) / 6.0f;
    return rcp(density);
}

void TrainGuide(uint slot, uint bin, float observation) {
    uint address = GuideIndex(slot) + (bin >> 1u);
    uint shift = (bin & 1u) * 16u;
    uint pair = gSurfelStamp[address];
    float previous = f16tof32(pair >> shift);
    float energy = max(observation, 1e-4f); // zero encodes an unobserved direction
    float updated = previous > 0.0f ? lerp(previous, energy, 0.25f) : energy;
    gSurfelStamp[address] = (pair & ~(0xffffu << shift)) | (f32tof16(updated) << shift);
}

// Round cumulative endpoints with a shared rotating offset. Adjacent
// intervals telescope to the cap, even if it is smaller than the live set.
uint ScheduledRays(uint slot, uint frame) {
    uint packed = gSurfelStamp[SURFEL_REQUESTS + slot];
    uint count = packed & 63u;
    uint total = gSurfelStamp[SURFEL_TOTAL_RAYS];
    uint budget = gSkyLayout.y;
    if (total <= budget || count == 0u)
        return count;
    uint begin = gSurfelStamp[SURFEL_GROUPS + slot / 64u] + (packed >> 6u);
    float scale = float(budget) / float(total);
    float offset = float(PcgHash(frame) >> 8u) * (1.0f / 16777216.0f);
    uint lo = min(budget, uint(float(begin) * scale + offset));
    uint hi = begin + count == total ? budget : min(budget, uint(float(begin + count) * scale + offset));
    return min(count, hi - lo);
}

// Multi-scale mean estimator in luminance space. Measure independent batches
// before sharing, otherwise spatial smoothing hides Monte Carlo variance.
struct SurfelMoments {
    float longMean;
    float shortMean;
    float variance;
    float inconsistency;
};

SurfelMoments UpdateMoments(uint slot, float observation, float history, uint rays) {
    uint index = StatisticsIndex(slot);
    SurfelMoments m;
    m.longMean = asfloat(gSurfelStamp[index]);
    m.shortMean = asfloat(gSurfelStamp[index + 1u]);
    m.variance = asfloat(gSurfelStamp[index + 2u]);
    m.inconsistency = f16tof32(gSurfelStamp[index + 3u] >> 16u);
    float initial = rcp(history + 1.0f);
    float fast = max(initial, 0.22f);
    float delta = observation - m.shortMean;
    m.shortMean += fast * delta;
    // Weighted central moment, stable even on a nearly constant bright wall.
    m.variance = max(0.0f, (1.0f - fast) * (m.variance + fast * delta * delta));
    float difference = abs(m.shortMean - m.longMean) / (0.02f + sqrt(m.variance));
    m.inconsistency = history > 0.0f ? lerp(m.inconsistency, min(3.0f, difference), 0.15f) : 0.0f;
    float catchUp = smoothstep(0.45f, 1.2f, m.inconsistency);
    m.longMean = lerp(m.longMean, observation, max(initial, lerp(0.04f, fast, catchUp)));
    gSurfelStamp[index] = asuint(m.longMean);
    gSurfelStamp[index + 1u] = asuint(m.shortMean);
    gSurfelStamp[index + 2u] = asuint(m.variance);
    gSurfelStamp[index + 3u] = (f32tof16(m.inconsistency) << 16u) | rays;
    return m;
}

[numthreads(64, 1, 1)]
void RayHybridSurfelTraceCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= SURFEL_TOTAL_SLOTS)
        return;
    // Group equal slot numbers from adjacent hash cells. The first slot is
    // usually occupied and a 2/4-way time slice now takes a uniform branch.
    // Each slot keeps its original seed, stamp and output address.
    uint surfelIdx = (tid.x % SURFEL_HASH_CELLS) * SURFEL_SLOTS_PER_CELL +
                     tid.x / SURFEL_HASH_CELLS;

    uint frameStamp = max(gFrameRayCounts.x, 1u);
    uint stamp = gSurfelStamp[surfelIdx];
    SurfelData s = gSurfelIn[surfelIdx];
    // Keep the diagnostic count exact for time-sliced and expired slots.
    gSurfelStamp[StatisticsIndex(surfelIdx) + 3u] &= ~63u;
    if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE || s.posRadius.w <= 0.0f) {
        s.posRadius.w = 0.0f;
        s.normalWeight.w = 0.0f;
        gSurfelOut[surfelIdx] = s;
        return;
    }
    uint sliceCount = max(gLightMeta.y, 1u);
    float warmup = float(gSkyLayout.w);
    uint rayCount = ScheduledRays(surfelIdx, frameStamp);
    if (rayCount == 0u) {
        gSurfelOut[surfelIdx] = s;
        return;
    }

    float3 pos = s.posRadius.xyz;
    float3 normal = normalize(s.normalWeight.xyz);
    // The cache radius grows along with the cascade. It must not
    // move the ray through a close blocker when the camera recedes.
    float depthError = 0.0006f * abs(dot(pos - gCamPosCellSize.xyz, normal));
    // The AO bias can put the origin inside the lens at contact.
    // Respect depth precision but keep the offset within the receiver footprint.
    uint level = StoredCascade(s.posRadius.w, gCamPosCellSize.w);
    bool lensReceiver = level == LENS_LEVEL;
    float offset = lensReceiver ? min(gSkyGroundBias.w, 0.035f * s.posRadius.w) : gSkyGroundBias.w;
    float bias = max(depthError, offset);
    float3 origin = pos + normal * bias;

    float confidence = 0.0f, variance = 0.0f;
    float3 neighbors = 0.0f;
    if (gLightMeta.z != 0u) {
        // Filter history in the allocation grid even after camera motion.
        neighbors = LookupSurfelGrid(pos, normal, level, frameStamp, surfelIdx, confidence, variance);
    }
    // Use the same input pool as the spatial filter. Compare both local variance
    // and center residual to the local scale so a bright edge keeps its rays.
    float mean = Luminance(neighbors);
    float residual = Luminance(s.radianceAge.rgb) - mean;
    float tolerance = 0.025f + 0.20f * mean;
    // Stratify the cosine disk and rotate a stable per-surfel pattern over
    // time. A small emissive patch should not receive a cluster of rays
    // from the same batch. Advance the low-discrepancy sequence per
    // scheduled update, including when most slots skip a frame.
    uint seed = PcgHash(surfelIdx);
    float phase = s.normalWeight.w < warmup ? -1.0f - s.normalWeight.w
                                            : float((frameStamp / sliceCount) & 4095u);
    float radialShift = frac(NextFloat01(seed) + phase * 0.75487767f);
    float rotation = frac(NextFloat01(seed) + phase * 0.56984029f);
    float3 sunDir = normalize(gSunDirIntensity.xyz);
    float3 sunRad = gSunColorBounce.rgb * gSunDirIntensity.w;
    float feedbackLimit = saturate(gSunColorBounce.w);
    float maxRad = max(gSkyHorizonMax.w, 1.0f);
    uint matCount = max(gFrameRayCounts.w, 1u);

    uint pathSeed = PcgHash(surfelIdx + PcgHash(frameStamp));
    float3 irradAccum = SampleEmitter(origin, normal, bias, rayCount, seed, phase);
    bool sampleSky = gSkyboxInfo.x > 0.0f && gSkyboxInfo.z > 0.0f;
    float skyAux = 0.0f;
    if (sampleSky)
        irradAccum += SampleSky(origin, normal, bias, rayCount, PcgHash(pathSeed ^ 0x68bc21ebu), skyAux);
    float3 peakEmission = 0;
    float emissionSum = 0;
    Guide guide = LoadGuide(surfelIdx, s.normalWeight.w);
    [loop]
    for (uint r = 0u; r < rayCount; ++r) {
        float u1 = (float(r) + radialShift) / float(rayCount);
        float u2 = frac(rotation + float(reversebits(r)) * (1.0f / 4294967296.0f));
        uint bin;
        float inverseDensity = GuideDirection(guide, u1, u2, bin);
        float3 dir = SampleCosineHemisphere(normal, u1, u2);
        float3 li = 0.0f;
        float3 emission = 0.0f;
        float3 throughput = 1.0f;
        float3 rayOrigin = origin;
        float rayBias = bias;
        // The cache contains camera-visible surfaces. If a diffuse hit has
        // no history, continue until a source or cache hit, up to four
        // segments. A covered black surface must stay black.
        const uint maxSegments = 4u;
        [loop]
        for (uint segment = 0u; segment < maxSegments; ++segment) {
            bool bent;
            TraceHit hit = TraceDiffuseSegment(rayOrigin, dir, rayBias, throughput, bent);
            if (!hit.hit) {
                float3 sky = EvaluateSkyRadiance(dir);
                if (sampleSky && segment == 0u && !bent) {
                    float luma = Luminance(sky);
                    float ratio = SkyRelativePdf(luma, skyAux + luma);
                    sky *= float(rayCount) / (float(rayCount) + ratio);
                }
                li += throughput * sky;
                break;
            }

            uint triId = hit.primitive;
            uint i0 = gIndices[triId * 3u + 0u];
            uint i1 = gIndices[triId * 3u + 1u];
            uint i2 = gIndices[triId * 3u + 2u];
            float3 p0 = gPositions[i0].xyz;
            float3 p1 = gPositions[i1].xyz;
            float3 p2 = gPositions[i2].xyz;
            float w0 = max(0.0f, 1.0f - hit.bary.x - hit.bary.y);
            float3 hitN = gNormals[i0].xyz * w0 + gNormals[i1].xyz * hit.bary.x +
                          gNormals[i2].xyz * hit.bary.y;
            if (dot(hitN, hitN) < 1e-6f)
                hitN = cross(p1 - p0, p2 - p0);
            hitN = normalize(hitN);
            if (dot(hitN, dir) > 0.0f)
                hitN = -hitN;

            float3 hitPos = rayOrigin + dir * hit.t;
            uint matIdx = min(gTriMaterial[triId], matCount - 1u);
            SurfelMaterialGpu mat = gMaterials[matIdx];
            float3 hitAlbedo = saturate(mat.albedoOpacity.rgb);
            uint matFlags = uint(mat.emissionFlags.w + 0.5f);
            if (gAtlasInfo.z != 0u && (matFlags & 1u) != 0u) {
                float2 hitUv = float2(gPositions[i0].w, gNormals[i0].w) * w0 +
                               float2(gPositions[i1].w, gNormals[i1].w) * hit.bary.x +
                               float2(gPositions[i2].w, gNormals[i2].w) * hit.bary.y;
                hitAlbedo *= SampleAtlasLinearRgba(mat.atlasRect.xy + frac(hitUv) * mat.atlasRect.zw).rgb;
            }
            float hitBias = max(gSkyGroundBias.w, hit.t * 0.002f);

            float3 emitted = throughput * BoundedEmission(mat);
            if (segment == 0u && !bent && hit.t > 2.0f * bias && any(emitted > 0.0f)) {
                float ratio = CosineToLightPdf(normal, dir, cross(p1 - p0, p2 - p0),
                                               hit.t * hit.t, rayCount);
                // Complementary power-heuristic weight for the cosine hit.
                emitted *= 1.0f - rcp(1.0f + ratio * ratio);
            } else {
                emission += emitted;
            }
            li += emitted;
            // Integrate the broad reflected return into the irradiance
            // estimate. A texture tints the base, not the dielectric lobe.
            if (mat.glass.w == 0.0f) {
                float dielectric = (1.0f - mat.glass.x) * mat.glass.y;
                hitAlbedo += DielectricReturn(dielectric, mat.glass.z, saturate(-dot(hitN, dir)));
            }
            // The sum of diffuse and dielectric returns cannot exceed the
            // incoming flux, even for an over-bright texture or a grazing hit.
            throughput *= saturate(hitAlbedo);
            if (!any(throughput > 0.0f))
                break;

            float nl = dot(hitN, sunDir);
            if (gSunDirIntensity.w > 0.0f && nl > 0.0f) {
                float3 visibility = LightTransmission(hitPos + hitN * hitBias, sunDir, hitBias, 10000.0f);
                li += visibility * throughput * SURFEL_INV_PI * sunRad * nl;
            }
            li += EvaluateAnalyticLightsAtHit(hitPos, hitN, throughput, hitBias);

            if (feedbackLimit <= 0.0f)
                break;
            float support;
            float3 cachedBounce = LookupBounce(hitPos, hitN, frameStamp, support);
            if (support > 0.0f) {
                // Blend uncertain fringe hits with a traced continuation.
                // Split the throughput exactly once. A valid black result
                // occludes the path, as does a fully covered surface.
                float reuse = smoothstep(0.0f, 0.18f, support);
                if (segment + 1u == maxSegments || !any(cachedBounce > 0.0f))
                    reuse = 1.0f;
                // Cap the whole path by a scalar to preserve color ratios.
                float peakWeight = max(throughput.r, max(throughput.g, throughput.b));
                float feedback = min(1.0f, feedbackLimit / max(peakWeight, 1e-6f));
                li += throughput * (reuse * feedback) * cachedBounce;
                if (reuse >= 1.0f)
                    break;
                throughput *= 1.0f - reuse;
            }
            if (segment + 1u == maxSegments || gLightMeta.z == 0u)
                break;
            rayOrigin = hitPos + hitN * hitBias;
            rayBias = hitBias;
            // Give every continuation its own cosine direction.
            uint continuationSeed = PcgHash(pathSeed ^ (r + 1u + segment * rayCount));
            float radial = NextFloat01(continuationSeed);
            float angle = NextFloat01(continuationSeed);
            dir = SampleCosineHemisphere(hitN, radial, angle);
        }
        // Firefly clamp
        float lum = Luminance(li);
        float scale = min(1.0f, maxRad / max(lum, 1e-6f));
        if (gSkyLayout.z != 0u)
            TrainGuide(surfelIdx, bin, lum * scale);
        // Keep both complementary MIS weights in the original cosine measure.
        // Only the hemisphere estimator changes proposal, after the radiance clamp.
        scale *= inverseDensity;
        emission *= scale;
        emissionSum += Luminance(emission);
        if (Luminance(emission) > Luminance(peakEmission))
            peakEmission = emission;
        irradAccum += max(li * scale, 0.0f);
    }

    // Bound a lone emitter hit outside the MIS pair (e.g. a continuation).
    // Repeated hits, cold starts and non-emissive light retain full energy.
    float oldW = s.normalWeight.w;
    float peak = Luminance(peakEmission);
    if (oldW >= 2.0f && rayCount > 1u && peak > 0.9f * emissionSum) {
        float limit = float(rayCount) * max(0.2f, 3.0f * Luminance(s.radianceAge.rgb));
        irradAccum -= peakEmission * saturate(1.0f - limit / max(peak, 1e-6f));
    }
    float3 sampleIrrad = irradAccum / float(rayCount);
    // Detect a local lighting step (moving blocker or emitter) only after
    // two independent updates agree. A single firefly cannot flush history.
    if (oldW >= 6.0f && !lensReceiver) {
        uint rawIndex = RawIrradianceIndex(surfelIdx);
        float3 last = float3(UnpackHalf2(gSurfelStamp[rawIndex]),
                             f16tof32(gSurfelStamp[rawIndex + 1u]));
        float3 a = sampleIrrad - s.radianceAge.rgb;
        float3 b = last - s.radianceAge.rgb;
        float sigma = sqrt(asfloat(gSurfelStamp[StatisticsIndex(surfelIdx) + 2u]));
        float threshold = 0.06f + 0.55f * Luminance(s.radianceAge.rgb) + 1.25f * sigma;
        if (dot(a, b) > 0.9f * length(a) * length(b) &&
            min(Luminance(abs(a)), Luminance(abs(b))) > threshold) {
            oldW = 1.0f;
            s.radianceAge.rgb = last;
            gSurfelStamp[StatisticsIndex(surfelIdx)] = asuint(Luminance(last));
            gSurfelStamp[StatisticsIndex(surfelIdx) + 1u] = asuint(Luminance(last));
            gSurfelStamp[StatisticsIndex(surfelIdx) + 2u] = 0u;
            gSurfelStamp[StatisticsIndex(surfelIdx) + 3u] = 0u;
        }
    }
    // Capture before MSME and neighbor sharing. Unscheduled slots keep their last batch.
    float3 raw = clamp(sampleIrrad, 0.0f, 65504.0f);
    gSurfelStamp[RawIrradianceIndex(surfelIdx)] = PackHalf2(raw.rg);
    gSurfelStamp[RawIrradianceIndex(surfelIdx) + 1u] = f32tof16(raw.b);
    SurfelMoments moments = UpdateMoments(surfelIdx, Luminance(sampleIrrad), oldW, rayCount);
    // Smooth history rather than the new ray batch. Mixing neighbors into
    // the observation and then applying the EMA attenuates a new bounce twice.
    float maxHist = max(float(gFrameRayCounts.z), 1.0f);
    float newW = min(oldW + 1.0f, maxHist);
    // Let indirect bounces propagate at full speed while the cache fills.
    // Once mature, average independent batches per update. A persistent
    // gradient on a curved receiver is not a change in lighting.
    float slices = float(min(sliceCount, 4u));
    float decay = lerp(slices, 1.0f, smoothstep(8.0f, 16.0f, oldW));
    float noise = saturate(sqrt(moments.variance) / (0.05f + moments.longMean));
    float change = smoothstep(0.45f, 1.2f, moments.inconsistency);
    float rate = lerp(0.08f, 0.035f, noise * smoothstep(4.0f, 12.0f, oldW));
    rate = lerp(rate, 0.25f, change);
    float alpha = max(1.0f / newW, 1.0f - pow(1.0f - rate, decay));
    // Each update can propagate only one additional cached bounce. A
    // running mean locks in the first, single-bounce observation for too
    // long in enclosed rooms. Relax the feedback iteration while warming
    // up, then return to the variance-based estimator. Weights still sum
    // to one and a constant radiance remains a fixed point.
    if (gBvhInfo.w > 0u && !lensReceiver && gLightMeta.z != 0u)
        alpha = max(alpha, 0.35f * (1.0f - smoothstep(8.0f, 18.0f, oldW)));
    // Borrow more on noisy flat patches, less across spatial gradients or a
    // sustained lighting change. Neighbor radiance comes from the read pool.
    float lowSampleWeight = saturate(4.0f / float(rayCount));
    float spatialError = variance + residual * residual;
    float agreement = (tolerance * tolerance + moments.variance) /
                      (tolerance * tolerance + moments.variance + spatialError);
    float shareW = confidence * lowSampleWeight * lowSampleWeight *
                   lerp(0.06f, 0.55f, noise) * agreement * (1.0f - change);
    // Do not diffuse a bright neighbor across a persistent shadow edge.
    if (gBvhInfo.w != 0u && oldW >= 2.0f)
        shareW *= 1.0f - 0.8f * smoothstep(1.0f, 2.0f, -residual / tolerance);
    // Do not feed a blurred caustic back into neighboring receivers.
    float3 history = lerp(s.radianceAge.rgb, neighbors, lensReceiver ? 0.0f : alpha * shareW);
    float3 blended = lerp(history, sampleIrrad, alpha);

    s.normalWeight = float4(normal, newW);
    s.radianceAge = float4(blended, float(frameStamp));
    gSurfelOut[surfelIdx] = s;
}

// ============================================================================
// Kernel 3: Screen-Space Smooth Surfel Gathering
// ============================================================================
#elif defined(MDS_SURFEL_SAMPLE)

BIND(0) cbuffer SurfelSampleParams : register(b0) {
    float4 gViewInvRow0;
    float4 gViewInvRow1;
    float4 gViewInvRow2;
    float4 gViewInvRow3;
    float4 gCamPosCellSize; // xyz = camera world pos, w = base cell size
    float4 gCameraFov;      // xy = tanHalfFov, z = cascade start, w = emitter and glass mask
    uint4 gDimsFrame;       // xy = size, z = frameStamp, w = SurfelDebugView
};

BIND(3) StructuredBuffer<SurfelData> gSurfelIn : register(t3);
BIND(4) StructuredBuffer<uint> gSurfelStamp : register(t4);
BIND(5) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gRawGiOut : register(u5);
// The temporal pass overwrites this frame's record. Use its spare word
// for the fraction of the footprint actually traced in this frame.
BIND(6) RWStructuredBuffer<HybridGiHistory> gSampleHistory : register(u6);

float GatherWeight(float3 worldPos, float3 worldN, SurfelData sd, uint cascade,
                   float cellSize, float footprint, float distanceSq) {
    float w = SurfelWeight(worldPos, worldN, sd);
    // Shrinking the projection must not leave a pixel with a single noisy
    // measurement. Keep coplanar support for a sub-cell disk, and fade the
    // extra cold-cache support with age. Never widen a glass caustic.
    float shrink = saturate((0.95f - sd.posRadius.w / cellSize) / 0.35f);
    if (cascade != LENS_LEVEL && (sd.normalWeight.w < 12.0f || shrink > 0.0f)) {
        float wide = CacheNeighborWeight(worldPos, worldN, sd, cellSize, true);
        float prior = 1.0f - smoothstep(2.0f, 12.0f, sd.normalWeight.w);
        float taper = 1.0f - smoothstep(0.25f, 0.95f * 0.95f, distanceSq);
        w = lerp(w, max(w, wide * taper), max(prior * footprint, shrink));
    }
    return w;
}

// SurfelDebugView values shared with scene_display_options.hpp.
static const uint DEBUG_VARIANCE = 1u;
static const uint DEBUG_RAYS = 2u;
static const uint DEBUG_CONTRIBUTORS = 3u;
static const uint DEBUG_FRESHNESS = 4u;
static const uint DEBUG_RAW_DISKS = 5u;

static const uint DEBUG_ACCUMULATED_DISKS = 6u;
static const uint DEBUG_ID_DISKS = 7u;
static const uint DEBUG_LIFECYCLE = 8u;
static const uint DEBUG_GI_ONLY = 9u;
static const uint DEBUG_COVERAGE = 10u;

float4 DisplayIrradiance(float3 rgb) {
    float3 srgb = lerp(12.92f * rgb, 1.055f * pow(max(rgb, 0.0f), 1.0f / 2.4f) - 0.055f,
                       step(0.0031308f, rgb));
    return float4(saturate(srgb), 1.0f);
}

// Measure compact, traced support before repair, screen filtering or cascade
// blending. Count each occupied level independently, including a retiring grid.
float4 CoverageHeat(float3 pos, float3 normal, uint frame) {
    float total = 0.0f, strongestLevel = 0.0f, strongestPoint = 0.0f;
    [loop]
    for (uint level = 0u; level <= LENS_LEVEL; ++level) {
        float size = CascadeCellSize(gCamPosCellSize.w, level);
        float3 coord = pos / size;
        float support = 0.0f;
        [loop]
        for (uint i = 0u; i < 27u; ++i) {
            int3 cell = int3(floor(coord)) + int3(i % 3u, (i / 3u) % 3u, i / 9u) - 1;
            float3 d = max(0.0f, abs(float3(cell) + 0.5f - coord) - 0.5f);
            if (dot(d, d) >= 0.95f * 0.95f)
                continue;
            uint base = HashSurfelCell(cell, level) * SURFEL_SLOTS_PER_CELL;
            [unroll]
            for (uint j = 0u; j < SURFEL_SLOTS_PER_CELL; ++j) {
                uint slot = base + j;
                uint stamp = gSurfelStamp[slot];
                if (!stamp || frame - stamp > SURFEL_MAX_AGE)
                    continue;
                SurfelData s = gSurfelIn[slot];
                if (s.normalWeight.w <= 0.5f || !OwnsSurfel(s, cell, size))
                    continue;
                float w = SurfelWeight(pos, normal, s) * Residency(frame - stamp);
                support += w;
                strongestPoint = max(strongestPoint, w);
            }
        }
        strongestLevel = max(strongestLevel, support);
        total += support;
    }
    if (total < 0.001f)
        return float4(1.0f, 0.03f, 0.02f, 1.0f);
    float coverage = min(total, 2.0f * strongestPoint);
    float3 color = lerp(float3(0.05f, 0.25f, 1.0f), float3(0.12f, 0.85f, 0.42f),
                        smoothstep(0.05f, 0.55f, coverage));
    color = lerp(color, float3(1.0f, 0.60f, 0.04f), smoothstep(1.75f, 3.5f, total));
    return float4(lerp(color, float3(0.95f, 0.12f, 1.0f),
                       smoothstep(0.12f, 0.5f, total - strongestLevel)), 1.0f);
}


// Resolve one owner before shading. Search the resident grids, not the
// camera's current LOD, so a frozen cache remains inspectable during a dolly.
void FindSurfelDisk(float3 worldPos, float3 worldN, uint frameStamp, uint level,
                    inout float best, inout uint owner) {
    const float radius = 0.14f;
    const float thickness = 0.04f;
    const float extent = 0.95f * sqrt(radius * radius + thickness * thickness);
    float size = CascadeCellSize(gCamPosCellSize.w, level);
    float3 coord = worldPos / size;
    int3 lo = int3(floor(coord - extent));
    int3 hi = int3(floor(coord + extent));
    [loop]
    for (int z = lo.z; z <= hi.z; ++z) {
        [loop]
        for (int y = lo.y; y <= hi.y; ++y) {
            [loop]
            for (int x = lo.x; x <= hi.x; ++x) {
                int3 cell = int3(x, y, z);
                uint base = HashSurfelCell(cell, level) * SURFEL_SLOTS_PER_CELL;
                [unroll]
                for (uint i = 0u; i < SURFEL_SLOTS_PER_CELL; ++i) {
                    uint slot = base + i;
                    uint stamp = gSurfelStamp[slot];
                    if (stamp == 0u || frameStamp - stamp > SURFEL_MAX_AGE)
                        continue;
                    SurfelData s = gSurfelIn[slot];
                    if ((s.normalWeight.w <= 0.5f && gDimsFrame.w <= DEBUG_ACCUMULATED_DISKS) ||
                        !OwnsSurfel(s, cell, size) || dot(worldN, s.normalWeight.xyz) < 0.85f)
                        continue;
                    float3 delta = (worldPos - s.posRadius.xyz) / s.posRadius.w;
                    float height = dot(delta, s.normalWeight.xyz);
                    float r2 = dot(delta, delta) - height * height;
                    if (abs(height) > thickness || r2 >= best)
                        continue;
                    // Contract outgoing disks without blending colors. Keep a
                    // small marker for the full retirement period in Lifecycle.
                    float scale = 1.0f - smoothstep(0.0f, 8.0f, float(frameStamp - stamp));
                    float age = float(frameStamp - gSurfelStamp[SURFEL_BIRTH + slot]);
                    scale *= lerp(0.5f, 1.0f, smoothstep(0.0f, 4.0f, age));
                    if (gDimsFrame.w == DEBUG_LIFECYCLE)
                        scale = max(scale, 0.35f);
                    if (r2 < radius * radius * scale * scale) {
                        best = r2;
                        owner = slot;
                    }
                }
            }
        }
    }
}

float4 SurfelDisk(float3 worldPos, float3 worldN, uint frameStamp) {
    float best = 1.0f;
    uint owner = SURFEL_TOTAL_SLOTS;
    [loop]
    for (uint level = 0u; level <= LENS_LEVEL; ++level)
        FindSurfelDisk(worldPos, worldN, frameStamp, level, best, owner);
    if (owner == SURFEL_TOTAL_SLOTS)
        return float4(0.035f, 0.035f, 0.035f, 1.0f);
    uint birth = gSurfelStamp[SURFEL_BIRTH + owner];
    if (gDimsFrame.w == DEBUG_ID_DISKS) {
        // A recycled slot represents a different world anchor.
        uint id = PcgHash(owner ^ PcgHash(birth));
        return float4(0.20f + 0.80f * float3(uint3(id, id >> 8u, id >> 16u) & 255u) / 255.0f, 1.0f);
    }
    if (gDimsFrame.w == DEBUG_LIFECYCLE) {
        if (gSurfelStamp[owner] != frameStamp)
            return float4(1.0f, 0.19f, 0.13f, 1.0f);  // retained after losing coverage
        if (gSurfelIn[owner].normalWeight.w <= 0.5f)
            return float4(0.57f, 0.57f, 0.57f, 1.0f); // awaiting first ray
        if (frameStamp - birth < 4u)
            return float4(1.0f, 0.78f, 0.10f, 1.0f); // newly traced
        if ((gSurfelStamp[StatisticsIndex(owner) + 3u] & 63u) == 0u)
            return float4(0.18f, 0.52f, 1.0f, 1.0f);  // reusing history
        return float4(0.17f, 0.88f, 0.39f, 1.0f);     // updated
    }
    float3 rgb = gSurfelIn[owner].radianceAge.rgb;
    if (gDimsFrame.w == DEBUG_RAW_DISKS) {
        uint index = RawIrradianceIndex(owner);
        rgb = float3(UnpackHalf2(gSurfelStamp[index]), f16tof32(gSurfelStamp[index + 1u]));
    }
    return DisplayIrradiance(rgb);
}

void AccumulateCascade(float3 worldPos, float3 worldN, uint cascade, float baseCellSize,
                       uint frameStamp, inout float3 irradSum, inout float wSum,
                       inout float weightSq, inout float fresh, bool repair = false) {
    float cellSize = CascadeCellSize(baseCellSize, cascade);
    float3 coord = worldPos / cellSize;
    int3 baseCell = int3(floor(coord));
    float footprint = cascade == 0u
                          ? GrazingFootprint(dot(normalize(worldPos - gCamPosCellSize.xyz), worldN))
                          : 1.0f;
    float planeLimit = 0.06f + 0.5f * dot(abs(worldN), float3(1, 1, 1));
    [loop]
    for (int oz = -1; oz <= 1; ++oz) {
        [loop]
        for (int oy = -1; oy <= 1; ++oy) {
            [loop]
            for (int ox = -1; ox <= 1; ++ox) {
                int3 cell = baseCell + int3(ox, oy, oz);
                // Reject whole buckets only when no point in the unit
                // cube can be inside this kernel's support.
                float3 delta = float3(cell) + 0.5f - coord;
                float3 nearest = max(abs(delta) - 0.5f, 0.0f);
                if (repair ? abs(dot(worldN, delta)) > planeLimit
                           : dot(nearest, nearest) > 0.95f * 0.95f)
                    continue;
                uint cellIdx = HashSurfelCell(cell, cascade);
                uint baseSlot = cellIdx * SURFEL_SLOTS_PER_CELL;
                [unroll]
                for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
                    uint slot = baseSlot + s;
                    uint stamp = gSurfelStamp[slot];
                    if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE)
                        continue;
                    SurfelData sd = gSurfelIn[slot];
                    if (sd.normalWeight.w <= 0.5f || !OwnsSurfel(sd, cell, cellSize))
                        continue;
                    float distanceSq = dot(nearest, nearest);
                    float w = repair ? CacheNeighborWeight(worldPos, worldN, sd, cellSize, true)
                                     : GatherWeight(worldPos, worldN, sd, cascade, cellSize,
                                                    footprint, distanceSq);
                    if (w <= 0.0f)
                        continue;
                    // Estimate uncertainty of the accumulated mean, not raw
                    // luminance. Keep real high-contrast and glass features.
                    float reliability = Residency(frameStamp - stamp);
                    if (cascade != LENS_LEVEL && sd.normalWeight.w > 1.0f) {
                        uint index = StatisticsIndex(slot);
                        float mean = asfloat(gSurfelStamp[index]);
                        float variance = asfloat(gSurfelStamp[index + 2u]);
                        float change = f16tof32(gSurfelStamp[index + 3u] >> 16u);
                        float error = variance / (sd.normalWeight.w * (0.05f + mean) * (0.05f + mean));
                        reliability *= max(0.25f, rcp(1.0f + error + 0.5f * change));
                    }
                    w *= reliability;
                    if (w > 0.0f) {
                        float3 sampleValue = sd.radianceAge.rgb;
                        if (gDimsFrame.w == DEBUG_VARIANCE)
                            sampleValue.x = asfloat(gSurfelStamp[StatisticsIndex(slot) + 2u]);
                        if (gDimsFrame.w == DEBUG_RAYS)
                            sampleValue.x = float(gSurfelStamp[StatisticsIndex(slot) + 3u] & 63u);
                        // Store the compact/repair cross term in the unused green
                        // channel so a slot visited by both counts exactly once.
                        if (gDimsFrame.w == DEBUG_CONTRIBUTORS && repair)
                            sampleValue.y = distanceSq > 0.95f * 0.95f ? 0.0f :
                                reliability * GatherWeight(worldPos, worldN, sd, cascade, cellSize, footprint, distanceSq);
                        irradSum += w * sampleValue;
                        wSum += w;
                        weightSq += w * w;
                        if (sd.radianceAge.w == float(frameStamp))
                            fresh += w;
                    }
                }
            }
        }
    }
}

struct GiEstimate {
    float3 rgb;
    float confidence;
    float fresh;
};

GiEstimate GatherLevel(float3 worldPos, float3 worldN, uint cascade, uint frameStamp) {
    float3 irradSum = float3(0.0f, 0.0f, 0.0f);
    float wSum = 0.0f;
    float weightSq = 0.0f, fresh = 0.0f;
    AccumulateCascade(worldPos, worldN, cascade, gCamPosCellSize.w, frameStamp, irradSum,
                      wSum, weightSq, fresh);
    // Effective number of independent donors, (sum w)^2 / sum(w^2).
    // A single fringe sample should not get the same authority as a
    // well-covered patch. Reconstruct weak support with coplanar taps.
    float effective = wSum * wSum / max(weightSq, 1e-8f);
    float target = lerp(0.75f, 0.5f, saturate(effective - 1.0f));
    float confidence = saturate(wSum / target);
    if (wSum < target) {
        float3 nearby = 0.0f;
        float support = 0.0f, supportSq = 0.0f, repairFresh = 0.0f;
        AccumulateCascade(worldPos, worldN, cascade, gCamPosCellSize.w, frameStamp,
                          nearby, support, supportSq, repairFresh, true);
        float gain = (target - wSum) / max(target, support);
        irradSum += nearby * gain;
        wSum += support * gain;
        fresh += repairFresh * gain;
        // Both kernels can visit the same slot. Do not count it twice.
        float donors = support * support / max(supportSq, 1e-8f);
        if (gDimsFrame.w == DEBUG_CONTRIBUTORS) {
            float combinedSq = weightSq + gain * (2.0f * nearby.y + gain * supportSq);
            effective = wSum * wSum / max(combinedSq, 1e-8f);
        }
        confidence = max(confidence, saturate(support / target) * saturate(0.5f * donors));
    }

    GiEstimate result;
    result.rgb = irradSum / max(wSum, 1e-4f);
    if (gDimsFrame.w == DEBUG_CONTRIBUTORS)
        result.rgb.x = effective;
    result.confidence = wSum > 1e-4f ? confidence : 0.0f;
    result.fresh = saturate(fresh / max(wSum, 1e-4f));
    return result;
}

[numthreads(8, 8, 1)]
void RayHybridSurfelSampleCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFrame.x || tid.y >= gDimsFrame.y)
        return;

    int2 p = int2(tid.xy);
    if (gDimsFrame.w == DEBUG_GI_ONLY) {
        float4 resolved = gGlassOrResolvedGi.Load(int3(p, 0));
        gRawGiOut[p] = DisplayIrradiance(resolved.a > 0.0f ? resolved.rgb : 0.0f);
        return;
    }
    uint gbW = gDimsFrame.x;
    uint gbH = gDimsFrame.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFrame.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float linearDepth = gGBuffer4.Load(int3(gbP, 0)).x;
    if (linearDepth <= 0.0f) {
        gRawGiOut[p] = float4(0.0f, 0.0f, 0.0f, gDimsFrame.w != 0u ? 1.0f : 0.0f);
        return;
    }

    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraFov.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));

    uint frameStamp = max(gDimsFrame.z, 1u);
    float contact;
    if (gDimsFrame.w == DEBUG_COVERAGE) {
        gRawGiOut[p] = CoverageHeat(worldPos, worldN, frameStamp);
        return;
    }
    if (gDimsFrame.w >= DEBUG_RAW_DISKS && gDimsFrame.w <= DEBUG_LIFECYCLE) {
        gRawGiOut[p] = SurfelDisk(worldPos, worldN, frameStamp);
        return;
    }
    uint other;
    float blend;
    uint cascade = SurfaceCascade(gbP, gbSize, viewPos, viewN, gCameraFov.xy,
                                  gCamPosCellSize.w, gCameraFov.z, gCameraFov.w > 0.5f,
                                  contact, other, blend);
    GiEstimate result = GatherLevel(worldPos, worldN, cascade, frameStamp);
    if (cascade >= DETAIL_LEVEL && result.confidence <= 0.0f)
        result = GatherLevel(worldPos, worldN, 0u, frameStamp);
    // Outside the band only query a neighboring level to fill holes
    // left by camera motion. Try the coarser grid first when available.
    if (cascade < DETAIL_LEVEL && blend == 0.0f && result.confidence == 0.0f) {
        other = cascade < 4u ? cascade + 1u : cascade - 1u;
        blend = 1.0f;
    }
    if (blend > 0.0f) {
        GiEstimate adjacent = GatherLevel(worldPos, worldN, other, frameStamp);
        float t = BlendWeight(result.confidence, adjacent.confidence, blend);
        if (gDimsFrame.w == DEBUG_CONTRIBUTORS) {
            // Cascades have disjoint donors and independently normalized weights.
            float a = (1.0f - t) * (1.0f - t) / max(result.rgb.x, 1e-6f);
            float b = t * t / max(adjacent.rgb.x, 1e-6f);
            result.rgb.x = rcp(a + b);
        } else {
            result.rgb = lerp(result.rgb, adjacent.rgb, t);
        }
        result.fresh = lerp(result.fresh, adjacent.fresh, t);
        result.confidence = lerp(result.confidence, adjacent.confidence, t);
        if (result.confidence == 0.0f && cascade > 0u && cascade < 4u)
            result = GatherLevel(worldPos, worldN, 2u * cascade - other, frameStamp);
    }
    if (gDimsFrame.w != 0u) {
        // Weighted local measurements. A skipped surfel contributes zero rays.
        float value = gDimsFrame.w == DEBUG_FRESHNESS ? result.fresh : result.rgb.x;
        if (gDimsFrame.w == DEBUG_VARIANCE)
            value = log2(1.0f + 1024.0f * value) / 10.0f;
        if (gDimsFrame.w == DEBUG_RAYS)
            value = log2(1.0f + value) / log2(33.0f);
        if (gDimsFrame.w == DEBUG_CONTRIBUTORS)
            value /= 12.0f;
        float3 heat = lerp(float3(0.02f, 0.06f, 0.18f), float3(0.0f, 0.75f, 0.78f),
                           saturate(2.0f * value));
        heat = lerp(heat, float3(1.0f, 0.91f, 0.24f), saturate(2.0f * value - 1.0f));
        gRawGiOut[p] = float4(result.confidence > 0.0f ? heat : 0.0f, 1.0f);
        return;
    }
    gSampleHistory[tid.y * gDimsFrame.x + tid.x].reserved = asuint(result.fresh);
    gRawGiOut[p] = result.confidence > 0.0f
                       ? float4(clamp(result.rgb, 0.0f, 65504.0f), result.confidence)
                       : 0.0f;
}

// ============================================================================
// Kernel 4: GI SVGF Temporal Reprojection + Moments + Variance Bootstrap
// ============================================================================
#elif defined(MDS_GI_SVGF_TEMPORAL)

BIND(0) cbuffer GiSvgfTemporalParams : register(b0) {
    float4 gViewInvRow0;
    float4 gViewInvRow1;
    float4 gViewInvRow2;
    float4 gViewInvRow3;
    float4 gPrevViewRow0;
    float4 gPrevViewRow1;
    float4 gPrevViewRow2;
    float4 gPrevViewRow3;
    float4 gPrevViewProjRow0;
    float4 gPrevViewProjRow1;
    float4 gPrevViewProjRow2;
    float4 gPrevViewProjRow3;
    float4 gCameraParams;   // x tanHalfFovX, y tanHalfFovY, z depthRel, w normalDot
    float4 gTemporalParams; // x maxHistory, y alphaMin, z time slices
    uint4 gDimsFlags;       // x width, y height, z reuseHistory, w bypassSvgf
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) Texture2D<float4> gRawGiIn : register(t3);
BIND(4) StructuredBuffer<HybridGiHistory> gPrevGiHistory : register(t4);
BIND(5) RWStructuredBuffer<HybridGiHistory> gCurrGiHistory : register(u5);
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGiAtrousInit : register(u6);
BIND(7) Texture2D<float4> gMotionVectors : register(t7);

uint PixelIndex(int2 p) {
    return uint(p.y) * gDimsFlags.x + uint(p.x);
}

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsFlags.x) && p.y < int(gDimsFlags.y);
}

float4 UnpackHistoryRgbCov(HybridGiHistory h) {
    return float4(UnpackHalf2(h.rgbRG), UnpackHalf2(h.rgbBCov));
}

[numthreads(8, 8, 1)]
void RayHybridGiSvgfTemporalCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFlags.x || tid.y >= gDimsFlags.y)
        return;

    int2 p = int2(tid.xy);
    uint idx = PixelIndex(p);
    uint gbW = gDimsFlags.x;
    uint gbH = gDimsFlags.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFlags.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 raw = gRawGiIn.Load(int3(p, 0));
    float linearDepth = gGBuffer4.Load(int3(gbP, 0)).x;

    if (linearDepth <= 0.0f) {
        HybridGiHistory emptyH;
        emptyH.rgbRG = 0u;
        emptyH.rgbBCov = 0u;
        emptyH.mean = 0.0f;
        emptyH.secondMoment = 0.0f;
        emptyH.historyLen = 0.0f;
        emptyH.linearDepth = 0.0f;
        emptyH.packedWorldNormal = 0u;
        emptyH.reserved = 0u;
        gCurrGiHistory[idx] = emptyH;
        gGiAtrousInit[p] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }

    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraParams.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));

    float fresh = gTemporalParams.z > 1.0f ? asfloat(gCurrGiHistory[idx].reserved) : 1.0f;
    float3 rgb = max(raw.rgb, 0.0f);
    float cov = saturate(raw.a);
    float lum = Luminance(rgb);
    float m1 = lum;
    float m2 = lum * lum;
    float historyLen = (cov > 0.01f) ? 1.0f : 0.0f;

    bool bypass = ((gDimsFlags.w & 1u) != 0u);
    bool hasMotionVectors = ((gDimsFlags.w & 2u) != 0u);
    if (!bypass && gDimsFlags.z != 0u) {
        float2 prevUv = float2(-1.0f, -1.0f);
        float prevExpectedZ = -1.0f;
        bool validReproj = false;
        float objectMotion = 0.0f;
        if (hasMotionVectors) {
            float4 mv = gMotionVectors.Load(int3(gbP, 0));
            if (mv.a > 0.5f && mv.z > 1e-4f) {
                float2 currUv = (float2(gbP) + 0.5f) / float2(gbSize);
                prevUv = currUv + mv.xy;
                prevExpectedZ = mv.z;
                validReproj = true;
                // Subtract camera-only reprojection before testing object motion.
                float4 clip = TransformPointRowMajor4(worldPos, gPrevViewProjRow0,
                                                       gPrevViewProjRow1, gPrevViewProjRow2,
                                                       gPrevViewProjRow3);
                float2 cameraUv = clip.xy / max(clip.w, 1e-4f) * float2(0.5f, -0.5f) + 0.5f;
                objectMotion = smoothstep(1.0f, 5.0f, length((cameraUv - prevUv) * float2(gbSize)));
            }
        }
        if (!validReproj) {
            float4 prevClip = TransformPointRowMajor4(worldPos, gPrevViewProjRow0,
                                                      gPrevViewProjRow1, gPrevViewProjRow2,
                                                      gPrevViewProjRow3);
            float3 prevViewPos = TransformPointRowMajor(worldPos, gPrevViewRow0, gPrevViewRow1,
                                                        gPrevViewRow2, gPrevViewRow3);
            prevExpectedZ = prevViewPos.z;
            if (prevClip.w > 1e-4f && prevExpectedZ > 1e-4f) {
                float2 prevNdc = prevClip.xy / prevClip.w;
                prevUv = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
                validReproj = true;
            }
        }
        if (validReproj) {
            if (all(prevUv >= 0.0f) && all(prevUv <= 1.0f)) {
                // Match the G-buffer sample at trace pixel p * traceScale.
                float2 prevCoord = (prevUv * float2(gbSize) - 0.5f) / float2(traceScale);
                int2 base = int2(floor(prevCoord));
                float2 f = frac(prevCoord);

                float wSum = 0.0f;
                float3 oldRgb = float3(0.0f, 0.0f, 0.0f);
                float oldCov = 0.0f;
                float oldM1 = 0.0f;
                float oldM2 = 0.0f;
                float oldLen = 0.0f;
                float depthTol = gCameraParams.z * max(prevExpectedZ, 0.1f);

                [unroll]
                for (int dy = 0; dy < 2; ++dy) {
                    [unroll]
                    for (int dx = 0; dx < 2; ++dx) {
                        int2 tap = base + int2(dx, dy);
                        if (!InBounds(tap))
                            continue;
                        float bw = (dx == 0 ? (1.0f - f.x) : f.x) * (dy == 0 ? (1.0f - f.y) : f.y);
                        if (bw <= 1e-5f)
                            continue;
                        HybridGiHistory h = gPrevGiHistory[PixelIndex(tap)];
                        if (h.historyLen <= 0.0f || h.linearDepth <= 0.0f)
                            continue;
                        if (abs(h.linearDepth - prevExpectedZ) > depthTol)
                            continue;
                        float3 prevN = DecodeOctahedral(UnpackHalf2(h.packedWorldNormal));
                        if (dot(worldN, prevN) < gCameraParams.w)
                            continue;
                        float4 prevRgba = UnpackHistoryRgbCov(h);
                        wSum += bw;
                        oldRgb += bw * prevRgba.rgb;
                        oldCov += bw * prevRgba.a;
                        oldM1 += bw * h.mean;
                        oldM2 += bw * h.secondMoment;
                        oldLen += bw * h.historyLen;
                    }
                }

                if (wSum > 0.25f) {
                    oldRgb /= wSum;
                    oldCov /= wSum;
                    oldM1 /= wSum;
                    oldM2 /= wSum;
                    oldLen /= wSum;

                    if (cov > 0.01f && fresh == 0.0f && wSum > 0.999f) {
                        // No new observation. Clamping to the repeated sample
                        // would keep injecting its error even with zero alpha.
                        rgb = oldRgb;
                        m1 = oldM1;
                        m2 = oldM2;
                        historyLen = oldLen;
                    } else if (cov > 0.01f) {
                        // Soft 3x3 neighborhood clamp to avoid stale lighting ghosting.
                        float3 lo = rgb;
                        float3 hi = rgb;
                        [unroll]
                        for (int ny = -1; ny <= 1; ++ny) {
                            [unroll]
                            for (int nx = -1; nx <= 1; ++nx) {
                                if (nx == 0 && ny == 0)
                                    continue;
                                int2 q = p + int2(nx, ny);
                                if (!InBounds(q))
                                    continue;
                                int2 gbQ = min(q * int2(traceScale), int2(gbSize) - int2(1, 1));
                                float qDepth = gGBuffer4.Load(int3(gbQ, 0)).x;
                                if (qDepth <= 0.0f || abs(qDepth - linearDepth) > depthTol)
                                    continue;
                                float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbQ, 0)).xyz);
                                if (dot(viewN, qN) < gCameraParams.w)
                                    continue;
                                float4 qRaw = gRawGiIn.Load(int3(q, 0));
                                if (qRaw.a > 0.01f) {
                                    lo = min(lo, max(qRaw.rgb, 0.0f));
                                    hi = max(hi, max(qRaw.rgb, 0.0f));
                                }
                            }
                        }
                        // Only moving receivers with changed local radiance
                        // lose history. Static camera pans retain full reuse.
                        float delta = Luminance(abs(oldRgb - rgb));
                        float reference = 0.03f + max(Luminance(oldRgb), Luminance(rgb));
                        float reject = objectMotion * smoothstep(0.20f, 0.70f, delta / reference);
                        if (cov > 0.5f)
                            oldLen = lerp(oldLen, 0.0f, reject);
                        float3 slack = 0.04f + 0.15f * hi;
                        oldRgb = clamp(oldRgb, max(lo - slack, 0.0f), min(hi + slack, 65504.0f));

                        historyLen = min(oldLen + 1.0f, max(gTemporalParams.x, 1.0f));
                        // Incomplete reprojection footprints and fading coverage
                        // are weak evidence, particularly along moving silhouettes.
                        float confidence = wSum * saturate(oldCov * 2.0f);
                        // Each surfel already accumulates its own lighting. During
                        // time-sliced bootstrap the first screen estimates lack
                        // indirect bounces. Fade that bias before settling.
                        float start = saturate((gTemporalParams.z - 1.0f) / 3.0f);
                        float response = 0.5f * start * (1.0f - smoothstep(5.0f, 16.0f, historyLen));
                        float rate = max(gTemporalParams.y, max(response, 1.0f / historyLen));
                        float alpha = lerp(1.0f, rate, confidence);
                        // Weight a mixed footprint by the share that changed.
                        // Preserve the response to disocclusions.
                        alpha *= lerp(1.0f, saturate(fresh * gTemporalParams.z), wSum);
                        float oldVar = max(0.0f, oldM2 - oldM1 * oldM1);
                        rgb = lerp(oldRgb, rgb, alpha);
                        cov = max(cov, oldCov * 0.75f * wSum);
                        float oldClampedL = Luminance(oldRgb);
                        m1 = lerp(oldClampedL, lum, alpha);
                        m2 = lerp(oldClampedL * oldClampedL + oldVar, lum * lum, alpha);
                    } else if (oldCov * wSum > 0.02f) {
                        // Bridge brief coverage holes, then expire stale light.
                        rgb = oldRgb;
                        cov = 0.5f * oldCov * wSum;
                        m1 = oldM1;
                        m2 = oldM2;
                        historyLen = max(1.0f, oldLen * 0.5f);
                    }
                }
            }
        }
    }

    float lumaVar = max(0.0f, m2 - m1 * m1);
    if (!bypass && historyLen > 0.0f && historyLen < 4.0f) {
        float wSum = 1.0f;
        float lSum = m1;
        float l2Sum = m1 * m1;
        float depthTol = gCameraParams.z * max(linearDepth, 0.1f);
        [unroll]
        for (int dy = -1; dy <= 1; ++dy) {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0)
                    continue;
                int2 q = p + int2(dx, dy);
                if (!InBounds(q))
                    continue;
                int2 gbQ = min(q * int2(traceScale), int2(gbSize) - int2(1, 1));
                float qDepth = gGBuffer4.Load(int3(gbQ, 0)).x;
                if (qDepth <= 0.0f)
                    continue;
                float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbQ, 0)).xyz);
                float wn = pow(saturate(dot(viewN, qN)), 32.0f);
                float wz = exp(-abs(qDepth - linearDepth) / max(depthTol, 1e-3f));
                float w = wn * wz;
                if (w > 1e-4f) {
                    float4 qRaw = gRawGiIn.Load(int3(q, 0));
                    if (qRaw.a > 0.01f) {
                        float ql = Luminance(max(qRaw.rgb, 0.0f));
                        wSum += w;
                        lSum += w * ql;
                        l2Sum += w * ql * ql;
                    }
                }
            }
        }
        float invW = 1.0f / max(wSum, 1e-4f);
        float mean = lSum * invW;
        lumaVar = max(lumaVar, max(0.0f, l2Sum * invW - mean * mean));
    }

    HybridGiHistory outH;
    outH.rgbRG = PackHalf2(clamp(rgb.rg, 0.0f, 65504.0f));
    outH.rgbBCov = PackHalf2(float2(clamp(rgb.b, 0.0f, 65504.0f), cov));
    outH.mean = m1;
    outH.secondMoment = m2;
    outH.historyLen = historyLen;
    outH.linearDepth = linearDepth;
    outH.packedWorldNormal = PackHalf2(EncodeOctahedral(worldN));
    outH.reserved = asuint(fresh);
    gCurrGiHistory[idx] = outH;

    // Negative alpha signals an uncovered pixel so AtrousCS writes cov=0 to gOutputGi.
    gGiAtrousInit[p] = float4(clamp(rgb, 0.0f, 65504.0f), (cov > 0.01f) ? lumaVar : -1.0f);
}

// ============================================================================
// Kernel 5: GI SVGF Variance-Guided À-Trous Wavelet Filter + Final Output
// ============================================================================
#elif defined(MDS_GI_SVGF_ATROUS)

BIND(0) cbuffer GiSvgfAtrousParams : register(b0) {
    uint4 gDimsStep;   // x width, y height, z stepSize (0 = bypass copy), w isFinalPass
    float4 gPhiParams; // x phiColor, y phiNormal, z phiDepth, w reserved
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) Texture2D<float4> gGiAtrousIn : register(t3);
BIND(4) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGiAtrousOut : register(u4);
BIND(5) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gOutputGi : register(u5);

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsStep.x) && p.y < int(gDimsStep.y);
}

[numthreads(8, 8, 1)]
void RayHybridGiSvgfAtrousCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsStep.x || tid.y >= gDimsStep.y)
        return;

    int2 p = int2(tid.xy);
    // Final bilateral upsample path when gPhiParams.w > 1.5 (half-res -> full-res).
    if (gPhiParams.w > 1.5f) {
        float centerDepth = gGBuffer4.Load(int3(p, 0)).x;
        if (centerDepth <= 0.0f) {
            gOutputGi[p] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        // The final resolve reads ceil(fullSize / 2), including odd extents.
        int2 fullSize = int2(gDimsStep.xy);
        int2 inSize = (fullSize + 1) / 2;
        float3 centerN = DecodeGbufferNormal(gGBuffer2.Load(int3(p, 0)).xyz);
        float2 tc = float2(p) * 0.5f;
        int2 base = int2(floor(tc));
        float2 fracT = frac(tc);
        float phiNormal = max(gPhiParams.y, 1.0f);
        float depthScale = max(gPhiParams.z, 0.05f) * max(centerDepth * 0.04f, 1e-3f) + 1e-4f;
        float wSum = 0.0f;
        float3 rgbSum = float3(0.0f, 0.0f, 0.0f);
        float4 fallback = 0;
        float bestScore = 0;
        [unroll]
        for (int dy = 0; dy < 2; ++dy) {
            [unroll]
            for (int dx = 0; dx < 2; ++dx) {
                int2 tap = clamp(base + int2(dx, dy), int2(0, 0), inSize - int2(1, 1));
                float4 val = gGiAtrousIn.Load(int3(tap, 0));
                if (val.a < 0.0f)
                    continue;
                int2 gbTap = tap * 2;
                float qDepth = gGBuffer4.Load(int3(gbTap, 0)).x;
                if (qDepth <= 0.0f)
                    continue;
                float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbTap, 0)).xyz);
                float bw = (dx == 0 ? (1.0f - fracT.x) : fracT.x) * (dy == 0 ? (1.0f - fracT.y) : fracT.y);
                float similarity = saturate(dot(centerN, qN));
                float wn = pow(similarity, phiNormal * 0.5f);
                float dz = abs(centerDepth - qDepth);
                float wz = exp(-dz / depthScale);
                // Keep a same-depth fallback for grazing or subpixel surfaces
                // where all normal weights vanish. Never borrow the backdrop.
                float score = wz * (0.1f + similarity) * (0.1f + bw);
                if (score > bestScore && dz < 0.04f * centerDepth) {
                    bestScore = score;
                    fallback = float4(max(val.rgb, 0.0f), 1.0f);
                }
                float w = bw * wn * wz;
                if (w > 1e-5f) {
                    wSum += w;
                    rgbSum += w * max(val.rgb, 0.0f);
                }
            }
        }
        if (wSum > 1e-5f) {
            gOutputGi[p] = float4(clamp(rgbSum / wSum, 0.0f, 65504.0f), 1.0f);
        } else {
            gOutputGi[p] = fallback;
        }
        return;
    }

    uint gbW = gDimsStep.x;
    uint gbH = gDimsStep.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsStep.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 center = gGiAtrousIn.Load(int3(p, 0));
    float centerDepth = gGBuffer4.Load(int3(gbP, 0)).x;

    if (centerDepth <= 0.0f || center.a < 0.0f || gDimsStep.z == 0u) {
        gGiAtrousOut[p] = center;
        if (gDimsStep.w != 0u) {
            float cov = (centerDepth > 0.0f && center.a >= 0.0f) ? 1.0f : 0.0f;
            gOutputGi[p] = float4(max(center.rgb, 0.0f), cov);
        }
        return;
    }

    float3 centerN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float centerLum = Luminance(max(center.rgb, 0.0f));

    static const float kGauss[3] = {0.25f, 0.5f, 0.25f};
    float filtVar = 0.0f;
    float varW = 0.0f;
    [unroll]
    for (int vy = -1; vy <= 1; ++vy) {
        [unroll]
        for (int vx = -1; vx <= 1; ++vx) {
            int2 q = p + int2(vx, vy);
            if (!InBounds(q))
                continue;
            float qVar = gGiAtrousIn.Load(int3(q, 0)).a;
            if (qVar < 0.0f)
                continue;
            float w = kGauss[vx + 1] * kGauss[vy + 1];
            filtVar += w * qVar;
            varW += w;
        }
    }
    filtVar /= max(varW, 1e-4f);

    int stepSize = int(gDimsStep.z);
    float phiColor = max(gPhiParams.x, 0.1f);
    float phiNormal = max(gPhiParams.y, 1.0f);
    float phiDepth = max(gPhiParams.z, 0.05f);
    float depthScale = phiDepth * max(centerDepth * 0.02f * float(stepSize), 1e-3f) + 1e-4f;
    float sigmaL = phiColor * sqrt(max(filtVar, 1e-4f)) + 1e-3f;

    float3 sumRgb = max(center.rgb, 0.0f);
    float sumVar = max(center.a, 0.0f);
    float wSum = 1.0f;

    static const float kKernel[3] = {0.5f, 1.0f, 0.5f};
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0)
                continue;
            int2 q = p + int2(dx, dy) * stepSize;
            if (!InBounds(q))
                continue;
            int2 gbQ = min(q * int2(traceScale), int2(gbSize) - int2(1, 1));
            float qDepth = gGBuffer4.Load(int3(gbQ, 0)).x;
            if (qDepth <= 0.0f)
                continue;
            float4 qVal = gGiAtrousIn.Load(int3(q, 0));
            if (qVal.a < 0.0f)
                continue;
            float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbQ, 0)).xyz);
            float h = kKernel[dx + 1] * kKernel[dy + 1];
            float wn = pow(saturate(dot(centerN, qN)), phiNormal);
            float wz = exp(-abs(centerDepth - qDepth) / depthScale);
            float wl = exp(-abs(centerLum - Luminance(max(qVal.rgb, 0.0f))) / sigmaL);
            // A saturated caustic can have the same luminance as the
            // adjacent floor. Keep the chromatic boundary during denoising.
            float3 centerColor = max(center.rgb, 0.0f);
            float3 tapColor = max(qVal.rgb, 0.0f);
            float3 difference = centerColor / (0.05f + centerLum) - tapColor / (0.05f + Luminance(tapColor));
            float w = h * wn * wz * wl * exp(-3.0f * dot(difference, difference));
            sumRgb += w * max(qVal.rgb, 0.0f);
            sumVar += w * w * max(qVal.a, 0.0f);
            wSum += w;
        }
    }

    float3 outRgb = clamp(sumRgb / max(wSum, 1e-5f), 0.0f, 65504.0f);
    float outVar = sumVar / max(wSum * wSum, 1e-6f);
    gGiAtrousOut[p] = float4(outRgb, outVar);
    if (gDimsStep.w != 0u)
        gOutputGi[p] = float4(outRgb, 1.0f);
}

#endif
