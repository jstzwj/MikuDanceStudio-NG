// Portable HLSL 6.5 inline ray-tracing (VK_KHR_ray_query) shaders for
// MikuDanceStudio-NG user-layer RenderGraph passes.
// Executed on Mesa Lavapipe (software Vulkan 1.4 RT) or RT-capable hardware GPUs.
//
// Binding layout (explicit Vulkan set 0 bindings matching ComputeProgramDesc):
//   binding 0: RaytracingAccelerationStructure (TLAS)
//   binding 1: RWTexture2D<float4> (output RGBA8/RGBA16F image)
//   binding 2: cbuffer RayRTParams (camera, sun, sky, RT options)
//   binding 3: StructuredBuffer<float4> (2 float4s per triangle: [normal.xyz, metallic], [albedo.rgb, roughness])
//   binding 4: StructuredBuffer<uint> (base triangle offset per TLAS instanceCustomIndex)

[[vk::binding(0, 0)]] RaytracingAccelerationStructure gTlas : register(t0);
[[vk::binding(1, 0)]] RWTexture2D<float4> gOutColor : register(u0);

[[vk::binding(2, 0)]] cbuffer RayRTParams : register(b2) {
    float4 gCamEye;         // xyz = world eye, w = tan(fovY * 0.5)
    float4 gCamRight;       // xyz = world right, w = aspect
    float4 gCamUp;          // xyz = world up, w = width
    float4 gCamForward;     // xyz = world forward, w = height
    float4 gSunDirInt;      // xyz = unit vector toward sun, w = sun intensity
    float4 gSunColor;       // rgb = sun color, w = exposure
    float4 gSkyZenith;      // rgb = zenith color, w = ibl intensity
    float4 gSkyHorizon;     // rgb = horizon color, w = ao radius
    float4 gSkyGround;      // rgb = ground color, w = shadow bias
    uint4  gFlags;          // x = enableShadows, y = enableReflections, z = aoSamples, w = frameSeed
};

[[vk::binding(3, 0)]] StructuredBuffer<float4> gTriAttribs : register(t3);
[[vk::binding(4, 0)]] StructuredBuffer<uint>   gInstOffsets : register(t4);

static const float RT_PI = 3.14159265359;

float3 SampleSky(float3 dir) {
    float3 d = normalize(dir);
    float up = d.y;
    float3 sky = (up >= 0.0)
        ? lerp(gSkyHorizon.rgb, gSkyZenith.rgb, pow(saturate(up), 0.55))
        : lerp(gSkyHorizon.rgb, gSkyGround.rgb, pow(saturate(-up), 0.45));
    float3 sunDir = normalize(gSunDirInt.xyz);
    float sunDot = saturate(dot(d, sunDir));
    float sunDisc = smoothstep(0.9965, 0.9992, sunDot) * 4.5 + pow(sunDot, 48.0) * 0.35;
    return sky + gSunColor.rgb * sunDisc;
}

float3 ACESFilmic(float3 x) {
    x = max(x, 0.0);
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return pow(c, 1.0 / 2.2);
}

uint HashUint(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float Rand01(inout uint seed) {
    seed = HashUint(seed);
    return float(seed & 0x00FFFFFFu) / 16777216.0;
}

void BuildOrthonormalBasis(float3 n, out float3 t, out float3 b) {
    float3 up = (abs(n.y) < 0.999) ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

bool TraceAnyHit(float3 origin, float3 dir, float tMin, float tMax) {
    RayDesc r;
    r.Origin = origin;
    r.Direction = dir;
    r.TMin = tMin;
    r.TMax = tMax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, r);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

void FetchHitMaterial(uint instanceCustomIndex, uint primIndex, float3 rayDir,
                      out float3 N, out float3 albedo, out float roughness, out float metallic) {
    uint triBase = gInstOffsets[instanceCustomIndex] + primIndex;
    float4 a0 = gTriAttribs[triBase * 2u + 0u];
    float4 a1 = gTriAttribs[triBase * 2u + 1u];
    N = normalize(a0.xyz);
    if (dot(N, -rayDir) < 0.0)
        N = -N;
    metallic = saturate(a0.w);
    albedo = saturate(a1.rgb);
    roughness = clamp(a1.w, 0.04, 1.0);
}

float3 ShadeSurface(float3 hitPos, float3 N, float3 V, float3 albedo, float roughness,
                    float metallic, float ao, float shadowVis) {
    float3 L = normalize(gSunDirInt.xyz);
    float3 H = normalize(L + V);
    float NdotL = saturate(dot(N, L));
    float NdotV = saturate(dot(N, V)) + 1e-4;
    float NdotH = saturate(dot(N, H));
    float VdotH = saturate(dot(V, H));

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
    float a2 = roughness * roughness;
    float a4 = a2 * a2;
    float denom = NdotH * NdotH * (a4 - 1.0) + 1.0;
    float D = a4 / max(RT_PI * denom * denom, 1e-5);
    float k = (roughness + 1.0) * (roughness + 1.0) * 0.125;
    float Gv = NdotV / (NdotV * (1.0 - k) + k);
    float Gl = NdotL / (NdotL * (1.0 - k) + k);
    float3 spec = (D * Gv * Gl * F) / max(4.0 * NdotV * NdotL, 1e-4);
    float3 kD = (1.0 - F) * (1.0 - metallic);
    float3 direct = (kD * albedo / RT_PI + spec) * gSunColor.rgb * gSunDirInt.w * NdotL * shadowVis;

    // Hemisphere sky/ground IBL modulated by ray-traced ambient occlusion
    float hemi = N.y * 0.5 + 0.5;
    float3 envDiff = lerp(gSkyGround.rgb, gSkyZenith.rgb, hemi) * gSkyZenith.w;
    float3 ambient = kD * albedo * envDiff * ao;
    return direct + ambient;
}

float ComputeRTAO(float3 hitPos, float3 N, uint2 pixel, uint sampleCount) {
    if (sampleCount == 0u)
        return 1.0;
    float3 T, B;
    BuildOrthonormalBasis(N, T, B);
    uint seed = HashUint(pixel.x * 1973u + pixel.y * 9277u + gFlags.w * 26699u + 17u);
    float radius = max(gSkyHorizon.w, 0.25);
    float bias = max(gSkyGround.w, 0.01);
    float unoccluded = 0.0;
    uint count = min(sampleCount, 16u);
    for (uint i = 0u; i < count; ++i) {
        float u1 = (float(i) + Rand01(seed)) / float(count);
        float u2 = Rand01(seed);
        float r = sqrt(u1);
        float phi = 2.0 * RT_PI * u2;
        float3 localDir = float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u1)));
        float3 worldDir = normalize(T * localDir.x + B * localDir.y + N * localDir.z);
        if (!TraceAnyHit(hitPos + N * bias, worldDir, bias, radius))
            unoccluded += 1.0;
    }
    return unoccluded / float(count);
}

[numthreads(8, 8, 1)]
void RayTracedPathCS(uint3 tid : SV_DispatchThreadID) {
    uint width = uint(gCamUp.w);
    uint height = uint(gCamForward.w);
    if (tid.x >= width || tid.y >= height)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(width, height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float tanHalfFov = gCamEye.w;
    float aspect = gCamRight.w;
    float3 rayDir = normalize(gCamForward.xyz +
                              gCamRight.xyz * (ndc.x * aspect * tanHalfFov) +
                              gCamUp.xyz * (ndc.y * tanHalfFov));

    RayDesc primary;
    primary.Origin = gCamEye.xyz;
    primary.Direction = rayDir;
    primary.TMin = 0.001;
    primary.TMax = 10000.0;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE, 0xFF, primary);
    q.Proceed();

    float3 radiance;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        radiance = SampleSky(rayDir);
    } else {
        float hitT = q.CommittedRayT();
        float3 hitPos = primary.Origin + primary.Direction * hitT;
        float3 N, albedo;
        float roughness, metallic;
        FetchHitMaterial(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(), rayDir,
                         N, albedo, roughness, metallic);

        float bias = max(gSkyGround.w, 0.015);
        float3 sunDir = normalize(gSunDirInt.xyz);
        float shadowVis = 1.0;
        if (gFlags.x != 0u && dot(N, sunDir) > 0.0) {
            if (TraceAnyHit(hitPos + N * bias, sunDir, bias, 10000.0))
                shadowVis = 0.0;
        }
        float ao = ComputeRTAO(hitPos, N, tid.xy, gFlags.z);
        radiance = ShadeSurface(hitPos, N, -rayDir, albedo, roughness, metallic, ao, shadowVis);

        // 1-bounce specular reflection ray for smooth/metallic surfaces (e.g. studio floor)
        float smoothness = saturate(1.0 - roughness);
        if (gFlags.y != 0u && smoothness > 0.25) {
            float3 reflDir = reflect(rayDir, N);
            RayDesc reflRay;
            reflRay.Origin = hitPos + N * bias;
            reflRay.Direction = reflDir;
            reflRay.TMin = bias;
            reflRay.TMax = 10000.0;

            RayQuery<RAY_FLAG_FORCE_OPAQUE> rq;
            rq.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE, 0xFF, reflRay);
            rq.Proceed();

            float3 reflColor;
            if (rq.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
                reflColor = SampleSky(reflDir);
            } else {
                float rt = rq.CommittedRayT();
                float3 rPos = reflRay.Origin + reflRay.Direction * rt;
                float3 rN, rAlbedo;
                float rRough, rMetal;
                FetchHitMaterial(rq.CommittedInstanceID(), rq.CommittedPrimitiveIndex(), reflDir,
                                 rN, rAlbedo, rRough, rMetal);
                float rShadow = 1.0;
                if (gFlags.x != 0u && dot(rN, sunDir) > 0.0) {
                    if (TraceAnyHit(rPos + rN * bias, sunDir, bias, 10000.0))
                        rShadow = 0.0;
                }
                reflColor = ShadeSurface(rPos, rN, -reflDir, rAlbedo, rRough, rMetal, 0.85, rShadow);
            }
            float3 F0 = lerp(float3(0.06, 0.06, 0.06), albedo, metallic);
            float fresnel = pow(1.0 - saturate(dot(N, -rayDir)), 5.0);
            float3 specWeight = (F0 + (1.0 - F0) * fresnel) * (smoothness * smoothness);
            radiance += reflColor * specWeight * (0.55 + 0.45 * shadowVis);
        }
    }

    float3 ldr = LinearToSrgb(ACESFilmic(radiance * max(gSunColor.w, 0.05)));
    gOutColor[tid.xy] = float4(ldr, 1.0);
}

[numthreads(8, 8, 1)]
void RayTracedShadowMaskCS(uint3 tid : SV_DispatchThreadID) {
    uint width = uint(gCamUp.w);
    uint height = uint(gCamForward.w);
    if (tid.x >= width || tid.y >= height)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(width, height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float tanHalfFov = gCamEye.w;
    float aspect = gCamRight.w;
    float3 rayDir = normalize(gCamForward.xyz +
                              gCamRight.xyz * (ndc.x * aspect * tanHalfFov) +
                              gCamUp.xyz * (ndc.y * tanHalfFov));

    RayDesc primary;
    primary.Origin = gCamEye.xyz;
    primary.Direction = rayDir;
    primary.TMin = 0.001;
    primary.TMax = 10000.0;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(gTlas, RAY_FLAG_FORCE_OPAQUE, 0xFF, primary);
    q.Proceed();

    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        gOutColor[tid.xy] = float4(1.0, 0.0, 1.0, 1.0);
        return;
    }

    float hitT = q.CommittedRayT();
    float3 hitPos = primary.Origin + primary.Direction * hitT;
    float3 N, albedo;
    float roughness, metallic;
    FetchHitMaterial(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(), rayDir,
                     N, albedo, roughness, metallic);
    float bias = max(gSkyGround.w, 0.015);
    float3 sunDir = normalize(gSunDirInt.xyz);
    float shadowVis = 1.0;
    if (gFlags.x != 0u && dot(N, sunDir) > 0.0) {
        if (TraceAnyHit(hitPos + N * bias, sunDir, bias, 10000.0))
            shadowVis = 0.0;
    }
    float ao = ComputeRTAO(hitPos, N, tid.xy, gFlags.z);
    gOutColor[tid.xy] = float4(shadowVis, 1.0, ao, 1.0);
}
