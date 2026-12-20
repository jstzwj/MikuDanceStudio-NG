// Scheme 3 preview-only processing. The film and tracer's own LDR output
// are never written by either pass.
#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#define IMAGE_FORMAT(format) [[vk::image_format(format)]]
#else
#define BIND(n)
#define IMAGE_FORMAT(format)
#endif

BIND(1) IMAGE_FORMAT("rgba8") RWTexture2D<float4> gOutput : register(u1);

#ifdef MDS_PREVIEW_SCALE

BIND(0) IMAGE_FORMAT("rgba8") RWTexture2D<float4> gInput : register(u0);

[numthreads(8, 8, 1)]
void PreviewScaleCS(uint3 tid : SV_DispatchThreadID) {
    uint2 dstSize;
    gOutput.GetDimensions(dstSize.x, dstSize.y);
    if (any(tid.xy >= dstSize))
        return;
    uint2 srcSize;
    gInput.GetDimensions(srcSize.x, srcSize.y);
    gOutput[tid.xy] = gInput[tid.xy * srcSize / dstSize];
}

#else

BIND(0) IMAGE_FORMAT("rgba16f") RWTexture2D<float4> gFilm : register(u0);
BIND(2) cbuffer DenoiseParams : register(b2) {
    float gExposure;
    float gTolerance;
    float2 gPadding;
};

// 8x8 output tile and a one-pixel halo. Tonemap and compute luminance only
// once per tile texel, then gather the 3x3 neighborhood from shared memory.
groupshared float4 gDisplay[100]; // RGB and luminance in display units [0,255].

float4 DisplaySample(float3 radiance) {
    precise float3 x = max(radiance * gExposure, 0.0);
    precise float3 mapped = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
    precise float3 rgb = pow(saturate(mapped), 1.0 / 2.2) * 255.0;
    precise float luminance = 0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b;
    return float4(rgb, luminance);
}

[numthreads(8, 8, 1)]
void PreviewDenoiseCS(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID,
                      uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex) {
    uint2 size;
    gOutput.GetDimensions(size.x, size.y);
    const int2 tileOrigin = int2(group.xy * 8u) - 1;
    for (uint i = index; i < 100u; i += 64u) {
        const int2 pixel = tileOrigin + int2(i % 10u, i / 10u);
        float4 display = 0.0;
        if (all(pixel >= 0) && all(pixel < int2(size)))
            display = DisplaySample(gFilm[pixel].rgb);
        gDisplay[i] = display;
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(tid.xy >= size))
        return;

    const int centerIndex = int((lane.y + 1u) * 10u + lane.x + 1u);
    const float center = gDisplay[centerIndex].w;
    precise float3 sum = 0.0;
    precise float total = 0.0;
    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            const int2 pixel = int2(tid.xy) + int2(dx, dy);
            if (any(pixel < 0) || any(pixel >= int2(size)))
                continue;
            const float4 display = gDisplay[centerIndex + dy * 10 + dx];
            precise float difference = abs(display.w - center);
            precise float weight = 1.0 / (1.0 + difference * gTolerance);
            sum += display.rgb * weight;
            total += weight;
        }
    }
    // Match positive lround after clamping; write exact byte levels as UNORM.
    const float3 quantized = floor(clamp(sum / total, 0.0, 255.0) + 0.5);
    gOutput[tid.xy] = float4(quantized / 255.0, 1.0);
}

#endif
