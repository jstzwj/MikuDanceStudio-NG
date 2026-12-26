// MikuDanceStudio-NG Hybrid Real-Time SSR Hit-Miss PT Fallback + Reflection SVGF Shaders
// (HLSL SM5.0/SM6.0/SM6.5 / SPIR-V 1.3)
// Three compute entry points with disjoint slots strictly within D3D11/D3D12/Vulkan
// limits (b0, u<=7, t<=15):
//   1. MDS_HYBRID_SSR_PT        -> RayHybridSsrPtFallbackCS (+ optional MDS_RAY_QUERY=1)
//      + MDS_HYBRID_GLASS       -> RayHybridGlassCS
//   2. MDS_REFL_SVGF_TEMPORAL   -> RayHybridReflSvgfTemporalCS
//   3. MDS_REFL_SVGF_ATROUS     -> RayHybridReflSvgfAtrousCS

#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(fmt) [[vk::image_format(fmt)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(fmt)
#endif

static const float SSR_PI = 3.14159265359f;
static const float SSR_INV_PI = 0.31830988618f;
static const float SSR_TWO_PI = 6.28318530718f;
static const float MIRROR_SMOOTHNESS = 0.95f;
static const float REUSE_REFLECTION = -2.0f;
static const uint SURFEL_HASH_CELLS = 8192u;
static const uint SURFEL_SLOTS_PER_CELL = 4u;
static const uint SURFEL_MAX_AGE = 16u;

struct SurfelData {
    float4 posRadius;
    float4 normalWeight;
    float4 radianceAge;
};

struct SurfelMaterialGpu {
    float4 albedoOpacity; // linear albedo, opacity (roughness for glass)
    float4 emissionFlags; // linear emission, atlas/cutout flags
    float4 atlasRect;
    float4 glass;         // Glass: absorption, IOR. Opaque: metal, smoothness, IOR, zero.
};

struct HybridReflHistory {
    uint rgbRG;
    uint rgbBHitDist;
    float mean;
    float secondMoment;
    float historyLen;
    float linearDepth;
    uint packedWorldNormal;
    uint packedSmooth;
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

// Sample GGX normals visible to V using a spherical cap in the stretched
// frame. The projected area cancels the view-side Smith factor in the PDF.
float3 SampleVisibleGgx(float3 N, float3 V, float alpha, float u1, float u2) {
    float3 up = abs(N.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);
    float3 view = normalize(float3(alpha * dot(V, T), alpha * dot(V, B), max(dot(V, N), 1e-5f)));
    float z = 1.0f - u2 * (1.0f + view.z);
    float radius = sqrt(saturate(1.0f - z * z));
    float phi = SSR_TWO_PI * u1;
    float3 h = view + float3(radius * cos(phi), radius * sin(phi), z);
    h.z = max(h.z, 1e-7f);
    return normalize(alpha * (T * h.x + B * h.y) + N * h.z);
}

// ============================================================================
// Kernel 1: Selective Out-of-Screen / Hit-Miss PT Reflection Fallback
// ============================================================================
#if defined(MDS_HYBRID_SSR_PT)

BIND(0) cbuffer SsrPtParams : register(b0) {
    float4 gViewInvRow0;
    float4 gViewInvRow1;
    float4 gViewInvRow2;
    float4 gViewInvRow3;
    float4 gCamPosCellSize;  // xyz = camera world pos, w = surfel base cell size
    float4 gSunDirIntensity; // xyz = unit world sun dir, w = sun intensity
    float4 gSunColorBounce;  // rgb = sun color, w = reserved
    float4 gSkyZenithIbl;    // rgb = sky zenith, w = ibl intensity
    float4 gSkyHorizonMax;   // rgb = sky horizon, w = max radiance clamp
    float4 gSkyGroundBias;   // rgb = sky ground, w = ray bias
    float4 gCameraSsr;       // x tanHalfFovX, y tanHalfFovY, z ssrMinSmoothness, w ptSamples
    uint4 gDimsFrame;        // x width, y height, z frameIndex, w flags (bit0=useSurfelGi, bit1=sunShadow, bit2=glass reuse)
    uint4 gBvhMatInfo;       // x bvhNodeCount, y bvhTriOffset, z materialCount, w surfelFrameStamp
    uint4 gAtlasInfo;        // x atlasW, y atlasH, z atlasEnabled, w hasAlphaCutout
    float4 gSkyboxInfo;      // x skyMaxRange (>0 enabled), y skyRotation, z skyExposure, w surfel cascade start
    uint4 gLightMeta;        // x lights, y material ID offset, z first non-glass BVH node
    float4 gLightPosRange[4];
    float4 gLightColorType[4];
    float4 gLightDirOuter[4];
    float4 gLightAux[4];
    uint4 gSamplingInfo; // x sky height, y mirror frame, z committed glass frames, w history limit
};

BIND(1) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gRawReflOut : register(u1);
BIND(2) Texture2D<float4> gGBuffer1 : register(t2);
BIND(3) Texture2D<float4> gGBuffer2 : register(t3);
BIND(4) Texture2D<float4> gGBuffer4 : register(t4);
BIND(5) Texture2D<float4> gSsrRaw : register(t5);
#if defined(MDS_RAY_QUERY)
BIND(6) RaytracingAccelerationStructure gTlas : register(t6);
#else
BIND(6) StructuredBuffer<float4> gBvh : register(t6);
#endif
BIND(7) StructuredBuffer<float4> gPositions : register(t7); // xyz = pos, w = uv.x
BIND(8) StructuredBuffer<float4> gNormals : register(t8);   // xyz = normal, w = uv.y
BIND(9) StructuredBuffer<uint> gIndices : register(t9);
#if defined(MDS_HYBRID_GLASS)
BIND(10) Texture2D<float4> gPreviousGlass : register(t10);
uint MaterialId(uint id) { return gIndices[gLightMeta.y + id]; }
#else
BIND(10) StructuredBuffer<uint> gTriMaterial : register(t10);
uint MaterialId(uint id) { return gTriMaterial[id]; }
#endif
BIND(11) StructuredBuffer<SurfelMaterialGpu> gMaterials : register(t11);
BIND(12) StructuredBuffer<SurfelData> gSurfelGrid : register(t12);
BIND(13) StructuredBuffer<uint> gSurfelStamp : register(t13);
BIND(14) Texture2D<float4> gAlbedoAtlas : register(t14);
BIND(15) Texture2D<float4> gSkyboxTex : register(t15);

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

bool TestAlphaPass(uint triId, float2 bary, bool includeGlass) {
    uint matCount = max(gBvhMatInfo.z, 1u);
    uint matIdx = min(MaterialId(triId), matCount - 1u);
    SurfelMaterialGpu mat = gMaterials[matIdx];
    uint flags = uint(mat.emissionFlags.w + 0.5f);
    if ((flags & 2u) == 0u)
        return true;
    if (mat.glass.w > 0.0f)
        return includeGlass;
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
        uint seed = PcgHash(triId ^ PcgHash(gDimsFrame.z) ^ asuint(bary.x) ^ PcgHash(asuint(bary.y)));
        return NextFloat01(seed) < alpha;
    }
    return alpha >= 0.5f;
}

#if defined(MDS_RAY_QUERY)
TraceHit TraceClosestHit(float3 origin, float3 direction, float tMin, float tMax, bool includeGlass = false) {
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
                              q.CandidateTriangleBarycentrics(), includeGlass))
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
                              q.CandidateTriangleBarycentrics(), false)) {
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
    // Roundoff at a shared edge can otherwise reject both triangles.
    const float edgeTolerance = 4.0f * 1.1920929e-7f;
    if (u < -edgeTolerance || u > 1.0f + edgeTolerance) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    float3 q = cross(s, e1);
    float v = dot(dir, q) * invDet;
    if (v < -edgeTolerance || u + v > 1.0f + edgeTolerance) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    float t = dot(e2, q) * invDet;
    if (t < tMin || t > bestT) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    bestT = t;
    bary = saturate(float2(u, v));
    bary.y = min(bary.y, 1.0f - bary.x);
    return true;
}

TraceHit TraceBvh(float3 origin, float3 direction, float tMin, float tMax, bool anyHit, bool includeGlass) {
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
    // Opaque-only endpoints can start at the second BVH root.
    // Glass returns must still see the other panes in front of them.
    uint node = includeGlass ? 0u : gLightMeta.z;
    [loop]
    while (node < gBvhMatInfo.x) {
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
            uint4 triangleRecord = asuint(gBvh[gBvhMatInfo.y + firstOrEnd + i]);
            uint triId = triangleRecord.x;
            uint i0 = triangleRecord.y;
            uint i1 = triangleRecord.z;
            uint i2 = triangleRecord.w;
            float candT = bestT;
            float2 bary;
            if (IntersectTriangle(gPositions[i0].xyz, gPositions[i1].xyz, gPositions[i2].xyz,
                                  origin, direction, tMin, candT, bary)) {
                if (gAtlasInfo.w != 0u && !TestAlphaPass(triId, bary, includeGlass))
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

TraceHit TraceClosestHit(float3 origin, float3 direction, float tMin, float tMax, bool includeGlass = false) {
    return TraceBvh(origin, direction, tMin, tMax, false, includeGlass);
}

bool TraceAnyHit(float3 origin, float3 direction, float tMin, float tMax) {
    return TraceBvh(origin, direction, tMin, tMax, true, false).hit;
}
#endif

uint ComputeSurfelCascade(float3 worldPos, float3 camPos, float cascadeStart) {
    float dist = length(worldPos - camPos);
    float ratio = dist / cascadeStart;
    if (ratio <= 1.0f)
        return 0u;
    return min(uint(floor(log2(ratio))), 4u);
}

// Mirrors and glass share the allocator's fine level for curved receivers.
static const uint DETAIL_LEVEL = 5u;
static const uint LENS_LEVEL = 6u;

float CascadeCellSize(float baseCellSize, uint cascade) {
    if (cascade == LENS_LEVEL)
        return 0.3f * baseCellSize;
    return baseCellSize * (cascade == DETAIL_LEVEL ? 0.5f : exp2(float(cascade)));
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
    float planeDist = abs(dot(diff, s.normalWeight.xyz));
    float midpoint = abs(dot(diff, 0.5f * (s.normalWeight.xyz + queryNormal)));
    planeDist = lerp(planeDist, midpoint, smoothstep(0.90f, 0.99f, nDot));
    float pu = saturate(1.0f - planeDist / max(radius * 0.50f, 1e-3f));
    float planeW = pu * pu * (3.0f - 2.0f * pu);
    if (planeW <= 1e-4f)
        return 0.0f;
    // Squared distance gives nearby surfels comparable influence without
    // extending support past the owning cell's 3x3x3 neighborhood.
    float u = saturate(1.0f - distSq / (maxDist * maxDist));
    float spatialW = u * u * (3.0f - 2.0f * u);
    float normalW = pow(saturate(nDot), 3.0f);
    return spatialW * normalW * planeW;
}

bool LookupSurfelLevel(float3 worldPos, float3 worldN, uint frameStamp, uint cascade,
                       out float3 irradiance) {
    float cellSize = CascadeCellSize(gCamPosCellSize.w, cascade);
    int3 baseCell = int3(floor(worldPos / cellSize - 0.5f));
    float3 irradSum = float3(0.0f, 0.0f, 0.0f);
    float wSum = 0.0f;
    [loop]
    for (int oz = 0; oz <= 1; ++oz) {
        [loop]
        for (int oy = 0; oy <= 1; ++oy) {
            [loop]
            for (int ox = 0; ox <= 1; ++ox) {
                int3 cell = baseCell + int3(ox, oy, oz);
                uint cellIdx = HashSurfelCell(cell, cascade);
                uint baseSlot = cellIdx * SURFEL_SLOTS_PER_CELL;
                [unroll]
                for (uint s = 0u; s < SURFEL_SLOTS_PER_CELL; ++s) {
                    uint slot = baseSlot + s;
                    uint stamp = gSurfelStamp[slot];
                    if (stamp == 0u || (frameStamp - stamp) > SURFEL_MAX_AGE)
                        continue;
                    SurfelData sd = gSurfelGrid[slot];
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
    irradiance = irradSum / max(wSum, 1e-4f);
    return wSum > 1e-4f;
}

bool LookupSurfelGi(float3 worldPos, float3 worldN, uint frameStamp, out float3 irradiance) {
    uint cascade = ComputeSurfelCascade(worldPos, gCamPosCellSize.xyz, gSkyboxInfo.w);
    if (LookupSurfelLevel(worldPos, worldN, frameStamp, cascade, irradiance))
        return true;
    // Reflection and glass hits lack screen-space derivatives. Curved
    // receivers may be stored one level finer than their distance suggests.
    uint finer = cascade > 0u ? cascade - 1u : DETAIL_LEVEL;
    if (LookupSurfelLevel(worldPos, worldN, frameStamp, finer, irradiance))
        return true;
    if (cascade > 1u || gLightMeta.y == 0u)
        return false;
    return LookupSurfelLevel(worldPos, worldN, frameStamp, LENS_LEVEL, irradiance);
}

#include "ray_environment.hlsli"

float3 SampleEquirectHdrSingle(float3 dir) {
    return SampleEquirectHdr(gSkyboxTex, dir, gSkyboxInfo.x, gSkyboxInfo.y, gSkyboxInfo.z, gSamplingInfo.x);
}

float3 EvaluateSkyRadiance(float3 dir) {
    // The traced direction already comes from the GGX distribution.
    // Convolving its miss a second time would blur grazing reflections.
    if (gSkyboxInfo.x > 0.0f)
        return SampleEquirectHdrSingle(dir);
    return AnalyticSky(dir.y, gSkyZenithIbl, gSkyHorizonMax.rgb, gSkyGroundBias.rgb);
}

// Match the units of a cosine-sampled surfel (irradiance / pi). The
// environment lookup is already radiance, even for uncached endpoints.
float3 EvaluateAmbientSky(float3 worldN) {
    if (gSkyboxInfo.x > 0.0f)
        return SampleEnvironmentDiffuse(gSkyboxTex, worldN, gSkyboxInfo.x, gSkyboxInfo.y,
                                        gSkyboxInfo.z, gSamplingInfo.x);
    return AnalyticDiffuse(worldN.y, gSkyZenithIbl, gSkyHorizonMax.rgb, gSkyGroundBias.rgb);
}

float3 LocalLightTransmission(float3 origin, float3 L, float bias, float dist) {
    return TraceAnyHit(origin, L, bias, dist) ? 0.0f : 1.0f;
}

#include "ray_analytic_light.hlsli"

float3 InterfaceNormal(TraceHit hit, float3 incident) {
    uint first = hit.primitive * 3u;
    uint a = gIndices[first], b = gIndices[first + 1u], c = gIndices[first + 2u];
    float3 n = gNormals[a].xyz * (1.0f - hit.bary.x - hit.bary.y) +
               gNormals[b].xyz * hit.bary.x + gNormals[c].xyz * hit.bary.y;
    if (dot(n, n) < 1e-8f)
        n = cross(gPositions[b].xyz - gPositions[a].xyz, gPositions[c].xyz - gPositions[a].xyz);
    if (dot(n, n) < 1e-8f)
        return -incident;
    return normalize(dot(n, incident) > 0.0f ? -n : n);
}

float3 SurfaceAlbedo(TraceHit hit, SurfelMaterialGpu mat) {
    float3 albedo = mat.albedoOpacity.rgb;
    if (gAtlasInfo.z != 0u && (uint(mat.emissionFlags.w) & 1u) != 0u) {
        uint i = hit.primitive * 3u;
        uint a = gIndices[i], b = gIndices[i + 1u], c = gIndices[i + 2u];
        float2 tex = float2(gPositions[a].w, gNormals[a].w) * (1.0f - hit.bary.x - hit.bary.y) +
                     float2(gPositions[b].w, gNormals[b].w) * hit.bary.x +
                     float2(gPositions[c].w, gNormals[c].w) * hit.bary.y;
        albedo *= SampleAtlasLinearRgba(mat.atlasRect.xy + frac(tex) * mat.atlasRect.zw).rgb;
    }
    return albedo;
}

float3 DiffuseRadiance(float3 pos, float3 n, float3 albedo, float bias,
                       bool allowBounce, out bool needsBounce) {
    float3 irradiance = 0;
    bool covered = false;
    if ((gDimsFrame.w & 1u) != 0u)
        covered = LookupSurfelGi(pos, n, gBvhMatInfo.w, irradiance);
    needsBounce = allowBounce && !covered && (gDimsFrame.w & 1u) != 0u;
    if (!covered && !needsBounce)
        irradiance = EvaluateAmbientSky(n);
    float3 sun = gSunDirIntensity.xyz;
    float nl = saturate(dot(n, sun));
    if (nl > 0 && gSunDirIntensity.w > 0 &&
        ((gDimsFrame.w & 2u) == 0u || !TraceAnyHit(pos + n * bias, sun, bias, 10000.0f)))
        irradiance += nl * SSR_INV_PI * gSunDirIntensity.w * gSunColorBounce.rgb;
    return albedo * irradiance + EvaluateAnalyticLightsAtHit(pos, n, albedo, bias);
}

#if defined(MDS_HYBRID_GLASS)
#include "reference_spectrum.hlsli"
// Full-resolution coverage comes from the depth-tested glass mask (t5).
// t2 contains opaque radiance. Reuse it only when both the position and
// surface orientation agree with the actual secondary intersection.
static const float GLASS_EPSILON = 0.0005f;

float3 GlassEndpoint(TraceHit hit, float3 origin, float3 dir, uint2 size) {
    if (!hit.hit)
        return EvaluateSkyRadiance(dir);

    SurfelMaterialGpu mat = gMaterials[MaterialId(hit.primitive)];
    float3 pos = origin + hit.t * dir;
    float3 n = InterfaceNormal(hit, dir);
    float3 v = pos - gCamPosCellSize.xyz;
    float3 view = float3(dot(v, gViewInvRow0.xyz), dot(v, gViewInvRow1.xyz), dot(v, gViewInvRow2.xyz));
    float2 uv = 0.5f + float2(0.5f, -0.5f) * view.xy / (max(view.z, 1e-5f) * gCameraSsr.xy);
    if (view.z > 0.0f && all(uv >= 0.0f) && all(uv < 1.0f)) {
        int3 p = int3(uv * float2(size), 0);
        float depth = gGBuffer4.Load(p).x;
        float3 vn = DecodeGbufferNormal(gGBuffer2.Load(p).xyz);
        float3 worldN = TransformDirRowMajor(vn, gViewInvRow0, gViewInvRow1, gViewInvRow2);
        if (abs(depth - view.z) < 0.012f * view.z && dot(n, worldN) > 0.9f)
            return max(gGBuffer1.Load(p).rgb, 0.0f) + mat.emissionFlags.rgb;
    }

    bool unused;
    return mat.emissionFlags.rgb +
           DiffuseRadiance(pos, n, SurfaceAlbedo(hit, mat), gSkyGroundBias.w, false, unused);
}

// The main path follows refraction, including any total internal reflections.
// Each path keeps one weighted sample of its Fresnel returns. Keeping
// only the strongest loses the other panes' reflected energy. Recycle
// the same slot on subsequent bounces, bounded by the shared step limit.
struct GlassBranch {
    float3 origin;
    float3 direction;
    float weight;
    float3 opticalDepth;
    uint4 media;
};

void MergeGlassBranch(inout GlassBranch selected, GlassBranch candidate, uint seed) {
    float total = selected.weight + candidate.weight;
    if (NextFloat01(seed) * total < candidate.weight)
        selected = candidate;
    selected.weight = total;
}

float GlassEnergy(float weight, float3 depth) {
    return weight * exp(-min(depth.r, min(depth.g, depth.b)));
}

float GlassMasking(float cosine, float alpha) {
    if (alpha == 0.0f)
        return 1.0f;
    if (cosine <= 0.0f)
        return 0.0f;
    return 2.0f * cosine / (cosine + sqrt(cosine * cosine + alpha * alpha * saturate(1.0f - cosine * cosine)));
}

float3 GlassPath(TraceHit hit, float3 dir, uint2 size, uint sampleId, uint sampleCount, uint scramble,
                 inout GlassBranch pending, inout bool stochastic) {
    float3 origin = gCamPosCellSize.xyz;
    float weight = 1.0f;
    float3 opticalDepth = 0.0f, result = 0.0f;
    // One-based material IDs. Reflection never changes the incident medium.
    uint4 media = 0u;
    float4 medium = float4(0, 0, 0, 1);
    GlassBranch deferred = (GlassBranch)0;
    // A return may cross other panes after leaving its own volume.
    // Bound all branches together, including total internal reflections.
    bool returned = false;
    bool multiple = false;
    uint sequence = PcgHash(sampleId + 1u) ^ scramble;
    // A rough lobe carries two samples per return and has a higher floor.
    const float minBranch = sampleCount > 1u ? 0.004f : 0.001f;
    // A stable quad has spare budget for paths that cross a stack
    // several times. Retain the shorter bound on camera motion.
    uint maxSteps = gSamplingInfo.z > 0u ? 32u : 20u;
    uint limit = maxSteps;
    [loop]
    for (uint step = 0u; step < limit; ++step) {
        if (step != 0u)
            hit = TraceClosestHit(origin, dir, GLASS_EPSILON, 10000.0f, true);
        uint id = hit.hit ? MaterialId(hit.primitive) + 1u : 0u;
        SurfelMaterialGpu mat = gMaterials[max(id, 1u) - 1u];
        if (hit.hit)
            opticalDepth += medium.rgb * hit.t;

        if (!hit.hit || mat.glass.w == 0.0f || GlassEnergy(weight, opticalDepth) < 1e-4f) {
            if (GlassEnergy(weight, opticalDepth) >= 1e-4f)
                result += weight * FilterGlassLight(GlassEndpoint(hit, origin, dir, size), opticalDepth);
            // Integrate the weaker internal lobe at half the rough-surface
            // sample rate, pooling both samples' return weights.
            if (!returned && sampleCount > 1u) {
                if ((sampleId & 1u) == 0u) {
                    pending = deferred;
                    break;
                }
                MergeGlassBranch(deferred, pending, sequence ^ 0xa53c9e31u);
            }
            returned = true;
            if (deferred.weight <= 0.0f || step + 1u >= maxSteps)
                break;
            // Budget each return by its surviving RGB throughput, undoing
            // the paired sample weight. Keep the full budget on the main
            // path and for strong or nested reflections. Weak returns
            // get an exit and endpoint, plus up to two extra interfaces.
            float energy = GlassEnergy(deferred.weight, deferred.opticalDepth) / float(min(sampleCount, 2u));
            limit = maxSteps;
            if ((!multiple || gSamplingInfo.z == 0u) && deferred.media.y == 0u && energy < 0.035f)
                limit = min(limit, step + (energy < 0.008f ? 3u : 5u));
            origin = deferred.origin;
            dir = deferred.direction;
            weight = deferred.weight;
            opticalDepth = deferred.opticalDepth;
            media = deferred.media;
            medium = float4(0, 0, 0, 1);
            if (media.x != 0u)
                medium = gMaterials[media.x - 1u].glass;
            deferred = (GlassBranch)0;
            continue;
        }

        // In overlapping volumes a buried boundary only removes its own
        // entry. The most recently entered medium still surrounds the ray.
        if (media.y == id || media.z == id || media.w == id) {
            if (media.y == id)
                media.yz = media.zw;
            else if (media.z == id)
                media.z = media.w;
            media.w = 0u;
            origin += hit.t * dir;
            continue;
        }
        bool exiting = media.x == id;
        float4 target = mat.glass;
        if (exiting) {
            target = float4(0, 0, 0, 1);
            if (media.y != 0u)
                target = gMaterials[media.y - 1u].glass;
        }
        float eta = medium.w / target.w;
        float3 surfaceN = InterfaceNormal(hit, dir);
        float3 normal = surfaceN;
        float rough = mat.albedoOpacity.w;
        float alpha = rough < 0.01f || eta == 1.0f ? 0.0f : rough * rough;
        if (alpha > 0.0f) {
            stochastic = true;
            // Distinct entry and exit facets. Both Fresnel lobes use the
            // same visible normal; Smith masking is applied on the exit side.
            uint seed = step == 0u ? scramble : PcgHash(step) ^ sequence;
            float u = frac(NextFloat01(seed) + float(sampleId) * 0.75487767f);
            float v = frac(NextFloat01(seed) + float(sampleId) * 0.56984029f);
            normal = SampleVisibleGgx(surfaceN, -dir, alpha, u, v);
        }
        float3 transmitted = refract(dir, normal, eta);
        float3 reflected = reflect(dir, normal);
        origin += hit.t * dir;
        if (dot(transmitted, transmitted) < 1e-6f) {
            weight *= GlassMasking(dot(surfaceN, reflected), alpha);
            dir = reflected;
            continue;
        }

        float f = InterfaceFresnel(saturate(-dot(normal, dir)),
                                   saturate(-dot(normal, transmitted)), eta);
        float reflectedWeight = weight * f * GlassMasking(dot(surfaceN, reflected), alpha);
        multiple = multiple || (step > 0u && !returned && media.x == 0u);
        // Further splitting of a sampled return repeatedly spends the
        // path budget on the nearest panes. Sample one Fresnel lobe per
        // interface instead. Its selection PDF cancels its Fresnel weight.
        // A smooth isolated slab still resolves discrete returns exactly.
        // For a smooth slab the entry, exit and endpoint cost three
        // steps. Keep the first two internal returns deterministic
        // (interfaces 3 and 5), then sample the higher orders.
        if (returned && (multiple || stochastic || step > 5u)) {
            stochastic = true;
            uint choose = sequence ^ PcgHash(step + 139u);
            if (NextFloat01(choose) < f) {
                weight *= GlassMasking(dot(surfaceN, reflected), alpha);
                dir = reflected;
                continue;
            }
            f = 0.0f;
        } else if (step == 0u) {
            TraceHit outside = TraceClosestHit(origin, reflected, GLASS_EPSILON, 10000.0f, false);
            result += reflectedWeight * GlassEndpoint(outside, origin, reflected, size);
        } else if (GlassEnergy(reflectedWeight, opticalDepth) >= minBranch) {
            stochastic = stochastic || deferred.weight > 0.0f;
            GlassBranch branch;
            branch.origin = origin;
            branch.direction = reflected;
            branch.weight = reflectedWeight;
            branch.opticalDepth = opticalDepth;
            branch.media = media;
            MergeGlassBranch(deferred, branch, sequence ^ PcgHash(step + 37u));
        }
        // eta = n_incident / n_transmitted. The factors cancel across
        // both faces of a closed pane, also when volumes are nested.
        weight *= (1.0f - f) * eta * eta * GlassMasking(-dot(surfaceN, transmitted), alpha);
        media = exiting ? uint4(media.yzw, 0u) : uint4(id, media.xyz);
        medium = target;
        dir = normalize(transmitted);
    }
    return result;
}

// After eight complete refreshes, alternate neighboring quads. Every
// covered pixel gets exactly one update per cycle, including odd extents.
static const uint GlassWarmupFrames = 32u;

float4 TraceGlassPixel(int2 p, uint2 size) {
    float3 view = ReconstructViewPos(p, size, 1.0f, gCameraSsr.xy);
    float3 dir = normalize(TransformDirRowMajor(view, gViewInvRow0, gViewInvRow1, gViewInvRow2));
    TraceHit first = TraceClosestHit(gCamPosCellSize.xyz, dir, GLASS_EPSILON, 10000.0f, true);
    if (!first.hit)
        return 0.0f;
    SurfelMaterialGpu mat = gMaterials[MaterialId(first.primitive)];
    if (mat.glass.w == 0.0f)
        return 0.0f;
    // No opaque motion vector can track a refracted endpoint. Start a
    // fresh sequence on cuts, refits, parameter changes and mask holes.
    float4 history = 0.0f;
    if ((gDimsFrame.w & 4u) != 0u)
        history = gPreviousGlass.Load(int3(p, 0));
    uint age = max(gSamplingInfo.z, 1u) - 1u;
    uint cycle = age / 4u;
    if (age >= GlassWarmupFrames)
        cycle = GlassWarmupFrames / 4u + (age - GlassWarmupFrames) / 8u;
    uint phase = history.a > 0.5f ? cycle + 1u : 0u;
    bool rough = mat.albedoOpacity.w >= 0.01f;
    bool stochastic = rough;
    // A nearly specular pane has little angular spread. Trace its GGX
    // lobe even at one sample. Spend extra rays where the exit surface
    // magnifies facet changes, then amortize them across stable frames.
    uint start = phase;
    uint samples = 1u;
    if (rough) {
        uint vertex = first.primitive * 3u;
        float3 n = gNormals[gIndices[vertex]].xyz;
        bool curved = dot(n, gNormals[gIndices[vertex + 1u]].xyz) < 0.99999f ||
                      dot(n, gNormals[gIndices[vertex + 2u]].xyz) < 0.99999f;
        if (mat.albedoOpacity.w > (curved ? 0.055f : 0.07f)) {
            uint initial = mat.albedoOpacity.w > 0.20f ? 4u : 2u;
            // After the cold batch, trace four pairs before switching
            // to singles. Keep the pair starts even for branch sharing.
            samples = phase == 0u ? initial : (phase <= 4u ? 2u : 1u);
            if (phase > 0u)
                start = initial + (phase - 1u) + min(phase - 1u, 4u);
        }
    }
    uint scramble = PcgHash(uint(p.x) + uint(p.y) * size.x);
    float3 sum = 0;
    GlassBranch pending = (GlassBranch)0;
    [loop]
    for (uint i = 0u; i < samples; ++i) {
        if ((i & 1u) == 0u)
            pending = (GlassBranch)0;
        sum += GlassPath(first, dir, size, (start & 4095u) + i, samples, scramble, pending, stochastic);
    }
    float3 radiance = sum / float(samples);
    // A deterministic slab should pick up changes to its receiver at
    // once. Limit the influence of early samples while the GI cache warms.
    if (stochastic && phase > 0u) {
        // Give freshly rebuilt irradiance little influence, then count
        // the two samples per initial refresh as the receiver settles.
        float prior = min(float(max(gSamplingInfo.w, 1u) - 1u),
                          phase <= 4u ? 1.0f : 1.0f + 2.0f * float(phase - 4u));
        radiance = lerp(history.rgb, radiance, float(samples) / (prior + float(samples)));
    }
    return float4(clamp(radiance, 0.0f, 65504.0f), 1.0f);
}

// Compact only rays needing an update. Each group covers 8x8 fresh or
// 16x16 stable pixels. A newly covered tile can request all 256 entries.
// Keeping the queue local avoids an indirect dispatch and CPU readback.
groupshared uint glassCount;
groupshared uint glassQueue[256];

[numthreads(8, 8, 1)]
void RayHybridGlassCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID,
                      uint index : SV_GroupIndex) {
    uint2 size;
    gSsrRaw.GetDimensions(size.x, size.y);
    bool reuse = (gDimsFrame.w & 4u) != 0u;
    uint side = reuse ? 2u : 1u;
    uint2 base = group.xy * (8u * side);
    if (index == 0u)
        glassCount = 0u;
    GroupMemoryBarrierWithGroupSync();
    [loop]
    for (uint i = 0u; i < side * side; ++i) {
        uint2 local = lane.xy * side + uint2(i & 1u, i >> 1u);
        uint2 p = base + local;
        if (any(p >= size))
            continue;
        bool covered = gLightMeta.y != 0u && gSsrRaw.Load(int3(p, 0)).a >= 0.5f;
        float4 previous = 0.0f;
        uint quad = (p.x >> 1u) ^ (p.y >> 1u);
        bool refresh = i == (gDimsFrame.z & 3u);
        if (gSamplingInfo.z > GlassWarmupFrames)
            refresh = refresh && ((quad ^ ((gSamplingInfo.z - 1u) >> 2u)) & 1u) == 0u;
        if (covered && reuse && !refresh)
            previous = gPreviousGlass.Load(int3(p, 0));
        // Keep the history store outside nested continue paths. FXC can
        // eliminate the UAV write while retaining the alpha test there.
        if (!covered || previous.a > 0.5f) {
            gRawReflOut[p] = previous;
        } else {
            uint slot;
            InterlockedAdd(glassCount, 1u, slot);
            glassQueue[slot] = local.x | (local.y << 4u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    [loop]
    for (uint ray = index; ray < glassCount; ray += 64u) {
        uint packed = glassQueue[ray];
        uint2 p = base + uint2(packed & 15u, packed >> 4u);
        gRawReflOut[p] = TraceGlassPixel(int2(p), size);
    }
}
#else
float3 CosineBounce(float3 n, uint seed) {
    float u = NextFloat01(seed);
    float angle = SSR_TWO_PI * NextFloat01(seed);
    float3 up = abs(n.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 t = normalize(cross(up, n));
    return sqrt(1.0f - u) * n + sqrt(u) * (cos(angle) * t + sin(angle) * cross(n, t));
}

// Follow the glossy part of a secondary hit. At the path limit, or for
// a broad lobe, the irradiance cache carries the remaining energy.
float3 TraceReflectionPath(float3 origin, float3 dir, float bias, bool roughRay,
                           uint bounceSeed, out float firstDistance) {
    firstDistance = 1000.0f;
    float3 radiance = 0.0f;
    float3 throughput = 1.0f;
    // A rough primary already integrates a wide footprint. Spend at
    // most one continuation there, keeping two for a sharp mirror.
    uint maxSegments = roughRay ? 2u : 3u;
    [loop]
    for (uint segment = 0u; segment < maxSegments; ++segment) {
        TraceHit hit = TraceClosestHit(origin, dir, bias, 10000.0f);
        if (!hit.hit) {
            radiance += throughput * EvaluateSkyRadiance(dir);
            break;
        }
        if (segment == 0u)
            firstDistance = hit.t;
        float3 pos = origin + dir * hit.t;
        float3 n = InterfaceNormal(hit, dir);
        uint materialId = min(MaterialId(hit.primitive), max(gBvhMatInfo.z, 1u) - 1u);
        SurfelMaterialGpu mat = gMaterials[materialId];
        float3 albedo = SurfaceAlbedo(hit, mat);
        radiance += throughput * mat.emissionFlags.rgb;
        bias = max(gSkyGroundBias.w, hit.t * 0.002f);

        float3 next = 0.0f;
        float metal = mat.glass.x;
        float smoothness = mat.glass.y;
        if (mat.glass.w == 0.0f) {
            float dielectric = (1.0f - metal) * smoothness;
            float3 conductor = albedo * (metal / max(1.0f - dielectric, 1e-6f));
            float cosine = saturate(-dot(n, dir));
            float3 glossy = lerp(conductor, metal, pow(1.0f - cosine, 5.0f)) +
                            DielectricReturn(dielectric, mat.glass.z, cosine);
            // Two broad lobes are better represented by filtered irradiance
            // than by one sharp continuation from an already scattered ray.
            float minSmooth = roughRay ? 0.60f : 0.35f;
            float continuation = segment + 1u < maxSegments ? smoothstep(minSmooth, 0.8f, smoothness) : 0.0f;
            next = throughput * continuation * glossy;
            if (max(next.x, max(next.y, next.z)) < 0.005f) {
                next = 0.0f;
                continuation = 0.0f;
            }
            // Return the untraced fraction to the broad cache lobe.
            albedo = max(albedo - conductor, 0.0f) + (1.0f - continuation) * glossy;
        }

        bool needsBounce = false;
        if (any(albedo > 0.0f)) {
            bool allowBounce = roughRay && segment == 0u && !any(next > 0.0f);
            radiance += throughput * DiffuseRadiance(pos, n, albedo, bias, allowBounce, needsBounce);
        }
        if (needsBounce) {
            // An uncached wall may face a local emitter. Trace one cosine
            // direction instead of assuming unoccluded sky irradiance.
            throughput *= albedo;
            origin = pos + n * bias;
            dir = CosineBounce(n, bounceSeed);
            continue;
        }
        if (!any(next > 0.0f))
            break;
        throughput = next;
        origin = pos + n * bias;
        dir = reflect(dir, n);
    }
    return radiance;
}

[numthreads(8, 8, 1)]
void RayHybridSsrPtFallbackCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFrame.x || tid.y >= gDimsFrame.y)
        return;

    uint gbW = gDimsFrame.x;
    uint gbH = gDimsFrame.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFrame.xy);
    // Plane zero traces the regular grid. The other planes complete
    // each 2x2 footprint only where a deterministic mirror ray is needed.
    uint2 offset = uint2(tid.z & 1u, tid.z >> 1u);
    uint2 coord = tid.xy * traceScale + offset;
    if (any(coord >= gbSize))
        return;
    int2 gbP = int2(coord);
    float4 gb1 = gGBuffer1.Load(int3(gbP, 0));
    float linearDepth = gGBuffer4.Load(int3(gbP, 0)).x;
    float smoothness = gb1.w;
    if ((tid.z != 0u && smoothness < MIRROR_SMOOTHNESS) ||
        linearDepth <= 0.0f || smoothness < gCameraSsr.z) {
        gRawReflOut[gbP] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }

    float4 ssr = gSsrRaw.Load(int3(gbP, 0));
    if (ssr.a < 0.0f) {
        gRawReflOut[gbP] = float4(0, 0, 0, -1);
        return;
    }
    float ssrConf = saturate(ssr.a);
    float3 ssrRgb = max(ssr.rgb, 0.0f);

    // Fast path: clean interior screen-space hit skips RT ray tracing entirely.
    if (ssrConf >= 0.99f) {
        gRawReflOut[gbP] = float4(clamp(ssrRgb, 0.0f, 65504.0f), 1.0f);
        return;
    }

    // Keep whole 8x8 groups coherent and all four native mirror planes
    // in phase. The negative tag distinguishes reuse from a miss (-1).
    bool roughRay = smoothness < MIRROR_SMOOTHNESS;
    uint sampleFrame = gDimsFrame.z;
    if (gSamplingInfo.y != 0u) {
        uint frame = gSamplingInfo.y - 1u;
        uint tile = (tid.x >> 3u) + (tid.y >> 3u);
        uint mask = roughRay ? 1u : 3u;
        if (((frame + tile) & mask) != 0u) {
            gRawReflOut[gbP] = float4(0, 0, 0, REUSE_REFLECTION);
            return;
        }
        // Advance the low-discrepancy sequence once per new observation.
        sampleFrame -= (frame + 1u) >> 1u;
    }

    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraSsr.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));
    float3 worldV = normalize(gCamPosCellSize.xyz - worldPos);

    float rough = clamp(1.0f - smoothness, 0.02f, 1.0f);
    float alpha = rough * rough;
    float bias = max(gSkyGroundBias.w, linearDepth * 0.002f);
    float3 origin = worldPos + worldN * bias;

    uint ptSamples = max(1u, uint(gCameraSsr.w + 0.5f));
    if (!roughRay)
        ptSamples = 1u; // Perfect mirror needs only 1 deterministic ray.

    // Rotate stratified GGX samples across frames. With one ray per pixel
    // the temporal filter otherwise sees repeated clusters of ceiling hits.
    uint seed = PcgHash(tid.x + PcgHash(tid.y + 101u));
    float phase = float(sampleFrame & 4095u);
    float azimuthShift = frac(NextFloat01(seed) + phase * 0.75487767f);
    float radialShift = frac(NextFloat01(seed) + phase * 0.56984029f);
    float maxRad = max(gSkyHorizonMax.w, 1.0f);
    float3 idealR = normalize(reflect(-worldV, worldN));
    float3 radAccum = float3(0.0f, 0.0f, 0.0f);
    float hitDistAccum = 0.0f;

    [loop]
    for (uint s = 0u; s < ptSamples; ++s) {
        float3 dir = idealR;
        float sampleWeight = 1.0f;
        if (roughRay) {
            float u1 = (float(s) + azimuthShift) / float(ptSamples);
            float u2 = frac(radialShift + float(reversebits(s)) * (1.0f / 4294967296.0f));
            float3 H = SampleVisibleGgx(worldN, worldV, alpha, u1, u2);
            dir = reflect(-worldV, H);
            float nl = dot(dir, worldN);
            if (nl <= 0.0f)
                continue;
            sampleWeight = 2.0f * nl / (nl + sqrt(nl * nl + alpha * alpha * saturate(1.0f - nl * nl)));
        }

        float hitDist;
        uint bounceSeed = PcgHash(seed ^ PcgHash(sampleFrame) ^ PcgHash(s));
        float3 li = TraceReflectionPath(origin, dir, bias, roughRay, bounceSeed, hitDist);
        float lum = Luminance(li);
        if (lum > maxRad)
            li *= (maxRad / lum);
        radAccum += sampleWeight * max(li, 0.0f);
        hitDistAccum += hitDist;
    }

    float3 ptRad = radAccum / float(ptSamples);
    float avgHitDist = hitDistAccum / float(ptSamples);
    float3 combined = lerp(ptRad, ssrRgb, ssrConf);
    gRawReflOut[gbP] = float4(clamp(combined, 0.0f, 65504.0f), max(avgHitDist, 0.01f));
}

#endif // MDS_HYBRID_GLASS

// ============================================================================
// Kernel 2: Reflection SVGF Temporal Reprojection (Virtual Parallax + Surface)
// ============================================================================
#elif defined(MDS_REFL_SVGF_TEMPORAL)

BIND(0) cbuffer ReflSvgfTemporalParams : register(b0) {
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
    float4 gTemporalParams; // x maxHistory, y alphaMin, z camPosX, w camPosY
    float4 gCamPosZPad;     // x camPosZ, y/z/w reserved
    uint4 gDimsFlags;       // x width, y height, z reuseHistory, w bypass / motion vectors / interleaved
};

BIND(1) Texture2D<float4> gGBuffer1 : register(t1);
BIND(2) Texture2D<float4> gGBuffer2 : register(t2);
BIND(3) Texture2D<float4> gGBuffer4 : register(t3);
BIND(4) Texture2D<float4> gRawReflIn : register(t4);
BIND(5) StructuredBuffer<HybridReflHistory> gPrevReflHistory : register(t5);
BIND(6) RWStructuredBuffer<HybridReflHistory> gCurrReflHistory : register(u6);
BIND(7) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gReflAtrousInit : register(u7);
BIND(8) Texture2D<float4> gMotionVectors : register(t8);

uint PixelIndex(int2 p) {
    return uint(p.y) * gDimsFlags.x + uint(p.x);
}

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsFlags.x) && p.y < int(gDimsFlags.y);
}

[numthreads(8, 8, 1)]
void RayHybridReflSvgfTemporalCS(uint3 tid : SV_DispatchThreadID) {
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
    float4 raw = gRawReflIn.Load(int3(gbP, 0));
    float linearDepth = gGBuffer4.Load(int3(gbP, 0)).x;

    bool interleaved = (gDimsFlags.w & 4u) != 0u;
    if (interleaved && raw.a == REUSE_REFLECTION) {
        // A skipped sample carries its moments and count unchanged.
        HybridReflHistory h = gPrevReflHistory[idx];
        gCurrReflHistory[idx] = h;
        float3 color = float3(UnpackHalf2(h.rgbRG), UnpackHalf2(h.rgbBHitDist).x);
        float variance = max(h.secondMoment - h.mean * h.mean, 0.0f);
        gReflAtrousInit[p] = float4(color, h.historyLen > 0.0f ? variance : -1.0f);
        return;
    }

    if (linearDepth <= 0.0f || raw.a < 0.0f) {
        HybridReflHistory emptyH;
        emptyH.rgbRG = 0u;
        emptyH.rgbBHitDist = 0u;
        emptyH.mean = 0.0f;
        emptyH.secondMoment = 0.0f;
        emptyH.historyLen = 0.0f;
        emptyH.linearDepth = 0.0f;
        emptyH.packedWorldNormal = 0u;
        emptyH.packedSmooth = 0u;
        gCurrReflHistory[idx] = emptyH;
        gReflAtrousInit[p] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }

    float smoothness = gGBuffer1.Load(int3(gbP, 0)).w;
    float3 viewN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraParams.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));
    float3 camPos = float3(gTemporalParams.z, gTemporalParams.w, gCamPosZPad.x);

    float3 rgb = max(raw.rgb, 0.0f);
    float hitDist = max(raw.a, 0.01f);
    float lum = Luminance(rgb);
    float m1 = lum;
    float m2 = lum * lum;
    float historyLen = 1.0f;

    bool bypass = ((gDimsFlags.w & 1u) != 0u);
    bool hasMotionVectors = ((gDimsFlags.w & 2u) != 0u);
    if (!bypass && gDimsFlags.z != 0u) {
        float2 currUv = (float2(gbP) + 0.5f) / float2(gbSize);
        float4 camClip = TransformPointRowMajor4(worldPos, gPrevViewProjRow0, gPrevViewProjRow1,
                                                 gPrevViewProjRow2, gPrevViewProjRow3);
        float3 prevSurfaceView = TransformPointRowMajor(worldPos, gPrevViewRow0, gPrevViewRow1,
                                                        gPrevViewRow2, gPrevViewRow3);
        float prevExpectedZ = prevSurfaceView.z;
        float2 prevUv = float2(-1.0f, -1.0f);
        bool validReproj = false;
        bool useMv = false;
        if (hasMotionVectors) {
            float4 mv = gMotionVectors.Load(int3(gbP, 0));
            if (mv.a > 0.5f && mv.z > 1e-4f) {
                float2 mvPrevUv = currUv + mv.xy;
                bool objectMoved = true;
                if (smoothness > 0.75f && hitDist < 500.0f && camClip.w > 1e-4f) {
                    float2 camNdc = camClip.xy / camClip.w;
                    float2 camPrevUv = float2(camNdc.x * 0.5f + 0.5f, 0.5f - camNdc.y * 0.5f);
                    float2 diffPx = (mvPrevUv - camPrevUv) * float2(gDimsFlags.xy);
                    objectMoved = (dot(diffPx, diffPx) > 0.25f);
                }
                if (objectMoved) {
                    prevUv = mvPrevUv;
                    prevExpectedZ = mv.z;
                    validReproj = true;
                    useMv = true;
                }
            }
        }
        if (!useMv) {
            // Use virtual reflection point parallax for smooth static mirrors so moving-camera
            // reflections track the reflected object instead of smearing across the mirror surface.
            float3 reprojPos = worldPos;
            if (smoothness > 0.75f && hitDist < 500.0f) {
                float3 viewRay = normalize(worldPos - camPos);
                float parallaxW = saturate((smoothness - 0.75f) * 4.0f);
                reprojPos = worldPos + viewRay * (hitDist * parallaxW);
            }
            float4 prevClip = TransformPointRowMajor4(reprojPos, gPrevViewProjRow0,
                                                      gPrevViewProjRow1, gPrevViewProjRow2,
                                                      gPrevViewProjRow3);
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
                        HybridReflHistory h = gPrevReflHistory[PixelIndex(tap)];
                        if (h.historyLen <= 0.0f || h.linearDepth <= 0.0f)
                            continue;
                        if (abs(h.linearDepth - prevExpectedZ) > depthTol)
                            continue;
                        float3 prevN = DecodeOctahedral(UnpackHalf2(h.packedWorldNormal));
                        if (dot(worldN, prevN) < gCameraParams.w)
                            continue;
                        float prevSmooth = UnpackHalf2(h.packedSmooth).x;
                        if (abs(prevSmooth - smoothness) > 0.15f)
                            continue;
                        float2 rg = UnpackHalf2(h.rgbRG);
                        float2 bd = UnpackHalf2(h.rgbBHitDist);
                        wSum += bw;
                        oldRgb += bw * float3(rg, bd.x);
                        oldM1 += bw * h.mean;
                        oldM2 += bw * h.secondMoment;
                        oldLen += bw * h.historyLen;
                    }
                }

                if (wSum > 0.25f) {
                    oldRgb /= wSum;
                    oldM1 /= wSum;
                    oldM2 /= wSum;
                    oldLen /= wSum;

                    // Tight 3x3 neighborhood clamp (tighter on glossy/mirror reflections to prevent lag)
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
                            float4 qRaw = gRawReflIn.Load(int3(gbQ, 0));
                            if (qRaw.a >= 0.0f) {
                                lo = min(lo, max(qRaw.rgb, 0.0f));
                                hi = max(hi, max(qRaw.rgb, 0.0f));
                            }
                        }
                    }
                    // The reflection hit can project very little motion while the
                    // receiver crosses several pixels (especially on a curved mirror).
                    float2 travel = (prevUv - currUv) * float2(gbSize);
                    float speed = length(travel);
                    if (!useMv && camClip.w > 1e-4f) {
                        float2 surfaceUv = (camClip.xy / camClip.w) * float2(0.5f, -0.5f) + 0.5f;
                        speed = max(speed, length((surfaceUv - currUv) * float2(gbSize)));
                    }
                    float moving = smoothstep(0.05f, 1.0f, speed);
                    float mirror = smoothstep(0.90f, MIRROR_SMOOTHNESS, smoothness);
                    float stable = (1.0f - moving) * (1.0f - mirror) * saturate(wSum);
                    float oldVar = max(0.0f, oldM2 - oldM1 * oldM1);
                    // One noisy 3x3 footprint may miss an emitter entirely.
                    float3 slack = 0.02f + 0.10f * hi + stable * min(sqrt(oldVar), oldM1);
                    // A partial footprint can miss a bright emitter. Only
                    // trust it to constrain history on a full-rate frame.
                    if (!interleaved)
                        oldRgb = clamp(oldRgb, max(lo - slack, 0.0f), min(hi + slack, 65504.0f));

                    historyLen = min(oldLen + 1.0f, max(gTemporalParams.x, 1.0f));
                    float response = lerp(gTemporalParams.y, gTemporalParams.y * gTemporalParams.y, stable);
                    float alpha = max(response, 1.0f / historyLen);
                    // Polished reflections use a deterministic ray. Follow its
                    // current hit during motion to avoid dragging old highlights.
                    alpha = lerp(alpha, 1.0f, moving * mirror);
                    rgb = lerp(oldRgb, rgb, alpha);
                    float oldClampedL = Luminance(oldRgb);
                    m1 = lerp(oldClampedL, lum, alpha);
                    m2 = lerp(oldClampedL * oldClampedL + oldVar, lum * lum, alpha);
                }
            }
        }
    }

    float lumaVar = max(0.0f, m2 - m1 * m1);
    if (!bypass && historyLen < 4.0f && smoothness < MIRROR_SMOOTHNESS) {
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
                    float4 qRaw = gRawReflIn.Load(int3(gbQ, 0));
                    if (qRaw.a >= 0.0f) {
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

    HybridReflHistory outH;
    outH.rgbRG = PackHalf2(clamp(rgb.rg, 0.0f, 65504.0f));
    outH.rgbBHitDist = PackHalf2(float2(clamp(rgb.b, 0.0f, 65504.0f), min(hitDist, 65504.0f)));
    outH.mean = m1;
    outH.secondMoment = m2;
    outH.historyLen = historyLen;
    outH.linearDepth = linearDepth;
    outH.packedWorldNormal = PackHalf2(EncodeOctahedral(worldN));
    outH.packedSmooth = PackHalf2(float2(smoothness, 0.0f));
    gCurrReflHistory[idx] = outH;

    gReflAtrousInit[p] = float4(clamp(rgb, 0.0f, 65504.0f), lumaVar);
}

// ============================================================================
// Kernel 3: Roughness-Aware Reflection SVGF À-Trous Wavelet Filter
// ============================================================================
#elif defined(MDS_REFL_SVGF_ATROUS)

BIND(0) cbuffer ReflSvgfAtrousParams : register(b0) {
    uint4 gDimsStep;   // x width, y height, z stepSize (0 = bypass copy), w isFinalPass
    float4 gPhiParams; // xyz filter parameters, w: 1 wavelet, 2 resolve, 3 static resolve
};

BIND(1) Texture2D<float4> gGBuffer1 : register(t1);
BIND(2) Texture2D<float4> gGBuffer2 : register(t2);
BIND(3) Texture2D<float4> gGBuffer4 : register(t3);
BIND(4) Texture2D<float4> gReflAtrousIn : register(t4);
BIND(5) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gReflAtrousOut : register(u5);
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gOutputRefl : register(u6);
BIND(7) Texture2D<float4> gNativeReflection : register(t7);
BIND(8) Texture2D<float4> gPreviousReflection : register(t8);

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsStep.x) && p.y < int(gDimsStep.y);
}

// The half-resolution SVGF grid has no history for the three extra
// lanes. Keep the current native image sharp when the view changes.
float4 ResolveMirror(int2 p, float centerDepth) {
    float4 mirror = gNativeReflection.Load(int3(p, 0));
    if (mirror.a == REUSE_REFLECTION && gPhiParams.w > 2.5f)
        return gPreviousReflection.Load(int3(p, 0));
    // Integrate the subpixel lobe only where curvature magnifies
    // the reflected footprint. Preserve planar mirrors and silhouettes.
    float3 n = DecodeGbufferNormal(gGBuffer2.Load(int3(p, 0)).xyz);
    float3 sum = 0.0f;
    float weight = 0.0f;
    const int2 taps[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [unroll]
    for (int t = 0; t < 4; ++t) {
        int2 q = p + taps[t];
        if (!InBounds(q) || gGBuffer1.Load(int3(q, 0)).w < MIRROR_SMOOTHNESS)
            continue;
        float4 adjacent = gNativeReflection.Load(int3(q, 0));
        if (adjacent.a < 0.0f || abs(gGBuffer4.Load(int3(q, 0)).x - centerDepth) > centerDepth * 0.03f)
            continue;
        float3 qn = DecodeGbufferNormal(gGBuffer2.Load(int3(q, 0)).xyz);
        float d = 1.0f - dot(n, qn);
        float w = smoothstep(4e-6f, 1.2e-4f, d) * (1.0f - smoothstep(0.003f, 0.02f, d));
        sum += adjacent.rgb * w;
        weight += w;
    }
    mirror.rgb = (mirror.rgb * 6.0f + sum) / (6.0f + weight);
    // Reuse the resolved pixel only for an identical camera, geometry
    // and lighting key. Filter before blending to avoid feedback blur.
    if (gPhiParams.w > 2.5f && mirror.a >= 0.0f) {
        float4 previous = gPreviousReflection.Load(int3(p, 0));
        float diff = length(previous.rgb - mirror.rgb);
        float scale = 0.03f + 0.3f * length(mirror.rgb);
        float reuse = 0.92f * (1.0f - smoothstep(scale, 2.0f * scale, diff));
        if (previous.a > 0.0f)
            mirror.rgb = lerp(mirror.rgb, previous.rgb, reuse);
    }
    return float4(max(mirror.rgb, 0.0f), mirror.a >= 0.0f ? 1.0f : 0.0f);
}

[numthreads(8, 8, 1)]
void RayHybridReflSvgfAtrousCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsStep.x || tid.y >= gDimsStep.y)
        return;

    int2 p = int2(tid.xy);
    // Final bilateral upsample path when gPhiParams.w > 1.5 (half-res -> full-res).
    if (gPhiParams.w > 1.5f) {
        float centerDepth = gGBuffer4.Load(int3(p, 0)).x;
        float centerSmooth = gGBuffer1.Load(int3(p, 0)).w;
        if (centerDepth <= 0.0f) {
            gOutputRefl[p] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        if (centerSmooth >= MIRROR_SMOOTHNESS) {
            gOutputRefl[p] = ResolveMirror(p, centerDepth);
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
        [unroll]
        for (int dy = 0; dy < 2; ++dy) {
            [unroll]
            for (int dx = 0; dx < 2; ++dx) {
                int2 tap = clamp(base + int2(dx, dy), int2(0, 0), inSize - int2(1, 1));
                float4 val = gReflAtrousIn.Load(int3(tap, 0));
                if (val.a < 0.0f)
                    continue;
                int2 gbTap = tap * 2;
                float qDepth = gGBuffer4.Load(int3(gbTap, 0)).x;
                if (qDepth <= 0.0f)
                    continue;
                float qSmooth = gGBuffer1.Load(int3(gbTap, 0)).w;
                float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbTap, 0)).xyz);
                float bw = (dx == 0 ? (1.0f - fracT.x) : fracT.x) * (dy == 0 ? (1.0f - fracT.y) : fracT.y);
                float wn = pow(saturate(dot(centerN, qN)), phiNormal * 0.5f);
                float wz = exp(-abs(centerDepth - qDepth) / depthScale);
                float ws = exp(-abs(centerSmooth - qSmooth) * 16.0f);
                float w = bw * wn * wz * ws;
                if (w > 1e-5f) {
                    wSum += w;
                    rgbSum += w * max(val.rgb, 0.0f);
                }
            }
        }
        if (wSum > 1e-5f) {
            gOutputRefl[p] = float4(clamp(rgbSum / wSum, 0.0f, 65504.0f), 1.0f);
        } else {
            int2 nn = clamp(int2(floor(tc + 0.5f)), int2(0, 0), inSize - int2(1, 1));
            float4 val = gReflAtrousIn.Load(int3(nn, 0));
            gOutputRefl[p] = float4(max(val.rgb, 0.0f), val.a >= 0.0f ? 1.0f : 0.0f);
        }
        return;
    }

    uint gbW = gDimsStep.x;
    uint gbH = gDimsStep.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsStep.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 center = gReflAtrousIn.Load(int3(p, 0));
    float centerDepth = gGBuffer4.Load(int3(gbP, 0)).x;
    float centerSmooth = gGBuffer1.Load(int3(gbP, 0)).w;

    // Preserve razor-sharp reflections on near-perfect mirrors
    // and bypass invalid/uncovered pixels.
    if (centerDepth <= 0.0f || center.a < 0.0f || gDimsStep.z == 0u || centerSmooth >= MIRROR_SMOOTHNESS) {
        gReflAtrousOut[p] = center;
        if (gDimsStep.w != 0u) {
            float valid = (centerDepth > 0.0f && center.a >= 0.0f) ? 1.0f : 0.0f;
            gOutputRefl[p] = float4(max(center.rgb, 0.0f), valid);
        }
        return;
    }

    float3 centerN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);
    float centerLum = Luminance(max(center.rgb, 0.0f));
    float rough = clamp(1.0f - centerSmooth, 0.06f, 1.0f);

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
            float qVar = gReflAtrousIn.Load(int3(q, 0)).a;
            if (qVar < 0.0f)
                continue;
            float w = kGauss[vx + 1] * kGauss[vy + 1];
            filtVar += w * qVar;
            varW += w;
        }
    }
    filtVar /= max(varW, 1e-4f);

    int stepSize = int(gDimsStep.z);
    float phiColor = max(gPhiParams.x, 0.1f) * lerp(0.5f, 1.35f, rough);
    // A broad GGX lobe tolerates more normal variation on curved surfaces.
    // Preserve the tight normal cutoff for polished reflections.
    float alpha = rough * rough;
    float phiNormal = max(gPhiParams.y / (1.0f + gPhiParams.y * alpha * alpha), 1.0f);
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
            float4 qVal = gReflAtrousIn.Load(int3(q, 0));
            if (qVal.a < 0.0f)
                continue;
            float qSmooth = gGBuffer1.Load(int3(gbQ, 0)).w;
            float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbQ, 0)).xyz);
            float h = kKernel[dx + 1] * kKernel[dy + 1];
            float wn = pow(saturate(dot(centerN, qN)), phiNormal);
            float wz = exp(-abs(centerDepth - qDepth) / depthScale);
            float ws = exp(-abs(centerSmooth - qSmooth) * 16.0f);
            float wl = exp(-abs(centerLum - Luminance(max(qVal.rgb, 0.0f))) / sigmaL);
            float w = h * wn * wz * ws * wl;
            sumRgb += w * max(qVal.rgb, 0.0f);
            sumVar += w * w * max(qVal.a, 0.0f);
            wSum += w;
        }
    }

    float3 outRgb = clamp(sumRgb / max(wSum, 1e-5f), 0.0f, 65504.0f);
    float outVar = sumVar / max(wSum * wSum, 1e-6f);
    gReflAtrousOut[p] = float4(outRgb, outVar);
    if (gDimsStep.w != 0u)
        gOutputRefl[p] = float4(outRgb, 1.0f);
}

#endif
