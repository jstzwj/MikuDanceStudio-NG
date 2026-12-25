// MikuDanceStudio-NG Portable Ray-MMD Stage 1 Pixel Shaders (HLSL SM6.0 / SPIR-V 1.3)
// Passes 1 - 8: Forward Sky/Mesh, Dual 4-MRT G-Buffer, PSSM Cascades, SSAO Visibility,
// IBL Sky Lighting Probe, Multi-Light Analytic & Finite Area Lights, Volumetric Fog, Outline.

#include "ray_common.hlsli"
#include "ray_environment.hlsli"
#include "ray_analytic_light.hlsli"

// ============================================================================
// STAGE 1: Passes 1 - 8
// ============================================================================

// 1a. Forward Sky Background (Analytic Dome OR Equirectangular RGBM HDR Skybox)
float4 ForwardSkyPS(FullscreenVSOut i) : SV_TARGET0 {
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = normalize(float3(ndc * Param4.xy, 1.0f));
    float3 worldRay = normalize(mul(float4(viewRay, 0.0f), MatAux0).xyz);
    if (Param3.x > 0.0f)
        return float4(SampleEquirectHdr(Tex0, worldRay, Param3.x, Param3.y, Param3.z, uint(Param3.w)), 1.0f);
    return float4(AnalyticSky(worldRay.y, Param0, Param1.rgb, Param2.rgb), 1.0f);
}

// 1b. Forward Base MatCap Mesh (Main/main.fx)
float4 ForwardMeshPS(MeshVSOut i) : SV_TARGET0 {
    float4 texSample = Tex0.SampleLevel(SampLinearWrap, i.uv, 0);
    float alpha = texSample.a * Param0.w;
    clip(alpha - 0.999f);
    float3 n = normalize(i.viewNormal);
    float2 mcUv = n.xy * 0.5f + 0.5f;
    mcUv.y = 1.0f - mcUv.y;
    float3 matcap = Tex1.SampleLevel(SampLinear, mcUv, 0).rgb * Param1.x;
    return float4(matcap, 0.0f);
}

// 2. Dual 4-MRT G-Buffer (Materials/material_2.0.fx)
struct GBufferOut {
    float4 mrt0 : SV_TARGET0;
    float4 mrt1 : SV_TARGET1;
    float4 mrt2 : SV_TARGET2;
    float4 mrt3 : SV_TARGET3;
};

GBufferOut BuildGBufferPixel(MeshVSOut i, bool isAlphaPass) {
    const SurfaceSample s = SampleSurface(i, isAlphaPass);

    GBufferOut o;
    o.mrt0 = float4(s.albedoSrgb, s.smoothness);
    o.mrt1 = float4(EncodeNormal(s.normal), s.customA);
    // F0 alone cannot distinguish a dark metal from a dielectric.
    if (s.modelId == SHADINGMODELID_DEFAULT)
        o.mrt2 = float4(s.f0, s.glossyWeight);
    else
        o.mrt2 = float4(s.f0.x, s.customB);
    float packedModel = isAlphaPass
        ? ((float)s.modelId + saturate(s.alpha) * MAX_FRACTIONAL_8_BIT)
        : ((float)s.modelId + MAX_FRACTIONAL_8_BIT);
    o.mrt3 = float4(max(i.viewPos.z, 0.01f), s.emissiveIntensity, s.visibility, packedModel);
    return o;
}

GBufferOut GBufferOpaquePS(MeshVSOut i) {
    return BuildGBufferPixel(i, false);
}

GBufferOut GBufferAlphaPS(MeshVSOut i) {
    return BuildGBufferPixel(i, true);
}

// 3. PSSM Cascade Depth (Shadow/PSSM1..4.fx)
float4 PSSMCascadePS(MeshVSOut i) : SV_TARGET0 {
    float4 baseTex = Tex0.SampleLevel(SampLinearWrap, i.uv, 0);
    float alpha = baseTex.a * Param0.w;
    // Param0.z selects the caster alpha policy: 0 = legacy binary cutout at 1%,
    // 1 = 4x4 Bayer dither so semi-transparent casters keep partial coverage.
    float threshold = Param0.z > 0.5f ? Bayer4x4(i.pos.xy) : 0.01f;
    clip(alpha - threshold);
    float linearZ = saturate((i.viewPos.z - Param0.x) / max(Param0.y - Param0.x, 1e-3f));
    return float4(linearZ, linearZ, linearZ, 1.0f);
}

// 4. SSAO Visibility Mask
float4 SSAOVisibilityPS(MeshVSOut i) : SV_TARGET0 {
    float4 baseTex = Tex0.SampleLevel(SampLinearWrap, i.uv, 0);
    clip(baseTex.a * Param0.w - 0.01f);
    float vis = saturate(Param0.x);
    return float4(vis, vis, vis, vis);
}

// 5. IBL Sky Lighting Probe (Shader/ibl.fxsub + skylighting.fxsub)
float4 PackIBLYcbcr(float3 diff, float3 spec, float2 pixelPos) {
    float3 yd = EncodeYcbcr(diff);
    float3 ys = EncodeYcbcr(spec);
    bool even = fmod(floor(pixelPos.x) + floor(pixelPos.y), 2.0f) < 0.5f;
    return float4(yd.x, even ? yd.y : yd.z, ys.x, even ? ys.y : ys.z);
}

float4 IBLProbeSinglePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb1 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb2 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f)
        return float4(0.0f, MIDPOINT_8_BIT, 0.0f, MIDPOINT_8_BIT);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = normalize(float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f));
    float2 pix = floor(i.uv * ViewportParams.zw);

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    if (m.alpha <= 1e-4f)
        return float4(0.0f, MIDPOINT_8_BIT, 0.0f, MIDPOINT_8_BIT);
    float3 V = -viewRay;
    float3 worldN = normalize(mul(float4(m.normal, 0.0f), MatAux0).xyz);
    float3 R = reflect(-V, m.normal);
    float3 worldR = normalize(mul(float4(R, 0.0f), MatAux0).xyz);
    float rough = SmoothnessToRoughness(m.smoothness);
    float3 diff;
    float3 spec;
    float3 F = FresnelSchlick(m.specular, saturate(dot(m.normal, V)));
    if (Param4.z > 0.0f) {
        SampleEnvironmentLobes(Tex4, Param4.z, Param4.w, Param5.x, uint(Param5.y),
                               worldN, worldR, rough, F, diff, spec);
    } else {
        AnalyticLobes(Param0, Param1.rgb, Param2.rgb, worldN, worldR, rough, F, diff, spec);
    }
    return PackIBLYcbcr(diff, spec, pix);
}

// 6. Multi-Light Analytic & Finite Area Lights (Lighting/*)
void EvalAnalyticLight(MaterialParam m, float3 viewPos, float3 V, out float3 dOut, out float3 sOut) {
    float3 Lvec = Param0.xyz - viewPos;
    float3 L = Lvec * rsqrt(max(dot(Lvec, Lvec), 1e-8f));
    int ltype = int(Param1.w);
    float atten = LocalLightFalloff(Lvec, Param0.w, ltype, Param2, Param3.z);
    if (Param5.y > 0.5f) {
        // Sample 1D/2D IES angular intensity LUT (Tex6, U = polar angle / pi)
        float3 lDir = Param2.xyz;
        float cosTheta = clamp(dot(-L, lDir), -1.0f, 1.0f);
        float u = acos(cosTheta) * INV_PI;
        float iesVal = Tex6.SampleLevel(SampLinear, float2(u, 0.5f), 0).r;
        atten *= lerp(1.0f, iesVal, saturate(Param3.w > 0.0f ? Param3.w : 1.0f));
    } else if (Param3.w > 0.0f) {
        float polar = dot(-L, Param2.xyz);
        atten *= lerp(1.0f, 0.35f + 0.65f * saturate(polar * 0.5f + 0.5f) * (0.8f + 0.2f * cos(polar * 6.0f)), Param3.w);
    }

    float lightShadow = 1.0f;
    if (Param5.x > 0.5f)
        lightShadow = AnalyticShadow(Tex5, Lvec, Param0.w, Param2, ltype, int(Param4.z), Param5.z, int(Param5.w));

    IntegrateLocalLight(m, V, Lvec, Param1, Param2, Param3.xy, atten, lightShadow, dOut, sOut);
}

struct MultiLightOpaqueOut {
    float4 diffLight : SV_TARGET0;
    float4 specLight : SV_TARGET1;
};

MultiLightOpaqueOut MultiLightOpaquePS(FullscreenVSOut i) {
    MultiLightOpaqueOut o;
    o.diffLight = 0.0f;
    o.specLight = 0.0f;
    float4 gb4 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f)
        return o;
    float4 gb1 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb2 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex2.SampleLevel(SampPoint, i.uv, 0);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f);
    float3 V = normalize(-viewRay);

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float3 viewPos = viewRay * m.linearDepth;
    float3 d, s;
    m.visibility = min(m.visibility, Tex4.SampleLevel(SampPoint, i.uv, 0).a);
    EvalAnalyticLight(m, viewPos, V, d, s);
    o.diffLight = float4(d, 0.0f);
    o.specLight = float4(s, 0.0f);
    return o;
}

float4 MultiLightAlphaPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb8 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    if (gb8.x <= 0.0f)
        return 0.0f;
    float4 gb5 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb6 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb7 = Tex2.SampleLevel(SampPoint, i.uv, 0);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f);
    float3 V = normalize(-viewRay);

    MaterialParam ma;
    DecodeGbuffer(gb5, gb6, gb7, gb8, ma);
    if (ma.alpha <= 1e-4f)
        return 0.0f;
    float3 viewPos = viewRay * ma.linearDepth;
    float3 d, s;
    ma.visibility = LayerVisibility(ma.visibility, ma.linearDepth, Tex7.SampleLevel(SampPoint, i.uv, 0).x,
                                    Tex4.SampleLevel(SampPoint, i.uv, 0).a);
    EvalAnalyticLight(ma, viewPos, V, d, s);
    return float4(d * ma.albedo * (1.0f - ma.glossyWeight) + s, 0.0f);
}

// 7. Volumetric & Atmospheric Fog (Fog/* + PhaseFunctions.fxsub)
float HenyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * PI * pow(max(1.0f + g2 - 2.0f * g * cosTheta, 1e-4f), 1.5f));
}

float4 VolumetricFogPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb4 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float linearDepth = (gb4.x > 0.0f) ? gb4.x : Param0.w;
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param3.x, ndc.y * Param3.y, 1.0f) * linearDepth;
    float3 worldPos = mul(float4(viewPos, 1.0f), MatAux0).xyz;
    float3 camWorldPos = MatAux0[3].xyz;
    float3 rayDir = normalize(worldPos - camWorldPos);
    float dist = min(length(worldPos - camWorldPos), Param0.w);

    float density = Param0.x;
    float heightFalloff = Param0.y;
    float baseHeight = Param0.z;
    float h0 = camWorldPos.y - baseHeight;
    float opticalDepth = density * exp(-h0 * heightFalloff) * dist;
    if (abs(rayDir.y * heightFalloff) > 1e-3f) {
        float k = rayDir.y * heightFalloff;
        opticalDepth = density * exp(-h0 * heightFalloff) * (1.0f - exp(-k * dist)) / k;
    }
    opticalDepth = clamp(opticalDepth, 0.0f, 8.0f);
    float phase = HenyeyGreenstein(dot(rayDir, -normalize(Param2.xyz)), Param2.w);
    float3 fogColor = Param1.rgb * (1.0f + Param1.w * phase);
    float3 inscatter = fogColor * (1.0f - exp(-opticalDepth));
    return float4(inscatter, opticalDepth);
}

// 8. Backface Extruded Outline (Outline/Fixed Color/outline.fx)
float4 OutlinePS(MeshVSOut i) : SV_TARGET0 {
    return float4(Param0.rgb, saturate(Param1.x));
}

// Per-pixel rigid + skinned/morphed motion vectors for SVGF temporal reprojection.
// Outputs (prevUv - currUv, prevViewZ, validFlag).
float4 MotionVectorPS(MeshVSOut i) : SV_TARGET0 {
    float alpha = Tex0.SampleLevel(SampLinearWrap, i.uv, 0).a * Param0.w;
    clip(alpha - 0.999f);
    float prevW = i.worldPos.z;
    float prevViewZ = i.viewPos.x;
    if (prevW <= 1e-4f || prevViewZ <= 1e-4f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 currUv = i.pos.xy * ViewportParams.xy;
    float2 prevNdc = i.worldPos.xy / prevW;
    float2 prevUv = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
    return float4(prevUv - currUv, prevViewZ, 1.0f);
}
