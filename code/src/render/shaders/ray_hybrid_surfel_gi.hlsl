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

struct SurfelData {
    float4 posRadius;    // xyz = world position, w = surfel radius (0 = inactive)
    float4 normalWeight; // xyz = unit world normal, w = accumulated EMA sample weight
    float4 radianceAge;  // rgb = diffuse irradiance (E / PI), w = last updated frame stamp
};

struct SurfelMaterialGpu {
    float4 albedoOpacity; // rgb = linear albedo, w = opacity
    float4 emissionFlags; // rgb = linear emission, w = flags (bit0 = atlas, bit1 = alphaCutout)
    float4 atlasRect;     // xy = normalized offset, zw = normalized scale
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

uint ComputeSurfelCascade(float3 worldPos, float3 camPos, float cascadeStart) {
    float dist = length(worldPos - camPos);
    float ratio = dist / cascadeStart;
    if (ratio <= 1.0f)
        return 0u;
    return min(uint(floor(log2(ratio))), 4u);
}

float CascadeCellSize(float baseCellSize, uint cascade) {
    return baseCellSize * exp2(float(cascade));
}

uint HashSurfelCell(int3 coord, uint cascade) {
    uint h = (uint(coord.x) * 73856093u) ^ (uint(coord.y) * 19349663u) ^
             (uint(coord.z) * 83492791u) ^ (cascade * 2654435761u);
    return PcgHash(h) & (SURFEL_HASH_CELLS - 1u);
}

// A hash bucket can represent several neighbors. The stored radius encodes
// the allocation cascade, and the center identifies the owning cell.
bool OwnsSurfel(SurfelData s, int3 cell, float cellSize) {
    return abs(s.posRadius.w - 0.95f * cellSize) < 0.001f * cellSize &&
           all(int3(floor(s.posRadius.xyz / cellSize)) == cell);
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
    float4 gCameraFov;      // x = tanHalfFovX, y = tanHalfFovY, z = cascade start
    uint4 gDimsFrame;       // x = width, y = height, z = frameStamp, w = tileSize (0 for resolve)
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) RWStructuredBuffer<SurfelData> gSurfelPool : register(u3);
BIND(4) RWStructuredBuffer<uint> gSurfelStamp : register(u4);

// The upper half of the stamp buffer holds one vote per slot. Refresh beats
// replacement, and zero means no request. Tile scheduling cannot affect the winner.
static const uint SURFEL_REFRESH = 0xFFFFFFFFu;

void ReadSurfelSurface(int2 p, float depth, out float3 worldPos, out float3 worldN) {
    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(p, 0)).xyz);
    float3 viewPos = ReconstructViewPos(p, gDimsFrame.xy, depth, gCameraFov.xy);
    worldPos = TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2,
                                      gViewInvRow3);
    worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));
}

void ResolveSurfel(uint slot, uint frameStamp) {
    if (slot >= SURFEL_TOTAL_SLOTS)
        return;
    uint vote = gSurfelStamp[SURFEL_TOTAL_SLOTS + slot];
    if (vote == 0u)
        return;
    gSurfelStamp[SURFEL_TOTAL_SLOTS + slot] = 0u;
    if (vote != SURFEL_REFRESH) {
        uint pixel = reversebits(vote) - 1u;
        int2 p = int2(pixel % gDimsFrame.x, pixel / gDimsFrame.x);
        float3 worldPos, worldN;
        ReadSurfelSurface(p, gGBuffer4.Load(int3(p, 0)).x, worldPos, worldN);
        uint cascade = ComputeSurfelCascade(worldPos, gCamPosCellSize.xyz, gCameraFov.z);
        SurfelData s;
        s.posRadius = float4(worldPos, CascadeCellSize(gCamPosCellSize.w, cascade) * 0.95f);
        s.normalWeight = float4(worldN, 0.0f);
        s.radianceAge = float4(0.0f, 0.0f, 0.0f, float(frameStamp));
        gSurfelPool[slot] = s;
    }
    gSurfelStamp[slot] = frameStamp;
}

float EvaluateLocalCoverage(float3 worldPos, float3 worldN, uint cellIdx, int3 cell,
                            float cellSize, uint frameStamp, out uint matchedSlot) {
    matchedSlot = 0xFFFFFFFFu;
    float bestCov = 0.0f;
    float covSum = 0.0f;
    uint baseSlot = cellIdx * SURFEL_SLOTS_PER_CELL;
    [unroll]
    for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
        uint slot = baseSlot + s;
        uint stamp = gSurfelStamp[slot];
        if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE)
            continue;
        SurfelData sd = gSurfelPool[slot];
        if (!OwnsSurfel(sd, cell, cellSize))
            continue;
        float w = SurfelWeight(worldPos, worldN, sd);
        if (w > 0.0f) {
            covSum += w;
            if (w > bestCov) {
                bestCov = w;
                matchedSlot = slot;
            }
        }
    }
    return covSum;
}

[numthreads(8, 8, 1)]
void RayHybridSurfelAllocateCS(uint3 tid : SV_DispatchThreadID) {
    uint frameStamp = max(gDimsFrame.z, 1u);
    uint tileSize = gDimsFrame.w;
    if (tileSize == 0u) {
        // Resolve dispatch is one 8x8 group wide.
        ResolveSurfel(tid.y * 8u + tid.x, frameStamp);
        return;
    }
    uint2 tileOrigin = tid.xy * tileSize;
    if (tileOrigin.x >= gDimsFrame.x || tileOrigin.y >= gDimsFrame.y)
        return;

    uint seed = PcgHash(tid.x + PcgHash(tid.y + PcgHash(frameStamp * 3571u + 13u)));

    // Inspect 4 jittered candidate pixels inside this tile and pick the one with
    // the lowest surfel coverage so holes fill rapidly without over-allocating.
    bool foundCandidate = false;
    float lowestCov = 1e9f;
    uint bestPixel = 0u;
    uint bestCellIdx = 0u;

    [unroll]
    for (uint c = 0u; c < 4u; ++c) {
        uint ox = ((c & 1u) * (tileSize / 2u) + (PcgHash(seed + c * 17u) % max(tileSize / 2u, 1u)));
        uint oy = (((c >> 1u) & 1u) * (tileSize / 2u) +
                   (PcgHash(seed + c * 31u + 7u) % max(tileSize / 2u, 1u)));
        int2 p = int2(min(tileOrigin.x + ox, gDimsFrame.x - 1u),
                      min(tileOrigin.y + oy, gDimsFrame.y - 1u));
        float4 gb4 = gGBuffer4.Load(int3(p, 0));
        float linearDepth = gb4.x;
        if (linearDepth <= 0.0f)
            continue;

        float3 worldPos, worldN;
        ReadSurfelSurface(p, linearDepth, worldPos, worldN);

        uint cascade = ComputeSurfelCascade(worldPos, gCamPosCellSize.xyz, gCameraFov.z);
        float cellSize = CascadeCellSize(gCamPosCellSize.w, cascade);
        int3 cellCoord = int3(floor(worldPos / cellSize));
        uint cellIdx = HashSurfelCell(cellCoord, cascade);

        uint matchedSlot = 0xFFFFFFFFu;
        float cov = EvaluateLocalCoverage(worldPos, worldN, cellIdx, cellCoord, cellSize,
                                          frameStamp, matchedSlot);
        if (matchedSlot != 0xFFFFFFFFu) {
            InterlockedMax(gSurfelStamp[SURFEL_TOTAL_SLOTS + matchedSlot], SURFEL_REFRESH);
        }
        if (cov < lowestCov) {
            lowestCov = cov;
            bestPixel = uint(p.y) * gDimsFrame.x + uint(p.x);
            bestCellIdx = cellIdx;
            foundCandidate = true;
        }
    }

    if (!foundCandidate || lowestCov >= 0.50f)
        return;

    uint baseSlot = bestCellIdx * SURFEL_SLOTS_PER_CELL;
    // Distribute equal-age candidates across the bucket. Older slots always win.
    uint victimSlot = 0xFFFFFFFFu;
    uint victimStamp = frameStamp;
    [unroll]
    for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
        uint slot = baseSlot + (seed + s) % SURFEL_SLOTS_PER_CELL;
        uint stamp = gSurfelStamp[slot];
        if (stamp < victimStamp) {
            victimSlot = slot;
            victimStamp = stamp;
        }
    }
    // Reversible priority avoids always favoring the bottom of the viewport.
    if (victimSlot != 0xFFFFFFFFu)
        InterlockedMax(gSurfelStamp[SURFEL_TOTAL_SLOTS + victimSlot], reversebits(bestPixel + 1u));
}

// ============================================================================
// Kernel 2: Budgeted Surfel Ray Tracing (Direct Sun + Emissive + Recursive Multi-Bounce + Sky)
// ============================================================================
#elif defined(MDS_SURFEL_TRACE)

BIND(0) cbuffer SurfelTraceParams : register(b0) {
    float4 gCamPosCellSize;  // xyz = camera world pos, w = base cell size
    float4 gSunDirIntensity; // xyz = unit world sun dir, w = sun intensity
    float4 gSunColorBounce;  // rgb = sun color, w = multi-bounce attenuation (e.g. 0.95)
    float4 gSkyZenithIbl;    // rgb = sky zenith, w = ibl intensity
    float4 gSkyHorizonMax;   // rgb = sky horizon, w = max radiance clamp
    float4 gSkyGroundBias;   // rgb = sky ground, w = ray bias
    uint4 gFrameRayCounts;   // x = frameStamp, y = raysPerSurfel, z = maxHistory, w = materialCount
    uint4 gBvhInfo;          // x = nodeCount, y = triangleIdOffset, z/w = reserved
    uint4 gAtlasInfo;        // x = atlasW, y = atlasH, z = atlasEnabled, w = hasAlphaCutout
    float4 gSkyboxInfo;      // x = skyMaxRange (>0 enabled), y = skyRotation, z = skyExposure, w = cascade start
    uint4 gLightMeta;        // x = activeLightCount, y = time slices, z = warm cache
    float4 gLightPosRange[4];  // xyz = world pos, w = range
    float4 gLightColorType[4]; // rgb = color * intensity, w = type (0=Point,1=Spot,2=Sphere,3=Rect)
    float4 gLightDirOuter[4];  // xyz = unit world dir, w = outerConeCos
    float4 gLightAux[4];       // x = innerConeCos, y = areaRadius, z = castShadow, w = enabled
};

BIND(1) RWStructuredBuffer<SurfelData> gSurfelOut : register(u1);
BIND(2) StructuredBuffer<SurfelData> gSurfelIn : register(t2);
BIND(3) StructuredBuffer<uint> gSurfelStamp : register(t3);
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
    return alpha >= 0.5f;
}

#if defined(MDS_RAY_QUERY)
TraceHit TraceClosestHit(float3 origin, float3 direction, float tMin, float tMax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = tMax;
    TraceHit res;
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
            if (TestAlphaPass(q.CandidateInstanceID() + q.CandidatePrimitiveIndex(),
                              q.CandidateTriangleBarycentrics()))
                q.CommitNonOpaqueTriangleHit();
        }
    }
    res.hit = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
    res.t = res.hit ? q.CommittedRayT() : 0.0f;
    res.primitive = res.hit ? (q.CommittedInstanceID() + q.CommittedPrimitiveIndex()) : 0u;
    res.bary = res.hit ? q.CommittedTriangleBarycentrics() : float2(0.0f, 0.0f);
    return res;
}

bool TraceAnyHit(float3 origin, float3 direction, float tMin, float tMax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = tMax;
    if (gAtlasInfo.w == 0u) {
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
        q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                         0xFF, ray);
        q.Proceed();
        return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    }
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(gTlas, RAY_FLAG_NONE, 0xFF, ray);
    [loop]
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            if (TestAlphaPass(q.CandidateInstanceID() + q.CandidatePrimitiveIndex(),
                              q.CandidateTriangleBarycentrics())) {
                q.CommitNonOpaqueTriangleHit();
                q.Abort();
            }
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
#else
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

TraceHit TraceBvh(float3 origin, float3 direction, float tMin, float tMax, bool anyHit) {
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
                if (gAtlasInfo.w != 0u && !TestAlphaPass(triId, bary))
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

TraceHit TraceClosestHit(float3 origin, float3 direction, float tMin, float tMax) {
    return TraceBvh(origin, direction, tMin, tMax, false);
}

bool TraceAnyHit(float3 origin, float3 direction, float tMin, float tMax) {
    return TraceBvh(origin, direction, tMin, tMax, true).hit;
}
#endif

float3 SampleEquirectHdrSky(float3 worldDir) {
    uint skyW = 1u;
    uint skyH = 1u;
    gSkyboxTex.GetDimensions(skyW, skyH);
    int w = int(max(skyW, 1u));
    int h = int(max(skyH, 1u));
    float angle = gSkyboxInfo.y;
    float c = cos(angle);
    float s = sin(angle);
    float3 d = normalize(worldDir);
    float3 rd = float3(d.x * c + d.z * s, d.y, -d.x * s + d.z * c);
    float u = atan2(rd.x, rd.z) * (0.5f * SURFEL_INV_PI) + 0.5f;
    float v = acos(clamp(rd.y, -1.0f, 1.0f)) * SURFEL_INV_PI;
    float2 p = float2(frac(u) * float(w), saturate(v) * float(h)) - 0.5f;
    int2 base = int2(floor(p));
    float2 f = frac(p);
    int x0 = (base.x % w + w) % w;
    int x1 = (x0 + 1) % w;
    int y0 = clamp(base.y, 0, h - 1);
    int y1 = clamp(base.y + 1, 0, h - 1);
    float4 t00 = gSkyboxTex.Load(int3(x0, y0, 0));
    float4 t10 = gSkyboxTex.Load(int3(x1, y0, 0));
    float4 t01 = gSkyboxTex.Load(int3(x0, y1, 0));
    float4 t11 = gSkyboxTex.Load(int3(x1, y1, 0));
    float3 c00 = t00.rgb * (t00.a * gSkyboxInfo.x);
    float3 c10 = t10.rgb * (t10.a * gSkyboxInfo.x);
    float3 c01 = t01.rgb * (t01.a * gSkyboxInfo.x);
    float3 c11 = t11.rgb * (t11.a * gSkyboxInfo.x);
    float3 rgb = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    return rgb * gSkyboxInfo.z * gSkyZenithIbl.w;
}

float3 EvaluateSkyRadiance(float3 dir) {
    if (gSkyboxInfo.x > 0.0f)
        return SampleEquirectHdrSky(dir);
    float up = dir.y;
    float3 sky = (up >= 0.0f)
                     ? lerp(gSkyHorizonMax.rgb, gSkyZenithIbl.rgb, pow(saturate(up), 0.6f))
                     : lerp(gSkyHorizonMax.rgb, gSkyGroundBias.rgb, saturate(-up * 2.0f));
    return sky * gSkyZenithIbl.w;
}

float3 EvaluateAnalyticLightsAtHit(float3 hitPos, float3 hitN, float3 hitAlbedo, float hitBias) {
    uint count = min(gLightMeta.x, 4u);
    if (count == 0u)
        return float3(0.0f, 0.0f, 0.0f);
    float3 accum = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (uint li = 0u; li < count; ++li) {
        if (gLightAux[li].w < 0.5f)
            continue;
        float3 toLight = gLightPosRange[li].xyz - hitPos;
        float dist = length(toLight);
        float range = max(gLightPosRange[li].w, 1e-3f);
        if (dist >= range || dist < 1e-4f)
            continue;
        float3 L = toLight / dist;
        float nl = dot(hitN, L);
        if (nl <= 0.0f)
            continue;
        float r2 = dist / range;
        float rangeFactor = saturate(1.0f - r2 * r2 * r2 * r2);
        float atten = (rangeFactor * rangeFactor) / (dist * dist + 1.0f);
        int ltype = int(gLightColorType[li].w + 0.5f);
        if (ltype == 1) {
            float cd = dot(-L, normalize(gLightDirOuter[li].xyz));
            atten *= smoothstep(gLightDirOuter[li].w, gLightAux[li].x, cd);
        }
        if (atten <= 1e-5f)
            continue;
        if (gLightAux[li].z > 0.5f) {
            float tMax = max(dist - hitBias, hitBias);
            if (TraceAnyHit(hitPos + hitN * hitBias, L, hitBias, tMax))
                continue;
        }
        accum += (hitAlbedo * SURFEL_INV_PI) * gLightColorType[li].rgb * nl * atten;
    }
    return accum;
}

// The trace dispatch reads an immutable input pool. For cache filtering only,
// exclude the center slot and widen support along the common tangent plane.
// A bounce lookup still uses the compact reconstruction kernel.
float CacheNeighborWeight(float3 pos, float3 normal, SurfelData neighbor, float cellSize) {
    float3 delta = (pos - neighbor.posRadius.xyz) / cellSize;
    float3 otherNormal = neighbor.normalWeight.xyz;
    float plane = max(abs(dot(normal, delta)), abs(dot(otherNormal, delta)));
    float normalW = smoothstep(0.90f, 0.99f, dot(normal, otherNormal));
    float planeW = 1.0f - smoothstep(0.03f, 0.15f, plane);
    float spatialW = saturate(1.0f - dot(delta, delta) * 0.25f);
    return normalW * planeW * spatialW * spatialW;
}

float3 LookupSurfelGrid(float3 worldPos, float3 worldN, uint frameStamp, uint excludedSlot,
                        out float confidence, out float variance) {
    bool filterCache = excludedSlot < SURFEL_TOTAL_SLOTS;
    float secondMoment = 0.0f;
    uint cascade = ComputeSurfelCascade(worldPos, gCamPosCellSize.xyz, gSkyboxInfo.w);
    float cellSize = CascadeCellSize(gCamPosCellSize.w, cascade);
    int3 baseCell = int3(floor(worldPos / cellSize));
    float3 irradSum = float3(0.0f, 0.0f, 0.0f);
    float wSum = 0.0f;
    [loop]
    for (int oz = -1; oz <= 1; ++oz) {
        [loop]
        for (int oy = -1; oy <= 1; ++oy) {
            [loop]
            for (int ox = -1; ox <= 1; ++ox) {
                int3 cell = baseCell + int3(ox, oy, oz);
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
                    float w = filterCache ? CacheNeighborWeight(worldPos, worldN, sd, cellSize)
                                          : SurfelWeight(worldPos, worldN, sd);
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
    confidence = saturate(wSum * 0.5f);
    float invWeight = (wSum > 1e-4f) ? rcp(wSum) : 0.0f;
    float3 mean = irradSum * invWeight;
    float meanLuma = Luminance(mean);
    variance = max(0.0f, secondMoment * invWeight - meanLuma * meanLuma);
    return mean;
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
    if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE || s.posRadius.w <= 0.0f) {
        s.posRadius.w = 0.0f;
        s.normalWeight.w = 0.0f;
        gSurfelOut[surfelIdx] = s;
        return;
    }
    // Newly allocated surfels trace immediately so uncovered areas never lag dark.
    uint sliceCount = max(gLightMeta.y, 1u);
    // Keep a recently hidden surface available to secondary bounces, but
    // spend its update budget on visible surfaces until it is refreshed.
    bool stale = frameStamp - stamp > 3u;
    if (sliceCount > 1u && s.normalWeight.w >= 2.0f &&
        (stale || (surfelIdx % sliceCount) != (frameStamp % sliceCount))) {
        gSurfelOut[surfelIdx] = s;
        return;
    }

    float3 pos = s.posRadius.xyz;
    float3 normal = normalize(s.normalWeight.xyz);
    float bias = max(gSkyGroundBias.w, s.posRadius.w * 0.03f);
    float3 origin = pos + normal * bias;

    float confidence, variance;
    float3 neighbors = LookupSurfelGrid(pos, normal, frameStamp, surfelIdx, confidence, variance);
    // Use the same input pool as the spatial filter. Compare both local variance
    // and center residual to the local scale so a bright edge keeps its rays.
    float mean = Luminance(neighbors);
    float residual = Luminance(s.radianceAge.rgb) - mean;
    float tolerance = 0.025f + 0.20f * mean;
    bool bootstrap = s.normalWeight.w < 2.0f;
    float error = variance + (bootstrap ? 0.0f : residual * residual);
    // Invest extra rays while rebuilding the cache after a reset. Once warm,
    // only halve the budget where compatible neighbors agree.
    uint rayCount = max(1u, gFrameRayCounts.y);
    if (bootstrap && gLightMeta.z == 0u)
        rayCount = min(32u, rayCount * 2u);
    else if (confidence >= 0.5f && error < tolerance * tolerance)
        rayCount = (rayCount + 1u) / 2u;

    // Stratify the cosine disk and rotate a stable per-surfel pattern over
    // time. A small emissive patch should not receive a cluster of rays
    // from the same batch. Advance the low-discrepancy sequence per
    // scheduled update, including when most slots skip a frame.
    uint seed = PcgHash(surfelIdx);
    float phase = bootstrap ? -1.0f - s.normalWeight.w : float((frameStamp / sliceCount) & 4095u);
    float radialShift = frac(NextFloat01(seed) + phase * 0.75487767f);
    float rotation = frac(NextFloat01(seed) + phase * 0.56984029f);
    float3 sunDir = normalize(gSunDirIntensity.xyz);
    float3 sunRad = gSunColorBounce.rgb * gSunDirIntensity.w;
    float bounceAtten = saturate(gSunColorBounce.w);
    float maxRad = max(gSkyHorizonMax.w, 1.0f);
    uint matCount = max(gFrameRayCounts.w, 1u);

    float3 irradAccum = float3(0.0f, 0.0f, 0.0f);
    float3 peakEmission = 0;
    float emissionSum = 0;
    [loop]
    for (uint r = 0u; r < rayCount; ++r) {
        float u1 = (float(r) + radialShift) / float(rayCount);
        float u2 = frac(rotation + float(reversebits(r)) * (1.0f / 4294967296.0f));
        float3 dir = SampleCosineHemisphere(normal, u1, u2);
        TraceHit hit = TraceClosestHit(origin, dir, bias, 10000.0f);
        float3 li = float3(0.0f, 0.0f, 0.0f);
        float3 emission = 0;
        if (!hit.hit) {
            li = EvaluateSkyRadiance(dir);
        } else {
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

            float3 hitPos = origin + dir * hit.t;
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

            // 1) Emissive contribution
            emission = max(mat.emissionFlags.rgb, 0.0f);
            li += emission;

            // 2) Direct sun bounce (1 shadow ray)
            float nl = dot(hitN, sunDir);
            if (gSunDirIntensity.w > 0.0f && nl > 0.0f) {
                if (!TraceAnyHit(hitPos + hitN * hitBias, sunDir, hitBias, 10000.0f))
                    li += (hitAlbedo * SURFEL_INV_PI) * sunRad * nl;
            }

            // 3) Analytic local lights (lights[0..3])
            li += EvaluateAnalyticLightsAtHit(hitPos, hitN, hitAlbedo, hitBias);

            // 4) Recursive multi-bounce diffuse GI via previous-frame surfel grid lookup
            if (bounceAtten > 0.0f) {
                float unusedConfidence, unusedVariance;
                float3 cachedBounce = LookupSurfelGrid(hitPos, hitN, frameStamp,
                                                      SURFEL_TOTAL_SLOTS, unusedConfidence,
                                                      unusedVariance);
                li += hitAlbedo * cachedBounce * bounceAtten;
            }
        }
        // Firefly clamp
        float lum = Luminance(li);
        float scale = min(1.0f, maxRad / max(lum, 1e-6f));
        emission *= scale;
        emissionSum += Luminance(emission);
        if (Luminance(emission) > Luminance(peakEmission))
            peakEmission = emission;
        irradAccum += max(li * scale, 0.0f);
    }

    // Bound a lone emitter hit relative to the previous irradiance.
    // Repeated hits, cold starts and non-emissive light retain full energy.
    float oldW = s.normalWeight.w;
    float peak = Luminance(peakEmission);
    if (oldW >= 2.0f && rayCount > 1u && peak > 0.9f * emissionSum) {
        float limit = float(rayCount) * max(0.2f, 3.0f * Luminance(s.radianceAge.rgb));
        irradAccum -= peakEmission * saturate(1.0f - limit / max(peak, 1e-6f));
    }
    float3 sampleIrrad = irradAccum / float(rayCount);
    // Filter the new observation before the EMA, including valid black
    // neighbors. Lean more on the cache when using a reduced ray count.
    float shareW = lerp(0.70f, 0.45f, saturate(oldW / 8.0f)) * confidence;
    if (rayCount < gFrameRayCounts.y)
        shareW = lerp(shareW, 0.80f * confidence, 0.5f);
    // Dense ray batches can resolve local color bleeding on their own.
    float lowSampleWeight = saturate(4.0f / float(gFrameRayCounts.y));
    sampleIrrad = lerp(sampleIrrad, neighbors, shareW * lowSampleWeight * lowSampleWeight);
    float maxHist = max(float(gFrameRayCounts.z), 1.0f);
    float newW = min(oldW + 1.0f, maxHist);
    float alpha = (oldW <= 0.5f) ? 1.0f : max(1.0f / newW, 0.08f);
    float3 blended = lerp(s.radianceAge.rgb, sampleIrrad, alpha);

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
    float4 gCameraFov;      // x = tanHalfFovX, y = tanHalfFovY, z = cascade start
    uint4 gDimsFrame;       // x = width, y = height, z = frameStamp, w = reserved
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) StructuredBuffer<SurfelData> gSurfelIn : register(t3);
BIND(4) StructuredBuffer<uint> gSurfelStamp : register(t4);
BIND(5) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gRawGiOut : register(u5);

void AccumulateCascade(float3 worldPos, float3 worldN, uint cascade, float baseCellSize,
                       uint frameStamp, inout float3 irradSum, inout float wSum) {
    float cellSize = CascadeCellSize(baseCellSize, cascade);
    int3 baseCell = int3(floor(worldPos / cellSize));
    [loop]
    for (int oz = -1; oz <= 1; ++oz) {
        [loop]
        for (int oy = -1; oy <= 1; ++oy) {
            [loop]
            for (int ox = -1; ox <= 1; ++ox) {
                int3 cell = baseCell + int3(ox, oy, oz);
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
                    float w = SurfelWeight(worldPos, worldN, sd);
                    if (w > 0.0f) {
                        irradSum += w * sd.radianceAge.rgb;
                        wSum += w;
                    }
                }
            }
        }
    }
}

[numthreads(8, 8, 1)]
void RayHybridSurfelSampleCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFrame.x || tid.y >= gDimsFrame.y)
        return;

    int2 p = int2(tid.xy);
    uint gbW = gDimsFrame.x;
    uint gbH = gDimsFrame.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFrame.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float linearDepth = gGBuffer4.Load(int3(gbP, 0)).x;
    if (linearDepth <= 0.0f) {
        gRawGiOut[p] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraFov.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));

    uint frameStamp = max(gDimsFrame.z, 1u);
    uint cascade = ComputeSurfelCascade(worldPos, gCamPosCellSize.xyz, gCameraFov.z);
    float3 irradSum = float3(0.0f, 0.0f, 0.0f);
    float wSum = 0.0f;
    AccumulateCascade(worldPos, worldN, cascade, gCamPosCellSize.w, frameStamp, irradSum, wSum);
    // Fallback to next coarser cascade across cascade transitions to avoid sparse gaps.
    if (wSum < 0.05f && cascade < 4u)
        AccumulateCascade(worldPos, worldN, cascade + 1u, gCamPosCellSize.w, frameStamp, irradSum,
                          wSum);
    if (wSum < 0.05f && cascade > 0u)
        AccumulateCascade(worldPos, worldN, cascade - 1u, gCamPosCellSize.w, frameStamp, irradSum,
                          wSum);

    if (wSum > 1e-4f) {
        float3 irrad = irradSum / wSum;
        float cov = saturate(wSum * 2.0f);
        gRawGiOut[p] = float4(clamp(irrad, 0.0f, 65504.0f), cov);
    } else {
        gRawGiOut[p] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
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
    float4 gTemporalParams; // x maxHistory, y alphaMin, z/w reserved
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
        if (hasMotionVectors) {
            float4 mv = gMotionVectors.Load(int3(gbP, 0));
            if (mv.a > 0.5f && mv.z > 1e-4f) {
                float2 currUv = (float2(gbP) + 0.5f) / float2(gbSize);
                prevUv = currUv + mv.xy;
                prevExpectedZ = mv.z;
                validReproj = true;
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

                    if (cov > 0.01f) {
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
                        float3 slack = 0.04f + 0.15f * hi;
                        oldRgb = clamp(oldRgb, max(lo - slack, 0.0f), min(hi + slack, 65504.0f));

                        historyLen = min(oldLen + 1.0f, max(gTemporalParams.x, 1.0f));
                        // Incomplete reprojection footprints and fading coverage
                        // are weak evidence, particularly along moving silhouettes.
                        float confidence = wSum * saturate(oldCov * 2.0f);
                        float alpha = lerp(1.0f, max(gTemporalParams.y, 1.0f / historyLen), confidence);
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
    outH.reserved = 0u;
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
            float w = h * wn * wz * wl;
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
