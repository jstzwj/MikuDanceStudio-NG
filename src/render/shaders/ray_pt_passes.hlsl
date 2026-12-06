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
//   0 RaytracingAccelerationStructure TLAS
//   1 RWTexture2D<float4>              output RGBA8
//   2 cbuffer RayPTParams              camera / sky / options / area lights
//   3 StructuredBuffer<float4>         vertex positions (xyz)
//   4 StructuredBuffer<float4>         vertex normals (xyz)
//   5 StructuredBuffer<float4>         vertex uvs (xy)
//   6 StructuredBuffer<uint>           triangle indices
//   7 StructuredBuffer<uint>           per-triangle material index
//   8 StructuredBuffer<float4>         material table, 4 float4 per material
//
// Material layout (4 x float4):
//   m0: albedo.rgb, smoothness
//   m1: emission.rgb, emissionScale
//   m2: metallic, ior, transmission, roughness
//   m3: extinction.rgb, checker (0/1)
[[vk::binding(0, 0)]] RaytracingAccelerationStructure gTlas : register(t0);
[[vk::binding(1, 0)]] RWTexture2D<float4> gOut : register(u0);

[[vk::binding(2, 0)]] cbuffer RayPTParams : register(b2) {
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
};

[[vk::binding(3, 0)]] StructuredBuffer<float4> gPositions : register(t3);
[[vk::binding(4, 0)]] StructuredBuffer<float4> gNormals : register(t4);
[[vk::binding(5, 0)]] StructuredBuffer<float4> gUvs : register(t5);
[[vk::binding(6, 0)]] StructuredBuffer<uint> gIndices : register(t6);
[[vk::binding(7, 0)]] StructuredBuffer<uint> gTriMaterial : register(t7);
[[vk::binding(8, 0)]] StructuredBuffer<float4> gMaterials : register(t8);

static const float PT_PI = 3.14159265359;

uint WangHash(inout uint seed) {
    seed = (seed ^ 61u) ^ (seed >> 16);
    seed *= 9u;
    seed ^= seed >> 4;
    seed *= 0x27d4eb2du;
    seed ^= seed >> 15;
    return seed;
}

float Random01(inout uint seed) {
    return float(WangHash(seed)) / float(0xFFFFFFFFu);
}

float3 RandomUnitVector(inout uint seed) {
    float z = Random01(seed) * 2.0 - 1.0;
    float a = Random01(seed) * 2.0 * PT_PI;
    float r = sqrt(max(0.0, 1.0 - z * z));
    return float3(r * cos(a), r * sin(a), z);
}

float FresnelSchlick(float n1, float n2, float3 incident, float3 normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    float cosX = -dot(normal, incident);
    float x = 1.0 - saturate(cosX);
    float xx = x * x;
    return r0 + (1.0 - r0) * xx * xx * x;
}

float FresnelDielectric(float n1, float n2, float3 incident, float3 normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    float cosX = -dot(normal, incident);
    if (n1 > n2) {
        float n = n1 / n2;
        float sinT2 = n * n * (1.0 - cosX * cosX);
        if (sinT2 >= 1.0)
            return 1.0;
        cosX = sqrt(1.0 - sinT2);
    }
    float x = 1.0 - saturate(cosX);
    float xx = x * x;
    return r0 + (1.0 - r0) * xx * xx * x;
}

float3 SkyRadiance(float3 direction) {
    float3 d = normalize(direction);
    float up = d.y;
    float3 color = up >= 0.0
                       ? lerp(gSkyHorizon.rgb, gSkyZenith.rgb, pow(saturate(up), 0.55))
                       : lerp(gSkyHorizon.rgb, gSkyGround.rgb, pow(saturate(-up), 0.45));
    return color * gSkyZenith.w;
}

struct Hit {
    bool hit;
    float t;
    uint primitive;
    float2 bary;
};

Hit TraceClosest(RayDesc ray) {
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

bool TraceOccluded(RayDesc ray) {
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(gTlas,
                         RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF,
                         ray);
    query.Proceed();
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

struct Surface {
    float3 position;
    float3 normal; // interpolated, unflipped
    uint material;
    float t;
    float2 uv;
};

Surface MakeSurface(RayDesc ray, Hit hit) {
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
    surface.material = gTriMaterial[hit.primitive];
    surface.t = hit.t;
    surface.uv = uv0 * w + uv1 * hit.bary.x + uv2 * hit.bary.y;
    return surface;
}

float3 MaterialAlbedo(uint material, float2 uv) {
    float4 m0 = gMaterials[material * 4 + 0];
    float3 albedo = m0.rgb;
    float4 m3 = gMaterials[material * 4 + 3];
    if (m3.w > 0.5) {
        int cx = (int)floor(uv.x);
        int cy = (int)floor(uv.y);
        if (((cx + cy) & 1) != 0)
            albedo *= 0.35;
    }
    return albedo;
}

float3 TracePath(RayDesc primaryRay, inout uint rng) {
    float3 radiance = 0.0;
    float3 throughput = 1.0;
    RayDesc ray = primaryRay;
    uint opaqueBounces = 0;
    uint transparentBounces = 0;
    bool primary = true;
    const uint maxOpaque = gCounts.y;
    const uint maxTransparent = gCounts.z;

    [loop]
    for (uint step = 0; step < 64; ++step) {
        Hit hit = TraceClosest(ray);
        if (!hit.hit) {
            radiance += throughput * SkyRadiance(ray.Direction);
            break;
        }
        Surface surface = MakeSurface(ray, hit);
        float4 m0 = gMaterials[surface.material * 4 + 0];
        float4 m1 = gMaterials[surface.material * 4 + 1];
        float4 m2 = gMaterials[surface.material * 4 + 2];
        float4 m3 = gMaterials[surface.material * 4 + 3];
        float3 albedo = MaterialAlbedo(surface.material, surface.uv);
        float3 emission = m1.rgb * m1.w;
        if (primary || gLightCount.x == 0)
            radiance += throughput * emission;

        float3 outward = surface.normal;
        bool entering = dot(outward, ray.Direction) < 0.0;
        float3 facing = entering ? outward : -outward;

        if (m2.z > 0.5) {
            if (transparentBounces >= maxTransparent)
                break;
            float3 n = facing;
            if (m2.w > 0.0) {
                float3 perturb = RandomUnitVector(rng) * m2.w;
                n = normalize(n + perturb);
            }
            float3 reflection = reflect(ray.Direction, n);
            float n1 = entering ? 1.0 : m2.y;
            float n2 = entering ? m2.y : 1.0;
            float3 refraction = refract(ray.Direction, n, n1 / n2);
            bool tir = dot(refraction, refraction) < 1e-8;
            if (tir)
                refraction = reflection;
            float fresnel = FresnelDielectric(n1, n2, ray.Direction, n);
            bool doRefraction = !tir && Random01(rng) > fresnel;
            float3 transmittance = 1.0;
            if (!entering) {
                for (int c = 0; c < 3; ++c)
                    transmittance[c] = exp(-(1.0 - saturate(albedo[c])) * hit.t *
                                           max(0.0, m3[c]));
            }
            float k = doRefraction ? (1.0 - fresnel) : fresnel;
            throughput *= transmittance / max(k, 1e-3);
            ray.Origin = surface.position + n * (doRefraction ? -0.0015 : 0.0015);
            ray.Direction = normalize(doRefraction ? refraction : reflection);
            ++transparentBounces;
            primary = false;
        } else {
            if (opaqueBounces >= maxOpaque)
                break;
            // Directional sun.
            if (gSunDir.w > 0.0) {
                float3 L = normalize(gSunDir.xyz);
                float nDotL = dot(facing, L);
                if (nDotL > 0.0) {
                    RayDesc shadow;
                    shadow.Origin = surface.position + facing * 0.0015;
                    shadow.Direction = L;
                    shadow.TMin = 0.0;
                    shadow.TMax = 10000.0;
                    if (!TraceOccluded(shadow))
                        radiance += throughput * albedo * gSunColor.rgb * gSunDir.w * nDotL / PT_PI;
                }
            }
            // Rectangular area lights.
            uint lightCount = min(gLightCount.x, 4u);
            for (uint li = 0; li < lightCount; ++li) {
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
                if (lightCos <= 0.0)
                    continue;
                float surfaceCos = dot(facing, toLight);
                if (surfaceCos <= 0.0)
                    continue;
                RayDesc shadow;
                shadow.Origin = surface.position + facing * 0.0015;
                shadow.Direction = toLight;
                shadow.TMin = 0.0;
                shadow.TMax = dist - 0.001;
                if (TraceOccluded(shadow))
                    continue;
                float area = length(cross(gLightU[li].xyz, gLightV[li].xyz));
                float contribution = area * lightCos * surfaceCos / (dist2 * PT_PI);
                radiance += throughput * albedo * gLightEmission[li].rgb * contribution;
            }

            float fresnel = FresnelSchlick(1.0, m2.y, ray.Direction, facing);
            float specChance = m2.x + (1.0 - m2.x) * fresnel * m0.w;
            bool doSpecular = Random01(rng) < specChance;
            float3 diffuseDir = normalize(facing + RandomUnitVector(rng));
            float3 specularDir = reflect(ray.Direction, facing);
            specularDir = normalize(lerp(diffuseDir, specularDir, m0.w));
            float3 nextDir = doSpecular ? specularDir : diffuseDir;
            float3 specularColor = lerp(float3(0.04, 0.04, 0.04), albedo, m2.x);
            float3 weight = doSpecular ? specularColor : albedo;
            float k = doSpecular ? max(specChance, 1e-3) : max(1.0 - specChance, 1e-3);
            throughput *= weight / k;
            ray.Origin = surface.position + facing * 0.0015;
            ray.Direction = nextDir;
            ++opaqueBounces;
            primary = false;
        }

        float keep = max(throughput.r, max(throughput.g, throughput.b));
        if (keep < 1.0) {
            if (Random01(rng) > keep)
                break;
            throughput /= keep;
        }
        if (max(throughput.r, max(throughput.g, throughput.b)) > 1e6)
            break;
    }
    return radiance;
}

float3 ACESFilmic(float3 x) {
    x = max(x, 0.0);
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

[numthreads(8, 8, 1)]
void RayTracedPathTraceCS(uint3 tid : SV_DispatchThreadID) {
    uint width = uint(gCamUpWidth.w);
    uint height = uint(gCamForwardHeight.w);
    if (tid.x >= width || tid.y >= height)
        return;

    float3 forward = normalize(gCamForwardHeight.xyz);
    float3 right = normalize(gCamRightAspect.xyz);
    float3 up = normalize(gCamUpWidth.xyz);
    float tanHalf = gCamEyeTan.w;
    float aspect = gCamRightAspect.w;
    uint samples = max(1u, gCounts.x);
    float3 sum = 0.0;

    for (uint s = 0; s < samples; ++s) {
        uint rng = (tid.x * 1973u + tid.y * 9277u + (s + gCounts.w) * 26699u) | 1u;
        float2 jitter = float2(Random01(rng), Random01(rng)) - 0.5;
        float2 uv = (float2(tid.xy) + 0.5 + jitter) / float2(width, height);
        float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        float3 dir = normalize(forward + right * (ndc.x * aspect * tanHalf) +
                               up * (ndc.y * tanHalf));
        RayDesc ray;
        ray.Origin = gCamEyeTan.xyz;
        ray.Direction = dir;
        ray.TMin = 0.001;
        ray.TMax = 10000.0;
        sum += TracePath(ray, rng);
    }

    float3 color = sum / float(samples) * gSunColor.w;
    color = ACESFilmic(color);
    color = pow(saturate(color), 1.0 / 2.2);
    gOut[tid.xy] = float4(color, 1.0);
}

