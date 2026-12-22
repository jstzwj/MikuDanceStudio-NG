// Multi-bounce Monte-Carlo path tracer for VK_KHR_ray_query.
//
// This is the GPU counterpart of rt::RenderRtScene (src/render/rt/rt_scene.cpp)
// and follows the shading model of Timroo/RayTracing-unity:
//   * probabilistic diffuse/specular lobe choice for opaque materials,
//   * Fresnel reflect/refract choice with Beer-Lambert absorption for glass,
//   * Russian roulette, progressive samples inside one dispatch,
//   * next-event estimation for one directional sun and up to four rectangular
//     area lights, primary-hit emission in scenes without explicit lights.
//
// Binding layout (set 0):
//   0 RWTexture2D<float4>              linear output RGBA16F
//   1 RWTexture2D<float4>              output RGBA8
//   2 cbuffer RayPTParams              camera / sky / options / area lights
//   3 StructuredBuffer<float4>         vertex positions (xyz)
//   4 StructuredBuffer<float4>         vertex normals (xyz)
//   5 StructuredBuffer<float4>         vertex uvs (xy)
//   6 StructuredBuffer<uint>           triangle indices
//   7 StructuredBuffer<uint>           per-triangle material index
//   8 StructuredBuffer<float4>         material table
//  11 RaytracingAccelerationStructure  TLAS (hardware traversal)
//
// Material layout (matches RayPTSceneResources::Build):
//   m0: albedo.rgb, smoothness
//   m1: emission.rgb, emissionScale
//   m2: metallic, ior, transmission, roughness
//   m3: extinction.rgb, checker (0/1)
//   m4: opacity, atlas, one-sided emission, unused
//   m5: checker colour.rgb, checker scale
//   m6: atlas offset.xy, scale.zw
static const uint kMaterialStride = 7u;

// D3D compiles this file as plain HLSL (compute-BVH fallback), where the
// Vulkan binding attribute is unknown; SPIR-V uses explicit bindings instead.
#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(f) [[vk::image_format(f)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(f)
#endif

#ifdef MDS_RAY_QUERY
BIND(11) RaytracingAccelerationStructure gTlas : register(t11);
#endif
BIND(1) IMAGE_FORMAT("rgba8") RWTexture2D<float4> gOut : register(u1);
// Unexposed linear radiance (Rgba16Float) for HDR consumers and A/B parity.
// Kept on u0: D3D11 exposes only eight UAV registers.
BIND(0) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gOutLinear : register(u0);
// RayPTGuideCS is a separate dispatch; these outputs replace the film UAVs.
BIND(0) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGuidePosition : register(u0);
BIND(1) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGuideNormal : register(u1);

BIND(2) cbuffer RayPTParams : register(b2) {
    float4 gCamEyeTan;      // xyz eye, w = tan(fovY * 0.5)
    float4 gCamRightAspect; // xyz right, w = aspect
    float4 gCamUpWidth;     // xyz up, w = width
    float4 gCamForwardHeight; // xyz forward, w = height
    float4 gSkyZenith;      // rgb zenith, w intensity
    float4 gSkyHorizon;     // rgb horizon
    float4 gSkyGround;      // rgb ground
    float4 gSunDir;         // xyz toward sun, w intensity
    float4 gSunColor;       // rgb color, w exposure
    uint4 gCounts;          // x samples, y maxOpaque, z maxTransparent, w seed
    uint4 gLightCount;      // x = number of area lights (<= 4)
    float4 gLightCorner[4];
    float4 gLightU[4];
    float4 gLightV[4];
    float4 gLightEmission[4];
    float4 gLightNormal[4];
    // Compute-BVH fallback: x = node count, y = first node float4 (0),
    // z = triangle id offset in float4s, w = 0.
    uint4 gBvhInfo; // x node count, z triangle id offset, w accumulated preview samples
    uint4 gEnvInfo; // x enabled, y width, z height, w reserved
    uint4 gAtlasInfo; // x width, y height, z enabled, w reserved
    float4 gLightTri; // x light triangle count, y total area, z/w reserved
    uint4 gSpotCount; // x number of spot lights (<= 4)
    float4 gSpotPos[4];    // xyz position, w range (0 = unlimited)
    float4 gSpotDir[4];    // xyz direction, w castShadow
    float4 gSpotColor[4];  // rgb colour * intensity, w unused
    float4 gSpotCone[4];   // x inner cos, y outer cos, z/w unused
    // Caustic photon pass: x photons per pixel, y clear-only flag, z seed,
    // w total light area. The path pass reads x to decide whether to add splats.
    uint4 gPhotonInfo;
    float4 gPhotonScale;   // x 1/photonCount, y splat scale, z/w unused
    float4 gPhotonFocus;   // xyz centre of the glass cluster, w radius (0 = none)
    float4 gCameraMisc;    // x orthographic half height (0 = perspective)
#if defined(MDS_SHARC_UPDATE) || defined(MDS_SHARC_QUERY) || defined(MDS_SHARC_RESOLVE)
    float4 gSharcAnchor;  // xyz: fixed grid anchor until the cache is invalidated
    uint4 gSharcInfo;     // x cache frame, y update tile side, z capacity
#endif
};

#if defined(MDS_SHARC_UPDATE) || defined(MDS_SHARC_QUERY) || defined(MDS_SHARC_RESOLVE)
#define MDS_SHARC_ACTIVE 1
#ifdef MDS_SHARC_UPDATE
#define SHARC_UPDATE 1
#endif
#define SHARC_ENABLE_CACHE_RESAMPLING 0
#define SHARC_BLEND_ADJACENT_LEVELS 0
#define SHARC_SAMPLE_NUM_THRESHOLD 4
#include "SharcCommon.h"

BIND(16) RWStructuredBuffer<HashGridKey> gSharcKeys : register(u16);
BIND(17) RWStructuredBuffer<SharcAccumulationData> gSharcAccumulation : register(u17);
BIND(18) RWStructuredBuffer<SharcPackedData> gSharcResolved : register(u18);

SharcParameters PreviewSharcParameters() {
    SharcParameters p;
    p.hashGridParameters.cameraPosition = gSharcAnchor.xyz;
    p.hashGridParameters.logarithmBase = SHARC_GRID_LOGARITHM_BASE;
    p.hashGridParameters.sceneScale = 64.0;
    p.hashGridParameters.levelBias = 2.0;
    p.hashGridData.capacity = gSharcInfo.z;
    p.hashGridData.hashEntriesBuffer = gSharcKeys;
    p.radianceScale = 512.0;
    p.accumulationBuffer = gSharcAccumulation;
    p.resolvedBuffer = gSharcResolved;
    return p;
}

#ifdef MDS_SHARC_RESOLVE
[numthreads(64, 1, 1)]
void RayPTSharcClearCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gSharcInfo.z)
        return;
    gSharcKeys[tid.x] = HASH_GRID_INVALID_HASH_KEY;
    gSharcAccumulation[tid.x] = SharcZeroAccumulationData();
    gSharcResolved[tid.x] = SharcZeroPackedData();
}

[numthreads(64, 1, 1)]
void RayPTSharcResolveCS(uint3 tid : SV_DispatchThreadID) {
    SharcResolveParameters p;
    p.cameraPositionPrev = gSharcAnchor.xyz;
    p.accumulationFrameNum = 32u;
    p.responsiveFrameNum = 0u;
    p.staleFrameNumMax = 64u;
    p.frameIndex = gSharcInfo.x;
    SharcResolveEntry(tid.x, PreviewSharcParameters(), p);
}
#endif
#endif

BIND(10) StructuredBuffer<float4> gTriangleAlbedo : register(t10);
BIND(12) StructuredBuffer<float4> gEnvironment : register(t12);
// Emissive-triangle catalogue, 4 float4 per light: (p0, prefixArea), (p1, doubleSided),
// (p2, unused), (emission, unused).
BIND(14) StructuredBuffer<float4> gLightTris : register(t14);
BIND(15) Texture2D<float4> gAlbedoAtlas : register(t15);
#ifndef MDS_RAY_QUERY
BIND(9) StructuredBuffer<float4> gBvh : register(t9);
#endif

#ifdef MDS_PHOTON_PASS
// Caustic photon splats: four uints per pixel so the accumulation can use
// InterlockedCompareExchange (Vulkan has no guaranteed float atomic add). The
// camera pass reads the same buffer as floats and adds it to the film.
BIND(13) RWStructuredBuffer<uint> gPhotonOut : register(u7);
#else
BIND(13) StructuredBuffer<uint> gPhotonIn : register(t13);
#endif

BIND(3) StructuredBuffer<float4> gPositions : register(t3);
BIND(4) StructuredBuffer<float4> gNormals : register(t4);
BIND(5) StructuredBuffer<float4> gUvs : register(t5);
BIND(6) StructuredBuffer<uint> gIndices : register(t6);
BIND(7) StructuredBuffer<uint> gTriMaterial : register(t7);
BIND(8) StructuredBuffer<float4> gMaterials : register(t8);

#include "pt_sampling.hlsli"
#include "reference_spectrum.hlsli"
#include "reference_sampler.hlsli"

// Exact unpolarized dielectric Fresnel, matching the CPU reference's
// InterfaceFresnel. Schlick underestimates the reflected share over most of the
// angular range and left the glass probes 3-4% apart. Kept here rather than in
// pt_sampling.hlsli so the legacy reference worker's DXBC does not need a
// multi-minute fxc rebuild for a scheme-3-only change.
// ---------------------------------------------------------------------------
// Reference mixture BSDF, transcribed from src/render/shaders/reference_bsdf.hlsli
// (the source of truth; keep the two in sync). It is copied instead of #included
// because the D3D11/D3D12 backends compile this file at runtime from the
// flattened embed, which has no include handler.
// Directions point away from the surface; a continuous value is f * |cos theta|.
// ---------------------------------------------------------------------------
struct PtFrame {
    float3 x, y, z;
};
PtFrame MakeFrame(float3 n) {
    PtFrame f;
    f.z = n;
    f.x = normalize(cross(abs(n[2]) < 0.9f ? float3(0, 0, 1) : float3(0, 1, 0), n));
    f.y = cross(n, f.x);
    return f;
}
float3 ToLocal(PtFrame f, float3 w) {
    return float3(dot(w, f.x), dot(w, f.y), dot(w, f.z));
}
float3 ToWorld(PtFrame f, float3 w) {
    return f.x * w[0] + f.y * w[1] + f.z * w[2];
}
float PtInterfaceFresnel(float cosine, float eta) {
    if (eta == 1.f)
        return 0.f;
    float c = saturate(cosine);
    float sin2 = (1.f - c) * (1.f + c) / (eta * eta);
    if (sin2 >= 1.f)
        return 1.f;
    float t = sqrt(1.f - sin2);
    float rs = (c - eta * t) / (c + eta * t);
    float rp = (eta * c - t) / (eta * c + t);
    return 0.5f * (rs * rs + rp * rp);
}
float SmithG1(float c, float alpha) {
    if (c <= 0.f)
        return 0.f;
    return 2.f * c / (c + sqrt(c * c + alpha * alpha * max(0.f, 1.f - c * c)));
}
// Isotropic GGX visible-normal sampling (Heitz 2018), in the stretched frame.
float3 VisibleNormal(float3 wo, float alpha, float u, float v) {
    float3 view = normalize(float3(alpha * wo[0], alpha * wo[1], wo[2]));
    PtFrame frame = MakeFrame(view);
    if (view[0] * view[0] + view[1] * view[1] > 0.f) {
        frame.x = normalize(float3(-view[1], view[0], 0));
        frame.y = cross(view, frame.x);
    }
    float r = sqrt(u), phi = 2.f * PT_PI * v;
    float x = r * cos(phi), y = r * sin(phi);
    float blend = 0.5f * (1.f + view[2]);
    y = (1.f - blend) * sqrt(max(0.f, 1.f - x * x)) + blend * y;
    float3 h = ToWorld(frame, float3(x, y, sqrt(max(0.f, 1.f - x * x - y * y))));
    return normalize(float3(alpha * h[0], alpha * h[1], max(0.f, h[2])));
}
struct PtBsdf {
    float3 albedo;
    float3 guide;
    float alpha, metal, glossy, eta;
    bool glass;
};
PtBsdf MakeBsdf(float3 albedo, float smoothness, float metallic, float roughness, float eta,
                bool glass) {
    PtBsdf b;
    b.albedo = saturate(albedo);
    b.guide = float3(0, 0, 0);
    b.metal = saturate(metallic);
    b.glossy = b.metal + (1.f - b.metal) * saturate(smoothness);
    float r = glass ? saturate(roughness) : 1.f - saturate(smoothness);
    b.alpha = r < 0.01f || (glass && eta == 1.f) ? 0.f : r * r;
    b.eta = eta;
    b.glass = glass;
    return b;
}
float3 ReflectionColor(PtBsdf b, float cosine) {
    float x = 1.f - saturate(cosine);
    float grazing = x * x * x * x * x;
    float3 one = float3(1, 1, 1);
    return (b.albedo * (1.f - grazing) + one * grazing) * b.metal +
           one * ((b.glossy - b.metal) * PtInterfaceFresnel(cosine, b.eta));
}
struct BsdfValue {
    float3 energy;
    float pdf;
};
BsdfValue EvaluateBsdf(PtBsdf b, float3 wo, float3 wi) {
    BsdfValue result;
    float co = wo[2], ci = wi[2];
    float diffuse = b.glass ? 0.f : (1.f - b.glossy) * max(0.f, ci) / PT_PI;
    float guide2 = dot(b.guide, b.guide);
    result.pdf = diffuse;
    if (guide2 > 0.f && diffuse > 0.f) {
        float offset2 = guide2 * (wi[0] * wi[0] + wi[1] * wi[1]);
        result.pdf *= (1.f - offset2) / (1.f + offset2 - 2.f * dot(b.guide, wi));
    }
    result.energy = b.albedo * diffuse;
    if (co <= 0.f || ci == 0.f || b.alpha == 0.f || (!b.glass && (ci < 0.f || b.glossy == 0.f)))
        return result;
    bool transmit = ci < 0.f;
    float3 hv = wo + wi * (transmit ? b.eta : 1.f);
    if (dot(hv, hv) == 0.f)
        return result;
    float3 h = normalize(hv);
    if (h[2] < 0.f)
        h = -h;
    float oh = dot(wo, h), ih = dot(wi, h);
    if (oh <= 0.f || ih * ci <= 0.f)
        return result;
    float a2 = b.alpha * b.alpha;
    float d = h[0] * h[0] + h[1] * h[1] + a2 * h[2] * h[2];
    float visiblePdf = a2 / (PT_PI * d * d) * SmithG1(co, b.alpha) * oh / co;
    float g = SmithG1(abs(ci), b.alpha);
    if (b.glass) {
        float f = PtInterfaceFresnel(oh, b.eta);
        float denom = oh / b.eta + ih;
        result.pdf = transmit ? visiblePdf * (1.f - f) * abs(ih) / (denom * denom)
                              : visiblePdf * f / (4.f * oh);
        float value = result.pdf * g * (transmit ? 1.f / (b.eta * b.eta) : 1.f);
        result.energy = float3(value, value, value);
    } else {
        float reflectionPdf = visiblePdf / (4.f * oh);
        result.pdf += b.glossy * reflectionPdf;
        result.energy += ReflectionColor(b, oh) * (reflectionPdf * g);
    }
    return result;
}
struct BsdfSample {
    float3 wi, weight;
    float pdf; // Zero identifies a discrete (delta) event.
};
BsdfSample SampleBsdf(PtBsdf b, float3 wo, float u, float v, float choice) {
    BsdfSample s;
    s.weight = float3(0, 0, 0);
    s.pdf = 0.f;
    s.wi = float3(0, 0, 1);
    if (wo[2] <= 0.f)
        return s;
    if (b.glass || choice < b.glossy) {
        float3 h = b.alpha > 0.f ? VisibleNormal(wo, b.alpha, u, v) : float3(0, 0, 1);
        float oh = dot(wo, h);
        bool transmit = b.glass && choice >= PtInterfaceFresnel(oh, b.eta);
        s.wi = transmit ? refract(-wo, h, 1.f / b.eta) : reflect(-wo, h);
        if (transmit ? s.wi[2] >= 0.f : s.wi[2] <= 0.f)
            return s;
        if (b.alpha == 0.f || b.glass) {
            float g = b.alpha == 0.f ? 1.f : SmithG1(abs(s.wi[2]), b.alpha);
            float scale = transmit ? g / (b.eta * b.eta) : g;
            s.weight = b.glass ? float3(scale, scale, scale) : ReflectionColor(b, oh) / b.glossy;
            if (b.alpha > 0.f)
                s.pdf = EvaluateBsdf(b, wo, s.wi).pdf;
            return s;
        }
    } else {
        float r = sqrt(u), phi = 2.f * PT_PI * v;
        s.wi = float3(r * cos(phi), r * sin(phi), sqrt(1.f - u));
        float guide2 = dot(b.guide, b.guide);
        if (guide2 > 0.f) {
            float scale = (1.f - u * guide2) / (1.f + u * guide2 + 2.f * dot(b.guide, s.wi));
            float3 warped = b.guide * u + (s.wi + b.guide * u) * scale;
            s.wi = float3(warped[0], warped[1], s.wi[2]);
        }
    }
    BsdfValue sampleValue = EvaluateBsdf(b, wo, s.wi);
    s.pdf = sampleValue.pdf;
    if (s.pdf > 0.f)
        s.weight = sampleValue.energy / s.pdf;
    return s;
}

// ---------------------------------------------------------------------------
float FresnelDielectricExact(float n1, float n2, float3 incident, float3 normal) {
    if (n1 == n2)
        return 0.0;
    // eta = n2/n1 (destination over source), matching the CPU reference's
    // InterfaceEta: entering glass gives eta > 1 so no spurious total internal
    // reflection, and refract() is called with n1/n2 = 1/eta.
    const float eta = n2 / n1;
    const float c = saturate(-dot(normal, incident));
    const float sin2 = (1.0 - c) * (1.0 + c) / (eta * eta);
    if (sin2 >= 1.0)
        return 1.0;
    const float t = sqrt(1.0 - sin2);
    const float rs = (c - eta * t) / (c + eta * t);
    const float rp = (eta * c - t) / (eta * c + t);
    return 0.5 * (rs * rs + rp * rp);
}

float3 SkyRadiance(float3 direction) {
    float3 d = normalize(direction);
    if (gEnvInfo.x != 0u) {
        const float2 uv = float2(atan2(d.x, -d.z) / (2.0 * PT_PI) + 0.5,
                                 0.5 - asin(clamp(d.y, -1.0, 1.0)) / PT_PI);
        const int width = int(gEnvInfo.y);
        const int height = int(gEnvInfo.z);
        const float fx = frac(uv.x) * float(width) - 0.5;
        const float fy = clamp(uv.y, 0.0, 1.0) * float(height) - 0.5;
        const int x0 = int(floor(fx));
        const int y0 = int(floor(fy));
        const float tx = fx - float(x0);
        const float ty = fy - float(y0);
        const int wx0 = ((x0 % width) + width) % width;
        const int wx1 = (((x0 + 1) % width) + width) % width;
        const int wy0 = clamp(y0, 0, height - 1);
        const int wy1 = clamp(y0 + 1, 0, height - 1);
        const float3 top = lerp(gEnvironment[wy0 * width + wx0].rgb,
                                gEnvironment[wy0 * width + wx1].rgb, tx);
        const float3 bottom = lerp(gEnvironment[wy1 * width + wx0].rgb,
                                   gEnvironment[wy1 * width + wx1].rgb, tx);
        // The legacy worker scales environment radiance by the sky intensity,
        // so match it (gSkyZenith.w carries the intensity).
        return lerp(top, bottom, ty) * gSkyZenith.w;
    }
    float up = d.y;
    float3 color = up >= 0.0
                       ? lerp(gSkyHorizon.rgb, gSkyZenith.rgb, pow(saturate(up), 0.55))
                       : lerp(gSkyHorizon.rgb, gSkyGround.rgb, pow(saturate(-up), 0.45));
    return color * gSkyZenith.w;
}

// Portable ray: RayDesc and RayQuery do not exist on plain compute shader
// models, so the same traversal entry points are shared by both variants.
struct RaySpec {
    float3 Origin;
    float3 Direction;
    float TMin;
    float TMax;
};

struct Hit {
    bool hit;
    float t;
    uint primitive;
    float2 bary;
};

#ifdef MDS_RAY_QUERY
Hit TraceClosest(RaySpec spec) {
    RayDesc ray;
    ray.Origin = spec.Origin;
    ray.Direction = spec.Direction;
    ray.TMin = spec.TMin;
    ray.TMax = spec.TMax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE, 0xFF, ray);
    query.Proceed();
    Hit result;
    result.hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    result.t = result.hit ? query.CommittedRayT() : 0.0;
    result.primitive = result.hit ? query.CommittedPrimitiveIndex() : 0;
    result.bary = result.hit ? query.CommittedTriangleBarycentrics() : float2(0, 0);
    return result;
}

bool TraceOccluded(RaySpec spec) {
    RayDesc ray;
    ray.Origin = spec.Origin;
    ray.Direction = spec.Direction;
    ray.TMin = spec.TMin;
    ray.TMax = spec.TMax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(gTlas,
                         RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF,
                         ray);
    query.Proceed();
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
#else
// Software BVH in preorder (see ray_scene_bvh.hpp). Each node is two float4s:
//   0: bounds min.xyz, first triangle or index after this subtree (asuint)
//   1: bounds max.xyz, triangle count or zero for interiors (asuint)
// Triangle ids follow the nodes as float4s holding one id each (low word).
bool SlabHit(float3 boundsMin, float3 boundsMax, RaySpec ray, float best) {
    const float3 inv = 1.0 / ray.Direction;
    const float3 t0 = (boundsMin - ray.Origin) * inv;
    const float3 t1 = (boundsMax - ray.Origin) * inv;
    const float3 tmin = min(t0, t1);
    const float3 tmax = max(t0, t1);
    const float near = max(max(tmin.x, tmin.y), max(tmin.z, ray.TMin));
    const float far = min(min(tmax.x, tmax.y), min(tmax.z, min(best, ray.TMax)));
    return far >= near;
}

bool IntersectTriangle(const float3 p0, const float3 p1, const float3 p2, RaySpec ray,
                       inout float best, out float2 bary) {
    const float3 e1 = p1 - p0;
    const float3 e2 = p2 - p0;
    const float3 p = cross(ray.Direction, e2);
    const float det = dot(e1, p);
    if (abs(det) < 1e-12)
        return false;
    const float inv = 1.0 / det;
    const float3 s = ray.Origin - p0;
    const float u = dot(s, p) * inv;
    if (u < 0.0 || u > 1.0)
        return false;
    const float3 q = cross(s, e1);
    const float v = dot(ray.Direction, q) * inv;
    if (v < 0.0 || u + v > 1.0)
        return false;
    const float t = dot(e2, q) * inv;
    if (t < ray.TMin || t > best)
        return false;
    best = t;
    bary = float2(u, v);
    return true;
}

// Avoid dynamically indexed per-invocation stacks in the path and shadow loops.
// Each step either descends to the next node or skips a contiguous subtree.
Hit TraceBvh(RaySpec ray, bool anyHit) {
    Hit result = (Hit)0;
    float best = ray.TMax;
    uint node = 0;
    [loop]
    while (node < gBvhInfo.x) {
        const float4 a = gBvh[node * 2];
        const float4 b = gBvh[node * 2 + 1];
        const uint firstOrEnd = asuint(a.w);
        const uint count = asuint(b.w);
        ++node;
        if (!SlabHit(a.xyz, b.xyz, ray, best)) {
            if (count == 0)
                node = firstOrEnd;
            continue;
        }
        for (uint i = 0; i < count; ++i) {
            const uint triId = asuint(gBvh[gBvhInfo.z + firstOrEnd + i].x);
            const uint3 indices = uint3(gIndices[triId * 3], gIndices[triId * 3 + 1],
                                        gIndices[triId * 3 + 2]);
            float2 bary;
            if (IntersectTriangle(gPositions[indices.x].xyz, gPositions[indices.y].xyz,
                                  gPositions[indices.z].xyz, ray, best, bary)) {
                result.hit = true;
                result.t = best;
                result.primitive = triId;
                result.bary = bary;
                if (anyHit)
                    return result;
            }
        }
    }
    return result;
}

Hit TraceClosest(RaySpec ray) {
    return TraceBvh(ray, false);
}

bool TraceOccluded(RaySpec ray) {
    return TraceBvh(ray, true).hit;
}
#endif

// Transmission through glass for next-event estimation. Opaque blockers stop
// the ray; each glass interface contributes its Fresnel transmission and a
// short Beer segment (the legacy worker caps the estimated thickness).
float3 TraceShadowTransmission(RaySpec spec) {
    float3 transmittance = float3(1.0, 1.0, 1.0);
    float tmin = spec.TMin;
    // Absorption coefficient of the medium the shadow ray is currently inside
    // (zero in air) and the distance at which that medium was entered, so each
    // crossing is absorbed over its own interface-to-interface length instead of
    // the distance to the first hit.
    float3 sigma = 0.0;
    float enteredAt = spec.TMin;
    [loop]
    for (int step = 0; step < 6; ++step) {
        RaySpec shadow = spec;
        shadow.TMin = tmin;
        const Hit hit = TraceClosest(shadow);
        if (!hit.hit) {
            if (any(sigma > 0.0))
                transmittance *= exp(-sigma * max(spec.TMax - enteredAt, 0.0));
            return transmittance;
        }
        if (any(sigma > 0.0))
            transmittance *= exp(-sigma * max(hit.t - enteredAt, 0.0));
        const uint material = gTriMaterial[hit.primitive];
        const float4 m2 = gMaterials[material * kMaterialStride + 2];
        // Fractional coverage: the CPU reference lets a shadow ray pass a
        // partially covering surface with probability (1 - opacity). Attenuating
        // by the uncovered fraction and marching on is the deterministic
        // equivalent, and it stops transparent accessories/panes from casting
        // fully opaque shadows (they were 17% too dark on the opacity probe).
        const float opacity = saturate(gMaterials[material * kMaterialStride + 4].x);
        if (opacity < 1.0) {
            transmittance *= 1.0 - opacity;
            if (all(transmittance <= 1e-4))
                return float3(0.0, 0.0, 0.0);
            tmin = hit.t + 0.001;
            continue;
        }
        if (m2.z <= 0.5)
            return float3(0.0, 0.0, 0.0);
        const uint i0 = gIndices[hit.primitive * 3 + 0];
        const uint i1 = gIndices[hit.primitive * 3 + 1];
        const uint i2 = gIndices[hit.primitive * 3 + 2];
        const float3 p0 = gPositions[i0].xyz;
        const float3 n = normalize(cross(gPositions[i1].xyz - p0, gPositions[i2].xyz - p0));
        // Flip the triangle normal toward the shadow ray. Using the raw winding
        // made the Fresnel cosine zero on the far face of a slab, which reported
        // total reflection there and blocked every glass shadow completely.
        const float3 nf = dot(n, spec.Direction) < 0.0 ? n : -n;
        const float fresnel = FresnelDielectricExact(1.0, m2.y, spec.Direction, nf);
        transmittance *= saturate(1.0 - fresnel);
        // Entering a new medium: subsequent segments absorb over their own length.
        const float4 m3 = gMaterials[material * kMaterialStride + 3];
        const float3 albedo = gMaterials[material * kMaterialStride + 0].rgb;
        sigma = (1.0 - SrgbLinearToAcescg(saturate(albedo))) *
                max(SrgbLinearToAcescg(max(m3.rgb, 0.0)), 0.0);
        enteredAt = hit.t;
        tmin = hit.t + 0.001;
    }
    return transmittance;
}

// Shadow segment from the biased surface point to a sampled light position.
// The distance must be measured from the biased origin: measuring it from the
// un-offset surface point made the segment margin (0.001) smaller than the bias
// (0.0015) whenever the surface faced its light, so the emitter hit itself and
// head-on direct light vanished.
RaySpec ShadowSegment(float3 position, float3 normal, float3 target) {
    RaySpec ray;
    ray.Origin = position + normal * 0.0015;
    const float3 delta = target - ray.Origin;
    const float dist = length(delta);
    ray.Direction = delta / max(dist, 1e-8);
    ray.TMin = 0.0;
    ray.TMax = dist - (1e-5 + 1e-4 * dist);
    return ray;
}

struct Surface {
    float3 position;
    float3 normal; // interpolated, unflipped
    float3 geometricNormal;
    uint material;
    float t;
    float2 uv;
};

Surface MakeSurface(RaySpec ray, Hit hit) {
    uint3 indices = uint3(gIndices[hit.primitive * 3 + 0], gIndices[hit.primitive * 3 + 1],
                          gIndices[hit.primitive * 3 + 2]);
    float w = 1.0 - hit.bary.x - hit.bary.y;
    float3 p0 = gPositions[indices.x].xyz;
    float3 p1 = gPositions[indices.y].xyz;
    float3 p2 = gPositions[indices.z].xyz;
    float3 n0 = gNormals[indices.x].xyz;
    float3 n1 = gNormals[indices.y].xyz;
    float3 n2 = gNormals[indices.z].xyz;
    float2 uv0 = gUvs[indices.x].xy;
    float2 uv1 = gUvs[indices.y].xy;
    float2 uv2 = gUvs[indices.z].xy;
    Surface surface;
    surface.position = p0 * w + p1 * hit.bary.x + p2 * hit.bary.y;
    float3 n = n0 * w + n1 * hit.bary.x + n2 * hit.bary.y;
    if (dot(n, n) < 1e-12)
        n = cross(p1 - p0, p2 - p0);
    surface.normal = normalize(n);
    const float3 geom = cross(p1 - p0, p2 - p0);
    const float geomLength2 = dot(geom, geom);
    float3 boundary = geomLength2 > 1e-30 ? geom * rsqrt(geomLength2) : surface.normal;
    // Imported vertex normals may be opposite to triangle winding. The
    // reference's BoundaryNormal aligns the geometric plane with the shading
    // normal, which is required for inside/outside decisions on nested glass.
    if (dot(boundary, surface.normal) < 0.0)
        boundary = -boundary;
    surface.geometricNormal = boundary;
    surface.material = gTriMaterial[hit.primitive];
    surface.t = hit.t;
    surface.uv = uv0 * w + uv1 * hit.bary.x + uv2 * hit.bary.y;
    return surface;
}

float3 SpecularNormal(Surface surface, float3 dir, bool entering, float eta, bool glass) {
    const float3 geometric = entering ? surface.geometricNormal : -surface.geometricNormal;
    const float3 shading = entering ? surface.normal : -surface.normal;
    if (dot(dir, shading) < 0.0 && dot(reflect(dir, shading), geometric) > 0.0 &&
        (!glass || dot(refract(dir, shading, 1.0 / max(eta, 1e-6)), geometric) <= 0.0))
        return shading;
    return geometric;
}

float3 LoadAtlas(int2 coord) {
    const int2 size = int2(gAtlasInfo.x, gAtlasInfo.y);
    const int2 clamped = clamp(coord, int2(0, 0), size - int2(1, 1));
    return gAlbedoAtlas.Load(int3(clamped, 0)).rgb;
}

// Decode every texel to linear before filtering. Interpolating the sRGB bytes
// first and decoding afterwards biases high-contrast textures towards the dark
// texels (the sRGB curve is concave), which the CPU reference does not do.
float3 LinearAtlas(int2 coord) {
    const float3 srgb = LoadAtlas(coord);
    return float3(srgb.x <= 0.04045 ? srgb.x / 12.92 : pow((srgb.x + 0.055) / 1.055, 2.4),
                  srgb.y <= 0.04045 ? srgb.y / 12.92 : pow((srgb.y + 0.055) / 1.055, 2.4),
                  srgb.z <= 0.04045 ? srgb.z / 12.92 : pow((srgb.z + 0.055) / 1.055, 2.4));
}

float3 SampleAtlas(float2 uv) {
    const float2 size = float2(float(gAtlasInfo.x), float(gAtlasInfo.y));
    const float2 p = uv * size - 0.5;
    const int2 base = int2(floor(p));
    const float2 f = frac(p);
    const float3 top = lerp(LinearAtlas(base), LinearAtlas(base + int2(1, 0)), f.x);
    const float3 bottom =
        lerp(LinearAtlas(base + int2(0, 1)), LinearAtlas(base + int2(1, 1)), f.x);
    return lerp(top, bottom, f.y);
}

float3 MaterialAlbedo(uint material, float2 uv, uint primitive) {
    const uint base = material * kMaterialStride;
    float3 albedo = gMaterials[base].rgb;
    if (gAtlasInfo.z != 0u && gMaterials[base + 4].y > 0.5) {
        const float4 rect = gMaterials[base + 6];
        // Only wrap at the hit: wrapping the vertices collapses integer repeats.
        albedo *= SampleAtlas(rect.xy + frac(uv) * rect.zw);
    } else if (gBvhInfo.y != 0u && gAtlasInfo.z == 0u) {
        albedo = gTriangleAlbedo[primitive].rgb; // already tinted
    }
    if (gMaterials[base + 3].w > 0.5) {
        const float4 checker = gMaterials[base + 5];
        const int2 cell = int2(floor(uv * max(0.0001, checker.w)));
        if (((cell.x + cell.y) & 1) != 0)
            albedo *= checker.rgb;
    }
    return albedo;
}

// ---------------------------------------------------------------------------
// Reference medium stack, ported from reference_transport.hlsli's
// PtMedium/PtMedia. The previous boolean state could not represent nested
// volumes, a camera inside glass, or an exit that does not match the active
// material. This state is kept in the camera path only; the photon pass uses
// its own compact transport.
// ---------------------------------------------------------------------------
struct RayPTMedium {
    float3 sigma;
    float nd;
    float abbe;
    uint materialId;
};
struct RayPTMedia {
    RayPTMedium current;
    RayPTMedium parent;
    uint depth;
};
RayPTMedium AirMedium() {
    RayPTMedium m;
    m.sigma = 0.0;
    m.nd = 0.0;
    m.abbe = 0.0;
    m.materialId = 0xffffffffu;
    return m;
}
RayPTMedia ExteriorMedia() {
    RayPTMedia m;
    m.current = AirMedium();
    m.parent = m.current;
    m.depth = 0u;
    return m;
}
bool IsGlassMaterial(uint material) {
    return gMaterials[material * kMaterialStride + 2].z > 0.5;
}
RayPTMedium InteriorMedium(Surface surface, float3 albedo, uint first) {
    RayPTMedium m;
    const uint base = surface.material * kMaterialStride;
    const float4 m2 = gMaterials[base + 2];
    const float4 m3 = gMaterials[base + 3];
    m.sigma = (1.0 - saturate(ToSpectrum(SrgbLinearToAcescg(albedo), first))) *
              ToSpectrum(SrgbLinearToAcescg(max(m3.rgb, 0.0)), first);
    m.nd = m2.y;
    m.abbe = max(0.0, gMaterials[base + 4].w);
    m.materialId = surface.material;
    return m;
}
float MediumIor(RayPTMedium medium, uint slot) {
    if (!(medium.nd > 0.0))
        return 1.0;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    return medium.nd;
#else
    return GlassIor(medium.nd, medium.abbe, slot);
#endif
}
float3 MediumAttenuation(float3 sigma, float distance) {
    return exp(-sigma * distance);
}
bool InsideGlassBounds(float3 position) {
    if (!(gPhotonFocus.w > 0.0))
        return false;
    const float3 d = position - gPhotonFocus.xyz;
    return dot(d, d) <= gPhotonFocus.w * gPhotonFocus.w;
}
// Skip balanced entry/exit pairs and return the first exit of the volume
// containing the origin. Only called when the origin is inside the glass
// bounding sphere, so the common outside-camera path pays nothing.
RayPTMedium ContainingMedium(float3 origin, float3 direction, uint first) {
    uint entered = 0u;
    [loop]
    for (uint step = 0u; step < 64u; ++step) {
        RaySpec probe;
        probe.Origin = origin;
        probe.Direction = direction;
        probe.TMin = 0.001;
        probe.TMax = 10000.0;
        const Hit hit = TraceClosest(probe);
        if (!hit.hit)
            return AirMedium();
        const Surface surface = MakeSurface(probe, hit);
        if (IsGlassMaterial(surface.material)) {
            if (dot(direction, surface.geometricNormal) < 0.0) {
                ++entered;
            } else if (entered == 0u) {
                return InteriorMedium(
                    surface, MaterialAlbedo(surface.material, surface.uv, hit.primitive), first);
            } else {
                --entered;
            }
        }
        origin = surface.position +
                 surface.geometricNormal *
                     (dot(direction, surface.geometricNormal) < 0.0 ? -0.0001 : 0.0001);
    }
    return AirMedium();
}
RayPTMedia SensorMedia(float3 origin, float3 direction, uint first) {
    RayPTMedia media = ExteriorMedia();
    if (InsideGlassBounds(origin)) {
        media.current = ContainingMedium(origin, direction, first);
        if (media.current.nd > 0.0) {
            media.depth = 0xffffffffu;
            media.parent.nd = -1.0;
        }
    }
    return media;
}
RayPTMedium AcrossBoundary(RayPTMedia media, Surface surface, bool entering, float3 direction,
                           uint primitive, uint first) {
    if (!IsGlassMaterial(surface.material))
        return media.current;
    if (entering)
        return InteriorMedium(
            surface, MaterialAlbedo(surface.material, surface.uv, primitive), first);
    // Only a matching exit changes the active medium. Crossing a buried
    // boundary in overlapping volumes leaves the more recent medium active.
    if (media.current.materialId != surface.material)
        return media.current;
    if (media.depth <= 1u)
        return AirMedium();
    if (media.parent.nd >= 0.0)
        return media.parent;
    const float3 origin =
        surface.position + surface.geometricNormal *
                               (dot(direction, surface.geometricNormal) < 0.0 ? -0.0001 : 0.0001);
    return ContainingMedium(origin, direction, first);
}
float InterfaceEta(RayPTMedia media, RayPTMedium target, Surface surface, uint slot) {
    if (!IsGlassMaterial(surface.material))
        return 1.0;
    // The ratios telescope even for open or self-intersecting meshes.
    return MediumIor(target, slot) / MediumIor(media.current, slot);
}
RayPTMedia CrossBoundary(RayPTMedia media, RayPTMedium target, Surface surface, bool entering) {
    if (!entering && media.current.materialId != surface.material) {
        if (media.parent.nd > 0.0 && media.parent.materialId == surface.material) {
            if (media.depth != 0xffffffffu)
                --media.depth;
            media.parent.nd = -1.0;
        }
        return media;
    }
    if (target.nd == 0.0)
        return ExteriorMedia();
    if (entering) {
        media.parent = media.current;
        if (media.depth != 0xffffffffu)
            ++media.depth;
    } else {
        media.parent.nd = -1.0;
        if (media.depth != 0xffffffffu)
            --media.depth;
    }
    media.current = target;
    return media;
}


float3 TracePath(RaySpec primaryRay, inout uint rng, uint first, uint lane,
                 ReferencePath samples, out float3 solarCaustic) {
    float3 radiance = 0.0;
    solarCaustic = float3(0, 0, 0);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    float3 throughput = 1.0;
#else
    float3 throughput = float3(lane == 0 ? 1.0 : 0.0, lane == 1 ? 1.0 : 0.0,
                               lane == 2 ? 1.0 : 0.0);
#endif
    // Solid-angle pdf of the BSDF sample that produced the current hit (0 after a
    // delta event). Feeds the MIS weight of catalogue emitters.
    float lastBsdfPdf = 0.0;
    // Solar disc: zero radius keeps the delta-light behaviour.
    const float sunHalfSine = sin(0.5 * clamp(gCameraMisc.y, 0.0, PT_PI));
    const float sunWidth = 2.0 * sunHalfSine * sunHalfSine;
    const float sunSolidAngle = 2.0 * PT_PI * sunWidth;
    RaySpec ray = primaryRay;
    uint opaqueBounces = 0;
    uint transparentBounces = 0;
    // Reference medium state (current/parent/depth). The sigma is in the ACEScg
    // working space; the per-segment transmittance is converted back to linear
    // sRGB below before it is applied to the throughput.
    RayPTMedia media = SensorMedia(ray.Origin, ray.Direction, first);
    bool primary = true;
    // Set after the glass endpoint estimator has already added the chosen
    // endpoint's emission; the next loop iteration must not add it again.
    bool emissionAccounted = false;
    uint specDepth = 0u;
    const uint maxOpaque = gCounts.y;
    const uint maxTransparent = gCounts.z;
#if defined(MDS_SHARC_UPDATE) || defined(MDS_SHARC_QUERY)
    bool arrivedFromDiffuse = false;
#endif
#ifdef MDS_SHARC_UPDATE
    bool cacheTargetFound = false;
    SharcHitData cacheTarget = (SharcHitData)0;
#endif

    [loop]
    for (uint step = 0; step < 64; ++step) {
        Hit hit = TraceClosest(ray);
        // The segment that just ended travelled through the current medium: the
        // CPU transport applies the same attenuation before every vertex. Its
        // coefficient is formed in ACEScg while this transport runs in linear
        // sRGB, so convert the per-segment transmittance before applying it;
        // treating the ACEScg coefficient as an sRGB one left strongly coloured
        // glass visibly less saturated (red ~8% bright on the red-absorbing
        // probe) because the channel mixing was dropped.
        throughput *= MediumAttenuation(media.current.sigma, max(hit.t, 0.0));
        if (!hit.hit) {
            radiance +=
                throughput * ToSpectrum(SrgbLinearToAcescg(SkyRadiance(ray.Direction)), first);
            // Balance a BSDF hit on the disc against explicit sun sampling.
            // Primary and delta rays have no competing sample and see the full disc.
            if (sunWidth > 1e-9 && gSunDir.w > 0.0 &&
                dot(ray.Direction, normalize(gSunDir.xyz)) >= 1.0 - sunWidth) {
                const float sunPdf = 1.0 / sunSolidAngle;
                const float mis = lastBsdfPdf > 0.0 ? lastBsdfPdf / (lastBsdfPdf + sunPdf) : 1.0;
                const float3 solar =
                    throughput * ToSpectrum(SrgbLinearToAcescg(gSunColor.rgb), first) *
                    (gSunDir.w * sunPdf * mis);
                radiance += solar;
                if (transparentBounces > 0u && lastBsdfPdf == 0.0)
                    solarCaustic += solar;
            }
            break;
        }
        Surface surface = MakeSurface(ray, hit);
        float4 m0 = gMaterials[surface.material * kMaterialStride + 0];
        float4 m1 = gMaterials[surface.material * kMaterialStride + 1];
        float4 m2 = gMaterials[surface.material * kMaterialStride + 2];
        float4 m3 = gMaterials[surface.material * kMaterialStride + 3];
        const float materialOpacity = gMaterials[surface.material * kMaterialStride + 4].x;
        float3 albedo = MaterialAlbedo(surface.material, surface.uv, hit.primitive);
        albedo = ToSpectrum(SrgbLinearToAcescg(albedo), first);
#ifdef MDS_RT_DEBUG_ALBEDO
        if (primary)
            return albedo;
#endif
        float3 emission = ToSpectrum(SrgbLinearToAcescg(m1.rgb * m1.w), first);
        // Stochastic coverage: alpha below one lets the ray pass through
        // without shading, matching the coverage model of the legacy worker.
        if (materialOpacity < 1.0 && Random01(rng) >= saturate(materialOpacity)) {
            ray.Origin = surface.position + ray.Direction * 0.002;
            primary = false;
            continue;
        }
        const bool frontSide = dot(ray.Direction, surface.normal) <= 0.0;
        const bool oneSided = gMaterials[surface.material * kMaterialStride + 4].z > 0.5;
        const bool hasAnalyticLights = gLightCount.x != 0;
        const bool catalogueMode = !hasAnalyticLights && uint(gLightTri.x) != 0;
        // Keep the analytic-light policy for continuous paths: a rectangle can
        // proxy an emissive mesh, so adding both terms would double-count it.
        // Light sampling cannot generate a delta event such as a mirror bounce.
        const bool visibleEmission = primary || !hasAnalyticLights || lastBsdfPdf == 0.0;
        if (!emissionAccounted) {
            if (visibleEmission && (!oneSided || frontSide) && any(emission > 0.0)) {
                float misWeight = 1.0;
                // Only a continuous BSDF sample competes with the mesh light sampler.
                if (!primary && catalogueMode && lastBsdfPdf > 0.0) {
                    const float lightCos =
                        saturate(abs(dot(normalize(surface.normal), ray.Direction)));
                    if (lightCos > 1e-6) {
                        const float lightPdf = hit.t * hit.t / (gLightTri.y * lightCos);
                        misWeight = lastBsdfPdf / (lightPdf + lastBsdfPdf);
                    }
                }
                radiance += throughput * emission * misWeight;
            }
        }
        emissionAccounted = false;

        // Boundary membership uses the geometric plane; shading (including a
        // perturbed dielectric normal) uses the interpolated shading normal.
        const bool entering = dot(surface.geometricNormal, ray.Direction) < 0.0;
        const float3 facing =
            dot(surface.normal, ray.Direction) < 0.0 ? surface.normal : -surface.normal;
        // Reference BSDF fractions: a conductor fraction `metallic`, a dielectric
        // specular lobe of `(1-metallic)*smoothness` and a Lambertian remainder
        // `(1-metallic)*(1-smoothness)`. The diffuse albedo previously kept
        // `(1-F(theta))` of the full albedo (removing up to ~70% of the energy at
        // grazing angles, ~2x too dark head-on) and then also kept the whole
        // albedo for a glossy dielectric instead of its (1-smoothness) share.
        const float viewFresnel = FresnelSchlick(1.0, m2.y, ray.Direction, facing);
        const float specularWeight = saturate(m2.x + (1.0 - m2.x) * m0.w);
        const float3 diffuseAlbedo = albedo * ((1.0 - m2.x) * (1.0 - m0.w));

        if (m2.z > 0.5) {
            if (transparentBounces >= maxTransparent)
                break;
            const RayPTMedium target =
                AcrossBoundary(media, surface, entering, ray.Direction, hit.primitive, first);
            const float eta = InterfaceEta(media, target, surface, first + lane);
            float3 n = m2.w < 0.01 ? SpecularNormal(surface, ray.Direction, entering, eta, true)
                                   : facing;
            if (m2.w > 0.0) {
                float3 perturb = RandomUnitVector(rng) * m2.w;
                n = normalize(n + perturb);
            }
            float3 reflection = reflect(ray.Direction, n);
            float3 refraction = refract(ray.Direction, n, 1.0 / max(eta, 1e-6));
            bool tir = dot(refraction, refraction) < 1e-8;
            if (tir)
                refraction = reflection;
            float fresnel = FresnelDielectricExact(1.0, eta, ray.Direction, n);
            // Smooth glass has alpha == 0 in the reference BSDF. The reference
            // evaluates both Fresnel endpoints (SpecularStep) and continues from
            // the live branch with the summed live mass; sampling only one branch
            // left glass_full ~5.5% dark. Keep the rough-glass branch below on
            // ordinary BSDF sampling.
            if (m2.w < 0.01) {
                const float massR = fresnel;
                const float massT = tir ? 0.0 : saturate(1.0 - fresnel);
#ifdef MDS_ENABLE_GLINT
                const float choice = ReferencePathSample(samples, specDepth, 7u);
#else
                const float choice = Random01(rng);
#endif
                float liveMass = 0.0;
                bool continues = false;
                bool chosenTransmit = false;
                float3 chosenWeight = 0.0;
                RaySpec chosenRay = (RaySpec)0;
                [unroll]
                for (uint event = 0; event < 2; ++event) {
                    const bool transmit = event != 0;
                    const float mass = transmit ? massT : massR;
                    if (mass <= 0.0)
                        continue;
                    const float3 wi = transmit ? refraction : reflection;
                    if (dot(wi, wi) < 1e-8)
                        continue;
                    const float invEta2 = 1.0 / (eta * eta);
                    const float3 factor = transmit ? float3(invEta2, invEta2, invEta2)
                                                   : float3(1.0, 1.0, 1.0);
                    RaySpec endpointRay;
                    endpointRay.Origin =
                        surface.position +
                        surface.geometricNormal *
                            (dot(surface.geometricNormal, wi) < 0.0 ? -0.0015 : 0.0015);
                    endpointRay.Direction = normalize(wi);
                    endpointRay.TMin = 0.0;
                    endpointRay.TMax = 10000.0;
                    const Hit endpointHit = TraceClosest(endpointRay);
                    RayPTMedium medium = media.current;
                    if (transmit)
                        medium = target;
                    const float distance = endpointHit.hit ? endpointHit.t : 1e30;
                    const float3 attenuation = MediumAttenuation(medium.sigma, distance);
                    const float3 beta = factor * mass * attenuation;
                    if (endpointHit.hit) {
                        const Surface endpoint = MakeSurface(endpointRay, endpointHit);
                        const float4 em1 =
                            gMaterials[endpoint.material * kMaterialStride + 1];
                        const float3 endpointEmission =
                            ToSpectrum(SrgbLinearToAcescg(em1.rgb * em1.w), first);
                        const bool endpointOneSided =
                            gMaterials[endpoint.material * kMaterialStride + 4].z > 0.5;
                        const bool endpointFront =
                            dot(endpointRay.Direction, endpoint.normal) <= 0.0;
                        if (!endpointOneSided || endpointFront)
                            radiance += throughput * beta * endpointEmission;
                        liveMass += mass;
                        if (!continues || choice >= fresnel) {
                            continues = true;
                            chosenTransmit = transmit;
                            chosenWeight = factor;
                            chosenRay = endpointRay;
                        }
                    } else {
                        radiance += throughput * beta *
                                    ToSpectrum(SrgbLinearToAcescg(SkyRadiance(wi)), first);
                        if (sunWidth > 1e-9 && gSunDir.w > 0.0 &&
                            dot(wi, normalize(gSunDir.xyz)) >= 1.0 - sunWidth) {
                            const float sunPdf = 1.0 / sunSolidAngle;
                            const float3 solar =
                                throughput * beta *
                                ToSpectrum(SrgbLinearToAcescg(gSunColor.rgb), first) *
                                (gSunDir.w * sunPdf);
                            radiance += solar;
                            solarCaustic += solar;
                        }
                    }
                }
                if (!continues)
                    break;
                throughput *= chosenWeight * liveMass;
                if (chosenTransmit)
                    media = CrossBoundary(media, target, surface, entering);
                ray = chosenRay;
                lastBsdfPdf = 0.0;
                ++transparentBounces;
                ++specDepth;
                primary = false;
                emissionAccounted = true;
                continue;
            }
            // Unbiased Fresnel split: pick refraction with probability (1 - F) and
            // reflection with probability F, so both branches carry weight 1
            // exactly. Clamping the pick probability to [0.15, 0.85] used to make
            // the weight (1 - F)/0.15 < 1 at grazing angles, which lost a few
            // percent of the transmitted energy (~3-4% dark on the glass probes).
            const float refractProbability = tir ? 0.0 : saturate(1.0 - fresnel);
            bool doRefraction = !tir && Random01(rng) < refractProbability;
            const float glassPick = doRefraction ? max(refractProbability, 1e-6) : max(fresnel, 1e-6);
            throughput *= (doRefraction ? (1.0 - fresnel) : fresnel) / glassPick;
            lastBsdfPdf = 0.0; // delta event: no solid-angle pdf
            if (doRefraction) {
                // Radiance compression across a refractive interface: the CPU
                // reference's SpecularStep multiplies transmission by 1/eta^2
                // (eta = n2/n1). It cancels over a closed slab but matters for
                // nested shells and for paths that end inside the medium.
                throughput *= 1.0 / (eta * eta);
            }
            ray.Origin = surface.position + n * (doRefraction ? -0.0015 : 0.0015);
            ray.Direction = normalize(doRefraction ? refraction : reflection);
            if (doRefraction) {
                media = CrossBoundary(media, target, surface, entering);
            }
            ++transparentBounces;
            primary = false;
        } else {
            if (opaqueBounces >= maxOpaque)
                break;
#if defined(MDS_SHARC_UPDATE) || defined(MDS_SHARC_QUERY)
            // Train and query at the same bounce to keep the remaining depth
            // budget identical. Keep primary, glossy and transmission transport
            // exact, and don't merge short segments, alpha or emissive surfaces.
            if (opaqueBounces == 1u) {
                if (maxOpaque >= 3u && arrivedFromDiffuse && transparentBounces == 0u &&
                    materialOpacity >= 1.0 && specularWeight <= 0.1 && all(emission <= 0.0)) {
                    SharcParameters cache = PreviewSharcParameters();
                    SharcHitData target;
                    target.positionWorld = surface.position;
                    target.normalWorld = dot(surface.geometricNormal, ray.Direction) < 0.0
                                             ? surface.geometricNormal : -surface.geometricNormal;
                    float voxelSize;
                    HashGridCalculatePositionLogWithVoxelSize(target.positionWorld,
                                                              cache.hashGridParameters, voxelSize);
                    if (hit.t > voxelSize * 2.0) {
#ifdef MDS_SHARC_UPDATE
                        // Estimate outgoing radiance at this single vertex with
                        // unit throughput. Commit once, after the full suffix,
                        // rather than quantizing each weighted light term.
                        cacheTarget = target;
                        cacheTargetFound = true;
                        throughput = 1.0;
                        radiance = 0.0;
#else
                        float3 cached;
                        if (SharcGetCachedRadiance(cache, target, cached, false) &&
                            all(isfinite(cached))) {
                            radiance += throughput * max(cached, 0.0);
                            break;
                        }
#endif
                    }
                }
#ifdef MDS_SHARC_UPDATE
                if (!cacheTargetFound)
                    break;
#endif
            }
#endif
            // Reference mixture BSDF for NEE and for the continuation sample.
            PtBsdf bsdf = MakeBsdf(albedo, m0.w, m2.x, m2.w, m2.y, false);
            const PtFrame frame = MakeFrame(facing);
            const float3 wo = ToLocal(frame, -ray.Direction);
            // Guide diffuse BSDF sampling toward the sun. The Poisson warp
            // is already used by SampleBsdf/EvaluateBsdf; supplying a tangent
            // here lowers variance for sun-lit diffuse surfaces without
            // changing the estimator's mean.
            if (!primary && gCameraMisc.w < 0.5 && gSunDir.w > 0.0 && sunWidth > 1e-9 &&
                bsdf.glossy < 1.0) {
                const float3 sunLocal = ToLocal(frame, normalize(gSunDir.xyz));
                const float tangentLength = length(sunLocal.xy);
                bsdf.guide = float3(sunLocal.x, sunLocal.y, 0.0) *
                             saturate((tangentLength - 0.15) * 8.0);
            }
            // Sun. With a zero angular radius it is a delta light, so NEE with the
            // full BSDF is exact and needs no MIS; with a finite radius the
            // direction is sampled inside the disc (soft shadows) and the sampled
            // radiance is intensity / solidAngle, so the estimator keeps the same
            // total irradiance.
            if (gSunDir.w > 0.0) {
                float3 L = normalize(gSunDir.xyz);
                if (sunWidth > 1e-9) {
                    // Uniform cone sample around the sun direction.
                    const float cosTheta = 1.0 - Random01(rng) * sunWidth;
                    const float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
                    const float phi = 2.0 * PT_PI * Random01(rng);
                    PtFrame sunFrame = MakeFrame(L);
                    L = normalize(ToWorld(sunFrame, float3(cos(phi) * sinTheta, sin(phi) * sinTheta,
                                                           cosTheta)));
                }
                float nDotL = dot(facing, L);
                if (nDotL > 0.0) {
                    RaySpec shadow;
                    shadow.Origin = surface.position + facing * 0.0015;
                    shadow.Direction = L;
                    shadow.TMin = 0.0;
                    shadow.TMax = 10000.0;
                    const float3 sunVisibility = TraceShadowTransmission(shadow);
                    if (any(sunVisibility > 0.0)) {
                        const BsdfValue sunValue = EvaluateBsdf(bsdf, wo, ToLocal(frame, L));
                        const float mis = sunWidth > 1e-9 ? 1.0 / (1.0 + sunValue.pdf * sunSolidAngle)
                                                          : 1.0;
                        radiance += throughput * sunValue.energy *
                                    ToSpectrum(SrgbLinearToAcescg(gSunColor.rgb), first) *
                                    gSunDir.w * sunVisibility * mis;
                    }
                }
            }
            // Rectangular area lights.
            uint lightCount = min(gLightCount.x, 4u);
            for (uint li = 0; li < lightCount; ++li) {
                // Area-light samples use the per-vertex stratified dimensions.
                float su = Random01(rng);
                float sv = Random01(rng);
                float3 lightPoint =
                    gLightCorner[li].xyz + gLightU[li].xyz * su + gLightV[li].xyz * sv;
                float3 toLight = lightPoint - surface.position;
                float dist2 = dot(toLight, toLight);
                if (dist2 < 1e-8)
                    continue;
                float dist = sqrt(dist2);
                toLight /= dist;
                float lightCos = -dot(toLight, gLightNormal[li].xyz);
                lightCos = gLightNormal[li].w > 0.5 ? abs(lightCos) : max(0.0, lightCos);
                if (lightCos <= 0.0)
                    continue;
                float surfaceCos = dot(facing, toLight);
                if (surfaceCos <= 0.0)
                    continue;
                const float3 lightVisibility =
                    TraceShadowTransmission(ShadowSegment(surface.position, facing, lightPoint));
                if (all(lightVisibility <= 0.0))
                    continue;
                // Full BSDF instead of the diffuse term only. The analytic light has
                // no geometry, so a BSDF-sampled ray can never hit it: NEE needs no
                // MIS and this is what gives glossy surfaces their area-light
                // highlight. EvaluateBsdf already carries cos/PI and the GGX lobe.
                float area = length(cross(gLightU[li].xyz, gLightV[li].xyz));
                float contribution = area * lightCos / dist2;
                const BsdfValue lightValue = EvaluateBsdf(bsdf, wo, ToLocal(frame, toLight));
                radiance += throughput * lightValue.energy *
                            ToSpectrum(SrgbLinearToAcescg(gLightEmission[li].rgb), first) *
                            contribution *
                            lightVisibility;
            }

            // Spot lights.
            const uint spotCount = min(gSpotCount.x, 4u);
            for (uint si = 0; si < spotCount; ++si) {
                const float3 toLight = gSpotPos[si].xyz - surface.position;
                const float dist2 = dot(toLight, toLight);
                if (dist2 < 1e-8)
                    continue;
                const float dist = sqrt(dist2);
                const float3 L = toLight / dist;
                const float cosAngle = dot(-L, normalize(gSpotDir[si].xyz));
                const float outer = gSpotCone[si].y;
                if (cosAngle <= outer)
                    continue;
                const float inner = max(gSpotCone[si].x, outer + 1e-4);
                const float falloff = saturate((cosAngle - outer) / (inner - outer));
                float distanceAtten = 1.0 / max(dist2, 1e-4);
                if (gSpotPos[si].w > 0.0)
                    distanceAtten *= saturate(1.0 - (dist * dist) / (gSpotPos[si].w * gSpotPos[si].w));
                const float nDotL = dot(facing, L);
                if (nDotL <= 0.0)
                    continue;
                float3 spotVisibility = float3(1.0, 1.0, 1.0);
                if (gSpotDir[si].w > 0.5)
                    spotVisibility =
                        TraceShadowTransmission(ShadowSegment(surface.position, facing, gSpotPos[si].xyz));
                if (all(spotVisibility <= 0.0))
                    continue;
                // Delta light as well: evaluate the full BSDF so the spot
                // produces highlights instead of a purely Lambertian response.
                const BsdfValue spotValue = EvaluateBsdf(bsdf, wo, ToLocal(frame, L));
                radiance += throughput * spotValue.energy *
                            ToSpectrum(SrgbLinearToAcescg(gSpotColor[si].rgb), first) *
                            falloff * falloff *
                            distanceAtten * spotVisibility;
            }

            // Emissive-triangle catalogue (area sampling, no MIS). Mirrors the
            // legacy worker's lightPdf = distance^2 / projectedArea.
            const uint lightTriCount = uint(gLightTri.x);
            if (lightTriCount > 0) {
                const float pick = Random01(rng) * gLightTri.y;
                uint lo = 0, hi = lightTriCount - 1;
                [loop]
                while (lo < hi) {
                    const uint mid = (lo + hi) >> 1;
                    if (gLightTris[mid * 4].w < pick)
                        lo = mid + 1;
                    else
                        hi = mid;
                }
                const float4 lp0 = gLightTris[lo * 4 + 0];
                const float4 lp1 = gLightTris[lo * 4 + 1];
                const float4 lp2 = gLightTris[lo * 4 + 2];
                const float4 lemit = gLightTris[lo * 4 + 3];
                float r1 = Random01(rng), r2 = Random01(rng);
                if (r1 + r2 > 1.0) {
                    r1 = 1.0 - r1;
                    r2 = 1.0 - r2;
                }
                const float3 target = lp0.xyz + (lp1.xyz - lp0.xyz) * r1 +
                                      (lp2.xyz - lp0.xyz) * r2;
                const float3 delta = target - surface.position;
                const float dist2 = dot(delta, delta);
                if (dist2 > 1e-8) {
                    const float dist = sqrt(dist2);
                    const float3 L = delta / dist;
                    const float3 n = normalize(cross(lp1.xyz - lp0.xyz, lp2.xyz - lp0.xyz));
                    const float rawCos = dot(-L, n);
                    const float lightCos = lp1.w > 0.5 ? abs(rawCos) : max(0.0, rawCos);
                    const float surfaceCos = dot(facing, L);
                    if (lightCos > 0.0 && surfaceCos > 0.0) {

                        const RaySpec shadow = ShadowSegment(surface.position, facing, target);
                        float3 visibility = float3(1.0, 1.0, 1.0);
                        if (TraceOccluded(shadow))
                            visibility = TraceShadowTransmission(shadow);
                        if (any(visibility > 0.0)) {
                            // Uniform area sampling over the catalogue keeps the
                            // joint density at 1/totalArea, so the projected area
                            // is counted once. The BSDF-sampled hit path adds the
                            // complementary MIS weight (see the emission branch at
                            // the top of the loop), so the two estimators no longer
                            // double count and NEE can be weighted by the balance
                            // heuristic.
                            const float projected = gLightTri.y * lightCos;
                            const BsdfValue lightValue =
                                EvaluateBsdf(bsdf, wo, ToLocal(frame, L));
                            const float lightPdf = projected > 1e-8 ? dist2 / projected : 0.0;
                            const float bsdfPdf = max(lightValue.pdf, 0.0);
                            const float misWeight =
                                lightPdf > 0.0 && lightPdf + bsdfPdf > 0.0
                                    ? lightPdf / (lightPdf + bsdfPdf)
                                    : 1.0;
                            radiance += throughput * lightValue.energy *
                                        ToSpectrum(SrgbLinearToAcescg(lemit.rgb), first) *
                                        projected * (1.0 / dist2) * visibility * misWeight;
                        }
                    }
                }
            }

            // Continue with the same reference mixture BSDF used for NEE above.
            const float bsdfU = Random01(rng);
            const float bsdfV = Random01(rng);
            const float bsdfChoice = Random01(rng);
            const BsdfSample bsdfSample = SampleBsdf(bsdf, wo, bsdfU, bsdfV, bsdfChoice);
            lastBsdfPdf = bsdfSample.pdf;
            if (bsdfSample.wi.z <= 0.0 || all(bsdfSample.weight <= 0.0))
                break;
#if defined(MDS_SHARC_UPDATE) || defined(MDS_SHARC_QUERY)
            arrivedFromDiffuse = bsdfChoice >= bsdf.glossy;
#endif
            throughput *= bsdfSample.weight;
            ray.Origin = surface.position + facing * 0.0015;
            ray.Direction = normalize(ToWorld(frame, bsdfSample.wi));
            ++opaqueBounces;
            primary = false;
        }

        float keep = max(throughput.r, max(throughput.g, throughput.b));
        if (keep < 1.0) {
#ifdef MDS_ENABLE_GLINT
            const float survivalSample =
                gCameraMisc.w > 0.5 ? ReferencePathSample(samples, specDepth, 8u)
                                    : Random01(rng);
#else
            const float survivalSample = Random01(rng);
#endif
            if (survivalSample > keep)
                break;
            throughput /= keep;
        }
        if (max(throughput.r, max(throughput.g, throughput.b)) > 1e6)
            break;
    }
#ifdef MDS_SHARC_UPDATE
    if (cacheTargetFound && all(isfinite(radiance))) {
        SharcState state;
        SharcInit(state);
        // With at most 131072 paths/dispatch and scale 512, the cap
        // also bounds the worst-case unsigned accumulation at a single key.
        SharcUpdateHit(PreviewSharcParameters(), state, cacheTarget, clamp(radiance, 0.0, 16.0), 0.0);
    }
#endif
    const float maxRadiance = asfloat(gEnvInfo.w);
    if (maxRadiance > 0.0)
        radiance = min(radiance, float3(maxRadiance, maxRadiance, maxRadiance));
    return radiance;
}

// The legacy transport tone-maps in ACEScg (AP1) before converting back to
// linear sRGB, which keeps saturated colours saturated. Match that order so
// saturated materials A/B against the legacy worker.
float3 ACESFilmic(float3 x) {
    x = max(x, 0.0);
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

#ifdef MDS_ENABLE_GLINT
float3 GlintProbeRay(float3 offset, out float3 origin) {
    origin = gCamEyeTan.xyz;
    const float3 forward = normalize(gCamForwardHeight.xyz);
    const float ortho = max(0.0, gCameraMisc.x);
    if (ortho > 0.0) {
        origin += offset * ortho;
        return forward;
    }
    return normalize(forward + offset * gCamEyeTan.w);
}

float3 ProbeGlint(float3 offset, ReferencePath samples, uint first) {
    float3 origin;
    float3 dir = GlintProbeRay(offset, origin);
    RayPTMedia media = SensorMedia(origin, dir, first);
    [loop] for (uint depth = 0u; depth < 16u; ++depth) {
        RaySpec probe;
        probe.Origin = origin;
        probe.Direction = dir;
        probe.TMin = 0.001;
        probe.TMax = 10000.0;
        const Hit hit = TraceClosest(probe);
        if (!hit.hit)
            return depth > 0u ? dir : float3(0, 0, 0);
        const Surface surface = MakeSurface(probe, hit);
        const bool entering = dot(surface.geometricNormal, dir) < 0.0;
        const RayPTMedium target =
            AcrossBoundary(media, surface, entering, dir, hit.primitive, first);
        const float eta = InterfaceEta(media, target, surface, first);
        const float4 m0 = gMaterials[surface.material * kMaterialStride + 0];
        const float4 m2 = gMaterials[surface.material * kMaterialStride + 2];
        const PtBsdf b = MakeBsdf(float3(1, 1, 1), m0.w, m2.x, m2.w, eta, m2.z > 0.5);
        if (!(b.alpha == 0.0 && (b.glass || b.glossy == 1.0)))
            return float3(0, 0, 0);
        const float3 n = SpecularNormal(surface, dir, entering, eta, b.glass);
        const float f = b.glass ? FresnelDielectricExact(1.0, eta, dir, n) : 1.0;
        if (ReferencePathSample(samples, depth, 7u) >= f) {
            dir = refract(dir, n, 1.0 / max(eta, 1e-6));
            if (dot(dir, dir) < 1e-8)
                return float3(0, 0, 0);
            media = CrossBoundary(media, target, surface, entering);
        } else {
            dir = reflect(dir, n);
        }
        dir = normalize(dir);
        origin = surface.position +
                 surface.geometricNormal *
                     (dot(surface.geometricNormal, dir) < 0.0 ? -0.0015 : 0.0015);
    }
    return dir;
}

struct GlintSlice {
    float low, width;
};

GlintSlice LocateGlint(float3 base, float3 axis, ReferencePath samples, uint first) {
    GlintSlice slice;
    slice.low = 0.0;
    slice.width = 0.0;
    const float sunHalfSine = sin(0.5 * clamp(gCameraMisc.y, 0.0, PT_PI));
    const float sunWidth = 2.0 * sunHalfSine * sunHalfSine;
    const float radius = sqrt(sunWidth * (2.0 - sunWidth));
    const float3 sunDirection = normalize(gSunDir.xyz);
    float t = 0.5, previous = 0.0;
    float3 last = float3(0, 0, 0);
    [loop] for (uint iteration = 0u; iteration < 4u; ++iteration) {
        const float3 outDir = ProbeGlint(base + axis * t, samples, first);
        if (!(dot(outDir, sunDirection) > 0.98))
            break;
        float next = 0.53125;
        if (iteration > 0u) {
            const float3 slope = (outDir - last) / (t - previous);
            const float speed2 = dot(slope, slope);
            if (!(speed2 > 16.0 * radius * radius))
                break;
            const float3 residual = sunDirection - outDir;
            next = t + dot(residual, slope) / speed2;
            const float halfWidth = max(0.0001, 1.5 * radius / sqrt(speed2));
            if (!(next > -halfWidth && next < 1.0 + halfWidth))
                break;
            const float3 miss = residual - slope * (next - t);
            if (dot(miss, miss) < 4.0 * radius * radius) {
                slice.low = max(0.0, next - halfWidth);
                slice.width = min(1.0, next + halfWidth) - slice.low;
            }
            next = saturate(next);
            if (abs(next - t) < 0.0001)
                break;
        }
        previous = t;
        last = outDir;
        t = next;
    }
    return slice;
}

struct TraceSampleResult {
    float3 rgb;
    float3 solar;
};

TraceSampleResult TraceSample(RaySpec ray, uint rng, uint first, ReferencePath samples) {
    float3 spectral = 0.0;
    float3 solarSpectral = 0.0;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    spectral = TracePath(ray, rng, first, 0u, samples, solarSpectral);
#else
    for (uint lane = 0; lane < 3; ++lane) {
        uint laneRng = rng;
        float3 laneSolar;
        spectral += TracePath(ray, laneRng, first, lane, samples, laneSolar);
        solarSpectral += laneSolar;
    }
#endif
    TraceSampleResult result;
    result.rgb = ToFilm(spectral, first);
    result.solar = ToFilm(solarSpectral, first);
    return result;
}
#endif

#ifdef MDS_PHOTON_PASS
// ---------------------------------------------------------------------------
// Caustic photon pass
//
// The legacy worker traced light particles from the emitters, attenuated them
// through glass with Beer-Lambert absorption in the ACEScg working space and
// splatted the survivors into the film; the camera pass then added that splat.
// This kernel reproduces that path so coloured glass produces coloured
// caustics instead of a translucent, colourless shell.
// ---------------------------------------------------------------------------
struct PhotonSurface {
    bool hit;
    uint primitive;
    float t;
    uint material;
    float3 position;
    float3 normal;
    float2 uv;
};

PhotonSurface PhotonClosest(RaySpec ray) {
    const Hit hit = TraceClosest(ray);
    PhotonSurface result = (PhotonSurface)0;
    result.hit = hit.hit;
    if (!hit.hit)
        return result;
    const Surface surface = MakeSurface(ray, hit);
    result.t = hit.t;
    result.primitive = hit.primitive;
    result.material = surface.material;
    result.position = surface.position;
    result.normal = surface.normal;
    result.uv = surface.uv;
    return result;
}

// Splat radiance at the screen position of a photon hit. Shared by the photon
// kernel and the camera kernel's accumulation path.
void DepositPhoton(float3 position, float3 value) {
    const float3 eye = gCamEyeTan.xyz;
    const float3 forward = gCamForwardHeight.xyz;
    const float3 right = gCamRightAspect.xyz;
    const float3 up = gCamUpWidth.xyz;
    const float tanHalf = gCamEyeTan.w;
    const float aspect = gCamRightAspect.w;
    const float2 size = float2(gCamUpWidth.w, gCamForwardHeight.w);
    const float3 view = position - eye;
    const float depth = dot(view, forward);
    if (depth <= 1e-4)
        return;
    const float ndcX = dot(view, right) / (depth * tanHalf * aspect);
    const float ndcY = dot(view, up) / (depth * tanHalf);
    const int2 pixel = int2((ndcX * 0.5 + 0.5) * size.x, (0.5 - ndcY * 0.5) * size.y);
    if (pixel.x < 0 || pixel.y < 0 || pixel.x >= int(size.x) || pixel.y >= int(size.y))
        return;
    const uint index = uint(pixel.y) * uint(size.x) + uint(pixel.x);
    // Atomic float accumulation through a compare-exchange loop, as in the
    // legacy film buffer (Vulkan has no guaranteed float atomic add).
    for (uint c = 0; c < 3u; ++c) {
        const uint slot = index * 4u + c;
        uint previous = gPhotonOut[slot];
        [allow_uav_condition] for (;;) {
            uint found;
            InterlockedCompareExchange(gPhotonOut[slot], previous,
                                       asuint(asfloat(previous) + value[c]), found);
            if (found == previous)
                break;
            previous = found;
        }
    }
}

[numthreads(8, 8, 1)]
void RayPhotonCS(uint3 tid : SV_DispatchThreadID) {
    const uint2 pixel = tid.xy;
    if (pixel.x >= uint(gCamUpWidth.w) || pixel.y >= uint(gCamForwardHeight.w))
        return;
    const uint index = pixel.y * uint(gCamUpWidth.w) + pixel.x;
    if (gPhotonInfo.y != 0u) {
        gPhotonOut[index * 4u + 0u] = 0;
        gPhotonOut[index * 4u + 1u] = 0;
        gPhotonOut[index * 4u + 2u] = 0;
        gPhotonOut[index * 4u + 3u] = 0;
        return;
    }
    const uint lightCount = uint(gLightTri.x);
    if (lightCount == 0u || gPhotonInfo.x == 0u)
        return;
    for (uint p = 0; p < gPhotonInfo.x; ++p) {
        uint rng = (gPhotonInfo.z + index * 9781u + p * 6271u) | 1u;
        // Pick an emitter by area, then sample a point on it.
        const float pick = Random01(rng) * max(gLightTri.y, 1e-6);
        uint light = 0;
        float prefix = 0.0;
        for (uint i = 0; i < lightCount; ++i) {
            const float4 p0 = gLightTris[i * 4 + 0];
            if (pick <= p0.w) {
                light = i;
                prefix = i > 0 ? gLightTris[(i - 1) * 4 + 0].w : 0.0;
                break;
            }
            light = i;
            prefix = p0.w;
        }
        const float4 lp0 = gLightTris[light * 4 + 0];
        const float4 lp1 = gLightTris[light * 4 + 1];
        const float4 lp2 = gLightTris[light * 4 + 2];
        const float4 lem = gLightTris[light * 4 + 3];
        const float3 edge1 = lp1.xyz - lp0.xyz;
        const float3 edge2 = lp2.xyz - lp0.xyz;
        const float area = 0.5 * length(cross(edge1, edge2));
        if (area <= 1e-8)
            continue;
        const float su = Random01(rng);
        const float sv = Random01(rng);
        const float3 lightPoint = lp0.xyz + edge1 * su + edge2 * sv;
        float3 n = normalize(cross(edge1, edge2));
        if (dot(n, lightPoint - gCamEyeTan.xyz) > 0.0)
            n = -n;
        // Aim at the glass cluster when one was detected (the legacy worker
        // launches its particles towards the optical chain), otherwise use a
        // cosine-weighted launch over the emitting hemisphere.
        float3 dir;
        if (gPhotonFocus.w > 0.0) {
            const float3 target =
                gPhotonFocus.xyz + RandomUnitVector(rng) * gPhotonFocus.w * 0.35;
            dir = normalize(target - lightPoint);
        } else {
            const float r = sqrt(Random01(rng));
            const float phi = 2.0 * PT_PI * Random01(rng);
            const float3 tangent =
                normalize(cross(n, abs(n.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
            const float3 bitangent = cross(n, tangent);
            const float z = sqrt(max(0.0, 1.0 - r * r));
            dir = normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + n * z);
        }
        // Photon power: emitted radiance over the emitting hemisphere, divided by
        // the number of photons traced for this batch.
        const float3 flux = lem.rgb * area * PT_PI * gPhotonScale.x;
        RaySpec ray;
        ray.Origin = lightPoint + n * 0.0015;
        ray.Direction = dir;
        ray.TMin = 0.001;
        ray.TMax = 10000.0;
        float3 weight = flux;
        for (uint step = 0; step < 8; ++step) {
            const PhotonSurface surface = PhotonClosest(ray);
            if (!surface.hit)
                break;
            const float4 m2 = gMaterials[surface.material * kMaterialStride + 2];
            const float4 m3 = gMaterials[surface.material * kMaterialStride + 3];
            const float3 albedo = MaterialAlbedo(surface.material, surface.uv, surface.primitive);
            if (m2.z > 0.5) {
                // Glass: refract or reflect with the Fresnel split, then absorb
                // over the segment inside the medium.
                const float3 workingAlbedo = SrgbLinearToAcescg(saturate(albedo));
                const float3 density =
                    (1.0 - workingAlbedo) * max(SrgbLinearToAcescg(max(m3.rgb, 0.0)), 0.0);
                weight *= exp(-density * max(surface.t, 0.0));
                float3 nIn = surface.normal;
                if (dot(nIn, ray.Direction) > 0.0)
                    nIn = -nIn;
                const float3 refraction = refract(ray.Direction, nIn, 1.0 / max(m2.y, 1.0));
                const float3 reflection = reflect(ray.Direction, nIn);
                const bool tir = dot(refraction, refraction) < 1e-8;
                const float fresnel = FresnelDielectricExact(1.0, m2.y, ray.Direction, nIn);
                const float refractProbability = tir ? 0.0 : clamp(1.0 - fresnel, 0.15, 0.85);
                const bool doRefraction = !tir && Random01(rng) < refractProbability;
                const float pickProb =
                    doRefraction ? refractProbability : max(1.0 - refractProbability, 1e-3);
                weight *= (doRefraction ? (1.0 - fresnel) : fresnel) / pickProb;
                ray.Origin = surface.position + nIn * (doRefraction ? -0.0015 : 0.0015);
                ray.Direction = normalize(doRefraction ? refraction : reflection);
                continue;
            }
            // Diffuse receiver: deposit the kernel estimate and stop.
            const float viewFresnel =
                FresnelSchlick(1.0, m2.y, ray.Direction, surface.normal);
            const float specularMass = saturate(m2.x + (1.0 - m2.x) * viewFresnel);
            const float3 diffuseAlbedo = albedo * (1.0 - specularMass);
            const float depth = max(dot(surface.position - gCamEyeTan.xyz, gCamForwardHeight.xyz), 1e-3);
            const float radius =
                depth * gCamEyeTan.w * 2.0 / max(gCamForwardHeight.w, 1.0) *
                max(gPhotonScale.z, 0.05);
            const float area = PT_PI * radius * radius;
            DepositPhoton(surface.position,
                          weight * diffuseAlbedo / (PT_PI * area) * gPhotonScale.y);
            break;
        }
    }
}

#endif // MDS_PHOTON_PASS

RaySpec PixelCentreRay(uint2 pixel, uint2 extent, float3 forward, float3 right, float3 up,
                       float aspect, float tanHalf, float orthoHalfHeight) {
    const float2 uv = (float2(pixel) + 0.5) / float2(extent);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float3 offset = right * (ndc.x * aspect) + up * ndc.y;
    RaySpec ray;
    ray.Origin = gCamEyeTan.xyz;
    if (orthoHalfHeight > 0.0) {
        ray.Origin += offset * orthoHalfHeight;
        ray.Direction = forward;
    } else {
        ray.Direction = normalize(forward + offset * tanHalf);
    }
    ray.TMin = 0.001;
    ray.TMax = 10000.0;
    return ray;
}

[numthreads(8, 8, 1)]
void RayTracedPathTraceCS(uint3 tid : SV_DispatchThreadID) {
    uint width = uint(gCamUpWidth.w);
    uint height = uint(gCamForwardHeight.w);
#ifdef MDS_SHARC_UPDATE
    const uint tileSide = gSharcInfo.y;
    const uint2 basePixel = tid.xy * tileSide;
    if (any(basePixel >= uint2(width, height)))
        return;
    uint updateRng = (tid.x * 1973u + tid.y * 9277u + (gSharcInfo.x + 101u) * 26699u) | 1u;
    const uint2 tileExtent = min(tileSide, uint2(width, height) - basePixel);
    const float2 offsetInTile = float2(Random01(updateRng), Random01(updateRng));
    tid.xy = basePixel + min(uint2(offsetInTile * tileExtent), tileExtent - 1u);
#endif
    if (tid.x >= width || tid.y >= height)
        return;

    float3 forward = normalize(gCamForwardHeight.xyz);
    float3 right = normalize(gCamRightAspect.xyz);
    float3 up = normalize(gCamUpWidth.xyz);
    float tanHalf = gCamEyeTan.w;
    float aspect = gCamRightAspect.w;
    // Mirrors the CPU reference's orthographic branch: the ray origin slides on
    // the image plane by halfHeight and the direction stays `forward`.
    float orthoHalfHeight = max(0.0, gCameraMisc.x);
#ifdef MDS_SHARC_UPDATE
    const uint samples = 1u;
#else
    uint samples = max(1u, gCounts.x);
#endif
    float3 sum = 0.0;
    // Match the CPU's FirstBand inputs: the pixel key uses the base seed, while
    // the progressive sample index includes the accumulated film count.
    const uint baseSeed = gCounts.w - gBvhInfo.w;
    const uint pixelSeed =
        (tid.x * 1973u + tid.y * 9277u + baseSeed * 26699u) | 1u;

    for (uint s = 0; s < samples; ++s) {
#ifdef MDS_SHARC_UPDATE
        uint rng = updateRng;
#else
        uint rng = (tid.x * 1973u + tid.y * 9277u + (s + gCounts.w) * 26699u) | 1u;
#endif
        // White-noise jitter. Owen-Sobol stratification of this dimension was
        // measured (see docs 7.12) and reverted: stratifying only the pixel while
        // the path dimensions stay white noise couples the two and biases
        // highlight-dominated probes by 5-9%.
        float2 jitter = float2(Random01(rng), Random01(rng)) - 0.5;
#ifdef MDS_ENABLE_GLINT
        // Match the reference camera sequence for the glint pilot. The two
        // Wang draws above are still consumed so the path RNG stream is
        // unchanged; only the pixel coverage changes.
        if (gCameraMisc.w > 0.5) {
            const ReferenceSample2D glintJitter =
                ReferenceCameraJitter(tid.x, tid.y, gBvhInfo.w + s, baseSeed);
            jitter = float2(glintJitter.x, glintJitter.y) - 0.5;
        }
#endif
        float2 uv = (float2(tid.xy) + 0.5 + jitter) / float2(width, height);
        float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        const float3 offset = right * (ndc.x * aspect) + up * ndc.y;
        RaySpec ray;
        ray.Origin = gCamEyeTan.xyz;
        if (orthoHalfHeight > 0.0) {
            ray.Origin += offset * orthoHalfHeight;
            ray.Direction = forward;
        } else {
            ray.Direction = normalize(forward + offset * tanHalf);
        }
        ray.TMin = 0.001;
        ray.TMax = 10000.0;
#ifdef MDS_ENABLE_GLINT
        const uint sampleIndex = gBvhInfo.w + s;
        const float2 jitter01 = jitter + 0.5;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
        const uint first = 0u;
#else
        const uint first = FirstBand(pixelSeed, sampleIndex);
#endif
        const float sunHalfSine = sin(0.5 * clamp(gCameraMisc.y, 0.0, PT_PI));
        const float sunWidth = 2.0 * sunHalfSine * sunHalfSine;
        ReferencePath glintSamples;
        glintSamples.key = ReferenceMix32(pixelSeed);
        glintSamples.index = sampleIndex;
        GlintSlice slice;
        slice.low = 0.0;
        slice.width = 0.0;
        const uint schedule =
            ReferenceMix32(glintSamples.key ^ (sampleIndex * 0x9e3779b9u) ^ 0xd5b970afu);
        const bool horizontal = (schedule & 4u) == 0u;
        const float freeCoord = horizontal ? jitter01.x : jitter01.y;
        const float3 axis =
            horizontal ? right * (2.0 * aspect / float(width)) : up * (-2.0 / float(height));
        float3 baseOffset = float3(0, 0, 0);
        if ((schedule & 3u) == 0u && gCameraMisc.w > 0.5 && sunWidth > 1e-9 &&
            gSunDir.w > 0.0) {
            const ReferenceSample2D gj =
                ReferenceCameraJitter(tid.x, tid.y, sampleIndex, baseSeed);
            const float nx0 =
                (float(tid.x) + (horizontal ? 0.0 : gj.x)) / float(width) * 2.0 - 1.0;
            const float ny0 =
                1.0 - (float(tid.y) + (horizontal ? gj.y : 0.0)) / float(height) * 2.0;
            baseOffset = right * (nx0 * aspect) + up * ny0;
            slice = LocateGlint(baseOffset, axis, glintSamples, first);
        }
        const TraceSampleResult baseSample = TraceSample(ray, rng, first, glintSamples);
        if (slice.width > 0.0) {
            const float mis0 = freeCoord >= slice.low && freeCoord < slice.low + slice.width
                                   ? slice.width / (1.0 + slice.width)
                                   : 1.0;
            float3 pathRgb = baseSample.rgb - baseSample.solar * (1.0 - mis0);
            const uint extraSeed =
                ReferenceMix32(glintSamples.key ^ 0x673a5471u ^ sampleIndex);
            const float coord = slice.low + slice.width * float(extraSeed >> 8u) *
                                                  (1.0 / 16777216.0);
            const float3 sensorOffset = baseOffset + axis * coord;
            RaySpec conditionalRay;
            conditionalRay.Origin = gCamEyeTan.xyz;
            if (orthoHalfHeight > 0.0) {
                conditionalRay.Origin += sensorOffset * orthoHalfHeight;
                conditionalRay.Direction = forward;
            } else {
                conditionalRay.Direction = normalize(forward + sensorOffset * tanHalf);
            }
            conditionalRay.TMin = 0.001;
            conditionalRay.TMax = 10000.0;
            const TraceSampleResult conditional =
                TraceSample(conditionalRay, rng, first, glintSamples);
            const float mis1 = slice.width / (1.0 + slice.width);
            pathRgb += conditional.solar * mis1;
            sum += AcescgToSrgbLinear(pathRgb);
        } else {
            sum += AcescgToSrgbLinear(baseSample.rgb);
        }
#else
        ReferencePath dummySamples = (ReferencePath)0;
        float3 unusedSolar;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
        const uint first = 0u;
        const float3 spectral = TracePath(ray, rng, first, 0u, dummySamples, unusedSolar);
#else
        const uint first = FirstBand(pixelSeed, gBvhInfo.w + s);
        float3 spectral = 0.0;
        for (uint lane = 0; lane < 3; ++lane) {
            uint laneRng = rng;
            float3 laneSolar;
            spectral += TracePath(ray, laneRng, first, lane, dummySamples, laneSolar);
        }
#endif
        sum += AcescgToSrgbLinear(ToFilm(spectral, first));
#endif
    }

#ifndef MDS_SHARC_UPDATE
    float3 linearRadiance = sum / float(samples);
    // Progressive preview: blend with the previous frame when w > 0. The seed
    // is bumped by the caller every advance, so samples stay independent.
    if (gBvhInfo.w > 0u) {
        const float previous = float(gBvhInfo.w);
        const float total = previous + float(samples);
        const float3 accumulated = gOutLinear[tid.xy].rgb;
        linearRadiance = (accumulated * previous + linearRadiance * float(samples)) / total;
    }
#ifndef MDS_PHOTON_PASS
    // Caustic photons are an independent estimate of the same radiance, so they
    // are added after the history blend and never accumulate across advances
    // (the legacy worker re-traced its particles every advance as well).
    if (gPhotonInfo.x > 0u) {
        const uint photonIndex = tid.y * width + tid.x;
        linearRadiance += float3(asfloat(gPhotonIn[photonIndex * 4u + 0u]),
                                 asfloat(gPhotonIn[photonIndex * 4u + 1u]),
                                 asfloat(gPhotonIn[photonIndex * 4u + 2u]));
    }
#endif
    // Transparent background: primary rays that escape see through the frame.
    float alpha = 1.0;
    if (gAtlasInfo.w != 0u) {
        const RaySpec probe = PixelCentreRay(tid.xy, uint2(width, height), forward, right, up,
                                             aspect, tanHalf, orthoHalfHeight);
        if (!TraceClosest(probe).hit)
            alpha = 0.0;
    }
    gOutLinear[tid.xy] = float4(linearRadiance, alpha);
    // Match the legacy film transform exactly: the ACES fit is applied to linear
    // sRGB (the worker converts its ACEScg film back first), then the piecewise
    // sRGB encode. Applying the fit in ACEScg with pow(1/2.2) shifted every
    // scene's brightness.
    float3 displayColor = max(0.0, linearRadiance * gSunColor.w);
    displayColor = saturate((displayColor * (2.51 * displayColor + 0.03)) /
                            (displayColor * (2.43 * displayColor + 0.59) + 0.14));
    displayColor = lerp(12.92 * displayColor,
                        1.055 * pow(displayColor, 1.0 / 2.4) - 0.055,
                        step(0.0031308, displayColor));
    gOut[tid.xy] = float4(saturate(displayColor), alpha);
#endif
}

[numthreads(8, 8, 1)]
void RayPTGuideCS(uint3 tid : SV_DispatchThreadID) {
    const uint2 extent = uint2(gCamUpWidth.w, gCamForwardHeight.w);
    if (any(tid.xy >= extent))
        return;

    const RaySpec ray = PixelCentreRay(tid.xy, extent, normalize(gCamForwardHeight.xyz),
                                      normalize(gCamRightAspect.xyz), normalize(gCamUpWidth.xyz),
                                      gCamRightAspect.w, gCamEyeTan.w, max(0.0, gCameraMisc.x));
    // Both alphas encode a reusable surface (>0), miss (0), or unstable hit (-1).
    if (!all(isfinite(ray.Origin)) || !all(isfinite(ray.Direction)) ||
        !(dot(ray.Direction, ray.Direction) > 0.0)) {
        gGuidePosition[tid.xy] = gGuideNormal[tid.xy] = float4(0.0, 0.0, 0.0, -1.0);
        return;
    }
    const Hit hit = TraceClosest(ray);
    float4 position = 0.0;
    float4 normal = 0.0;
    if (hit.hit) {
        position.w = normal.w = -1.0;
        const Surface surface = MakeSurface(ray, hit);
        const uint material = surface.material * kMaterialStride;
        const float smoothness = gMaterials[material + 0].w;
        const float3 materialTransport = gMaterials[material + 2].xyz;
        const float opacity = gMaterials[material + 4].x;
        // Bypass stochastic coverage, glass and view-dependent specular transport.
        const float diffuseFraction = (1.0 - saturate(materialTransport.x)) *
                                      (1.0 - saturate(smoothness));
        const bool stable = all(isfinite(float4(smoothness, materialTransport))) &&
                            opacity == 1.0 && materialTransport.z <= 0.5 &&
                            diffuseFraction >= 0.25;
        // Keep half-float overflow or degenerate geometry out of the history.
        const float normalLen2 = dot(surface.normal, surface.normal);
        if (stable && all(abs(surface.position) <= 65504.0) &&
            normalLen2 >= 0.5 && normalLen2 <= 1.5) {
            // Use the film's tinted, wrapped albedo for material-edge detection.
            const float3 albedo = MaterialAlbedo(surface.material, surface.uv, hit.primitive);
            if (all(isfinite(albedo))) {
                const uint3 color = uint3(round(sqrt(saturate(albedo)) * 31.0));
                const uint signature = color.r | (color.g << 5u) | (color.b << 10u) |
                                       ((surface.material & 127u) << 15u);
                // Positive integers through 2048 are exact in the two FP16 lanes.
                position = float4(surface.position, float(1u + (signature & 2047u)));
                normal = float4(surface.normal, float(1u + (signature >> 11u)));
            }
        }
    }
    gGuidePosition[tid.xy] = position;
    gGuideNormal[tid.xy] = normal;
}
