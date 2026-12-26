// MikuDanceStudio-NG Hybrid Real-Time Ray Tracing Shaders (HLSL SM5.0/SM6.0/SM6.5 / SPIR-V 1.3)
// Three compute entry points sharing strictly disjoint slots 0..7 so every
// backend (Null contract, D3D11 CS5.0, D3D12 DXIL/RayQuery, Vulkan SPIR-V/RayQuery)
// executes the exact same RenderGraph passes without CPU readback:
//   1. MDS_HYBRID_SHADOW_AO     -> RayHybridShadowAoCS (RT soft sun shadows + RTAO + bent normal)
//   2. MDS_HYBRID_SVGF_TEMPORAL -> RayHybridSvgfTemporalCS (reprojection + moments + variance bootstrap)
//   3. MDS_HYBRID_SVGF_ATROUS   -> RayHybridSvgfAtrousCS (variance-guided à-trous + final resolve)

#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(fmt) [[vk::image_format(fmt)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(fmt)
#endif

static const float HYBRID_PI = 3.14159265359f;
static const float HYBRID_TWO_PI = 6.28318530718f;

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

// Persistent per-pixel SVGF temporal history (32 bytes, 16-byte aligned).
struct HybridPixelHistory {
    float shadow;
    float ao;
    float shadowM2;
    float aoM2;
    float historyLen;
    float linearDepth;
    uint packedWorldNormal;
    uint packedBentNormal;
};

// Shared hit-point material record (64 bytes, 16-byte aligned).
struct SurfelMaterialGpu {
    float4 albedoOpacity; // linear albedo, opacity (roughness for glass)
    float4 emissionFlags; // linear emission, atlas/cutout flags
    float4 atlasRect;
    float4 glass;         // sigma.rgb, IOR (zero for non-glass)
};

// ============================================================================
// Kernel 1: RT Soft Sun Shadows + RTAO + Bent Normal
// ============================================================================
#if defined(MDS_HYBRID_SHADOW_AO)
#include "reference_spectrum.hlsli"

BIND(0) cbuffer HybridShadowAoParams : register(b0) {
    float4 gViewInvRow0;
    float4 gViewInvRow1;
    float4 gViewInvRow2;
    float4 gViewInvRow3;
    float4 gViewRow0;
    float4 gViewRow1;
    float4 gViewRow2;
    float4 gSunDirRadius; // xyz unit world sun dir (toward sun), w angular radius (rad)
    float4 gCameraAo;     // x tanHalfFovX, y tanHalfFovY, z rtaoRadius, w rtaoBias
    float4 gAoScale;      // x rtaoIntensity, y shadowSamples, z rtaoSamples, w hasGlassMask
    uint4 gDimsFlags;     // x width, y height, z frameIndex, w flags (bit0=shadow, bit1=ao, bit2=clear)
    uint4 gBvhInfo;       // x nodeCount, y triangleIdOffset, z materialCount, w glass flags (bit0=tint, bit1=focus)
    uint4 gAtlasInfo;     // x atlasWidth, y atlasHeight, z atlasEnabled, w hasAlphaCutout
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gRawShadowAo : register(u3);
#if defined(MDS_RAY_QUERY)
BIND(4) RaytracingAccelerationStructure gTlas : register(t4);
#else
BIND(4) StructuredBuffer<float4> gBvh : register(t4);
#endif
BIND(5) RWStructuredBuffer<uint2> gGlassLight : register(u5);
BIND(12) Texture2D<float4> gGlassMask : register(t12);
BIND(11) StructuredBuffer<float4> gPositions : register(t11); // xyz = pos, w = uv.x
// The second wavelet target is free between tracing and temporal resolve.
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gShadowGuide : register(u6);
BIND(13) StructuredBuffer<float4> gNormals : register(t13);   // xyz = normal, w = uv.y
BIND(7) StructuredBuffer<uint> gIndices : register(t7);
BIND(8) StructuredBuffer<uint> gTriMaterial : register(t8);
BIND(9) StructuredBuffer<SurfelMaterialGpu> gMaterials : register(t9);
BIND(10) Texture2D<float4> gAlbedoAtlas : register(t10);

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

// A directional shadow query visits interfaces in arbitrary order. Signed
// distances cancel outside each closed volume and sum to its path length.
// Opposing slab normals cancel too, while curved glass bends rays away
// from the narrow solar disk. The shadow history stores scalar visibility.
struct GlassShadow {
    float3 opticalDepth;
    float3 bend;
    float transmission;
    float distanceMoment;
    float power;
    float roughness;
};

// First-order solid lens. Move only the flux lost to angular deflection,
// then intersect the bent beam with the receiver's tangent plane. Reject
// offscreen or unrelated receivers instead of wrapping or spilling light.
void ScatterCaustic(float3 pos, float3 normal, float3 dir, float3 offset, float3 flux) {
    float cosine = dot(normal, dir);
    if (cosine < 0.1f)
        return;
    offset -= dir * (dot(normal, offset) / cosine);
    float3 view = TransformDirRowMajor(pos + offset - gViewInvRow3.xyz, gViewRow0, gViewRow1, gViewRow2);
    if (view.z <= 0.0f)
        return;
    float2 uv = 0.5f + float2(0.5f, -0.5f) * view.xy / (view.z * gCameraAo.xy);
    if (any(uv < 0.0f) || any(uv >= 1.0f))
        return;
    uint2 size;
    gGBuffer4.GetDimensions(size.x, size.y);
    uint2 scale = 1u + uint2(size > gDimsFlags.xy);
    float2 coord = (uv * float2(size) - 0.5f) / float2(scale);
    float3 viewN = TransformDirRowMajor(normal, gViewRow0, gViewRow1, gViewRow2);
    [unroll]
    for (int k = 0; k < 4; ++k) {
        int2 tap = int2(floor(coord)) + int2(k & 1, k >> 1);
        if (any(tap < 0) || any(tap >= int2(gDimsFlags.xy)))
            continue;
        int3 gb = int3(tap * int2(scale), 0);
        // The screen-space estimate belongs to a directly visible receiver.
        // Reusing it through a lens magnifies one splat over the entire lens.
        if (gAoScale.w > 0.5f && gGlassMask.Load(gb).a > 0.5f)
            continue;
        float z = gGBuffer4.Load(gb).x;
        if (abs(z - view.z) > 0.03f * view.z ||
            dot(DecodeGbufferNormal(gGBuffer2.Load(gb).xyz), viewN) < 0.88f)
            continue;
        float2 tent = 1.0f - abs(coord - float2(tap));
        uint3 value = uint3(round(flux * (1024.0f * tent.x * tent.y)));
        uint index = uint(tap.y) * gDimsFlags.x + uint(tap.x);
        InterlockedAdd(gGlassLight[2u * index].x, value.x);
        InterlockedAdd(gGlassLight[2u * index].y, value.y);
        InterlockedAdd(gGlassLight[2u * index + 1u].x, value.z);
    }
}

float3 SunTransmission(GlassShadow glass, float3 dir, float3 pos, float3 normal) {
    float3 bend = glass.bend - dot(glass.bend, dir) * dir;
    float radius = max(gSunDirRadius.w, 0.005f);
    float alignment = exp(-dot(bend, bend) / (radius * radius));
    float3 energy = glass.transmission * saturate(FilterGlassLight(1.0f, abs(glass.opticalDepth)));
    if ((gBvhInfo.w & 2u) != 0u && alignment < 0.999f && glass.power > 0.0f) {
        float3 offset = -bend * (glass.distanceMoment / max(glass.power, 1e-6f));
        // The paraxial approximation loses validity for strongly deflected
        // rays. Fade the estimate as the tangent slope approaches one.
        float coherent = exp(-16.0f * glass.roughness * glass.roughness)
                       * (1.0f - smoothstep(0.16f, 1.0f, dot(bend, bend)));
        float3 flux = energy * ((1.0f - alignment) * coherent / max(1.0f, gAoScale.y));
        ScatterCaustic(pos, normal, dir, offset, flux);
    }
    return energy * alignment;
}

bool BlocksRay(uint triId, float2 bary, float distance, float3 dir, bool ambient,
               inout GlassShadow glass) {
    uint matCount = max(gBvhInfo.z, 1u);
    uint matIdx = min(gTriMaterial[triId], matCount - 1u);
    SurfelMaterialGpu mat = gMaterials[matIdx];
    uint flags = uint(mat.emissionFlags.w + 0.5f);
    if ((flags & 2u) == 0u)
        return true;
    if (mat.glass.w > 0.0f) {
        uint start = triId * 3u;
        float3 n = gNormals[gIndices[start]].xyz * (1.0f - bary.x - bary.y)
                 + gNormals[gIndices[start + 1u]].xyz * bary.x
                 + gNormals[gIndices[start + 2u]].xyz * bary.y;
        n *= rsqrt(max(dot(n, n), 1e-10f));
        float cosine = dot(n, dir);
        float f0 = (mat.glass.w - 1.0f) / (mat.glass.w + 1.0f);
        float transmitted = (1.0f - f0 * f0) * (1.0f - pow(1.0f - saturate(abs(cosine)), 5.0f));
        if (ambient) {
            // Clip absorption at the AO radius if only the near face was hit.
            float remaining = max(gCameraAo.z - distance, 0.0f);
            glass.opticalDepth -= sign(cosine) * remaining * mat.glass.rgb;
            glass.transmission *= lerp(transmitted, 1.0f, smoothstep(0.0f, gCameraAo.z, distance));
            return false;
        }
        glass.transmission *= transmitted;
        glass.opticalDepth += sign(cosine) * distance * mat.glass.rgb;
        // The opposite side of a solid lens is reached at a smaller
        // height after refraction. For a sphere (or a cylinder across its
        // axis), the paraxial focal length is n*R / (2*(n-1)).
        float power = 1.0f - rcp(mat.glass.w);
        glass.bend += power * n;
        glass.distanceMoment += power * distance;
        glass.power += power;
        glass.roughness = max(glass.roughness, mat.albedoOpacity.w);
        return false;
    }
    float alpha = mat.albedoOpacity.w;
    // Forward-blended emissive sheets represent light, not opaque coverage
    // for ambient rays. Opaque emitters still use their texture cutouts.
    if (ambient && alpha < 0.99f && any(mat.emissionFlags.rgb > 0.0f))
        return false;
    if (gAtlasInfo.z != 0u && (flags & 1u) != 0u) {
        uint i0 = gIndices[triId * 3u + 0u];
        uint i1 = gIndices[triId * 3u + 1u];
        uint i2 = gIndices[triId * 3u + 2u];
        float w0 = max(0.0f, 1.0f - bary.x - bary.y);
        float2 uv = float2(gPositions[i0].w, gNormals[i0].w) * w0 +
                    float2(gPositions[i1].w, gNormals[i1].w) * bary.x +
                    float2(gPositions[i2].w, gNormals[i2].w) * bary.y;
        float2 atlasUv = mat.atlasRect.xy + frac(uv) * mat.atlasRect.zw;
        alpha *= SampleAtlasAlpha(atlasUv);
    }
    // Alpha-tested texture holes have binary coverage. A blended sheet
    // instead transmits the uncovered fraction at every intersection.
    if (mat.albedoOpacity.w < 0.99f) {
        glass.transmission *= 1.0f - saturate(alpha);
        return false;
    }
    return alpha >= 0.5f;
}

#if defined(MDS_RAY_QUERY)
float3 TraceVisibility(float3 origin, float3 direction, float tMin, float tMax, bool ambient, float3 receiverN,
                       out float blocker) {
    blocker = 0.0f;
    GlassShadow glass = (GlassShadow)0;
    glass.transmission = 1.0f;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = tMax;
    if (gAtlasInfo.w == 0u) {
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
        query.TraceRayInline(gTlas,
                             RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                             0xFF, ray);
        query.Proceed();
        if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            return 1.0f;
        blocker = query.CommittedRayT();
        return 0.0f;
    }
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(gTlas, RAY_FLAG_NONE, 0xFF, ray);
    [loop]
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            if (BlocksRay(query.CandidateInstanceID() + query.CandidatePrimitiveIndex(),
                          query.CandidateTriangleBarycentrics(), query.CandidateTriangleRayT(),
                          direction, ambient, glass)) {
                query.CommitNonOpaqueTriangleHit();
                query.Abort();
            }
        }
    }
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        blocker = query.CommittedRayT();
        return 0.0f;
    }
    return SunTransmission(glass, direction, origin - receiverN * tMin, receiverN);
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

bool IntersectTriangleAny(float3 p0, float3 p1, float3 p2, float3 origin, float3 dir, float tMin,
                          float tMax, out float2 bary, out float distance) {
    distance = 0.0f;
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
    if (t < tMin || t > tMax) {
        bary = float2(0.0f, 0.0f);
        return false;
    }
    distance = t;
    bary = float2(u, v);
    return true;
}

float3 TraceVisibility(float3 origin, float3 direction, float tMin, float tMax, bool ambient, float3 receiverN,
                       out float blocker) {
    blocker = 0.0f;
    GlassShadow glass = (GlassShadow)0;
    glass.transmission = 1.0f;
    float3 safeDir = float3(
        abs(direction.x) < 1e-8f ? (direction.x < 0.0f ? -1e-8f : 1e-8f) : direction.x,
        abs(direction.y) < 1e-8f ? (direction.y < 0.0f ? -1e-8f : 1e-8f) : direction.y,
        abs(direction.z) < 1e-8f ? (direction.z < 0.0f ? -1e-8f : 1e-8f) : direction.z);
    float3 invDir = 1.0f / safeDir;
    uint node = 0u;
    [loop]
    while (node < gBvhInfo.x) {
        float4 a = gBvh[node * 2u];
        float4 b = gBvh[node * 2u + 1u];
        uint firstOrEnd = asuint(a.w);
        uint count = asuint(b.w);
        ++node;
        if (!SlabHit(a.xyz, b.xyz, origin, invDir, tMin, tMax)) {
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
            float2 bary;
            float distance;
            if (IntersectTriangleAny(gPositions[i0].xyz, gPositions[i1].xyz, gPositions[i2].xyz,
                                     origin, direction, tMin, tMax, bary, distance)) {
                if (gAtlasInfo.w == 0u || BlocksRay(triId, bary, distance, direction, ambient, glass)) {
                    blocker = distance;
                    return 0.0f;
                }
            }
        }
    }
    return SunTransmission(glass, direction, origin - receiverN * tMin, receiverN);
}
#endif

float3 SampleConeDirection(float3 axis, float halfAngleRad, float u1, float u2) {
    if (halfAngleRad <= 1e-5f)
        return axis;
    float cosMax = cos(halfAngleRad);
    float cosTheta = lerp(1.0f, cosMax, u1);
    float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
    float phi = HYBRID_TWO_PI * u2;
    float3 t, b;
    BuildOrthonormalBasis(axis, t, b);
    return normalize(t * (sinTheta * cos(phi)) + b * (sinTheta * sin(phi)) + axis * cosTheta);
}

float3 SampleCosineHemisphere(float3 normal, float u1, float u2) {
    float r = sqrt(saturate(u1));
    float phi = HYBRID_TWO_PI * u2;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(1.0f - u1, 0.0f));
    float3 t, b;
    BuildOrthonormalBasis(normal, t, b);
    return normalize(t * x + b * y + normal * z);
}

[numthreads(8, 8, 1)]
void RayHybridShadowAoCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFlags.x || tid.y >= gDimsFlags.y)
        return;
    if ((gDimsFlags.w & 4u) != 0u) {
        uint index = 2u * (tid.y * gDimsFlags.x + tid.x);
        gGlassLight[index] = 0u;
        gGlassLight[index + 1u] = 0u;
        return;
    }

    int2 p = int2(tid.xy);
    uint gbW = gDimsFlags.x;
    uint gbH = gDimsFlags.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFlags.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 gb2 = gGBuffer2.Load(int3(gbP, 0));
    float4 gb4 = gGBuffer4.Load(int3(gbP, 0));
    float linearDepth = gb4.x;
    if (linearDepth <= 0.0f) {
        if (gBvhInfo.w != 0u)
            gGlassLight[2u * (tid.y * gDimsFlags.x + tid.x) + 1u].y = 0u;
        gShadowGuide[p] = 0.0f;
        gRawShadowAo[p] = float4(1.0f, 1.0f, 0.0f, 0.0f);
        return;
    }

    float3 viewN = DecodeGbufferNormal(gb2.xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraAo.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));

    float3 shadow = 1.0f;
    float contact = 0.0f;
    bool traceShadows = (gDimsFlags.w & 1u) != 0u;
    if (traceShadows) {
        float3 sunDir = normalize(gSunDirRadius.xyz);
        if (dot(worldN, sunDir) <= 0.0f) {
            shadow = 0.0f;
        } else {
            uint samples = max(1u, uint(gAoScale.y + 0.5f));
            // AO's world-space radius bias can skip an entire contact
            // shadow. Bound the sun offset by receiver depth precision.
            float sunBias = max(1e-5f, linearDepth * 0.0006f);
            float3 sunOrigin = worldPos + worldN * sunBias;
            float footprint = 2.0f * linearDepth * gCameraAo.y / float(gDimsFlags.y);
            float pixelRadius = tan(gSunDirRadius.w) / max(footprint, 1e-6f);
            float3 unoccluded = 0.0f;
            // R2 rotation (1/g, 1/g^2, plastic constant g) on the light disk.
            // 32-bit fixed-point increments avoid a short frame wrap.
            uint shift = PcgHash((tid.x >> 2u) + PcgHash((tid.y >> 2u) + 173u));
            uint2 phase = uint2(shift, PcgHash(shift)) +
                          gDimsFlags.z * uint2(0xc13fa9a9u, 0x91e10da5u);
            // Opposite directions within each pair, quarter turns across
            // rows. Stagger the four pairs of rows by 1/8 of the disk area
            // and 3/16 of a turn so each 4x4 tile covers all azimuth bins.
            uint quad = ((tid.x >> 1u) & 1u) | (tid.y & 2u);
            phase.x += (tid.y << 31u) + (quad << 29u);
            phase.y += (tid.x << 31u) + ((tid.y & 1u) << 30u) + ((quad * 3u) << 28u);
            float2 rotation = float2(phase >> 8u) * (1.0f / 16777216.0f);
            [loop]
            for (uint s = 0u; s < samples; ++s) {
                // A rotated Hammersley set stratifies multi-ray presets.
                float u1 = frac(rotation.x + float(s) / float(samples));
                float u2 = frac(rotation.y + float(reversebits(s)) * (1.0f / 4294967296.0f));
                float3 rayDir = SampleConeDirection(sunDir, gSunDirRadius.w, u1, u2);
                if (dot(worldN, rayDir) > 0.0f) {
                    float blocker;
                    unoccluded += TraceVisibility(sunOrigin, rayDir, sunBias, 10000.0f, false,
                                                  worldN, blocker);
                    // Any-hit distance gives an upper bound on the nearest
                    // opaque blocker's penumbra. Ignore transparent segments.
                    if (blocker > 0.0f && gSunDirRadius.w > 1e-5f)
                        contact += 1.0f - smoothstep(0.35f, 1.15f, blocker * pixelRadius);
                }
            }
            shadow = unoccluded / float(samples);
            contact /= float(samples);
        }
    }

    float ao = 1.0f;
    float3 bentNormalV = viewN;
    bool traceAo = (gDimsFlags.w & 2u) != 0u;
    if (traceAo) {
        uint samples = max(1u, uint(gAoScale.z + 0.5f));
        float aoRadius = max(gCameraAo.z, 0.05f);
        // Only the normal component of FP16 depth error can put the
        // receiver below its surface. At grazing angles a full depth
        // offset can land inside the blocker itself.
        float depthError = abs(dot(viewPos, viewN)) * 0.0006f;
        float bias = max(depthError, min(gCameraAo.w, 0.002f * aoRadius));
        float3 origin = worldPos + worldN * bias;
        float unoccluded = 0.0f;
        float3 bentW = float3(0.0f, 0.0f, 0.0f);
        // Rotate a stratified disk by the per-pixel R2 sequence. The
        // default two rays have opposite azimuths, reducing bent-axis noise.
        uint aoSeed = PcgHash(tid.x + PcgHash(tid.y));
        float shiftX = NextFloat01(aoSeed);
        float shiftY = NextFloat01(aoSeed);
        float2 phase = frac(float2(shiftX, shiftY) +
                            float(gDimsFlags.z & 4095u) * float2(0.754877666f, 0.569840296f));
        [loop]
        for (uint s = 0u; s < samples; ++s) {
            float u1 = (float(s) + phase.x) / float(samples);
            float u2 = frac(phase.y + float(reversebits(s)) * (1.0f / 4294967296.0f));
            float3 rayDir = SampleCosineHemisphere(worldN, u1, u2);
            float unused;
            float3 trans = TraceVisibility(origin, rayDir, 1e-5f, aoRadius, true, worldN, unused);
            float visibility = dot(trans, float3(0.2126f, 0.7152f, 0.0722f));
            unoccluded += visibility;
            bentW += visibility * rayDir;
        }
        float rawVisibility = saturate(unoccluded / float(samples));
        ao = min(pow(rawVisibility, max(gAoScale.x, 0.05f)), saturate(gb4.z));
        float3 bentWorldDir = (dot(bentW, bentW) > 1e-6f) ? normalize(bentW) : worldN;
        bentNormalV = normalize(TransformDirRowMajor(bentWorldDir, gViewRow0, gViewRow1, gViewRow2));
    }

    float2 octBent = EncodeOctahedral(bentNormalV);
    // Leave the temporal moments scalar. The final depth-aware resolve
    // restores hue from the same taps used for shadow visibility.
    if (gBvhInfo.w != 0u) {
        uint3 rgb = uint3(round(saturate(shadow) * 1023.0f));
        uint packed = rgb.r | (rgb.g << 10u) | (rgb.b << 20u);
        if ((gBvhInfo.w & 2u) != 0u && gAoScale.w > 0.5f && gGlassMask.Load(int3(gbP, 0)).a > 0.5f)
            packed |= 0x80000000u;
        gGlassLight[2u * (tid.y * gDimsFlags.x + tid.x) + 1u].y = packed;
    }
    float luminance = dot(shadow, float3(0.2126f, 0.7152f, 0.0722f));
    gShadowGuide[p] = float4(contact, 0, 0, 0);
    gRawShadowAo[p] = float4(luminance, ao, octBent.x, octBent.y);
}

// ============================================================================
// Kernel 2: SVGF Temporal Reprojection + Moments + Variance Bootstrap
// ============================================================================
#elif defined(MDS_HYBRID_SVGF_TEMPORAL)

BIND(0) cbuffer HybridSvgfTemporalParams : register(b0) {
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
    float4 gTemporalParams; // x maxHistory, y alphaMin, z AO samples, w soft sun samples (0 = hard/off)
    uint4 gDimsFlags;       // xy size, z reuseHistory, w bits: bypass, motion, focus, read plane, reuse focus
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) RWStructuredBuffer<uint2> gGlassLight : register(u3);
BIND(4) StructuredBuffer<HybridPixelHistory> gPrevHistory : register(t4);
BIND(5) RWStructuredBuffer<HybridPixelHistory> gCurrHistory : register(u5);
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gAtrousInit : register(u6);
BIND(7) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gBentNormalOut : register(u7);
BIND(8) Texture2D<float4> gMotionVectors : register(t8);
BIND(9) Texture2D<float4> gRawShadowAo : register(t9);
BIND(10) Texture2D<float4> gShadowGuide : register(t10);

// The raw splats and both history planes share one allocation. Only the
// two interleaved raw records are cleared each frame. Temporal threads
// never read the plane that they write, even during reprojection.
uint3 RawFlux(uint index) {
    return uint3(gGlassLight[index * 2u], gGlassLight[index * 2u + 1u].x);
}

float4 FocusedFlux(int2 p, int2 size) {
    uint index = uint(p.y * size.x + p.x);
    uint3 flux = RawFlux(index);
    // The upper bit denotes a receiver behind camera-side glass. Reject
    // the whole history here even if the underlying opaque plane matches.
    if ((gGlassLight[index * 2u + 1u].y & 0x80000000u) != 0u)
        return 0.0f;
    uint3 support = 0u;
    if (p.x > 0)
        support += RawFlux(index - 1u);
    if (p.x + 1 < size.x)
        support += RawFlux(index + 1u);
    if (p.y > 0)
        support += RawFlux(index - size.x);
    if (p.y + 1 < size.y)
        support += RawFlux(index + size.x);
    // No local bundle means that a moving caustic has left the receiver.
    // An occasional missed center inside a bundle is a valid zero sample.
    if (!any(support) && !any(flux))
        return 0.0f;
    float density = float(max(support.x, max(support.y, support.z))) / 4096.0f;
    float3 filtered = lerp(float3(flux) / 1024.0f, float3(support) / 4096.0f, 0.5f);
    float3 energy = any(flux) ? smoothstep(0.35f, 1.0f, density) * min(filtered, 4.0f) : 0.0f;
    return float4(energy, 1.0f);
}

uint PixelIndex(int2 p) {
    return uint(p.y) * gDimsFlags.x + uint(p.x);
}

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsFlags.x) && p.y < int(gDimsFlags.y);
}

[numthreads(8, 8, 1)]
void RayHybridSvgfTemporalCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsFlags.x || tid.y >= gDimsFlags.y)
        return;

    int2 p = int2(tid.xy);
    uint idx = PixelIndex(p);
    bool focus = (gDimsFlags.w & 4u) != 0u;
    bool reuseFocus = focus && (gDimsFlags.w & 16u) != 0u;
    uint plane = (gDimsFlags.w >> 3u) & 1u;
    uint area = gDimsFlags.x * gDimsFlags.y;
    uint currFocus = (3u - plane) * area + idx;
    uint prevFocus = (2u + plane) * area;
    uint gbW = gDimsFlags.x;
    uint gbH = gDimsFlags.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsFlags.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 raw = gRawShadowAo.Load(int3(p, 0));
    float4 gb2 = gGBuffer2.Load(int3(gbP, 0));
    float4 gb4 = gGBuffer4.Load(int3(gbP, 0));
    float linearDepth = gb4.x;

    if (linearDepth <= 0.0f) {
        HybridPixelHistory emptyH;
        emptyH.shadow = 1.0f;
        emptyH.ao = 1.0f;
        emptyH.shadowM2 = 1.0f;
        emptyH.aoM2 = 1.0f;
        emptyH.historyLen = 0.0f;
        emptyH.linearDepth = 0.0f;
        emptyH.packedWorldNormal = 0u;
        emptyH.packedBentNormal = 0u;
        if (focus)
            gGlassLight[currFocus] = 0u;
        gCurrHistory[idx] = emptyH;
        gAtrousInit[p] = float4(1.0f, 1.0f, 0.0f, 0.0f);
        gBentNormalOut[p] = float4(0.5f, 0.5f, 1.0f, 0.0f);
        return;
    }

    float3 viewN = DecodeGbufferNormal(gb2.xyz);
    float3 viewPos = ReconstructViewPos(gbP, gbSize, linearDepth, gCameraParams.xy);
    float3 worldPos =
        TransformPointRowMajor(viewPos, gViewInvRow0, gViewInvRow1, gViewInvRow2, gViewInvRow3);
    float3 worldN = normalize(TransformDirRowMajor(viewN, gViewInvRow0, gViewInvRow1, gViewInvRow2));
    float3 rawBentV = DecodeOctahedral(raw.ba);

    float contact = gShadowGuide.Load(int3(p, 0)).r;
    float shadow = saturate(raw.r);
    float ao = saturate(raw.g);
    float shadowM2 = shadow * shadow;
    float aoM2 = ao * ao;
    float historyLen = 1.0f;
    float3 bentV = rawBentV;
    float4 flux = 0.0f;
    if (focus)
        flux = FocusedFlux(p, int2(gDimsFlags.xy));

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
        } else {
            // An invalid motion sample can be a surface behind the previous
            // camera. Only a missing motion buffer permits rigid reprojection.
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
                // Trace texel p samples G-buffer pixel p * traceScale, even for odd extents.
                float2 prevCoord = (prevUv * float2(gbSize) - 0.5f) / float2(traceScale);
                int2 base = int2(floor(prevCoord));
                float2 f = frac(prevCoord);

                float wSum = 0.0f;
                float oldShadow = 0.0f;
                float oldAo = 0.0f;
                float oldShadowM2 = 0.0f;
                float oldAoM2 = 0.0f;
                float oldLen = 0.0f;
                float4 oldFlux = 0.0f;
                float focusWeight = 0.0f;
                float3 oldBentW = 0.0f;

                float depthTol = gCameraParams.z * max(prevExpectedZ, 0.1f);
                float2 prevNdc = prevUv * float2(2, -2) + float2(-1, 1);
                float3 expectedPos = float3(prevNdc * gCameraParams.xy, 1) * prevExpectedZ;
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
                        HybridPixelHistory h = gPrevHistory[PixelIndex(tap)];
                        if (h.historyLen <= 0.0f || h.linearDepth <= 0.0f)
                            continue;
                        if (abs(h.linearDepth - prevExpectedZ) > depthTol)
                            continue;
                        float3 prevWorldN = DecodeOctahedral(UnpackHalf2(h.packedWorldNormal));
                        if (dot(worldN, prevWorldN) < gCameraParams.w)
                            continue;
                        // Z alone admits nearby parallel strands. Test distance to the
                        // previous tangent plane so sloped receivers still reproject.
                        float3 tapN = TransformDirRowMajor(prevWorldN, gPrevViewRow0,
                                                           gPrevViewRow1, gPrevViewRow2);
                        float3 tapPos = ReconstructViewPos(tap * int2(traceScale), gbSize,
                                                            h.linearDepth, gCameraParams.xy);
                        if (abs(dot(tapN, tapPos - expectedPos)) > 0.003f * prevExpectedZ)
                            continue;
                        if (reuseFocus && flux.w > 0.0f) {
                            uint2 packed = gGlassLight[prevFocus + PixelIndex(tap)];
                            float4 value = float4(UnpackHalf2(packed.x), UnpackHalf2(packed.y));
                            if (value.w > 0.0f) {
                                oldFlux += bw * value;
                                focusWeight += bw;
                            }
                        }
                        wSum += bw;
                        oldShadow += bw * h.shadow;
                        oldAo += bw * h.ao;
                        oldShadowM2 += bw * h.shadowM2;
                        oldAoM2 += bw * h.aoM2;
                        oldLen += bw * h.historyLen;
                        oldBentW += bw * DecodeOctahedral(UnpackHalf2(h.packedBentNormal));
                    }
                }

                if (wSum > 0.25f) {
                    if (focusWeight > 0.25f) {
                        oldFlux /= focusWeight;
                        // Keep a short independent history. A partial footprint
                        // at a moving edge must lose confidence immediately.
                        // A narrow moving footprint loses contrast on each
                        // bilinear resample. Limit feedback to three frames
                        // once motion reaches half a trace texel per frame.
                        float travel = saturate(2.0f * length(prevCoord - float2(p)));
                        float limit = lerp(12.0f, 3.0f, travel);
                        flux.w = min(1.0f + oldFlux.w * saturate(2.0f * focusWeight),
                                     clamp(gTemporalParams.x, 1.0f, limit));
                        flux.rgb = lerp(oldFlux.rgb, flux.rgb, max(gTemporalParams.y, rcp(flux.w)));
                    }
                    oldShadow /= wSum;
                    oldAo /= wSum;
                    oldShadowM2 /= wSum;
                    oldAoM2 /= wSum;
                    oldLen /= wSum;
                    // History directions are world-relative. Rotate the validated
                    // footprint into this frame's view before filtering.
                    float3 oldBentV = float3(dot(oldBentW, gViewInvRow0.xyz),
                                             dot(oldBentW, gViewInvRow1.xyz),
                                             dot(oldBentW, gViewInvRow2.xyz));
                    oldBentV = dot(oldBentV, oldBentV) > 1e-6f ? normalize(oldBentV) : rawBentV;

                    // Soft 3x3 neighborhood clamping over geometry-compatible pixels
                    // suppresses ghosting during motion without destroying soft penumbrae.
                    float sMin = shadow, sMax = shadow;
                    float aMin = ao, aMax = ao;
                    float support = 1.0f;
                    float2 localMoments = float2(shadow, shadowM2);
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
                            float4 qRaw = gRawShadowAo.Load(int3(q, 0));
                            sMin = min(sMin, qRaw.r);
                            sMax = max(sMax, qRaw.r);
                            aMin = min(aMin, qRaw.g);
                            aMax = max(aMax, qRaw.g);
                            support += 1.0f;
                            contact = max(contact, gShadowGuide.Load(int3(q, 0)).r);
                            localMoments += float2(qRaw.r, qRaw.r * qRaw.r);
                        }
                    }
                    float oldSVar = max(0.0f, oldShadowM2 - oldShadow * oldShadow);
                    // A receiver can be still while its shadow moves. Compare
                    // the reprojected visibility with a patch of independent
                    // observations, not the binary result of a single ray.
                    localMoments /= support;
                    float error = abs(localMoments.x - oldShadow);
                    float confidence = sqrt(min(4.0f, gTemporalParams.w) * support / 9.0f);
                    float mismatch = error * confidence;
                    // Fractional reprojection across a stationary penumbra
                    // already mixes samples. Require stronger evidence of a
                    // change there, and reduce noise in the new observation.
                    float travel = saturate(length(prevCoord - float2(p)) * 3.0f);
                    float reactive = lerp(smoothstep(0.26f, 0.48f, mismatch),
                                          smoothstep(0.62f, 1.0f, mismatch), travel);
                    const float slack = 0.08f;
                    oldShadow = clamp(oldShadow, saturate(sMin - slack), saturate(sMax + slack));
                    // One-bit AO is a Bernoulli observation. With few compatible
                    // neighbors a uniform patch gives a weak bound: (1-p)^N = .05.
                    float aoSlack = gTemporalParams.z == 1.0f
                        ? 1.0f - exp2(-4.321928f / support) : slack;
                    oldAo = clamp(oldAo, saturate(aMin - aoSlack), saturate(aMax + aoSlack));

                    // A small surviving part of the footprint should not carry
                    // the confidence of a complete history through an edge.
                    oldLen *= saturate(2.0f * wSum);
                    historyLen = min(oldLen + 1.0f, max(gTemporalParams.x, 1.0f));
                    float alpha = max(gTemporalParams.y, 1.0f / historyLen);
                    float oldAVar = max(0.0f, oldAoM2 - oldAo * oldAo);
                    // Contact edges need a fast response but no patch blur.
                    float edgeChange = contact * smoothstep(0.23f, 0.45f, error);
                    float shadowAlpha = lerp(alpha, 1.0f, max(reactive, edgeChange));
                    float spatial = max(reactive, 0.45f * travel) * (1.0f - contact);
                    spatial = gTemporalParams.w > 0.0f ? spatial : 0.0f;
                    shadowM2 = lerp(shadowM2, localMoments.y, spatial);
                    shadow = lerp(shadow, localMoments.x, spatial);
                    shadow = lerp(oldShadow, shadow, shadowAlpha);
                    // Accumulate a stationary receiver to its history budget.
                    // Preserve the configured response on motion or at alpha=1.
                    float aoAlpha = max(1.0f / historyLen, lerp(alpha * alpha, alpha, travel));
                    ao = lerp(oldAo, ao, aoAlpha);
                    shadowM2 = lerp(oldShadow * oldShadow + oldSVar, shadowM2, shadowAlpha);
                    aoM2 = lerp(oldAo * oldAo + oldAVar, aoM2, aoAlpha);
                    float3 mixedBent = lerp(oldBentV, rawBentV, aoAlpha);
                    bentV = (dot(mixedBent, mixedBent) > 1e-6f) ? normalize(mixedBent) : rawBentV;
                }
            }
        }
    }

    float shadowVar = max(0.0f, shadowM2 - shadow * shadow);
    float aoVar = max(0.0f, aoM2 - ao * ao);

    // SVGF spatial variance bootstrap when history is short (< 4 frames).
    if (!bypass && historyLen < 4.0f) {
        float wSum = 1.0f;
        float sSum = shadow, s2Sum = shadow * shadow;
        float aSum = ao, a2Sum = ao * ao;
        float aoWeight = 1.0f;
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
                    float4 qRaw = gRawShadowAo.Load(int3(q, 0));
                    wSum += w;
                    sSum += w * qRaw.r;
                    s2Sum += w * qRaw.r * qRaw.r;
                    float wa = sqrt(wn) * exp(-abs(qDepth - linearDepth) / (linearDepth * 0.006f));
                    aoWeight += wa;
                    aSum += wa * qRaw.g;
                    a2Sum += wa * qRaw.g * qRaw.g;
                }
            }
        }
        float invW = 1.0f / max(wSum, 1e-4f);
        float sMean = sSum * invW;
        float aMean = aSum / aoWeight;
        // On disocclusion a one-ray estimate is binary. Seed its two
        // moments from the same layer in the current frame, counted as
        // a single observation. No spatial feedback on subsequent frames.
        if (gDimsFlags.z != 0u && gTemporalParams.z == 1.0f && historyLen == 1.0f) {
            ao = aMean;
            aoM2 = a2Sum / aoWeight;
        }
        shadowVar = max(shadowVar, max(0.0f, s2Sum * invW - sMean * sMean));
        aoVar = max(aoVar, max(0.0f, a2Sum / aoWeight - aMean * aMean));
    }

    HybridPixelHistory outH;
    outH.shadow = shadow;
    outH.ao = ao;
    outH.shadowM2 = shadowM2;
    outH.aoM2 = aoM2;
    outH.historyLen = historyLen;
    outH.linearDepth = linearDepth;
    outH.packedWorldNormal = PackHalf2(EncodeOctahedral(worldN));
    float3 bentW = TransformDirRowMajor(bentV, gViewInvRow0, gViewInvRow1, gViewInvRow2);
    outH.packedBentNormal = PackHalf2(EncodeOctahedral(bentW));
    if (focus)
        gGlassLight[currFocus] = uint2(PackHalf2(flux.xy), PackHalf2(flux.zw));
    gCurrHistory[idx] = outH;

    gAtrousInit[p] = float4(shadow, ao, shadowVar, aoVar);
    gBentNormalOut[p] = float4(bentV * 0.5f + 0.5f, contact);
}

// ============================================================================
// Kernel 3: Variance-Guided À-Trous Wavelet Filter + Final Output Resolve
// ============================================================================
#elif defined(MDS_HYBRID_SVGF_ATROUS)

BIND(0) cbuffer HybridSvgfAtrousParams : register(b0) {
    uint4 gDimsStep;  // xy size, z stepSize (0 = copy), w bits: final, colored, focus, read plane
    float4 gPhiParams; // xyz color, normal, depth. w 0 hard/off, 1 soft, 2 upsample
};

BIND(1) Texture2D<float4> gGBuffer2 : register(t1);
BIND(2) Texture2D<float4> gGBuffer4 : register(t2);
BIND(3) Texture2D<float4> gAtrousIn : register(t3);
BIND(4) Texture2D<float4> gBentNormalIn : register(t4);
BIND(5) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gAtrousOut : register(u5);
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gOutputShadow : register(u6);
BIND(7) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gOutputSsdo : register(u7);
BIND(8) StructuredBuffer<uint2> gGlassLight : register(t8);

float3 ResolveSun(int2 p, int2 size, float visibility) {
    if ((gDimsStep.w & 2u) == 0u)
        return visibility.xxx;
    uint index = uint(p.y * size.x + p.x);
    uint packed = gGlassLight[index * 2u + 1u].y;
    float3 rgb = float3(uint3(packed, packed >> 10u, packed >> 20u) & 1023u) / 1023.0f;
    float luma = dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
    float3 direct = luma > 0.0001f ? saturate(rgb * (visibility / luma)) : visibility.xxx;
    if ((gDimsStep.w & 4u) != 0u) {
        uint plane = (gDimsStep.w >> 3u) & 1u;
        uint2 flux = gGlassLight[(3u - plane) * uint(size.x * size.y) + index];
        direct += float3(UnpackHalf2(flux.x), UnpackHalf2(flux.y).x);
    }
    return direct;
}

bool InBounds(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < int(gDimsStep.x) && p.y < int(gDimsStep.y);
}

[numthreads(8, 8, 1)]
void RayHybridSvgfAtrousCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDimsStep.x || tid.y >= gDimsStep.y)
        return;

    int2 p = int2(tid.xy);
    // Final bilateral upsample (half-res -> full-res).
    if (gPhiParams.w > 1.5f) {
        float centerDepth = gGBuffer4.Load(int3(p, 0)).x;
        if (centerDepth <= 0.0f) {
            gOutputShadow[p] = float4(1.0f, 1.0f, 1.0f, 1.0f);
            gOutputSsdo[p] = float4(0.5f, 0.5f, 1.0f, 1.0f);
            return;
        }
        // The final resolve reads ceil(fullSize / 2), including odd extents.
        int2 fullSize = int2(gDimsStep.xy);
        int2 inSize = (fullSize + 1) >> 1;
        float3 centerN = DecodeGbufferNormal(gGBuffer2.Load(int3(p, 0)).xyz);
        // Tap i was traced at full-resolution pixel 2*i. Center a symmetric tent
        // there: weights 1:3:1 on sampled axes and 1:1 between two samples.
        float2 tc = float2(p) * 0.5f;
        int2 base = int2(floor(tc));
        float2 fracT = frac(tc);
        float phiNormal = max(gPhiParams.y, 1.0f);
        float depthScale = max(gPhiParams.z, 0.05f) * max(centerDepth * 0.04f, 1e-3f) + 1e-4f;
        float wSum = 0.0f;
        float3 sSum = 0.0f;
        float aSum = 0.0f;
        float aoWeight = 0.0f;
        float3 bentSum = float3(0.0f, 0.0f, 0.0f);
        [unroll]
        for (int dy = -1; dy <= 1; ++dy) {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx) {
                float2 tent = 1.5f - abs(float2(dx, dy) - fracT);
                float bw = tent.x * tent.y;
                if (bw <= 0.0f)
                    continue;
                int2 tap = clamp(base + int2(dx, dy), int2(0, 0), inSize - int2(1, 1));
                int2 gbTap = tap * 2;
                float qDepth = gGBuffer4.Load(int3(gbTap, 0)).x;
                if (qDepth <= 0.0f)
                    continue;
                float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbTap, 0)).xyz);
                float alignment = saturate(dot(centerN, qN));
                float dz = abs(centerDepth - qDepth) / depthScale;
                // A quarter of the shadow normal exponent follows curved hair
                // and folds. Tighten depth tolerance from 6% to 0.5% at defaults
                // so a neighboring layer cannot flatten those details.
                float aoNormal = pow(alignment, phiNormal * 0.125f);
                float shadowNormal = aoNormal * aoNormal;
                shadowNormal *= shadowNormal;
                float4 bentContact = gBentNormalIn.Load(int3(tap, 0));
                // Tighten the tent around the traced texel at contacts.
                // Midpoints retain symmetric support on both sides.
                float2 tight = saturate(tent - 0.5f);
                float sw = lerp(bw, tight.x * tight.y * 2.25f, 0.65f * bentContact.w);
                float w = sw * shadowNormal * exp(-dz);
                float wa = bw * aoNormal * exp(-12.0f * dz);
                float4 val = gAtrousIn.Load(int3(tap, 0));
                if (w > 1e-5f) {
                    wSum += w;
                    sSum += w * ResolveSun(tap, inSize, val.r);
                }
                if (wa > 1e-5f) {
                    aoWeight += wa;
                    aSum += wa * val.g;
                    bentSum += wa * bentContact.xyz;
                }
            }
        }
        float3 s;
        if (wSum > 1e-5f) {
            s = sSum / wSum;
        } else {
            int2 nearest = min(int2(floor(tc + 0.5f)), inSize - 1);
            s = ResolveSun(nearest, inSize, saturate(gAtrousIn.Load(int3(nearest, 0)).r));
        }
        gOutputShadow[p] = float4(s, 1.0f);
        // Thin silhouettes can be missed by every half-resolution tap.
        // Never copy an unrelated surface's occlusion across that boundary.
        float3 bent = aoWeight > 1e-5f ? bentSum / aoWeight : centerN * 0.5f + 0.5f;
        float a = aoWeight > 1e-5f ? aSum / aoWeight : 1.0f;
        gOutputSsdo[p] = float4(bent, saturate(a));
        return;
    }

    uint gbW = gDimsStep.x;
    uint gbH = gDimsStep.y;
    gGBuffer4.GetDimensions(gbW, gbH);
    uint2 gbSize = uint2(max(gbW, 1u), max(gbH, 1u));
    uint2 traceScale = 1u + uint2(gbSize > gDimsStep.xy);
    int2 gbP = min(p * int2(traceScale), int2(gbSize) - int2(1, 1));
    float4 center = gAtrousIn.Load(int3(p, 0));
    float4 bentIn = gBentNormalIn.Load(int3(p, 0));
    float centerDepth = gGBuffer4.Load(int3(gbP, 0)).x;

    // Background or bypass mode (stepSize == 0): pass through verbatim.
    if (centerDepth <= 0.0f || gDimsStep.z == 0u) {
        gAtrousOut[p] = center;
        if (gDimsStep.w != 0u) {
            float s = (centerDepth <= 0.0f) ? 1.0f : saturate(center.r);
            float a = (centerDepth <= 0.0f) ? 1.0f : saturate(center.g);
            float3 bent = (centerDepth <= 0.0f) ? float3(0.5f, 0.5f, 1.0f) : bentIn.xyz;
            gOutputShadow[p] = float4(ResolveSun(p, int2(gDimsStep.xy), s), 1.0f);
            gOutputSsdo[p] = float4(bent, a);
        }
        return;
    }

    float3 centerN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbP, 0)).xyz);

    // 3x3 Gaussian-filtered variance guidance (SVGF section 4.3).
    static const float kGauss[3] = {0.25f, 0.5f, 0.25f};
    float2 filtVar = float2(0.0f, 0.0f);
    float varW = 0.0f;
    float2 gradient = 0.0f;
    [unroll]
    for (int vy = -1; vy <= 1; ++vy) {
        [unroll]
        for (int vx = -1; vx <= 1; ++vx) {
            int2 q = p + int2(vx, vy);
            if (!InBounds(q))
                continue;
            float w = kGauss[vx + 1] * kGauss[vy + 1];
            float4 guide = gAtrousIn.Load(int3(q, 0));
            filtVar += w * max(guide.ba, 0.0f);
            gradient += w * float2(vx, vy) * (guide.r - center.r);
            varW += w;
        }
    }
    filtVar /= max(varW, 1e-4f);

    int stepSize = int(gDimsStep.z);
    float phiColor = max(gPhiParams.x, 0.1f);
    float phiNormal = max(gPhiParams.y, 1.0f);
    float phiDepth = max(gPhiParams.z, 0.05f);
    float depthScale = phiDepth * max(centerDepth * 0.02f * float(stepSize), 1e-3f) + 1e-4f;
    float sigmaS = phiColor * sqrt(max(filtVar.x, 1e-4f)) + 1e-3f;
    float sigmaA = phiColor * sqrt(max(filtVar.y, 1e-4f)) + 1e-3f;

    // Reuse the variance taps to find the penumbra normal. In flat
    // regions the regularizer smoothly returns to an isotropic kernel.
    float2 axis = gradient * rsqrt(dot(gradient, gradient) + 0.001f);
    float sumS = center.r;
    float sumA = center.g;
    float sumVarS = center.b;
    float sumVarA = center.a;
    float wSumS = 1.0f;
    float wSumA = 1.0f;

    // 3x3 à-trous kernel with weights 1/4 center, 1/8 axial, 1/16 diagonal (normalized to center=1).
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
            float3 qN = DecodeGbufferNormal(gGBuffer2.Load(int3(gbQ, 0)).xyz);
            float4 qVal = gAtrousIn.Load(int3(q, 0));

            float h = kKernel[dx + 1] * kKernel[dy + 1];
            float wn = pow(saturate(dot(centerN, qN)), phiNormal);
            float wz = exp(-abs(centerDepth - qDepth) / depthScale);
            float wGeom = h * wn * wz;

            float ws = (1.0f - 0.8f * bentIn.w) * wGeom * exp(-abs(center.r - qVal.r) / sigmaS);
            // Match the stricter layer separation of the AO resolve. The
            // normal term is softer to retain support along curved strands.
            float wa = h * sqrt(wn) * wz * wz * wz * exp(-abs(center.g - qVal.g) / sigmaA);

            // Average along the edge in the first wavelet pass only.
            if (stepSize == 1 && gPhiParams.w > 0.5f) {
                float across = dot(axis, float2(dx, dy));
                ws *= lerp(1.0f, 4.0f * exp(-1.1f * across * across),
                           saturate(dot(axis, axis) - bentIn.w));
            }
            sumS += ws * qVal.r;
            sumA += wa * qVal.g;
            sumVarS += ws * ws * max(qVal.b, 0.0f);
            sumVarA += wa * wa * max(qVal.a, 0.0f);
            wSumS += ws;
            wSumA += wa;
        }
    }

    float outS = saturate(sumS / max(wSumS, 1e-5f));
    float outA = saturate(sumA / max(wSumA, 1e-5f));
    float outVarS = sumVarS / max(wSumS * wSumS, 1e-6f);
    float outVarA = sumVarA / max(wSumA * wSumA, 1e-6f);

    gAtrousOut[p] = float4(outS, outA, outVarS, outVarA);
    if (gDimsStep.w != 0u) {
        gOutputShadow[p] = float4(ResolveSun(p, int2(gDimsStep.xy), outS), 1.0f);
        gOutputSsdo[p] = float4(bentIn.xyz, outA);
    }
}

#endif
