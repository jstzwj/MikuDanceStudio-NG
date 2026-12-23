// MikuDanceStudio-NG Portable Ray-MMD Stage 1 Pixel Shaders (HLSL SM6.0 / SPIR-V 1.3)
// Passes 1 - 8: Forward Sky/Mesh, Dual 4-MRT G-Buffer, PSSM Cascades, SSAO Visibility,
// IBL Sky Lighting Probe, Multi-Light Analytic & LTC Area Lights, Volumetric Fog, Outline.

#include "ray_common.hlsli"

// ============================================================================
// STAGE 1: Passes 1 - 8
// ============================================================================

// 1a. Forward Sky Background (Analytic Dome OR Equirectangular RGBM HDR Skybox)
float4 ForwardSkyPS(FullscreenVSOut i) : SV_TARGET0 {
    if (Param3.x > 0.0f) {
        float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
        float3 viewRay = normalize(float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f));
        float3 worldRay = normalize(mul(float4(viewRay, 0.0f), MatAux0).xyz);
        return float4(SampleEquirectHdr(Tex0, worldRay, Param3.x, Param3.y, Param3.z), 1.0f);
    }
    float3 zenith = Param0.xyz;
    float3 horizon = Param1.xyz;
    float3 ground = Param2.xyz;
    float y = 1.0f - i.uv.y * 2.0f;
    float3 sky = (y >= 0.0f) ? lerp(horizon, zenith, pow(saturate(y), 0.65f))
                             : lerp(horizon, ground, pow(saturate(-y), 0.75f));
    return float4(sky, 1.0f);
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
    if (s.modelId == SHADINGMODELID_DEFAULT)
        o.mrt2 = float4(s.f0, 0.0f);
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
float3 EvalSkyIrradiance(float3 worldN) {
    float up = worldN.y * 0.5f + 0.5f;
    return lerp(Param1.rgb, Param0.rgb, up) * Param0.w;
}

float3 EvalSkyRadiance(float3 worldR, float roughness) {
    float up = saturate(worldR.y * 0.5f + 0.5f);
    float3 sky = lerp(Param1.rgb, Param0.rgb, pow(up, lerp(1.6f, 0.6f, roughness)));
    float sunLobe = pow(saturate(dot(worldR, normalize(Param2.xyz))), lerp(128.0f, 4.0f, roughness));
    return (sky + Param3.rgb * sunLobe * (1.0f - roughness * 0.8f)) * Param0.w;
}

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
        // Multi-tap equirectangular HDR IBL diffuse irradiance + roughness-spread specular
        float maxRange = Param4.z;
        float rot = Param4.w;
        float expScale = Param5.x * Param0.w;
        float3 upRef = abs(worldN.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        float3 tanX = normalize(cross(upRef, worldN));
        float3 tanY = cross(worldN, tanX);
        float3 irr = SampleEquirectHdr(Tex4, worldN, maxRange, rot, 1.0f) * 0.28f;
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
            irr += SampleEquirectHdr(Tex4, hemiDirs[k], maxRange, rot, 1.0f) * 0.12f;
        diff = irr * expScale * INV_PI;

        float3 rUp = abs(worldR.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        float3 rX = normalize(cross(rUp, worldR));
        float3 rY = cross(worldR, rX);
        float cone = rough * rough * 0.65f;
        float3 rad = SampleEquirectHdr(Tex4, worldR, maxRange, rot, 1.0f) * 0.40f;
        rad += SampleEquirectHdr(Tex4, normalize(worldR + rX * cone), maxRange, rot, 1.0f) * 0.15f;
        rad += SampleEquirectHdr(Tex4, normalize(worldR - rX * cone), maxRange, rot, 1.0f) * 0.15f;
        rad += SampleEquirectHdr(Tex4, normalize(worldR + rY * cone), maxRange, rot, 1.0f) * 0.15f;
        rad += SampleEquirectHdr(Tex4, normalize(worldR - rY * cone), maxRange, rot, 1.0f) * 0.15f;
        spec = rad * expScale * F * (1.0f - rough * 0.45f);
    } else {
        diff = EvalSkyIrradiance(worldN) * INV_PI;
        spec = EvalSkyRadiance(worldR, rough) * F * (1.0f - rough * 0.5f);
    }
    return PackIBLYcbcr(diff, spec, pix);
}

// 6. Multi-Light Analytic & LTC Area Lights (Lighting/*)
void EvalAnalyticLight(MaterialParam m, float3 viewPos, float3 V, out float3 dOut, out float3 sOut) {
    float3 Lvec = Param0.xyz - viewPos;
    float dist = length(Lvec);
    float3 L = Lvec / max(dist, 1e-4f);
    float rangeFactor = saturate(1.0f - pow(dist / max(Param0.w, 1e-3f), 4.0f));
    float atten = (rangeFactor * rangeFactor) / (dist * dist + 1.0f);

    int ltype = (int)(Param1.w + 0.5f);
    if (ltype == 1) {
        float cd = dot(-L, normalize(Param2.xyz));
        atten *= smoothstep(Param2.w, Param3.z, cd);
    } else if (ltype == 2) {
        float3 R = reflect(-V, m.normal);
        float3 centerToRay = dot(Lvec, R) * R - Lvec;
        float3 closest = Lvec + centerToRay * saturate(Param3.x / max(length(centerToRay), 1e-4f));
        L = normalize(closest);
    } else if (ltype == 3) {
        float3 R = reflect(-V, m.normal);
        L = normalize(lerp(L, R, saturate(Param3.x * 0.15f / max(dist, 0.5f))));
    }
    if (Param5.y > 0.5f) {
        // Sample 1D/2D IES angular intensity LUT (Tex6, U = polar angle / pi)
        float3 lDir = (ltype == 1) ? normalize(Param2.xyz) : float3(0.0f, -1.0f, 0.0f);
        float cosTheta = clamp(dot(-L, lDir), -1.0f, 1.0f);
        float u = acos(cosTheta) * INV_PI;
        float iesVal = Tex6.SampleLevel(SampLinear, float2(u, 0.5f), 0).r;
        atten *= lerp(1.0f, iesVal, saturate(Param3.w > 0.0f ? Param3.w : 1.0f));
    } else if (Param3.w > 0.0f) {
        float polar = dot(-L, float3(0.0f, -1.0f, 0.0f));
        atten *= lerp(1.0f, 0.35f + 0.65f * saturate(polar * 0.5f + 0.5f) * (0.8f + 0.2f * cos(polar * 6.0f)), Param3.w);
    }

    float lightShadow = 1.0f;
    if (Param5.x > 0.5f) {
        // Per-light spot/point shadow map PCF (Tex5, MatAux0=viewInv, MatAux1=lightViewProj)
        float3 worldPos = mul(float4(viewPos, 1.0f), MatAux0).xyz;
        float4 lp = mul(float4(worldPos, 1.0f), MatAux1);
        if (lp.w > 1e-4f) {
            float3 ndcL = lp.xyz / lp.w;
            float2 suv = float2(ndcL.x * 0.5f + 0.5f, 0.5f - ndcL.y * 0.5f);
            if (all(suv >= 0.005f) && all(suv <= 0.995f) && ndcL.z >= 0.0f && ndcL.z <= 1.0f) {
                float texel = Param5.w > 0.0f ? Param5.w : (1.0f / 512.0f);
                float bias = Param5.z > 0.0f ? Param5.z : 0.004f;
                float sSum = 0.0f;
                [unroll]
                for (int sy = -1; sy <= 1; ++sy) {
                    [unroll]
                    for (int sx = -1; sx <= 1; ++sx) {
                        float caster = Tex5.SampleLevel(SampPoint, saturate(suv + float2(sx, sy) * texel), 0).r;
                        float hasC = step(1e-4f, caster);
                        sSum += lerp(1.0f, step(ndcL.z - bias, caster), hasC);
                    }
                }
                lightShadow = sSum / 9.0f;
            }
        }
    }

    float3 brdfD, brdfS;
    EvaluateSurfaceBRDF(m, m.normal, L, V, lightShadow, brdfD, brdfS);
    dOut = brdfD * Param1.rgb * atten;
    sOut = brdfS * Param1.rgb * atten;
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
    EvalAnalyticLight(ma, viewPos, V, d, s);
    return float4(d * ma.albedo + s, 0.0f);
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
