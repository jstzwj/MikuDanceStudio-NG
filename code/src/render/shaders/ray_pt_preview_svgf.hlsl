// Preview-only SVGF. The linear HDR film (including its alpha) is never modified.
#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(format) [[vk::image_format(format)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(format)
#endif

struct CameraParams {
    float4 eyeTan;
    float4 rightOrtho;
    float4 up;
    float4 forward;
};

BIND(0) cbuffer SvgfParams : register(b0) {
    CameraParams gCurrent;
    CameraParams gPrevious;
    uint2 gSize;
    uint gReuseHistory;
    uint gFilmSamples;
    float gExposure;
    float gHistoryMax;
    float gDepthRel;
    float gNormalDot;
    float gAlphaMin;
};

// Guides originate in RGBA16F, so packing them does not add quantization.
// RGB and alpha are packed separately from the FP32 luminance moments and age.
struct PixelHistory {
    uint posXY;
    uint posZNormalX;
    uint normalYZ;
    uint colorRG;
    uint colorBAlpha;
    uint signature;
    float mean;
    float secondMoment;
    float age;
};

struct Guide {
    float3 position;
    float3 normal;
    uint signature;
};

BIND(4) StructuredBuffer<PixelHistory> gHistory : register(t4);
#if defined(MDS_SVGF_TEMPORAL)
BIND(1) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gFilm : register(u1);
BIND(2) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGuidePosition : register(u2);
BIND(3) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gGuideNormal : register(u3);
BIND(5) RWStructuredBuffer<PixelHistory> gNewHistory : register(u5);
#else
BIND(6) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gAtrous : register(u6);
#if !defined(MDS_SVGF_ATROUS_FIRST)
BIND(7) IMAGE_FORMAT("rgba8") RWTexture2D<float4> gOutput : register(u7);
#endif
#endif

uint Index(int2 p) {
    return uint(p.y) * gSize.x + uint(p.x);
}

bool InBounds(int2 p) {
    return all(p >= 0) && all(p < int2(gSize));
}

uint PackHalf(float2 x) {
    return f32tof16(x.x) | (f32tof16(x.y) << 16u);
}

float2 UnpackHalf(uint x) {
    return float2(f16tof32(x & 0xffffu), f16tof32(x >> 16u));
}

Guide HistoryGuide(PixelHistory h) {
    const float2 zn = UnpackHalf(h.posZNormalX);
    Guide g;
    g.position = float3(UnpackHalf(h.posXY), zn.x);
    g.normal = normalize(float3(zn.y, UnpackHalf(h.normalYZ)));
    g.signature = h.signature;
    return g;
}

float4 HistoryColor(PixelHistory h) {
    return float4(UnpackHalf(h.colorRG), UnpackHalf(h.colorBAlpha));
}

float Luminance(float3 rgb) {
    return dot(rgb, float3(0.2126, 0.7152, 0.0722));
}

float Square(float x) {
    return x * x;
}

float HalfHeight(CameraParams camera, float depth) {
    return camera.rightOrtho.w > 0.0 ? camera.rightOrtho.w : depth * camera.eyeTan.w;
}

float Depth(CameraParams camera, float3 p) {
    return dot(p - camera.eyeTan.xyz, camera.forward.xyz);
}

float Footprint(CameraParams camera, float depth, Guide g) {
    const float verticalPixel = 2.0 * abs(HalfHeight(camera, depth)) / float(gSize.y);
    const float3 view = camera.rightOrtho.w > 0.0 ? camera.forward.xyz
                                                : normalize(g.position - camera.eyeTan.xyz);
    // Expand tangential reach on foreshortened planes without removing the
    // independent plane-offset test for occlusion boundaries.
    return max(0.0001, verticalPixel) / max(0.33, abs(dot(view, g.normal)));
}

int3 AlbedoCode(uint signature) {
    return int3(signature & 31u, (signature >> 5u) & 31u, (signature >> 10u) & 31u);
}

bool Compatible(Guide a, Guide b, float depth, float footprint, float radius,
                out float geometryWeight) {
    geometryWeight = 0.0;
    if ((a.signature >> 15u) != (b.signature >> 15u))
        return false;
    const int3 colorDelta = abs(AlbedoCode(a.signature) - AlbedoCode(b.signature));
    const int albedoEdge = max(colorDelta.x, max(colorDelta.y, colorDelta.z));
    if (albedoEdge > 2)
        return false;
    const float alignment = dot(a.normal, b.normal);
    if (alignment < gNormalDot)
        return false;
    const float3 delta = b.position - a.position;
    // Account for rounding at large world coordinates (two FP16 positions).
    const float3 quantization = (abs(a.position) + abs(b.position)) / 2048.0;
    if (dot(delta, delta) > Square(radius * footprint + length(quantization)))
        return false;
    const float offset = max(abs(dot(delta, a.normal)), abs(dot(delta, b.normal)));
    const float precision = max(dot(quantization, abs(a.normal)), dot(quantization, abs(b.normal)));
    const float limit = 0.001 + precision + min(gDepthRel * max(depth, 0.001), 0.75 * footprint);
    if (offset > limit)
        return false;
    geometryWeight = max(0.001, pow(saturate(alignment), 8.0)) *
                     exp(-2.0 * offset / limit - 0.5 * float(albedoEdge));
    return true;
}

#if defined(MDS_SVGF_TEMPORAL)

float4 ReadFilm(int2 p) {
    const float4 film = gFilm[p];
    return float4(clamp(film.rgb, 0.0, 65504.0), saturate(film.a));
}

bool ReadGuide(int2 p, float alpha, out Guide g) {
    const float4 position = gGuidePosition[p];
    const float4 normal = gGuideNormal[p];
    const float lenSq = dot(normal.xyz, normal.xyz);
    g.position = position.xyz;
    g.normal = normal.xyz * rsqrt(max(lenSq, 1e-12));
    g.signature = 0u;
    const bool stable = position.w >= 1.0 && position.w <= 2048.0 &&
                        normal.w >= 1.0 && normal.w <= 2048.0 && lenSq > 0.5 &&
                        alpha >= 1.0 - 1.0 / 255.0 &&
                        all(isfinite(position.xyz)) && all(isfinite(normal.xyz));
    if (stable)
        g.signature = uint(position.w - 1.0) | (uint(normal.w - 1.0) << 11u);
    return stable;
}

bool ProjectPrevious(Guide guide, out float2 pixel, out float depth) {
    const float3 view = guide.position - gPrevious.eyeTan.xyz;
    depth = dot(view, gPrevious.forward.xyz);
    const bool ortho = gPrevious.rightOrtho.w > 0.0;
    const float t = ortho ? depth : length(view);
    const float halfHeight = HalfHeight(gPrevious, depth);
    pixel = -1.0;
    if (!(depth > 0.0 && t >= 0.001 && t <= 10000.0 && halfHeight > 0.0))
        return false;
    const float aspect = float(gSize.x) / float(gSize.y);
    const float2 ndc = float2(dot(view, gPrevious.rightOrtho.xyz) / aspect,
                              dot(view, gPrevious.up.xyz)) / halfHeight;
    if (any(abs(ndc) > 1.0))
        return false;
    pixel = (ndc * float2(0.5, -0.5) + 0.5) * float2(gSize) - 0.5;
    return all(isfinite(pixel));
}

bool Reproject(Guide guide, out float3 oldRgb, out float2 oldMoments, out float oldAge) {
    oldRgb = 0.0;
    oldMoments = 0.0;
    oldAge = 0.0;
    float2 pixel;
    float depth;
    if (!ProjectPrevious(guide, pixel, depth))
        return false;
    const float footprint = Footprint(gPrevious, depth, guide);
    const int2 base = int2(floor(pixel));
    const float2 f = frac(pixel);
    float weight = 0.0;
    [unroll]
    for (int y = 0; y < 2; ++y) {
        [unroll]
        for (int x = 0; x < 2; ++x) {
            const int2 tap = base + int2(x, y);
            const float w = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y);
            if (w <= 0.0 || !InBounds(tap))
                continue;
            const PixelHistory h = gHistory[Index(tap)];
            if (h.age <= 0.0)
                continue;
            float geometryWeight;
            if (!Compatible(guide, HistoryGuide(h), depth, footprint, 2.0, geometryWeight))
                continue;
            oldRgb += w * HistoryColor(h).rgb;
            oldMoments += w * float2(h.mean, h.secondMoment);
            oldAge += w * h.age;
            weight += w;
        }
    }
    // Too little matching area is a disocclusion, not a stable history sample.
    if (weight < 0.5)
        return false;
    oldRgb /= weight;
    oldMoments /= weight;
    oldAge /= weight;
    return true;
}

uint NeighborBounds(int2 p, Guide guide, out float3 lo, out float3 hi) {
    const float depth = Depth(gCurrent, guide.position);
    const float footprint = Footprint(gCurrent, depth, guide);
    lo = 65504.0;
    hi = 0.0;
    uint count = 0u;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            const int2 q = p + int2(dx, dy);
            if ((dx == 0 && dy == 0) || !InBounds(q))
                continue;
            const float4 sample = ReadFilm(q);
            Guide other;
            float geometryWeight;
            if (ReadGuide(q, sample.a, other) &&
                Compatible(guide, other, depth, footprint, 2.0, geometryWeight)) {
                lo = min(lo, sample.rgb);
                hi = max(hi, sample.rgb);
                ++count;
            }
        }
    }
    return count;
}

float3 ClampHistory(float3 history, float3 lo, float3 hi) {
    // A soft margin tolerates undersampled current neighborhoods without
    // letting unrelated prior-frame illumination survive on a new surface.
    const float slack = 0.005 + 0.05 * Luminance(hi);
    return clamp(history, max(lo - slack, 0.0), min(hi + slack, 65504.0));
}

[numthreads(8, 8, 1)]
void PreviewSvgfTemporalCS(uint3 tid : SV_DispatchThreadID) {
    const int2 p = int2(tid.xy);
    if (!InBounds(p))
        return;
    const float4 film = ReadFilm(p);
    Guide guide;
    const bool stable = ReadGuide(p, film.a, guide);
    const float represented = min(float(gFilmSamples), gHistoryMax);
    float3 rgb = film.rgb;
    float3 lo = rgb, hi = rgb;
    // An isolated bright path can spread to a whole a-trous footprint. Limit
    // its peak only in the early display estimate, using same-surface pixels.
    // The progressive HDR film and exported image retain the original energy.
    const float peak = max(rgb.r, max(rgb.g, rgb.b));
    const bool early = gFilmSamples < 32u && peak > 0.025;
    [branch]
    if (stable && (early || gReuseHistory != 0u)) {
        const uint matches = NeighborBounds(p, guide, lo, hi);
        if (early && matches >= 4u) {
            const float neighborPeak = max(hi.r, max(hi.g, hi.b));
            const float cap = 0.025 + 1.5 * neighborPeak;
            const float strength = saturate((32.0 - float(gFilmSamples)) / 24.0);
            rgb *= lerp(1.0, min(1.0, cap / peak), strength);
        }
        lo = min(lo, rgb);
        hi = max(hi, rgb);
    }
    float2 moments = float2(Luminance(rgb), Square(Luminance(rgb)));
    float age = stable ? represented : 0.0;
    [branch]
    if (stable && gReuseHistory != 0u) {
        float3 oldRgb;
        float2 oldMoments;
        float oldAge;
        if (Reproject(guide, oldRgb, oldMoments, oldAge)) {
            oldRgb = ClampHistory(oldRgb, lo, hi);
            const float oldMean = Luminance(oldRgb);
            const float oldVar = max(0.0, oldMoments.y - Square(oldMoments.x));
            age = min(oldAge + represented, gHistoryMax);
            const float fresh = saturate(max(gAlphaMin, represented / max(age, 1.0)));
            rgb = lerp(oldRgb, rgb, fresh);
            moments = lerp(float2(oldMean, Square(oldMean) + oldVar), moments, fresh);
        }
    }
    const float3 position = stable ? guide.position : 0.0;
    const float3 normal = stable ? guide.normal : 0.0;
    PixelHistory h;
    h.posXY = PackHalf(position.xy);
    h.posZNormalX = PackHalf(float2(position.z, normal.x));
    h.normalYZ = PackHalf(normal.yz);
    h.colorRG = PackHalf(rgb.rg);
    h.colorBAlpha = PackHalf(float2(rgb.b, film.a));
    h.signature = guide.signature;
    h.mean = moments.x;
    h.secondMoment = moments.y;
    h.age = age;
    gNewHistory[Index(p)] = h;
}

#else

float Variance(PixelHistory h) {
    return max(0.0, h.secondMoment - Square(h.mean)) / max(h.age, 1.0);
}

float BootstrapVariance(int2 p, PixelHistory center, Guide guide, float depth, float footprint) {
    // Estimate luminance variance from geometry-consistent neighbors when too
    // little temporal history is available to estimate it from moments alone.
    const float timeVariance = Variance(center);
    if (center.age >= 4.0 && timeVariance > 1e-8)
        return timeVariance;
    float wSum = 1.0;
    float mean = center.mean;
    float mean2 = Square(center.mean) + timeVariance;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            const int2 q = p + int2(dx, dy);
            if ((dx == 0 && dy == 0) || !InBounds(q))
                continue;
            const PixelHistory sample = gHistory[Index(q)];
            float w;
            if (sample.age > 0.0 &&
                Compatible(guide, HistoryGuide(sample), depth, footprint, 2.0, w)) {
                wSum += w;
                mean += w * sample.mean;
                mean2 += w * (Square(sample.mean) + Variance(sample));
            }
        }
    }
    const float bootstrap = max(0.0, mean2 / wSum - Square(mean / wSum));
    return max(timeVariance, bootstrap);
}

float4 Filter(int2 p, PixelHistory center) {
    const float3 raw = HistoryColor(center).rgb;
    if (center.age <= 0.0)
        return float4(raw, 0.0);
    const Guide guide = HistoryGuide(center);
    const float depth = Depth(gCurrent, guide.position);
    const float footprint = Footprint(gCurrent, depth, guide);
    #if defined(MDS_SVGF_ATROUS_FIRST)
    const int stepSize = 1;
    const float3 rgb = raw;
    const float variance = BootstrapVariance(p, center, guide, depth, footprint);
    #else
    const int stepSize = 2;
    const float4 scratch = gAtrous[p];
    const float3 rgb = scratch.rgb;
    const float variance = Square(scratch.a);
    #endif
    // Separable [1 2 1] B-spline kernel with depth/normal/luminance edge stopping.
    // The second pass doubles the dilation, keeping the taps in the same tile lattice.
    const float luma = Luminance(rgb);
    float3 weighted = 4.0 * rgb;
    float varianceSum = 16.0 * variance;
    float weightSum = 4.0;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            const int2 q = p + int2(dx, dy) * stepSize;
            if ((dx == 0 && dy == 0) || !InBounds(q))
                continue;
            const PixelHistory sample = gHistory[Index(q)];
            float w;
            if (sample.age <= 0.0 ||
                !Compatible(guide, HistoryGuide(sample), depth, footprint, 2.0 * stepSize, w))
                continue;
            #if defined(MDS_SVGF_ATROUS_FIRST)
            const float3 sampleRgb = HistoryColor(sample).rgb;
            const float sampleVariance = max(variance, Variance(sample));
            #else
            const float4 tap = gAtrous[q];
            const float3 sampleRgb = tap.rgb;
            const float sampleVariance = Square(tap.a);
            #endif
            const float deltaLuma = abs(Luminance(sampleRgb) - luma);
            const float range = 0.005 + 0.02 * luma + 3.0 * sqrt(max(variance, sampleVariance));
            w *= (dx == 0 || dy == 0 ? 2.0 : 1.0) * exp(-deltaLuma / range);
            weighted += w * sampleRgb;
            varianceSum += Square(w) * sampleVariance;
            weightSum += w;
        }
    }
    return float4(clamp(weighted / weightSum, 0.0, 65504.0),
                  min(65504.0, sqrt(varianceSum) / weightSum));
}

#if defined(MDS_SVGF_ATROUS_FIRST)
[numthreads(8, 8, 1)]
void PreviewSvgfAtrousCS(uint3 tid : SV_DispatchThreadID) {
    const int2 p = int2(tid.xy);
    if (InBounds(p))
        gAtrous[p] = Filter(p, gHistory[Index(p)]);
}
#else
float3 LinearToDisplay(float3 rgb) {
    // Same ACES approximation and piecewise sRGB transfer as the tracer.
    // The clamp only affects already tone-map-saturated values and avoids overflow.
    const float3 x = clamp(rgb * gExposure, 0.0, 1e6);
    const float3 mapped = saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
    return lerp(12.92 * mapped, 1.055 * pow(mapped, 1.0 / 2.4) - 0.055,
                step(0.0031308, mapped));
}

[numthreads(8, 8, 1)]
void PreviewSvgfResolveCS(uint3 tid : SV_DispatchThreadID) {
    const int2 p = int2(tid.xy);
    if (!InBounds(p))
        return;
    const PixelHistory center = gHistory[Index(p)];
    gOutput[p] = float4(LinearToDisplay(Filter(p, center).rgb), HistoryColor(center).a);
}
#endif

#endif
