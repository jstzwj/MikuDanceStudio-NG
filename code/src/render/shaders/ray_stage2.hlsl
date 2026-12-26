// MikuDanceStudio-NG Portable Ray-MMD Stage 2 Pixel Shaders (HLSL SM6.0 / SPIR-V 1.3)
// Passes 9 - 14: Sun Shadow Reconstruction & Bilateral Blur, GTAO/CORTAO & Blur,
// Deferred Opaque Shading, SSSS, Deferred Transparent & Outline Composite, SSR.

#include "ray_common.hlsli"
#include "ray_environment.hlsli"
#include "ray_analytic_light.hlsli"

// ============================================================================
// STAGE 2: Passes 9 - 14
// ============================================================================

// 9. Sun Shadow Reconstruction & Bilateral Blur (Shader/ShadowMapCascaded.fxsub)
float PcfTap(Texture2D cascTex, float2 uv, float receiverDepth, float bias) {
    float caster = cascTex.SampleLevel(SampPoint, uv, 0).r;
    float hasCaster = step(0.0001f, caster);
    return lerp(1.0f, step(receiverDepth - bias, caster), hasCaster);
}

float SampleCascadePCF(Texture2D cascTex, float2 uv, float receiverDepth, float texelSize, float bias) {
    float sum = 0.0f;
    sum += PcfTap(cascTex, uv + float2(-texelSize, -texelSize), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2(0.0f,       -texelSize), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2( texelSize, -texelSize), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2(-texelSize,  0.0f     ), receiverDepth, bias);
    sum += PcfTap(cascTex, uv,                                  receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2( texelSize,  0.0f     ), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2(-texelSize,  texelSize), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2(0.0f,        texelSize), receiverDepth, bias);
    sum += PcfTap(cascTex, uv + float2( texelSize,  texelSize), receiverDepth, bias);
    return sum / 9.0f;
}

float4 SunShadowGenPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb2 = Tex4.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex5.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f)
        return 1.0f;

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f) * gb4.x;
    float3 worldPos = mul(float4(viewPos, 1.0f), MatAux0).xyz;
    float3 viewN = DecodeNormal(gb2.xyz);
    float nl = saturate(dot(viewN, normalize(Param3.xyz)));
    float bias = lerp(Param1.z, Param1.y, nl);

    float shadow = 1.0f;
    if (gb4.x < Param0.x) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux1);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex0, suv, saturate(lp.z), Param1.x, bias);
    } else if (gb4.x < Param0.y) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux2);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex1, suv, saturate(lp.z), Param1.x, bias * 1.5f);
    } else if (gb4.x < Param0.z) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux3);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex2, suv, saturate(lp.z), Param1.x, bias * 2.0f);
    } else if (gb4.x < Param0.w) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux4);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex3, suv, saturate(lp.z), Param1.x, bias * 2.5f);
    }

    if (Param1.w > 0.0f && shadow > 0.05f) {
        float3 stepView = normalize(Param3.xyz) * (gb4.x * 0.015f);
        float3 p = viewPos;
        [unroll]
        for (int s = 1; s <= 4; ++s) {
            p += stepView;
            float2 pNdc = p.xy / (max(p.z, 1e-3f) * Param2.xy);
            float2 pUv = float2(pNdc.x * 0.5f + 0.5f, 0.5f - pNdc.y * 0.5f);
            float inB = step(0.0f, pUv.x) * step(pUv.x, 1.0f) * step(0.0f, pUv.y) * step(pUv.y, 1.0f);
            float sceneZ = Tex5.SampleLevel(SampPoint, saturate(pUv), 0).x;
            float hit = inB * step(0.001f, sceneZ) * step(sceneZ + 0.02f, p.z) * step(p.z, sceneZ + 0.25f);
            shadow *= lerp(1.0f, 1.0f - 0.5f * Param1.w, hit);
        }
    }
    return float4(shadow, shadow, shadow, 1.0f);
}

float4 ShadowBilateralBlurPS(FullscreenVSOut i) : SV_TARGET0 {
    float centerShadow = Tex0.SampleLevel(SampPoint, i.uv, 0).r;
    float centerDepth = Tex1.SampleLevel(SampPoint, i.uv, 0).x;
    if (centerDepth <= 0.0f)
        return float4(centerShadow, centerShadow, centerShadow, 1.0f);
    float3 centerN = DecodeNormal(Tex2.SampleLevel(SampPoint, i.uv, 0).xyz);
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float sum = 0.0f, wsum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k) {
        float2 uv = saturate(i.uv + stepUv * (float)k);
        float s = Tex0.SampleLevel(SampPoint, uv, 0).r;
        float d = Tex1.SampleLevel(SampPoint, uv, 0).x;
        float3 n = DecodeNormal(Tex2.SampleLevel(SampPoint, uv, 0).xyz);
        float wd = exp(-abs(d - centerDepth) * Param0.z);
        float wn = pow(saturate(dot(n, centerN)), 8.0f);
        float w = weights[k + 2] * wd * max(wn, 0.05f);
        sum += s * w;
        wsum += w;
    }
    float res = sum / max(wsum, 1e-5f);
    return float4(res, res, res, 1.0f);
}

// 10. GTAO. Integrate the cosine-weighted visible arc between the two
// horizons in each view-aligned slice. Depth is linear view Z.
float3 ScreenAOPosition(float2 uv, float depth) {
    return float3((uv * float2(2, -2) + float2(-1, 1)) * Param1.xy, 1) * depth;
}

float GTAOHorizon(float2 uv, float2 direction, float3 P, float3 V, float3 N, float jitter) {
    float horizon = -1.0f;
    // A sub-texel offset often re-samples the center on foreshortened slices.
    float2 span = abs(direction) * ViewportParams.zw;
    float firstTexel = rcp(max(1.0f, max(span.x, span.y)));
    [unroll]
    for (int probe = 0; probe < 2; ++probe) {
        float t = (probe + jitter) * 0.5f;
        float2 q = uv + direction * max(t * t, firstTexel);
        if (any(q < 0) || any(q >= 1))
            continue;
        q = (floor(q * ViewportParams.zw) + 0.5f) * ViewportParams.xy;
        float z = Tex1.SampleLevel(SampPoint, q, 0).x;
        float3 delta = ScreenAOPosition(q, z) - P;
        float d2 = dot(delta, delta);
        // Reject the receiver plane before the horizon test. Rounding the
        // sample to a texel changes the slice direction at grazing incidence.
        // Keep the configured bias angular, with a depth-relative floor
        // covering a half-precision G-buffer depth step.
        float height = dot(N, delta);
        if (z <= 0 || height <= max(Param0.y * sqrt(d2), P.z * 0.001f))
            continue;
        float cosine = dot(delta, V) * rsqrt(max(d2, 1e-7f));
        float fade = saturate(2.0f * (1.0f - d2 / max(Param0.w * Param0.w, 1e-5f)));
        horizon = max(horizon, lerp(-1.0f, cosine, fade));
    }
    return acos(clamp(horizon, -1.0f, 1.0f));
}

float4 GTAOHorizonPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb4 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float z = gb4.x;
    float3 N = DecodeNormal(Tex0.SampleLevel(SampPoint, i.uv, 0).xyz);
    float normalChange = length(fwidth(N));
    if (z <= 0.0f)
        return float4(0.5f, 0.5f, 0.0f, 1.0f);
    float3 P = ScreenAOPosition(i.uv, z);
    float3 V = -normalize(P);
    float2 radius = Param0.x / (2.0f * z * max(Param1.xy, 1e-5f));
    // Keep two distinct probes possible for small radii and low resolutions.
    float minSpan = saturate(4.0f / max(radius.y * ViewportParams.w, 1e-5f));
    float noise = frac(52.982f * frac(dot(floor(i.pos.xy), float2(0.06711056f, 0.00583715f))));
    float rotation = frac(noise + Param1.z * 0.618034f);
    float visibility = 0;
    float weight = 0;
    float3 bent = N;
    float highHorizon = 0.0f;
    [unroll]
    for (int slice = 0; slice < 4; ++slice) {
        float phi = (slice + rotation) * (PI / 4);
        float3 axis = float3(cos(phi), sin(phi), 0);
        float3 T = normalize(axis - V * dot(axis, V));
        float2 projected = float2(dot(N, V), dot(N, T));
        float len = max(length(projected), 1e-5f);
        float2 cs = projected / len;
        float n = acos(clamp(cs.x, -1.0f, 1.0f)) * (cs.y < 0 ? -1 : 1);
        // A fixed world-space radius projects to a shorter span when the
        // surface recedes along the slice. Retain a minimum span for silhouettes.
        float2 dir = axis.xy * float2(1, -1) * radius * max(abs(cs.x), max(0.35f, minSpan));
        float jitter = 0.25f + 0.75f * frac(noise * 7.0f + slice * 0.37f + Param1.z * 0.414214f);
        float2 h = float2(-GTAOHorizon(i.uv, -dir, P, V, N, jitter),
                           GTAOHorizon(i.uv, dir, P, V, N, jitter));
        highHorizon += 1.0f - smoothstep(0.6f, 1.25f, min(-h.x, h.y));
        h = n + clamp(h - n, -PI * 0.5f, PI * 0.5f);
        float2 integral = (cs.x + 2 * h * cs.y - cos(2 * h - n)) * 0.25f;
        visibility += len * (integral.x + integral.y);
        weight += len * (cs.x + n * cs.y);
        bent += T * ((h.y + h.x) * 0.5f - n) * (len * 0.25f);
    }
    float mask = gb4.z;
    float occ = saturate(1.0f - visibility / max(weight, 1e-5f));
    // At grazing angles the front depth layer hides part of the horizon.
    // Blend toward squared visibility, preserving the open and closed limits.
    float grazing = 1.0f - saturate(dot(N, V));
    // A rapidly changing normal makes this estimate less reliable at a
    // silhouette. Scale the high-horizon correction with surface coherence.
    float coherent = 1.0f - smoothstep(0.08f, 0.55f, normalChange);
    grazing *= 1.0f - smoothstep(0.75f, 1.0f, grazing) * (1.0f - coherent);
    occ += grazing * saturate(4.0f * occ) * occ * (1.0f - occ);
    float recess = smoothstep(0.30f, 0.70f, occ) * saturate(highHorizon);
    occ += recess * lerp(0.2f, grazing, coherent) * (1.0f - occ);
    return float4(normalize(bent) * 0.5f + 0.5f, saturate(1 - occ * Param0.z * mask));
}

// Circular Occluder Ray-Traced AO. Adapted from Daniel Isheden's CORTAO
// (res/licenses/CORTAO/LICENSE) to positive view Z and the existing G-buffer.
// The sampling disc faces the camera. The ray hemisphere follows the receiver.
void CortaoBasis(float3 n, float angle, out float3 t, out float3 b) {
    float signZ = n.z < 0 ? -1.0f : 1.0f;
    float a = -1.0f / (signZ + n.z);
    float xy = n.x * n.y * a;
    float3 x = float3(1 + signZ * n.x * n.x * a, signZ * xy, -signZ * n.x);
    float3 y = float3(xy, signZ + n.y * n.y * a, -n.y);
    float s, c;
    sincos(angle, s, c);
    t = c * x + s * y;
    b = c * y - s * x;
}

uint CortaoMask(float3 localDir, float radius) {
    if (localDir.z <= -0.99f)
        return 0u;
    float2 sphere = 0.5f + localDir.xy * rsqrt(8.0f * (localDir.z + 1.0f));
    // Each layer of MakeCortaoTable is one 32x32 tile, stacked vertically.
    float3 uvw = float3(sphere, radius * sqrt(0.5f));
    int3 cell = int3(min(31.0f, saturate(uvw) * 32.0f));
    uint4 bytes = uint4(round(Tex2.Load(int3(cell.x, cell.y + 32 * cell.z, 0)) * 255.0f));
    return bytes.x | (bytes.y << 8u) | (bytes.z << 16u) | (bytes.w << 24u);
}

float4 CORTAOPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb4 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float z = gb4.x;
    if (z <= 0.0f)
        return float4(0.5f, 0.5f, 0.0f, 1.0f);
    float3 N = DecodeNormal(Tex0.SampleLevel(SampPoint, i.uv, 0).xyz);
    float3 P = ScreenAOPosition(i.uv, z);
    float3 V = -normalize(P);
    // Limit the apparent radius to 20% of screen height near the camera.
    float limit = 0.4f * Param1.y;
    float radius = min(min(Param0.x, Param0.w), z * limit * rsqrt(1.0f + limit * limit));
    if (radius <= 0.0f)
        return float4(N * 0.5f + 0.5f, 1.0f);
    float disc = radius * z * rsqrt(max(z * z - radius * radius, 1e-10f));
    float pixelBias = sqrt(2.0f) * Param1.y * ViewportParams.y * z;
    P += N * max(pixelBias, Param0.y);

    float2 pixel = floor(i.pos.xy);
    float noise = frac(52.982f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
    float3 jitter = frac(noise * float3(1, 7.31f, 13.73f) +
                         Param1.z * float3(0.618034f, 0.414214f, 0.754878f));
    float3 right, up, tangent, bitangent;
    CortaoBasis(V, jitter.x * (2 * PI), right, up);
    // Alternate spiral handedness to cancel directional bias.
    right *= frac(noise * 17.0f + Param1.z * 0.5f) < 0.5f ? -1.0f : 1.0f;
    CortaoBasis(N, jitter.z * (2 * PI), tangent, bitangent);

    const float goldenAngle = 2.39996323f;
    const int samples = 8;
    uint blocked = 0u;
    [unroll]
    for (int k = 0; k < samples; ++k) {
        float inner = pow(float(k) / samples, 1.75f);
        float outer = pow(float(k + 1) / samples, 1.75f);
        float angle = k * goldenAngle;
        float3 offset = right * cos(angle) + up * sin(angle);
        float3 probe = P + offset * (disc * lerp(inner, outer, jitter.y));
        if (probe.z <= 0.0f)
            continue;
        float2 q = 0.5f + float2(0.5f, -0.5f) * probe.xy / (probe.z * Param1.xy);
        if (any(q < 0) || any(q >= 1))
            continue;
        q = (floor(q * ViewportParams.zw) + 0.5f) * ViewportParams.xy;
        float depth = Tex1.SampleLevel(SampPoint, q, 0).x;
        float3 delta = ScreenAOPosition(q, depth) - P;
        float d2 = dot(delta, delta);
        if (depth <= 0 || d2 >= radius * radius || dot(delta, N) <= 0)
            continue;

        // A sample represents a circle with the area of its spiral annulus.
        float3 surfaceN = DecodeNormal(Tex0.SampleLevel(SampPoint, q, 0).xyz);
        float invDist = rsqrt(max(d2, 1e-10f));
        float3 direction = delta * invDist;
        float slope = rsqrt(max(dot(surfaceN, V), 0.25f));
        float cap = radius * sqrt(outer * outer - inner * inner) * invDist * slope;
        if (dot(surfaceN, direction) < 0.5f) {
            float shift = cap / max(1.0f - 0.5f * cap * cap, 1e-6f);
            direction = normalize(direction - surfaceN * shift);
        }
        float3 localDir = float3(dot(direction, tangent), dot(direction, bitangent),
                                 dot(direction, N));
        blocked |= CortaoMask(localDir, cap);
    }

    float3 bent = N;
    if (blocked != 0u && blocked != 0xffffffffu) {
        float3 visible = 0;
        [unroll]
        for (uint ray = 0; ray < 32; ++ray) {
            float angle = ray * goldenAngle;
            float r2 = (ray + 0.5f) / 32.0f;
            float2 xy = float2(cos(angle), sin(angle)) * sqrt(r2);
            if ((blocked & (1u << ray)) == 0u)
                visible += float3(xy, sqrt(1.0f - r2));
        }
        bent = normalize(tangent * visible.x + bitangent * visible.y + N * visible.z);
    }
    float occlusion = countbits(blocked) * (1.0f / 32.0f);
    return float4(bent * 0.5f + 0.5f, saturate(1.0f - occlusion * Param0.z * gb4.z));
}

float4 GTAOBilateralBlurPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 center = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float centerDepth = Tex1.SampleLevel(SampPoint, i.uv, 0).x;
    if (centerDepth <= 0.0f)
        return center;
    float3 normal = DecodeNormal(Tex2.SampleLevel(SampPoint, i.uv, 0).xyz);
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float4 sum = 0.0f;
    float wsum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k) {
        float2 uv = saturate(i.uv + stepUv * (float)k);
        float4 s = Tex0.SampleLevel(SampPoint, uv, 0);
        float d = Tex1.SampleLevel(SampPoint, uv, 0).x;
        float3 neighbor = DecodeNormal(Tex2.SampleLevel(SampPoint, uv, 0).xyz);
        float edge = pow(saturate(dot(normal, neighbor)), 8);
        float w = d > 0 ? weights[k + 2] * edge * exp(-abs(d - centerDepth) * Param0.z) : 0;
        sum += s * w;
        wsum += w;
    }
    return sum / max(wsum, 1e-5f);
}

// RGBA16F history: linear depth, two packed octahedral coordinates, AO.
// Keep both directions in world space so that a camera orbit does not
// rotate yesterday's bent normal relative to the receiver.
float2 AoOctEncode(float3 n) {
    n /= max(dot(abs(n), float3(1, 1, 1)), 1e-5f);
    float2 signs = float2(n.x < 0 ? -1 : 1, n.y < 0 ? -1 : 1);
    return (n.z < 0 ? (1 - abs(n.yx)) * signs : n.xy) * 0.5f + 0.5f;
}

float3 AoOctDecode(float2 uv) {
    float2 xy = uv * 2.0f - 1.0f;
    float3 n = float3(xy, 1.0f - abs(xy.x) - abs(xy.y));
    float t = max(-n.z, 0.0f);
    n.xy += float2(xy.x < 0 ? t : -t, xy.y < 0 ? t : -t);
    return normalize(n);
}

float4 GTAOHistoryStorePS(FullscreenVSOut i) : SV_TARGET0 {
    float z = Tex1.SampleLevel(SampPoint, i.uv, 0).x;
    if (z <= 0)
        return 0;
    float4 ao = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float3 n = DecodeNormal(Tex2.SampleLevel(SampPoint, i.uv, 0).xyz);
    float3 bent = ao.rgb * 2.0f - 1.0f;
    uint2 surfaceCode = uint2(round(AoOctEncode(mul(float4(n, 0), MatAux0).xyz) * 63.0f));
    uint2 bentCode = uint2(round(AoOctEncode(mul(float4(bent, 0), MatAux0).xyz) * 255.0f));
    // Bias each 6+8 bit word into the normal, finite half range 0x0400..0x43ff.
    uint2 words = (surfaceCode << 8u) | bentCode;
    return float4(z, f16tof32(words + 0x0400u), ao.a);
}

float4 GTAOTemporalPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 current = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 motion = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float2 uv = i.uv + motion.xy;
    if (Param0.x == 0 || motion.w < 0.5f || motion.z <= 0 || any(uv < 0) || any(uv >= 1))
        return current;
    float3 n = DecodeNormal(Tex2.SampleLevel(SampPoint, i.uv, 0).xyz);
    float3 worldN = mul(float4(n, 0), MatAux0).xyz;
    float2 pixel = uv * ViewportParams.zw - 0.5f;
    float visibility = 0.0f, support = 0.0f;
    float3 bentSum = 0.0f;
    [unroll]
    for (int t = 0; t < 4; ++t) {
        float2 offset = float2(t & 1, t >> 1);
        float2 q = (floor(pixel) + offset + 0.5f) * ViewportParams.xy;
        float4 prev = Tex1.SampleLevel(SampPoint, saturate(q), 0);
        if (prev.x <= 0.0f || abs(prev.x - motion.z) > 0.01f * motion.z)
            continue;
        uint2 words = f32tof16(prev.yz) - 0x0400u;
        float3 prevN = AoOctDecode(float2(words >> 8u) / 63.0f);
        if (dot(worldN, prevN) < 0.96f)
            continue;
        float2 w = 1.0f - abs(frac(pixel) - offset);
        float weight = w.x * w.y;
        visibility += prev.a * weight;
        bentSum += AoOctDecode(float2(words & 255u) / 255.0f) * weight;
        support += weight;
    }
    if (support < 0.25f)
        return current;

    float lo = current.a, hi = current.a;
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
            float2 q = saturate(i.uv + float2(x, y) * ViewportParams.xy);
            float a = Tex0.SampleLevel(SampPoint, q, 0).a;
            lo = min(lo, a);
            hi = max(hi, a);
        }
    }
    float speed = length(motion.xy * ViewportParams.zw);
    float moving = saturate(speed);
    float slack = lerp(0.08f, 0.025f, moving);
    float history = clamp(visibility / support, lo - slack, hi + slack);
    float3 bent = current.rgb * 2.0f - 1.0f;
    float3 oldBent = mul((float3x3)MatAux0, bentSum / support);
    float change = max(abs(current.a - history), length(bent - oldBent));
    float response = smoothstep(0.12f, 0.45f, change) * moving;
    float reuse = lerp(lerp(0.92f, 0.85f, moving), 0.25f, response) * saturate(support * 1.5f);
    float3 direction = lerp(bent, oldBent, reuse);
    current.rgb = normalize(lerp(direction, n, response)) * 0.5f + 0.5f;
    current.a = lerp(current.a, history, reuse);
    return current;
}

void SampleIBLYcbcr(Texture2D envTex, float2 uv, float2 texelSize, out float3 diff, out float3 spec) {
    float4 c = envTex.SampleLevel(SampPoint, uv, 0);
    float4 l = envTex.SampleLevel(SampPoint, saturate(uv - float2(texelSize.x, 0)), 0);
    float4 r = envTex.SampleLevel(SampPoint, saturate(uv + float2(texelSize.x, 0)), 0);
    float4 u = envTex.SampleLevel(SampPoint, saturate(uv - float2(0, texelSize.y)), 0);
    float4 d = envTex.SampleLevel(SampPoint, saturate(uv + float2(0, texelSize.y)), 0);
    float2 chromaAvg = (l.yw + r.yw + u.yw + d.yw) * 0.25f;
    float2 pix = floor(uv * ViewportParams.zw);
    bool even = fmod(pix.x + pix.y, 2.0f) < 0.5f;
    float3 yd = even ? float3(c.x, c.y, chromaAvg.x) : float3(c.x, chromaAvg.x, c.y);
    float3 ys = even ? float3(c.z, c.w, chromaAvg.y) : float3(c.z, chromaAvg.y, c.w);
    diff = DecodeYcbcrColor(yd);
    spec = DecodeYcbcrColor(ys);
}

// Both the lighting pass and reflection replacement need exactly the
// same attenuated probe contribution.
float SunVisibility(float3 transmission) {
    return saturate(dot(transmission, float3(0.2126f, 0.7152f, 0.0722f)));
}

float EnvironmentShadow(float3 normal, float3 light, float shadow, float strength) {
    return lerp(1.0f, min(shadow, saturate(dot(normal, light) * 3.0f)), strength);
}

// Visibility cone with projected area equal to AO. Test the receiver's
// reflection vector against the bent axis. Broad lobes converge to scalar
// occlusion; a nearly open aperture must be insensitive to normal noise.
float ReflectionVisibility(MaterialParam m, float3 V, float4 aoSample) {
    float nv = saturate(abs(dot(m.normal, V)));
    float ao = saturate(min(aoSample.a, m.visibility));
    if (ao <= 0.0f)
        return 0.0f;
    float scalar = SpecularOcclusion(nv, ao, m.smoothness);
    float3 bent = aoSample.rgb * 2.0f - 1.0f;
    float len2 = dot(bent, bent);
    if (len2 < 1e-5f || aoSample.a >= 1.0f)
        return scalar;
    bent *= rsqrt(len2);
    float rough = SmoothnessToRoughness(m.smoothness);
    float axis = dot(reflect(-V, m.normal), bent);
    float horizon = sqrt(1.0f - saturate(aoSample.a));
    float width = 0.12f + 0.65f * rough * rough;
    float cone = smoothstep(horizon - width, horizon + width, axis);
    float trust = smoothstep(0.0f, 0.3f, dot(m.normal, bent)) *
                  smoothstep(0.0f, 0.25f, 1.0f - aoSample.a);
    // A material-only cavity has no bent axis. Use the more conservative
    // visibility without multiplying correlated screen and material terms.
    return lerp(scalar, min(cone, m.visibility), trust * (1.0f - rough));
}

float3 ProbeSpecular(float visibility, float envShadow, float3 radiance) {
    return radiance * visibility * envShadow;
}

float3 ContactPosition(float2 uv, float depth) {
    float2 center = (floor(uv * ViewportParams.zw) + 0.5f) * ViewportParams.xy;
    return float3((center * float2(2, -2) + float2(-1, 1)) * Param2.xy, 1) * depth;
}

// Sample the blocker in the direction of the projected receiver normal.
// Use a second point on that sheet to account for convex curvature:
// a single tangent plane overestimates contact along a silhouette.
float FacingContact(float2 uv, float3 pos, float3 normal, float span, float reach) {
    float2 axis = normal.xy - normal.z * pos.xy / pos.z;
    float2 offset = axis * float2(0.5f, -0.5f) * span / (pos.z * Param2.xy);
    float2 q = uv + offset * 0.32f;
    float2 q2 = uv + offset * 0.54f;
    if (any(q2 <= 0.0f) || any(q2 >= 1.0f))
        return 0.0f;

    float3 other = DecodeNormal(Tex1.SampleLevel(SampPoint, q, 0).xyz);
    float facing = smoothstep(0.12f, 0.5f, -dot(normal, other));
    if (facing <= 0.0f)
        return 0.0f;
    float z = Tex3.SampleLevel(SampPoint, q, 0).x;
    float z2 = Tex3.SampleLevel(SampPoint, q2, 0).x;
    if (z <= 0.0f || z2 <= 0.0f)
        return 0.0f;
    float3 p = ContactPosition(q, z);
    float3 delta = (p - pos) / span;
    float3 chord = (ContactPosition(q2, z2) - p) / span;
    float3 n2 = DecodeNormal(Tex1.SampleLevel(SampPoint, q2, 0).xyz);
    // Rationalized signed distance to the local arc. The flat limit is
    // the plane distance, including when both taps hit the same pixel.
    float k = max(0.0f, dot(chord, n2 - other) / max(dot(chord, chord), 1e-4f));
    float gap = (dot(delta, delta) * k - 2.0f * dot(delta, other)) / (length(k * delta - other) + 1.0f);
    float w = 1.0f - smoothstep(1.3f, 2.0f, length(delta));
    w *= smoothstep(0.0f, 0.12f, dot(normal, delta));
    w *= smoothstep(0.0f, 0.24f, dot(other, -p) / z);
    w *= smoothstep(0.6f, 0.95f, dot(other, n2));
    w *= 1.0f - smoothstep(0.12f, 0.4f, abs(dot(chord, other + n2)));
    // Spread the contact beneath convex blockers and soften the peak.
    // The width grows as the square root of the gap limit for a local arc.
    float spread = 1.0f + 0.4f * smoothstep(0.1f, 1.0f, k);
    return w * facing * (1.0f - smoothstep(0.01f, reach * spread, abs(gap))) / sqrt(spread);
}

// Surfel irradiance already contains large-scale visibility. Apply only
// the local deficit relative to coplanar taps across its footprint.
float GiContactVisibility(float2 uv, float visibility, float3 pos, float3 normal) {
    if (visibility >= 0.75f)
        return 1.0f;
    float span = Param4.y;
    // Keep at least 3% of the viewport height as the coarse reference
    // when a projected base cell becomes smaller than the cache filter.
    float radius = max(span, pos.z * Param2.y * 0.06f);
    float2 offset = radius * 0.5f / (pos.z * Param2.xy);
    const float2 axes[4] = {float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1)};
    float support = 0.0f, weights = 0.0f;
    [unroll]
    for (int k = 0; k < 4; ++k) {
        float2 q = uv + axes[k] * offset;
        float z = Tex3.SampleLevel(SampPoint, q, 0).x;
        float3 p = ContactPosition(q, z);
        float3 delta = p - pos;
        float w = 1.0f - smoothstep(radius, radius * 2.0f, length(delta));
        w *= 1.0f - smoothstep(0.05f, 0.25f, abs(dot(normal, delta)) / radius);
        w *= (z > 0.0f && all(q > 0.0f) && all(q < 1.0f)) ? 1.0f : 0.0f;
        support += w * Tex5.SampleLevel(SampPoint, q, 0).a;
        weights += w;
    }
    float broad = (support + visibility) / (weights + 1.0f);
    float relative = saturate((broad - visibility) / max(broad, 0.04f));
    float coarse = 1.0f - span / radius;
    float contact = FacingContact(uv, pos, normal, span, lerp(0.35f, 0.62f, coarse));
    // Both estimates describe the same missing lobe. Keep the stronger
    // one and retain some multi-bounce light even in a closed crevice.
    float residual = relative * (1.0f - smoothstep(0.0f, 0.24f, visibility));
    contact *= 1.0f - smoothstep(0.4f, 0.75f, visibility);
    // Fine surfels capture part of the same contact shadow. Restore more
    // of the screen-space deficit only where the footprint is coarse.
    float correction = max(lerp(0.55f, 0.85f, coarse) * residual,
                           lerp(0.65f, 0.98f, coarse) * contact);
    return 1.0f - correction;
}

// 11. Deferred Opaque Shading (Shader/ShadingMaterials.fxsub)
struct DeferredOpaqueOut {
    float4 irradOrLit : SV_TARGET0;
    float4 specOut : SV_TARGET1;
};

DeferredOpaqueOut DeferredOpaquePS(FullscreenVSOut i) {
    DeferredOpaqueOut o;
    float4 gb1 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb2 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex3.SampleLevel(SampPoint, i.uv, 0);

    if (gb4.x <= 0.0f) {
        o.irradOrLit = 0.0f;
        o.specOut = 0.0f;
        return o;
    }

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 V = normalize(-float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f));
    float3 L = normalize(Param0.xyz);

    float3 visibility = Tex4.SampleLevel(SampPoint, i.uv, 0).rgb;
    float shadow = Param3.w > 0.5f ? SunVisibility(visibility) : visibility.r;
    float4 ssdoSample = Tex5.SampleLevel(SampPoint, i.uv, 0);
    float ssao = min(ssdoSample.w, m.visibility);
    float sunShadow = shadow;
    MaterialParam receiver = m;
    receiver.visibility = ssao;
    float3 sunDiff, sunSpec;
    EvaluateSurfaceBRDF(receiver, m.normal, L, V, sunShadow, sunDiff, sunSpec);
    float3 sunColor = Param1.rgb * Param0.w;
    if (Param3.w > 0.5f && sunShadow > 1e-5f)
        sunColor *= visibility / sunShadow;
    float3 diffuse = sunDiff * sunColor;
    if (Param0.w > 0.0f)
        diffuse += Param3.rgb * (1.0f - sunShadow);
    float3 specular = sunSpec * sunColor;

    float3 iblDiff, iblSpec;
    SampleIBLYcbcr(Tex6, i.uv, ViewportParams.xy, iblDiff, iblSpec);
    float envShadow = EnvironmentShadow(m.normal, L, shadow, Param1.w);
    float3 indirectSpec = ProbeSpecular(ReflectionVisibility(m, V, ssdoSample), envShadow, iblSpec);
    if (Param4.z > 0.5f) {
        float4 giSample = Tex9.SampleLevel(SampPoint, i.uv, 0);
        float3 surfelDiff = max(giSample.rgb, 0.0f) * Param4.x;
        float cov = saturate(giSample.a);
        float3 pos = float3(ndc * Param2.xy, 1.0f) * gb4.x;
        float giVisibility = min(m.visibility, GiContactVisibility(i.uv, ssdoSample.w, pos, m.normal));
        float3 localLight = surfelDiff * giVisibility;
        diffuse += lerp(iblDiff * ssao * envShadow, localLight, cov);
        // Below the SSR cutoff a broad GGX lobe still sees the local room.
        // Approximate its incoming radiance with E/pi and integrate the
        // packed glossy fraction using the full-hemisphere GGX moments.
        // Leave traced pixels on the exact probe removed by SSRCombinePS.
        if (UsesPackedBsdf(m) && m.smoothness < min(Param4.w, 0.5f) && Param4.x > 0.0f) {
            float nv = saturate(dot(m.normal, V));
            float2 energy = GgxEnergy(GgxLtcUv(1.0f - m.smoothness, nv));
            float3 response = m.specular * energy.x + (m.glossyWeight - m.specular) * energy.y;
            float broad = 1.0f - smoothstep(0.25f, 0.5f, m.smoothness);
            indirectSpec = lerp(indirectSpec, localLight * response, cov * broad);
        }
    } else {
        diffuse += iblDiff * ssao * envShadow;
    }
    specular += indirectSpec;

    diffuse += Tex7.SampleLevel(SampPoint, i.uv, 0).rgb;
    specular += Tex8.SampleLevel(SampPoint, i.uv, 0).rgb;

    // Apply the diffuse energy split once, including the SSSS path where
    // the base color is multiplied in a later pass.
    diffuse *= 1.0f - m.glossyWeight;
    bool splitSSSS = Param2.w > 0.5f;
    if (splitSSSS) {
        float skinDepth = (m.lightModel == SHADINGMODELID_SKIN || m.lightModel == SHADINGMODELID_SUBSURFACE) ? m.linearDepth : 0.0f;
        o.irradOrLit = float4(diffuse, skinDepth);
        o.specOut = float4(specular, 0.0f);
    } else {
        o.irradOrLit = float4(diffuse * m.albedo + specular, m.linearDepth);
        o.specOut = 0.0f;
    }
    return o;
}

// 12. Screen-Space Subsurface Scattering (Shader/PostProcessScattering.fxsub)
float4 SSSSStencilTestPS(FullscreenVSOut i) : SV_TARGET0 {
    float skinDepth = Tex0.SampleLevel(SampPoint, i.uv, 0).w;
    clip(skinDepth - 1e-4f);
    return 0.0f;
}

float4 SSSSBlurPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 center = Tex0.SampleLevel(SampPoint, i.uv, 0);
    if (center.w <= 0.0f)
        return center;
    float2 dir = Param0.xy * (Param0.z / max(center.w, 1.0f));
    float offsets[5] = {-2.0f, -1.0f, 0.0f, 1.0f, 2.0f};
    float3 profileW[5] = {
        float3(0.11f, 0.04f, 0.02f),
        float3(0.24f, 0.22f, 0.18f),
        float3(0.30f, 0.48f, 0.60f),
        float3(0.24f, 0.22f, 0.18f),
        float3(0.11f, 0.04f, 0.02f)
    };
    float3 sum = 0.0f, wsum = 0.0f;
    [unroll]
    for (int k = 0; k < 5; ++k) {
        float2 uv = saturate(i.uv + dir * offsets[k]);
        float4 s = Tex0.SampleLevel(SampPoint, uv, 0);
        float hasSkin = step(0.0001f, s.w);
        float depthWeight = hasSkin * exp(-abs(s.w - center.w) * Param0.w);
        float isCenter = step(abs((float)k - 2.0f), 0.5f);
        float3 w = profileW[k] * lerp(depthWeight, 1.0f, isCenter);
        sum += s.rgb * w;
        wsum += w;
    }
    return float4(sum / max(wsum, 1e-5f), center.w);
}

float4 SSSSAlbedoModulatePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb1 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f)
        return 1.0f;
    return float4(srgb2linear(gb1.rgb), 1.0f);
}

float4 SSSSSpecularAddPS(FullscreenVSOut i) : SV_TARGET0 {
    return float4(Tex0.SampleLevel(SampPoint, i.uv, 0).rgb, 0.0f);
}

// 13. Deferred Transparent + Glass Refraction + Fog + Emissive + Outline
float4 DeferredTransparentPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb5 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb6 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb7 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb8 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex4.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex5.SampleLevel(SampPoint, i.uv, 0);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 V = normalize(-float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f));
    float3 L = normalize(Param0.xyz);

    MaterialParam ma;
    DecodeGbuffer(gb5, gb6, gb7, gb8, ma);
    bool hasAlphaGeom = (gb8.x > 0.0f && ma.alpha > 1e-4f);

    float2 iorOffset = (hasAlphaGeom && ma.lightModel == SHADINGMODELID_GLASS)
                           ? ma.normal.xy * ma.customDataA * 0.04f
                           : 0.0f;
    float2 refUv = saturate(i.uv + iorOffset);
    float4 opaqueShaded = Tex6.SampleLevel(SampLinear, refUv, 0);
    float3 scnBase = Tex7.SampleLevel(SampLinear, refUv, 0).rgb;
    float4 gb4Ref = Tex5.SampleLevel(SampPoint, refUv, 0);
    float3 background = (gb4Ref.x > 0.0f) ? (opaqueShaded.rgb + scnBase) : scnBase;

    float3 lighting = background;
    float outDepth = (gb4.x > 0.0f) ? gb4.x : 0.0f;

    if (hasAlphaGeom) {
        float shadow = Tex8.SampleLevel(SampPoint, i.uv, 0).r;
        float3 sunD, sunS;
        float4 layerAo = Tex12.SampleLevel(SampPoint, i.uv, 0);
        layerAo.a = LayerVisibility(1.0f, ma.linearDepth, gb4.x, layerAo.a);
        ma.visibility = min(ma.visibility, layerAo.a);
        EvaluateSurfaceBRDF(ma, ma.normal, L, V, shadow, sunD, sunS);
        ma.albedo *= 1.0f - ma.glossyWeight;
        float3 alphaLit = (sunD * ma.albedo + sunS) * (Param1.rgb * Param0.w);
        float3 iblD, iblS;
        SampleIBLYcbcr(Tex9, i.uv, ViewportParams.xy, iblD, iblS);
        alphaLit += iblD * ma.albedo * ma.visibility + iblS * ReflectionVisibility(ma, V, layerAo);
        alphaLit += Tex10.SampleLevel(SampPoint, i.uv, 0).rgb;

        if (ma.lightModel == SHADINGMODELID_GLASS) {
            float3 dielectric = max(0.02f, ma.albedo);
            float3 fresnel = FresnelSchlick(ma.specular, saturate(dot(ma.normal, V)));
            lighting = lerp(background * dielectric, alphaLit, saturate(fresnel * ma.alpha));
        } else {
            lighting = lerp(background, alphaLit, ma.alpha);
        }
        outDepth = ma.linearDepth;
    }

    if (Param2.z > 0.5f) {
        float4 fog = Tex11.SampleLevel(SampPoint, i.uv, 0);
        lighting = lighting * exp(-fog.a) + fog.rgb;
    }

    int opModel = (int)floor(gb4.w + 1e-4f);
    float3 emissive0 = (gb4.x > 0.0f && opModel == SHADINGMODELID_EMISSIVE) ? (gb3.yzw * gb4.y) : 0.0f;
    float3 emissive1 = (hasAlphaGeom && ma.lightModel == SHADINGMODELID_EMISSIVE) ? (ma.customDataB * ma.customDataA) : 0.0f;
    lighting += emissive0 * (hasAlphaGeom ? (1.0f - ma.alpha) : 1.0f) + emissive1;

    return float4(max(lighting, 0.0f), outDepth);
}

float4 OutlineCompositePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 shaded = Tex0.SampleLevel(SampPoint, i.uv, 0);
    if (Param0.y > 0.5f) {
        // Expanded PMD/PMX edges can be narrower than one pixel. Resolve
        // their coverage before tone mapping without filtering the scene.
        float4 coverage = 0.0f;
        [unroll]
        for (int y = -1; y <= 1; ++y) {
            [unroll]
            for (int x = -1; x <= 1; ++x) {
                float2 uv = i.uv + float2(x, y) * ViewportParams.xy;
                float4 tap = Tex1.SampleLevel(SampPoint, saturate(uv), 0);
                float w = (x == 0 ? 0.5f : 0.25f) * (y == 0 ? 0.5f : 0.25f);
                coverage += float4(tap.rgb, 1.0f) * (tap.a * w);
            }
        }
        return float4(shaded.rgb * (1.0f - coverage.a) + coverage.rgb, shaded.a);
    }
    float4 edge = Tex1.SampleLevel(SampPoint, i.uv, 0);
    return float4(lerp(shaded.rgb, edge.rgb, edge.a * Param0.x), shaded.a);
}

// 14. Screen-Space Reflections (Shader/PostProcessSSR.fxsub)
// Adaptive 24-step view-space march + 4-step binary search refinement.
// When Param1.z > 0.5 (hybrid PT fallback mode), outputs un-Fresnel'd incoming HDR radiance
// in .rgb and pure geometric screen-hit confidence [0..1] in .a so RayHybridSsrPtFallbackCS
// traces path-traced reflection rays ONLY for off-screen / edge-faded / missed pixels.
float4 SSRConeTracePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb1 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb2 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex4.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f || gb1.w < Param0.z)
        return 0.0f;

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    // A broad, weak dielectric lobe is already integrated by the probe.
    // A negative confidence leaves that contribution intact at the resolve.
    if (Param1.z > 0.5f && m.smoothness < 0.5f && m.glossyWeight < 0.1f &&
        max(m.specular.r, max(m.specular.g, m.specular.b)) < 0.08f)
        return float4(0, 0, 0, -1);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param1.x, ndc.y * Param1.y, 1.0f) * m.linearDepth;
    float3 V = normalize(-viewPos);
    float3 R = reflect(-V, m.normal);
    if (R.z <= -0.85f)
        return 0.0f;

    float stepLen = max(Param0.x, 0.02f);
    float baseThickness = max(Param0.y, 0.05f);
    bool hybridMaskMode = (Param1.z > 0.5f);

    float3 prevP = viewPos + m.normal * max(0.03f, m.linearDepth * 0.002f);
    float3 curP = prevP;
    bool found = false;
    float2 hitUv = 0.0f;
    float hitStepFrac = 1.0f;
    float hitDistance = 0.0f;

    [loop]
    for (int s = 1; s <= 24; ++s) {
        float stride = stepLen * (0.45f + 0.12f * (float)s);
        curP = prevP + R * stride;
        if (curP.z <= 0.05f)
            break;
        float4 clipP = mul(float4(curP, 1.0f), MatAux0);
        if (clipP.w <= 1e-4f)
            break;
        float invW = 1.0f / clipP.w;
        float2 suv = float2(clipP.x * invW * 0.5f + 0.5f, 0.5f - clipP.y * invW * 0.5f);
        if (suv.x < 0.0f || suv.x > 1.0f || suv.y < 0.0f || suv.y > 1.0f)
            break;

        float sceneZ = Tex4.SampleLevel(SampPoint, suv, 0).x;
        float thickness = baseThickness + stride * 0.75f;
        if (sceneZ > 0.001f && curP.z >= sceneZ && (curP.z - sceneZ) <= thickness) {
            // 4-step binary refinement between prevP and curP
            float3 lo = prevP;
            float3 hi = curP;
            float2 bestUv = suv;
            [unroll]
            for (int b = 0; b < 4; ++b) {
                float3 mid = 0.5f * (lo + hi);
                float4 mClip = mul(float4(mid, 1.0f), MatAux0);
                float mInvW = 1.0f / max(mClip.w, 1e-4f);
                float2 mUv = saturate(float2(mClip.x * mInvW * 0.5f + 0.5f,
                                             0.5f - mClip.y * mInvW * 0.5f));
                float mSceneZ = Tex4.SampleLevel(SampPoint, mUv, 0).x;
                if (mSceneZ > 0.001f && mid.z >= mSceneZ && (mid.z - mSceneZ) <= thickness) {
                    hi = mid;
                    bestUv = mUv;
                } else {
                    lo = mid;
                }
            }
            float finalSceneZ = Tex4.SampleLevel(SampPoint, bestUv, 0).x;
            float finalErr = hi.z - finalSceneZ;
            if (finalSceneZ > 0.001f && finalErr >= -baseThickness * 0.25f &&
                finalErr <= max(baseThickness, stride * 0.35f)) {
                float2 pxDelta = abs(bestUv - i.uv) * ViewportParams.zw;
                if (max(pxDelta.x, pxDelta.y) >= 1.5f) {
                    found = true;
                    hitUv = bestUv;
                    hitStepFrac = (float)s / 24.0f;
                    hitDistance = length(hi - viewPos) / finalSceneZ;
                    break;
                }
            }
        }
        prevP = curP;
    }

    if (!found)
        return 0.0f;

    float2 edge = saturate(min(hitUv, 1.0f - hitUv) * 12.5f);
    float edgeFade = edge.x * edge.y;
    float distFade = saturate((1.0f - hitStepFrac) * 4.0f);
    float viewFacingFade = saturate((0.85f + R.z) * 2.5f);
    float confidence = saturate(edgeFade * distFade * viewFacingFade);
    float3 hitColor = max(Tex0.SampleLevel(SampLinear, hitUv, 0).rgb, 0.0f);

    if (hybridMaskMode) {
        // Project the GGX cone onto the hit plane. Beyond the support of
        // this cross filter, hand the lobe to the stochastic PT estimate.
        float rough = 1.0f - saturate(m.smoothness);
        float radius = rough * rough * hitDistance * 0.5f * ViewportParams.w / max(Param1.y, 1e-4f);
        confidence *= 1.0f - smoothstep(0.5f, 4.0f, radius);
        float4 hitGb = Tex1.SampleLevel(SampPoint, hitUv, 0);
        // The pre-reflection buffer lacks the return path of a glossy hit.
        float4 hitGb3 = Tex3.SampleLevel(SampPoint, hitUv, 0);
        float4 hitGb4 = Tex4.SampleLevel(SampPoint, hitUv, 0);
        MaterialParam hitMaterial;
        DecodeGbuffer(hitGb, Tex2.SampleLevel(SampPoint, hitUv, 0), hitGb3, hitGb4, hitMaterial);
        float3 spec = hitMaterial.specular;
        confidence *= 1.0f - smoothstep(0.3f, 0.75f, hitMaterial.smoothness) *
                                 smoothstep(0.04f, 0.3f, max(spec.r, max(spec.g, spec.b)));
        if (confidence > 0.0f && radius > 0.5f) {
            float depth = hitGb4.x;
            float weights = 2.0f;
            hitColor *= weights;
            const float2 taps[4] = {float2(-1, 0), float2(1, 0), float2(0, 1), float2(0, -1)};
            [unroll]
            for (int k = 0; k < 4; ++k) {
                float2 uv = hitUv + taps[k] * min(radius, 4.0f) * ViewportParams.xy;
                float z = Tex4.SampleLevel(SampPoint, uv, 0).x;
                float w = saturate(1.0f - abs(z - depth) / max(depth * 0.05f, 1e-4f));
                hitColor += w * max(Tex0.SampleLevel(SampLinear, uv, 0).rgb, 0.0f);
                weights += w;
            }
            hitColor /= weights;
            confidence *= weights / 6.0f;
        }
        return float4(hitColor, confidence);
    }

    // Filter incoming radiance, premultiplied by confidence to avoid
    // dark fringes at misses. Receiver Fresnel and AO are applied on resolve.
    return float4(hitColor * confidence, confidence);
}

float4 GaussianBlurPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float4 sum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k)
        sum += Tex0.SampleLevel(SampLinear, saturate(i.uv + stepUv * (float)k), 0) * weights[k + 2];
    return sum;
}

float4 SSRCombinePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 base = Tex0.SampleLevel(SampPoint, i.uv, 0);
    // Opaque G-buffer normals and Fresnel are behind the glass.
    if (Param2.y > 0.5f && Tex9.SampleLevel(SampPoint, i.uv, 0).a > 0.5f)
        return base;
    float4 gb1 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex6.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f || gb1.w < Param1.w)
        return base;
    float4 refl = Tex1.SampleLevel(SampPoint, i.uv, 0);
    if (Param0.w <= 0.5f) {
        float4 blurred = Tex2.SampleLevel(SampLinear, i.uv, 0);
        refl = lerp(blurred, refl, saturate(gb1.w));
        refl.rgb /= max(refl.a, 1e-4f);
        refl.a *= gb1.w;
    }
    if (refl.a <= 0.001f)
        return base;
    MaterialParam m;
    DecodeGbuffer(gb1, Tex4.SampleLevel(SampPoint, i.uv, 0), Tex5.SampleLevel(SampPoint, i.uv, 0), gb4, m);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 V = normalize(-float3(ndc * Param0.yz, 1.0f));
    float nv = saturate(dot(m.normal, V));
    float3 F = ReflectionFresnel(m, nv, false);
    if (Param0.w > 0.5f && UsesPackedBsdf(m) && m.smoothness < 0.95f) {
        // The VNDF estimator already includes Smith visibility. Normalize
        // the Schlick moment by its unit-Fresnel integral to avoid applying
        // masking twice when reconstructing the average lobe response.
        float2 energy = GgxEnergy(GgxLtcUv(1.0f - m.smoothness, nv));
        float grazing = saturate(energy.y / max(energy.x, 1e-6f));
        F = lerp(m.specular, max(m.specular, m.glossyWeight), grazing);
    }

    // Remove exactly the probe previously added by DeferredOpaquePS.
    // A screen or BVH hit already resolves visibility in the sampled direction.
    // The surface blocking the distant probe can itself return radiance.
    // Keep only unresolved material cavities on that returned radiance.
    float3 unused, iblSpec;
    SampleIBLYcbcr(Tex10, i.uv, ViewportParams.xy, unused, iblSpec);
    float3 transmission = Tex7.SampleLevel(SampPoint, i.uv, 0).rgb;
    float shadow = Param2.z > 0.5f ? SunVisibility(transmission) : transmission.r;
    float envShadow = EnvironmentShadow(m.normal, Param1.xyz, shadow, Param2.x);
    float visibility = ReflectionVisibility(m, V, Tex8.SampleLevel(SampPoint, i.uv, 0));
    float3 probe = Param2.w > 0.5f ? ProbeSpecular(visibility, envShadow, iblSpec) : 0.0f;
    float3 traced = max(refl.rgb, 0.0f) * F * m.visibility;
    float weight = saturate(refl.a * Param0.x);
    return float4(base.rgb + (traced - min(base.rgb, probe)) * weight, base.a);
}

// ============================================================================
// Forward transparent pass (deferred opaque + forward transparent hybrid)
//
// Ray-MMD stores one shaded alpha layer in GB5..GB8, so overlapping
// transparent surfaces overwrite each other and the composite is a single
// lerp. This pass instead shades each transparent draw in forward order,
// evaluates its own sun/IBL/analytic lighting and writes premultiplied color
// plus coverage into a dedicated target. `TransparentCompositePS` then
// resolves the coverage over the already shaded opaque scene.
// ============================================================================

float ForwardSunShadow(float3 worldPos, float3 viewPos, float3 viewN, float3 lightDirV) {
    float dist = max(viewPos.z, 0.001f);
    float nl = saturate(dot(viewN, lightDirV));
    float bias = lerp(ShadowParams.x, ShadowParams.y, nl);
    float shadow = 1.0f;
    if (dist < CascadeSplits.x) {
        float4 lp = mul(float4(worldPos, 1.0f), CascadeViewProj[0]);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex6, suv, saturate(lp.z), ShadowParams.z, bias);
    } else if (dist < CascadeSplits.y) {
        float4 lp = mul(float4(worldPos, 1.0f), CascadeViewProj[1]);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex7, suv, saturate(lp.z), ShadowParams.z, bias * 1.5f);
    } else if (dist < CascadeSplits.z) {
        float4 lp = mul(float4(worldPos, 1.0f), CascadeViewProj[2]);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex8, suv, saturate(lp.z), ShadowParams.z, bias * 2.0f);
    } else if (dist < CascadeSplits.w) {
        float4 lp = mul(float4(worldPos, 1.0f), CascadeViewProj[3]);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Tex9, suv, saturate(lp.z), ShadowParams.z, bias * 2.5f);
    }
    return shadow;
}

void EvalForwardLight(MaterialParam m, float3 viewPos, float3 V, int index,
                      out float3 dOut, out float3 sOut) {
    dOut = 0.0f;
    sOut = 0.0f;
    if (LightFlags[index].x < 0.5f)
        return;
    float3 Lvec = LightPosRange[index].xyz - viewPos;
    float3 L = Lvec * rsqrt(max(dot(Lvec, Lvec), 1e-8f));
    int ltype = int(LightColorType[index].w);
    float atten = LocalLightFalloff(Lvec, LightPosRange[index].w, ltype,
                                   LightDirCone[index], LightParams[index].z);
    if (LightParams[index].w > 0.0f) {
        // No IES LUT binding in this pass: approximate with the polar falloff.
        float polar = dot(-L, LightDirCone[index].xyz);
        float shaped = 0.35f + 0.65f * saturate(polar * 0.5f + 0.5f) *
                                   (0.8f + 0.2f * cos(polar * 6.0f));
        atten *= lerp(1.0f, shaped, saturate(LightParams[index].w));
    }

    float lightShadow = 1.0f;
    if (LightFlags[index].y > 0.5f)
        lightShadow = AnalyticShadow(Tex10, Lvec, LightPosRange[index].w, LightDirCone[index],
                                     ltype, int(LightFlags[index].y) - 1, LightFlags[index].z,
                                     int(LightFlags[index].w));
    bool tracedGlass = int(Param1.w + 0.5f) == SHADINGMODELID_GLASS && TransparentMisc.w > 1.5f;
    IntegrateLocalLight(m, V, Lvec, LightColorType[index], LightDirCone[index],
                        LightParams[index].xy, atten, lightShadow, !tracedGlass, dOut, sOut);
}

float4 TransparentForwardPS(MeshVSOut i) : SV_TARGET0 {
    const SurfaceSample s = SampleSurface(i, true);
    if (s.modelId == SHADINGMODELID_GLASS && TransparentMisc.w > 0.5f) {
        if (TransparentMisc.w < 1.5f)
            return float4(min(i.viewPos.z, 65504.0f), 0.0f, 0.0f, 1.0f);
        float4 traced = Tex15.Load(int3(int2(i.pos.xy), 0));
        if (traced.a > 0.5f)
            return traced;
    }
    if (Param5.z > 0.5f && s.modelId == SHADINGMODELID_DEFAULT)
        return float4(srgb2linear(s.albedoSrgb) * s.alpha, 0.0f);

    MaterialParam m;
    m.glossyWeight = s.modelId == SHADINGMODELID_DEFAULT ? s.glossyWeight : 0.0f;
    m.albedo = srgb2linear(s.albedoSrgb) * (1.0f - m.glossyWeight);
    m.specular = s.f0;
    m.normal = s.normal;
    m.smoothness = s.smoothness;
    m.alpha = s.alpha;
    float4 layerAo = 1.0f;
    m.visibility = s.visibility;
    if (s.modelId != SHADINGMODELID_GLASS) {
        int3 pixel = int3(int2(i.pos.xy), 0);
        layerAo = Tex13.Load(pixel);
        layerAo.a = LayerVisibility(1.0f, i.viewPos.z, Tex12.Load(pixel).x, layerAo.a);
        m.visibility = min(s.visibility, layerAo.a);
    }
    m.customDataA = s.customA;
    m.customDataB = s.customB;
    m.linearDepth = max(i.viewPos.z, 0.01f);
    m.lightModel = s.modelId;
    // Mirror DecodeGbuffer(): non-default shading models pack f0.x into the
    // specular slot and the emissive intensity into customDataA.
    if (m.lightModel != SHADINGMODELID_DEFAULT) {
        m.specular = s.f0.xxx;
        if (m.lightModel == SHADINGMODELID_EMISSIVE)
            m.customDataA = s.emissiveIntensity;
    }

    float3 V = normalize(-i.viewPos);
    float3 L = normalize(SunDirIntensity.xyz);
    float3 sunColor = SunColorParams.rgb * SunDirIntensity.w;

    float3 color = 0.0f;
    float shadow = ForwardSunShadow(i.worldPos, i.viewPos, m.normal, L);
    float3 sunD, sunS;
    EvaluateSurfaceBRDF(m, m.normal, L, V, shadow, sunD, sunS);
    color += (sunD * m.albedo + sunS) * sunColor;

    float3 worldN = normalize(mul(float4(m.normal, 0.0f), MatAux0).xyz);
    float3 Rv = reflect(-V, m.normal);
    float3 worldR = normalize(mul(float4(Rv, 0.0f), MatAux0).xyz);
    float rough = SmoothnessToRoughness(m.smoothness);
    float3 F = ReflectionFresnel(m, dot(m.normal, V), true);
    float3 iblDiff, iblSpec;
    if (SkyParams.x > 0.0f) {
        SampleEnvironmentLobes(Tex11, SkyParams.x, SkyParams.y, SkyParams.z, uint(SkyParams.w),
                               worldN, worldR, rough, F, iblDiff, iblSpec);
    } else {
        AnalyticLobes(SkyZenith, SkyHorizon.rgb, SkyGround.rgb, worldN, worldR, rough, F, iblDiff, iblSpec);
    }
    color += iblDiff * m.albedo * m.visibility + iblSpec * ReflectionVisibility(m, V, layerAo);

    [loop]
    for (int li = 0; li < 4; ++li) {
        float3 d, sp;
        EvalForwardLight(m, i.viewPos, V, li, d, sp);
        color += d * m.albedo + sp;
    }

    if (m.lightModel == SHADINGMODELID_EMISSIVE)
        color += m.customDataB * m.customDataA;

    float alpha = s.alpha;
    // MMD additive ("Add") layers contribute premultiplied light and no
    // coverage; the composite then adds them over the shaded scene instead of
    // blending them in front of it.
    if (Param5.z > 0.5f)
        return float4(color * alpha, 0.0f);
    if (m.lightModel == SHADINGMODELID_GLASS) {
        float2 refUv = saturate(i.pos.xy * ViewportParams.xy + m.normal.xy * m.customDataA * 0.04f);
        float3 background = Tex12.SampleLevel(SampLinear, refUv, 0).rgb +
                            Tex13.SampleLevel(SampLinear, refUv, 0).rgb;
        float3 dielectric = max(0.02f, m.albedo);
        float3 fresnel = FresnelSchlick(m.specular, saturate(dot(m.normal, V)));
        float3 glass = lerp(background * dielectric, color, saturate(fresnel * alpha));
        // Fully replaces the background: refraction cannot sample the layers
        // drawn before it, so it composites once against the opaque scene.
        return float4(glass, 1.0f);
    }
    return float4(color * alpha, alpha);
}

// Resolve the forward transparent target over the shaded opaque scene, then
// apply opaque emissive and atmospheric fog exactly like the deferred
// transparent composite did.
float4 TransparentCompositePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 trans = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 opaque = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float3 scn = Tex4.SampleLevel(SampPoint, i.uv, 0).rgb;

    float3 background = (gb4.x > 0.0f) ? (opaque.rgb + scn) : scn;
    float3 color = background * (1.0f - saturate(trans.a)) + trans.rgb;

    int opModel = (int)floor(gb4.w + 1e-4f);
    float3 emissive0 = (gb4.x > 0.0f && opModel == SHADINGMODELID_EMISSIVE) ? (gb3.yzw * gb4.y)
                                                                           : 0.0f;
    // A traced endpoint already contains the emission behind the glass.
    color += emissive0 * (1.0f - saturate(trans.a));

    if (Param2.z > 0.5f) {
        float4 fog = Tex5.SampleLevel(SampPoint, i.uv, 0);
        color = color * exp(-fog.a) + fog.rgb;
    }
    return float4(max(color, 0.0f), (gb4.x > 0.0f) ? opaque.a : 0.0f);
}
