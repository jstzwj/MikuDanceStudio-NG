// MikuDanceStudio-NG Portable Ray-MMD Stage 3 Pixel Shaders (HLSL SM6.0 / SPIR-V 1.3)
// Passes 15 - 19: Hexagonal Bokeh DOF, Eye Adaptation, HDR Glare/Bloom/Streaks/Ghost,
// Chromatic Dispersion/Color Grading/Filmic Tonemappers, Anti-Aliasing (FXAA/TAA/SMAA), Copy.

#include "ray_common.hlsli"

// ============================================================================
// STAGE 3: Passes 15 - 19
// ============================================================================

// 15. Hexagonal Bokeh Depth of Field (Shader/PostProcessHexDOF.fxsub)
float4 BokehCoCPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 shaded = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float depth = Tex1.SampleLevel(SampPoint, i.uv, 0).x;
    if (depth <= 0.0f)
        depth = Param0.w;
    float delta = (depth - Param0.x) / max(Param0.y, 0.1f);
    float coc = clamp(delta * Param0.z, -1.0f, 1.0f);
    return float4(shaded.rgb, coc);
}

struct HexBlurOut {
    float4 diag0 : SV_TARGET0;
    float4 diag1 : SV_TARGET1;
};

HexBlurOut BokehHexBlur1PS(FullscreenVSOut i) {
    HexBlurOut o;
    float4 center = Tex0.SampleLevel(SampLinear, i.uv, 0);
    float rad = abs(center.a) * Param0.z;
    float2 d0 = float2(0.0f, 1.0f) * ViewportParams.xy * rad;
    float2 d1 = float2(-0.8660254f, -0.5f) * ViewportParams.xy * rad;
    float4 sum0 = center, sum1 = center;
    float w0 = 1.0f, w1 = 1.0f;
    [unroll]
    for (int k = 1; k <= 4; ++k) {
        float t = (float)k / 4.0f;
        float4 s0 = Tex0.SampleLevel(SampLinear, saturate(i.uv + d0 * t), 0);
        float cw0 = saturate(abs(s0.a) * 4.0f + 0.1f);
        sum0 += s0 * cw0; w0 += cw0;
        float4 s1 = Tex0.SampleLevel(SampLinear, saturate(i.uv + d1 * t), 0);
        float cw1 = saturate(abs(s1.a) * 4.0f + 0.1f);
        sum1 += s1 * cw1; w1 += cw1;
    }
    o.diag0 = sum0 / w0;
    o.diag1 = sum1 / w1;
    return o;
}

float4 BokehHexGatherPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 sharp = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 b0 = Tex1.SampleLevel(SampLinear, i.uv, 0);
    float4 b1 = Tex2.SampleLevel(SampLinear, i.uv, 0);
    float rad = abs(sharp.a) * Param0.z;
    float2 d2 = float2(0.8660254f, -0.5f) * ViewportParams.xy * rad;
    float3 sum = (b0.rgb + b1.rgb) * 0.5f;
    [unroll]
    for (int k = 1; k <= 4; ++k) {
        float t = (float)k / 4.0f;
        sum += (Tex1.SampleLevel(SampLinear, saturate(i.uv + d2 * t), 0).rgb +
                Tex2.SampleLevel(SampLinear, saturate(i.uv + d2 * t), 0).rgb) * 0.5f;
    }
    float3 hexColor = sum / 5.0f;
    float blend = smoothstep(0.05f, 0.65f, abs(sharp.a));
    return float4(lerp(sharp.rgb, hexColor, blend), sharp.a);
}

// 16. Eye Adaptation / Auto Exposure (Shader/PostProcessEyeAdaptation.fxsub)
float4 EyeLogLumPS(FullscreenVSOut i) : SV_TARGET0 {
    float3 c = Tex0.SampleLevel(SampLinear, i.uv, 0).rgb;
    float lum = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    float logL = clamp(log2(max(lum, 1e-4f)), -8.0f, 8.0f);
    return float4(logL, logL, logL, 1.0f);
}

float4 EyeAdaptPS(FullscreenVSOut i) : SV_TARGET0 {
    float sum = 0.0f;
    sum += Tex0.SampleLevel(SampLinear, float2(0.125f, 0.125f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.375f, 0.125f), 0).r +
           Tex0.SampleLevel(SampLinear, float2(0.625f, 0.125f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.875f, 0.125f), 0).r;
    sum += Tex0.SampleLevel(SampLinear, float2(0.125f, 0.375f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.375f, 0.375f), 0).r +
           Tex0.SampleLevel(SampLinear, float2(0.625f, 0.375f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.875f, 0.375f), 0).r;
    sum += Tex0.SampleLevel(SampLinear, float2(0.125f, 0.625f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.375f, 0.625f), 0).r +
           Tex0.SampleLevel(SampLinear, float2(0.625f, 0.625f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.875f, 0.625f), 0).r;
    sum += Tex0.SampleLevel(SampLinear, float2(0.125f, 0.875f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.375f, 0.875f), 0).r +
           Tex0.SampleLevel(SampLinear, float2(0.625f, 0.875f), 0).r + Tex0.SampleLevel(SampLinear, float2(0.875f, 0.875f), 0).r;
    float avgLum = exp2(sum / 16.0f);
    float targetExposure = clamp(Param0.x / max(avgLum, 0.02f), Param0.y, Param0.z);
    float prevExposure = Tex1.SampleLevel(SampPoint, float2(0.5f, 0.5f), 0).r;
    if (prevExposure <= 0.0f || Param0.w >= 0.999f)
        return float4(targetExposure, targetExposure, targetExposure, 1.0f);
    float adapted = lerp(prevExposure, targetExposure, saturate(Param0.w));
    return float4(adapted, adapted, adapted, 1.0f);
}

// 17. HDR Glare, Multi-Level Bloom, Star Streaks & Lens Ghost
float4 GlareDetectionPS(FullscreenVSOut i) : SV_TARGET0 {
    float3 c = max(Tex0.SampleLevel(SampLinear, i.uv, 0).rgb * Param0.y, 0.0f);
    float lum = max(c.r, max(c.g, c.b));
    float soft = saturate((lum - Param0.x + Param0.z) / max(2.0f * Param0.z, 1e-4f));
    float contrib = max(lum - Param0.x, 0.0f) + soft * soft * Param0.z * 0.5f;
    float3 bright = c * (contrib / max(lum, 1e-4f)) * Param0.w;
    return float4(min(bright, 32.0f), 1.0f);
}

float4 StarStreakPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 stepUv = Param0.xy;
    float atten = Param0.z;
    float3 sum = 0.0f;
    float w = 1.0f, wsum = 0.0f;
    [unroll]
    for (int s = 0; s < 4; ++s) {
        sum += Tex0.SampleLevel(SampLinear, saturate(i.uv + stepUv * (float)s), 0).rgb * w;
        sum += Tex0.SampleLevel(SampLinear, saturate(i.uv - stepUv * (float)s), 0).rgb * w;
        wsum += 2.0f * w;
        w *= atten;
    }
    return float4(sum / max(wsum, 1e-4f) * Param1.rgb, 1.0f);
}

float4 GhostGlareCompPS(FullscreenVSOut i) : SV_TARGET0 {
    float3 b1 = Tex0.SampleLevel(SampLinear, i.uv, 0).rgb;
    float3 b2 = Tex1.SampleLevel(SampLinear, i.uv, 0).rgb;
    float3 b3 = Tex2.SampleLevel(SampLinear, i.uv, 0).rgb;
    float3 streak = Tex3.SampleLevel(SampLinear, i.uv, 0).rgb;
    float2 ghostUv = 1.0f - i.uv;
    float2 centerVec = ghostUv - 0.5f;
    float radial = pow(saturate(1.0f - length(centerVec) * 1.6f), 2.0f);
    float3 ghost;
    ghost.r = Tex1.SampleLevel(SampLinear, saturate(ghostUv + centerVec * 0.04f), 0).r;
    ghost.g = Tex1.SampleLevel(SampLinear, saturate(ghostUv), 0).g;
    ghost.b = Tex1.SampleLevel(SampLinear, saturate(ghostUv - centerVec * 0.04f), 0).b;
    float3 total = b1 * 0.45f + b2 * 0.35f + b3 * 0.20f + streak * Param0.x + ghost * radial * Param0.y;
    return float4(total * Param1.rgb, 1.0f);
}

// 18. Chromatic Dispersion, Color Grading & 7 Filmic Tonemappers
float3 ColorTemperatureToRGB(float kelvin) {
    float temp = clamp(kelvin, 1000.0f, 40000.0f) / 100.0f;
    float r, g, b;
    if (temp <= 66.0f) {
        r = 1.0f;
        g = saturate((99.4708f * log(max(temp, 1.0f)) - 161.11957f) / 255.0f);
        b = (temp <= 19.0f) ? 0.0f : saturate((138.51773f * log(max(temp - 10.0f, 1.0f)) - 305.0448f) / 255.0f);
    } else {
        r = saturate(329.69873f * pow(temp - 60.0f, -0.13320476f) / 255.0f);
        g = saturate(288.12217f * pow(temp - 60.0f, -0.07551485f) / 255.0f);
        b = 1.0f;
    }
    return float3(r, g, b);
}

float3 TonemapCurve(float3 x, int op) {
    x = max(x, 0.0f);
    if (op == 0) {
        return saturate(x);
    } else if (op == 1) {
        return x / (1.0f + x);
    } else if (op == 2 || op == 3) {
        float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
        float W = (op == 2) ? 4.0f : 8.0f;
        float3 curr = ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
        float whiteScale = 1.0f / (((W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F)) - E / F);
        return saturate(curr * whiteScale);
    } else if (op == 4) {
        float4 vh = float4(x, 4.0f);
        float4 va = 1.425f * vh + 0.05f;
        float4 vf = (vh * va + 0.004f) / (vh * (va + 0.55f) + 0.0491f) - 0.0821f;
        return saturate(vf.rgb / max(vf.www, 1e-4f));
    } else if (op == 5) {
        return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
    } else {
        float A = -2.5f, B = 0.45f;
        return saturate(1.0f - exp(A * pow(x, B)));
    }
}

float4 HDRTonemappingPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 centered = i.uv - 0.5f;
    float disp = Param0.z * dot(centered, centered);
    float3 hdr;
    hdr.r = Tex0.SampleLevel(SampLinear, saturate(i.uv + centered * disp), 0).r;
    hdr.g = Tex0.SampleLevel(SampLinear, i.uv, 0).g;
    hdr.b = Tex0.SampleLevel(SampLinear, saturate(i.uv - centered * disp), 0).b;

    float3 bloom = Tex1.SampleLevel(SampLinear, i.uv, 0).rgb * Param0.y;
    hdr += bloom;

    float autoExp = (Param3.w > 0.5f) ? Tex2.SampleLevel(SampPoint, float2(0.5f, 0.5f), 0).r : 1.0f;
    hdr *= Param0.x * autoExp;

    float dist2 = dot(centered, centered) * 4.0f;
    hdr *= saturate(1.0f - Param0.w * dist2 * 0.45f);

    float3 wb = ColorTemperatureToRGB(6600.0f) / max(ColorTemperatureToRGB(Param2.x), 1e-3f);
    hdr *= wb;

    hdr = max(hdr * (1.0f + Param3.xyz), 0.0f);

    float lumaLin = dot(hdr, float3(0.2126f, 0.7152f, 0.0722f));
    hdr = max(lerp(lumaLin.xxx, hdr, Param1.y), 0.0f);
    hdr = pow(max(hdr, 1e-5f), Param1.x);

    int op = (int)(Param1.w + 0.5f);
    float3 ldr = TonemapCurve(hdr, op);
    ldr = linear2srgb(pow(max(ldr, 1e-5f), Param1.z));

    float lumaSrgb = dot(ldr, float3(0.299f, 0.587f, 0.114f));
    return float4(ldr, lumaSrgb);
}

// 19. Anti-Aliasing: FXAA / TAA (with 3x3 YCoCg Variance Clipping) + 3-Pass LUT SMAA
float3 RgbToYCoCg(float3 c) {
    return float3(
        0.25f * c.r + 0.5f * c.g + 0.25f * c.b,
        0.5f * c.r - 0.5f * c.b,
        -0.25f * c.r + 0.5f * c.g - 0.25f * c.b);
}

float3 YCoCgToRgb(float3 y) {
    float tmp = y.x - y.z;
    return saturate(float3(tmp + y.y, y.x + y.z, tmp - y.y));
}

float4 AntiAliasingPS(FullscreenVSOut i) : SV_TARGET0 {
    int mode = (int)(Param0.x + 0.5f);
    float4 cM = Tex0.SampleLevel(SampLinear, i.uv, 0);
    if (mode == 0)
        return float4(cM.rgb, 1.0f);

    float2 rcpFrame = ViewportParams.xy;
    if (mode == 6) {
        // Cross-frame TAA with 3x3 YCoCg neighborhood variance clipping
        float3 m1 = 0.0f;
        float3 m2 = 0.0f;
        [unroll]
        for (int dy = -1; dy <= 1; ++dy) {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx) {
                float3 s = RgbToYCoCg(Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(dx, dy) * rcpFrame), 0).rgb);
                m1 += s;
                m2 += s * s;
            }
        }
        float3 mean = m1 / 9.0f;
        float3 sigma = sqrt(max(m2 / 9.0f - mean * mean, 0.0f));
        float3 nMin = mean - sigma * 1.25f;
        float3 nMax = mean + sigma * 1.25f;
        float3 histRgb = Tex1.SampleLevel(SampLinear, saturate(i.uv + Param1.xy), 0).rgb;
        float3 histClipped = YCoCgToRgb(clamp(RgbToYCoCg(histRgb), nMin, nMax));
        return float4(lerp(cM.rgb, histClipped, saturate(Param0.w)), 1.0f);
    }

    float lM = cM.a;
    float lN = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(0.0f, -rcpFrame.y)), 0).a;
    float lS = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(0.0f,  rcpFrame.y)), 0).a;
    float lW = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-rcpFrame.x, 0.0f)), 0).a;
    float lE = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2( rcpFrame.x, 0.0f)), 0).a;

    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;

    if (range < max(Param0.z, lMax * Param0.y))
        return float4(cM.rgb, 1.0f);

    float lNW = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-rcpFrame.x, -rcpFrame.y)), 0).a;
    float lNE = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2( rcpFrame.x, -rcpFrame.y)), 0).a;
    float lSW = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-rcpFrame.x,  rcpFrame.y)), 0).a;
    float lSE = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2( rcpFrame.x,  rcpFrame.y)), 0).a;

    float2 dir;
    dir.x = -((lNW + lNE) - (lSW + lSE));
    dir.y =  ((lNW + lSW) - (lNE + lSE));
    float dirReduce = max((lNW + lNE + lSW + lSE) * (0.25f * 0.25f), 1.0f / 128.0f);
    float rcpDirMin = 1.0f / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    float spanMax = (mode >= 2 && mode <= 5) ? 12.0f : 8.0f;
    dir = clamp(dir * rcpDirMin, -spanMax, spanMax) * rcpFrame;

    float3 rgbA = 0.5f * (
        Tex0.SampleLevel(SampLinear, saturate(i.uv + dir * (1.0f / 3.0f - 0.5f)), 0).rgb +
        Tex0.SampleLevel(SampLinear, saturate(i.uv + dir * (2.0f / 3.0f - 0.5f)), 0).rgb);
    float3 rgbB = rgbA * 0.5f + 0.25f * (
        Tex0.SampleLevel(SampLinear, saturate(i.uv + dir * -0.5f), 0).rgb +
        Tex0.SampleLevel(SampLinear, saturate(i.uv + dir *  0.5f), 0).rgb);
    float lB = dot(rgbB, float3(0.299f, 0.587f, 0.114f));
    float3 aa = (lB < lMin || lB > lMax) ? rgbA : rgbB;
    return float4(aa, 1.0f);
}

// 19a. True 3-Pass SMAA Pass 1: Color/Luma Edge Detection -> RG8 (x=left edge, y=top edge)
float4 SMAAEdgeDetectionPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 rcp = ViewportParams.xy;
    float thresh = max(Param0.x, 0.02f);
    float3 c = Tex0.SampleLevel(SampPoint, i.uv, 0).rgb;
    float3 cL = Tex0.SampleLevel(SampPoint, saturate(i.uv + float2(-rcp.x, 0.0f)), 0).rgb;
    float3 cT = Tex0.SampleLevel(SampPoint, saturate(i.uv + float2(0.0f, -rcp.y)), 0).rgb;
    float3 cR = Tex0.SampleLevel(SampPoint, saturate(i.uv + float2( rcp.x, 0.0f)), 0).rgb;
    float3 cB = Tex0.SampleLevel(SampPoint, saturate(i.uv + float2(0.0f,  rcp.y)), 0).rgb;

    float dL = max(abs(c.r - cL.r), max(abs(c.g - cL.g), abs(c.b - cL.b)));
    float dT = max(abs(c.r - cT.r), max(abs(c.g - cT.g), abs(c.b - cT.b)));
    float2 edges = step(thresh.xx, float2(dL, dT));
    if (dot(edges, float2(1.0f, 1.0f)) == 0.0f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    // Local contrast adaptation (Jimenez SMAA 1x)
    float dR = max(abs(c.r - cR.r), max(abs(c.g - cR.g), abs(c.b - cR.b)));
    float dB = max(abs(c.r - cB.r), max(abs(c.g - cB.g), abs(c.b - cB.b)));
    float maxDelta = max(max(dL, dT), max(dR, dB));
    edges *= step(maxDelta * 0.5f, float2(dL, dT));
    return float4(edges, 0.0f, 1.0f);
}

// 19b. True 3-Pass SMAA Pass 2: Blending Weight Calculation using AreaTex (Tex1) & SearchTex (Tex2)
float SmaaSearchAxis(Texture2D edgeTex, float2 uv, float2 dir, int maxSteps, bool horizontal) {
    float dist = 0.0f;
    [loop]
    for (int s = 1; s <= maxSteps; ++s) {
        float2 e = edgeTex.SampleLevel(SampLinear, saturate(uv + dir * (float)s), 0).rg;
        float active = horizontal ? e.g : e.r;
        if (active < 0.5f) {
            float sub = Tex2.SampleLevel(SampLinear, float2(active, horizontal ? e.r : e.g), 0).r;
            dist += sub;
            break;
        }
        dist += 1.0f;
    }
    return dist;
}

float4 SMAABlendingWeightPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 rcp = ViewportParams.xy;
    int maxSteps = clamp((int)(Param0.y + 0.5f), 4, 24);
    float2 e = Tex0.SampleLevel(SampPoint, i.uv, 0).rg;
    float4 weights = 0.0f;

    if (e.g > 0.0f) {
        // Horizontal edge (blend vertically with top/bottom)
        float dLeft = SmaaSearchAxis(Tex0, i.uv, float2(-rcp.x, 0.0f), maxSteps, true);
        float dRight = SmaaSearchAxis(Tex0, i.uv, float2( rcp.x, 0.0f), maxSteps, true);
        float2 eL = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-(dLeft + 0.5f) * rcp.x, -0.25f * rcp.y)), 0).rg;
        float2 eR = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2( (dRight + 0.5f) * rcp.x, -0.25f * rcp.y)), 0).rg;
        float u = saturate((dLeft + 0.5f) / max(dLeft + dRight + 1.0f, 1.0f));
        float v = saturate((eL.r * 0.5f + eR.r * 0.5f) * 0.75f + 0.125f);
        float2 area = Tex1.SampleLevel(SampLinear, float2(u, v), 0).rg;
        weights.rg = area * saturate((dLeft + dRight) / 2.0f);
    }
    if (e.r > 0.0f) {
        // Vertical edge (blend horizontally with left/right)
        float dUp = SmaaSearchAxis(Tex0, i.uv, float2(0.0f, -rcp.y), maxSteps, false);
        float dDown = SmaaSearchAxis(Tex0, i.uv, float2(0.0f,  rcp.y), maxSteps, false);
        float2 eU = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-0.25f * rcp.x, -(dUp + 0.5f) * rcp.y)), 0).rg;
        float2 eD = Tex0.SampleLevel(SampLinear, saturate(i.uv + float2(-0.25f * rcp.x,  (dDown + 0.5f) * rcp.y)), 0).rg;
        float u = saturate((dUp + 0.5f) / max(dUp + dDown + 1.0f, 1.0f));
        float v = saturate((eU.g * 0.5f + eD.g * 0.5f) * 0.75f + 0.125f);
        float2 area = Tex1.SampleLevel(SampLinear, float2(u, v), 0).rg;
        weights.ba = area * saturate((dUp + dDown) / 2.0f);
    }
    return weights;
}

// 19c. True 3-Pass SMAA Pass 3: Neighborhood Blending
float4 SMAANeighborhoodBlendPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 rcp = ViewportParams.xy;
    float4 a;
    a.x = Tex1.SampleLevel(SampPoint, saturate(i.uv + float2(rcp.x, 0.0f)), 0).a; // right
    a.y = Tex1.SampleLevel(SampPoint, saturate(i.uv + float2(0.0f, rcp.y)), 0).g; // bottom
    a.wz = Tex1.SampleLevel(SampPoint, i.uv, 0).xz;                               // left, top

    float4 c = Tex0.SampleLevel(SampLinear, i.uv, 0);
    if (dot(a, float4(1.0f, 1.0f, 1.0f, 1.0f)) < 1e-5f)
        return float4(c.rgb, 1.0f);

    bool horiz = max(a.x, a.z) > max(a.y, a.w);
    float4 blendingOffset = float4(0.0f, a.y, 0.0f, a.w);
    float2 blendingWeight = a.yw;
    if (horiz) {
        blendingOffset = float4(a.x, 0.0f, a.z, 0.0f);
        blendingWeight = a.xz;
    }
    blendingWeight /= max(dot(blendingWeight, float2(1.0f, 1.0f)), 1e-5f);
    float3 cPos = Tex0.SampleLevel(SampLinear, saturate(i.uv + blendingOffset.xy * rcp), 0).rgb;
    float3 cNeg = Tex0.SampleLevel(SampLinear, saturate(i.uv - blendingOffset.zw * rcp), 0).rgb;
    float3 res = cPos * blendingWeight.x + cNeg * blendingWeight.y;
    return float4(res, 1.0f);
}

// Helper: simple copy/passthrough for staging targets
float4 CopyPS(FullscreenVSOut i) : SV_TARGET0 {
    return Tex0.SampleLevel(SampPoint, i.uv, 0);
}
