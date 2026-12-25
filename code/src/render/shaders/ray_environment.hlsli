// Same radiance function as the reference path tracer. The display backdrop
// may override its colours without changing lighting.
float3 AnalyticSky(float y, float4 zenith, float3 horizon, float3 ground) {
    float3 radiance = y >= 0.0f ? lerp(horizon, zenith.rgb, pow(saturate(y), 0.55f))
                                : lerp(horizon, ground, pow(saturate(-y), 0.45f));
    return radiance * zenith.w;
}

// Cosine convolution E/pi of the two power gradients above. For l=0,1,2,4
// use (2l+1) * integral_0^1(t^p P_l(t)) * integral_0^1(t P_l(t)).
// A constant environment returns exactly its radiance for every normal.
float3 AnalyticDiffuse(float ny, float4 zenith, float3 horizon, float3 ground) {
    float y2 = ny * ny;
    float p2 = 1.5f * y2 - 0.5f;
    float p4 = (4.375f * y2 - 3.75f) * y2 + 0.375f;
    float top = max(0.0f, 0.32258065f + 0.39215686f * ny + 0.06247160f * p2 + 0.00489642f * p4);
    float bottom = max(0.0f, 0.34482759f - 0.40816327f * ny + 0.05622189f * p2 + 0.00479691f * p4);
    return (horizon + top * (zenith.rgb - horizon) + bottom * (ground - horizon)) * zenith.w;
}

void AnalyticLobes(float4 zenith, float3 horizon, float3 ground, float3 N, float3 R,
                   float rough, float3 F, out float3 diff, out float3 spec) {
    diff = AnalyticDiffuse(N.y, zenith, horizon, ground);
    float3 sharp = AnalyticSky(R.y, zenith, horizon, ground);
    float3 wide = AnalyticDiffuse(R.y, zenith, horizon, ground);
    spec = lerp(sharp, wide, rough * rough) * F * (1.0f - rough * 0.45f);
}

// Right-handed equirectangular map on MMD world directions. +Z is the seam.
// Positive Y rotation moves the lookup toward negative longitude.
float2 RayEnvironmentUv(float3 worldDir, float rotation) {
    float3 d = normalize(worldDir);
    // At the poles longitude is undefined. Use the center meridian
    // instead of feeding atan2(0,0) to the texture address calculation.
    float longitude = atan2(d.x, any(d.xz != 0.0f) ? -d.z : 1.0f) - rotation;
    return float2(frac(longitude * 0.15915494309f + 0.5f),
                  acos(clamp(d.y, -1.0f, 1.0f)) * 0.31830988618f);
}

float3 DecodeEnvironmentTexel(float4 rgbm) {
    return rgbm.rgb * rgbm.a;
}

// Interpolate radiance, not the independently encoded multipliers. Longitude
// wraps across the seam while latitude is clamped at both poles.
float3 ReadEnvironmentRect(Texture2D<float4> env, float2 uv, uint width, uint height, uint row) {
    float2 p = uv * float2(width, height) - 0.5f;
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    int x0 = cell.x < 0 ? int(width) - 1 : cell.x;
    int x1 = x0 + 1 == int(width) ? 0 : x0 + 1;
    int y0 = max(cell.y, 0);
    int y1 = min(cell.y + 1, int(height) - 1);
    y0 += int(row);
    y1 += int(row);
    float3 a = DecodeEnvironmentTexel(env.Load(int3(x0, y0, 0)));
    float3 b = DecodeEnvironmentTexel(env.Load(int3(x1, y0, 0)));
    float3 c = DecodeEnvironmentTexel(env.Load(int3(x0, y1, 0)));
    float3 d = DecodeEnvironmentTexel(env.Load(int3(x1, y1, 0)));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Only sky, visibility and already importance-sampled rays use the original.
float3 SampleEquirectHdr(Texture2D<float4> env, float3 worldDir, float maxRange,
                         float rotation, float exposure, uint sourceHeight) {
    uint width, height;
    env.GetDimensions(width, height);
    uint rows = sourceHeight > 0u ? sourceHeight : height;
    return ReadEnvironmentRect(env, RayEnvironmentUv(worldDir, rotation), width, rows, 0u)
           * maxRange * exposure;
}

// Six GGX levels follow the unmodified source. Their heights are
// 4, 2, 1, 1, 1, 1 units. Each rectangle has its own seam and poles.
float3 ReadEnvironmentLevel(Texture2D<float4> env, float2 uv, uint sourceHeight, uint level) {
    uint width, height;
    env.GetDimensions(width, height);
    uint row = 0u;
    if (sourceHeight > 0u) {
        uint unit = (height - sourceHeight) / 10u;
        height = sourceHeight;
        if (level > 0u) {
            uint offset = level == 1u ? 0u : level == 2u ? 4u : level + 3u;
            row += sourceHeight + offset * unit;
            height = (level == 1u ? 4u : level == 2u ? 2u : 1u) * unit;
            width = 2u * height;
        }
    }
    return ReadEnvironmentRect(env, uv, width, height, row);
}

// With V=N and alpha=1 the GGX prefilter is the normalized cosine integral.
float3 SampleEnvironmentDiffuse(Texture2D<float4> env, float3 worldN, float maxRange,
                                float rot, float expScale, uint sourceHeight) {
    if (sourceHeight > 0u)
        return ReadEnvironmentLevel(env, RayEnvironmentUv(worldN, rot), sourceHeight, 6u)
               * maxRange * expScale;
    float3 upRef = abs(worldN.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tanX = normalize(cross(upRef, worldN));
    float3 tanY = cross(worldN, tanX);
    float3 irr = SampleEquirectHdr(env, worldN, maxRange, rot, 1.0f, 0u) * 0.28f;
    float3 hemiDirs[6] = {
        normalize(worldN * 0.65f + tanX * 0.75f),
        normalize(worldN * 0.65f - tanX * 0.75f),
        normalize(worldN * 0.65f + tanY * 0.75f),
        normalize(worldN * 0.65f - tanY * 0.75f),
        normalize(worldN * 0.75f + (tanX + tanY) * 0.45f),
        normalize(worldN * 0.75f - (tanX + tanY) * 0.45f)
    };
    [unroll]
    for (int k = 0; k < 6; ++k)
        irr += SampleEquirectHdr(env, hemiDirs[k], maxRange, rot, 1.0f, 0u) * 0.12f;
    return irr * expScale;
}

// Standalone textures supplied directly by callers have no filtered
// levels. Keep the original quadrature for those and for upload fallback.
void SampleStandaloneLobes(Texture2D<float4> env, float maxRange, float rot, float expScale,
                           float3 worldN, float3 worldR, float rough, float3 F,
                           out float3 diff, out float3 spec) {
    diff = SampleEnvironmentDiffuse(env, worldN, maxRange, rot, expScale, 0u);

    float3 rUp = abs(worldR.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 rX = normalize(cross(rUp, worldR));
    float3 rY = cross(worldR, rX);
    float cone = rough * rough * 0.65f;
    float3 rad = SampleEquirectHdr(env, worldR, maxRange, rot, 1.0f, 0u) * 0.40f;
    rad += SampleEquirectHdr(env, normalize(worldR + rX * cone), maxRange, rot, 1.0f, 0u) * 0.15f;
    rad += SampleEquirectHdr(env, normalize(worldR - rX * cone), maxRange, rot, 1.0f, 0u) * 0.15f;
    rad += SampleEquirectHdr(env, normalize(worldR + rY * cone), maxRange, rot, 1.0f, 0u) * 0.15f;
    rad += SampleEquirectHdr(env, normalize(worldR - rY * cone), maxRange, rot, 1.0f, 0u) * 0.15f;
    spec = rad * expScale * F * (1.0f - rough * 0.45f);
}

void SampleEnvironmentLobes(Texture2D<float4> env, float maxRange, float rot, float expScale,
                            uint sourceHeight, float3 worldN, float3 worldR, float rough, float3 F,
                            out float3 diff, out float3 spec) {
    if (sourceHeight == 0u) {
        SampleStandaloneLobes(env, maxRange, rot, expScale, worldN, worldR, rough, F, diff, spec);
        return;
    }
    diff = SampleEnvironmentDiffuse(env, worldN, maxRange, rot, expScale, sourceHeight);
    float2 uv = RayEnvironmentUv(worldR, rot);
    // The material decoder floors mirror roughness at 0.045. Interpolate
    // the first interval in microfacet alpha to retain sharp highlights.
    float lod = saturate(rough) * 6.0f;
    if (lod < 1.0f)
        lod = saturate((lod * lod - 0.09f) / 0.91f);
    uint first = uint(lod);
    float3 rad = ReadEnvironmentLevel(env, uv, sourceHeight, first);
    if (frac(lod) > 0.0f)
        rad = lerp(rad, ReadEnvironmentLevel(env, uv, sourceHeight, first + 1u), frac(lod));
    spec = rad * maxRange * expScale * F * (1.0f - rough * 0.45f);
}
