#ifdef __spirv__
#define RGBA16F [[vk::image_format("rgba16f")]]
#else
#define RGBA16F
#endif

RGBA16F RWTexture2D<float4> film : register(u0);
RGBA16F RWTexture2D<float4> position : register(u1);
RGBA16F RWTexture2D<float4> normal : register(u2);

cbuffer FixtureParams : register(b3) {
    float2 eyeXY;
    uint fixtureFrame;
}

bool InPatch(uint2 pixel, uint2 origin) {
    return all(pixel >= origin) && all(pixel < origin + 8u);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint2 pixel = id.xy;
    const float2 ndc = (float2(pixel) + 0.5) / 32.0 - 1.0;
    // 64x64 orthographic camera looking down +Z, with a half height of 1.
    float4 p = float4(eyeXY + ndc * float2(1.0, -1.0), 4.0, 1.0);
    float4 n = float4(0.0, 0.0, -1.0, 1.0);
    const bool miss = fixtureFrame == 0u && InPatch(pixel, uint2(24, 24));
    if (miss) {
        p = 0.0;
        n = 0.0;
    } else if (fixtureFrame != 0u) {
        if (InPatch(pixel, uint2(32, 8)))
            p.z = 8.0;
        if (InPatch(pixel, uint2(16, 48)))
            n.xyz = float3(1.0, 0.0, 0.0);
        // The two alphas store the low and high 11 bits of the signature,
        // offset by one. Keep geometry identical when altering each field.
        uint signature = 0u;
        if (InPatch(pixel, uint2(32, 24)))
            signature = 31u; // red albedo, same material
        if (InPatch(pixel, uint2(0, 16)))
            signature = 1u << 15; // different material, same albedo
        p.w = 1u + (signature & 2047u);
        n.w = 1u + (signature >> 11u);
        if (InPatch(pixel, uint2(48, 48)))
            n.w = -1.0;
    }

    // Stationary film represents an already accumulated mean, with enough
    // local range that clamping alone cannot remove stale temporal samples.
    const float rgb = fixtureFrame < 2u ? 0.25 : (((pixel.x ^ pixel.y) & 1u) ? 0.625 : 0.125);
    film[pixel] = float4(rgb, rgb, rgb, miss ? 0.0 : 1.0);
    if (fixtureFrame == 3u) {
        // Equal isolated peaks on a dark plane. The second is a distinct
        // material, so it has no compatible neighbors to support clipping.
        film[pixel] = float4(0.01, 0.01, 0.01, 1.0);
        if (all(pixel == uint2(16, 16)) || all(pixel == uint2(40, 16)))
            film[pixel] = float4(1.0, 0.02, 0.01, 1.0);
        if (all(pixel == uint2(40, 16)))
            n.w = 17.0;
    }
    position[pixel] = p;
    normal[pixel] = n;
}
