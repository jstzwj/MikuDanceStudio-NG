// MikuDanceStudio-NG Portable Ray-MMD Shader Suite (HLSL SM6.0 / SPIR-V 1.3)
// Mirrors Ray-MMD 1.5.2 (Shader/*, Main/*, Materials/*, Shadow/*, Skybox/*, Lighting/*, Fog/*, Outline/*)
// and matches MikuDanceStudio DX9 A/B oracle equations bit-for-bit within FP16/FP32 rounding.

cbuffer RayConstants : register(b0) {
    row_major float4x4 MatWorld;
    row_major float4x4 MatView;
    row_major float4x4 MatProj;
    row_major float4x4 MatAux0;
    row_major float4x4 MatAux1;
    row_major float4x4 MatAux2;
    row_major float4x4 MatAux3;
    row_major float4x4 MatAux4;
    float4 ViewportParams; // xy = 1/size, zw = size
    float4 Param0;
    float4 Param1;
    float4 Param2;
    float4 Param3;
    float4 Param4;
    float4 Param5;
};

Texture2D Tex0 : register(t0);
Texture2D Tex1 : register(t1);
Texture2D Tex2 : register(t2);
Texture2D Tex3 : register(t3);
Texture2D Tex4 : register(t4);
Texture2D Tex5 : register(t5);
Texture2D Tex6 : register(t6);
Texture2D Tex7 : register(t7);
Texture2D Tex8 : register(t8);
Texture2D Tex9 : register(t9);
Texture2D Tex10 : register(t10);
Texture2D Tex11 : register(t11);

SamplerState SampPoint : register(s0);
SamplerState SampLinear : register(s1);
SamplerState SampLinearWrap : register(s2);

static const float PI = 3.14159265359f;
static const float INV_PI = 0.31830988618f;
static const float MIDPOINT_8_BIT = 127.0f / 255.0f;
static const float MAX_FRACTIONAL_8_BIT = 255.0f / 256.0f;

static const int SHADINGMODELID_DEFAULT = 0;
static const int SHADINGMODELID_SKIN = 1;
static const int SHADINGMODELID_EMISSIVE = 2;
static const int SHADINGMODELID_ANISOTROPY = 3;
static const int SHADINGMODELID_GLASS = 4;
static const int SHADINGMODELID_CLOTH = 5;
static const int SHADINGMODELID_CLEAR_COAT = 6;
static const int SHADINGMODELID_SUBSURFACE = 7;
static const int SHADINGMODELID_CEL = 8;
static const int SHADINGMODELID_MASK = 10;

float pow5(float x) {
    float x2 = x * x;
    return x2 * x2 * x;
}

// 4x4 ordered dither threshold in [0,1). Sampled in light-space pixel
// coordinates so alpha-dithered shadow casters stay stable while the camera
// moves and across the four PSSM cascades.
float Bayer4x4(float2 pixel) {
    static const float kBayer[16] = {
        0.0f / 16.0f,  8.0f / 16.0f,  2.0f / 16.0f, 10.0f / 16.0f,
        12.0f / 16.0f, 4.0f / 16.0f, 14.0f / 16.0f,  6.0f / 16.0f,
        3.0f / 16.0f, 11.0f / 16.0f,  1.0f / 16.0f,  9.0f / 16.0f,
        15.0f / 16.0f, 7.0f / 16.0f, 13.0f / 16.0f,  5.0f / 16.0f,
    };
    int2 cell = int2(pixel) & 3;
    return kBayer[cell.y * 4 + cell.x];
}

float3 srgb2linear(float3 rgb) {
    return pow(max(rgb, 1e-5f), 2.2f);
}

float3 linear2srgb(float3 rgb) {
    return pow(max(rgb, 1e-5f), 1.0f / 2.2f);
}

float3 EncodeYcbcr(float3 col) {
    col = sqrt(max(col, 0.0f));
    float3 encode;
    encode.x = dot(float3(0.299f, 0.587f, 0.114f), col);
    encode.y = dot(float3(-0.1687f, -0.3312f, 0.5f), col) * MIDPOINT_8_BIT + MIDPOINT_8_BIT;
    encode.z = dot(float3(0.5f, -0.4186f, -0.0813f), col) * MIDPOINT_8_BIT + MIDPOINT_8_BIT;
    return encode;
}

float3 DecodeYcbcrColor(float3 YCbCr) {
    YCbCr = float3(YCbCr.x, YCbCr.y / MIDPOINT_8_BIT - 1.0f, YCbCr.z / MIDPOINT_8_BIT - 1.0f);
    float R = YCbCr.x + 1.402f * YCbCr.z;
    float G = dot(float3(1.0f, -0.3441f, -0.7141f), YCbCr.xyz);
    float B = YCbCr.x + 1.772f * YCbCr.y;
    float3 c = max(float3(R, G, B), 0.0f);
    return c * c;
}

float3 EncodeNormal(float3 normal) {
    float3 n = normalize(normal);
    float p = sqrt(max(-n.z * 8.0f + 8.0f, 1e-4f));
    float2 enc = n.xy / p + 0.5f;
    float2 enc255 = enc * 255.0f;
    float2 residual = floor(frac(enc255) * 16.0f);
    return float3(floor(enc255), residual.x * 16.0f + residual.y) / 255.0f;
}

float3 DecodeNormal(float3 enc) {
    float nz = floor(enc.z * 255.0f);
    enc.xy += float2(floor(nz / 16.0f), fmod(nz, 16.0f)) / 16.0f / 255.0f;
    float2 fenc = enc.xy * 4.0f - 2.0f;
    float f = dot(fenc, fenc);
    float g = sqrt(max(1.0f - f / 4.0f, 0.0f));
    float3 normal;
    normal.xy = fenc * g;
    normal.z = f / 2.0f - 1.0f;
    return normalize(normal);
}

struct MaterialParam {
    float3 normal;
    float3 albedo;
    float3 specular;
    float smoothness;
    float alpha;
    float visibility;
    float customDataA;
    float3 customDataB;
    float linearDepth;
    int lightModel;
};

void DecodeGbuffer(float4 buffer1, float4 buffer2, float4 buffer3, float4 buffer4, out MaterialParam material) {
    material.albedo = srgb2linear(buffer1.xyz);
    material.specular = buffer3.xyz;
    material.normal = DecodeNormal(buffer2.xyz);
    material.smoothness = buffer1.w;
    material.customDataA = buffer2.w;
    material.customDataB = 0.0f;
    material.alpha = saturate(frac(buffer4.w) / MAX_FRACTIONAL_8_BIT);
    material.linearDepth = buffer4.x;
    material.visibility = buffer4.z;
    material.lightModel = (int)floor(buffer4.w + 1e-4f);
    if (material.lightModel >= SHADINGMODELID_MASK || material.lightModel < 0)
        material.lightModel = SHADINGMODELID_DEFAULT;
    if (material.lightModel != SHADINGMODELID_DEFAULT) {
        material.specular = buffer3.xxx;
        material.customDataB = buffer3.yzw;
        if (material.lightModel == SHADINGMODELID_EMISSIVE)
            material.customDataA = buffer4.y;
    }
}

float SmoothnessToRoughness(float smoothness) {
    return max(1.0f - smoothness * smoothness, 0.045f);
}

float3 FresnelSchlick(float3 f0, float vh) {
    return f0 + (1.0f - f0) * pow5(saturate(1.0f - vh));
}

float SpecularOcclusion(float nv, float ao, float smoothness) {
    return saturate(pow(max(nv + ao, 1e-4f), exp2(-16.0f * (1.0f - smoothness) - 1.0f)) - 1.0f + ao);
}

void EvaluateSurfaceBRDF(MaterialParam m, float3 N, float3 L, float3 V, float shadow, out float3 diffOut, out float3 specOut) {
    float3 H = normalize(L + V);
    float nl = saturate(dot(N, L));
    float nv = abs(dot(N, V)) + 1e-5f;
    float nh = saturate(dot(N, H));
    float vh = saturate(dot(V, H));
    float roughness = SmoothnessToRoughness(m.smoothness);
    float a2 = roughness * roughness;
    a2 = max(a2 * a2, 1e-4f);

    float fd90 = 0.5f + 2.0f * vh * vh * roughness;
    float burley = (1.0f + (fd90 - 1.0f) * pow5(1.0f - nl)) * (1.0f + (fd90 - 1.0f) * pow5(1.0f - nv)) * INV_PI;
    float atten = min(shadow, saturate(nl * 4.0f));
    diffOut = burley * nl * atten;

    float dDenom = (nh * nh * (a2 - 1.0f) + 1.0f);
    float D = a2 / max(PI * dDenom * dDenom, 1e-6f);
    float gv = nl * sqrt(nv * (nv - nv * a2) + a2);
    float gl = nv * sqrt(nl * (nl - nl * a2) + a2);
    float vis = 0.5f / max(gv + gl, 1e-5f);
    float3 F = FresnelSchlick(m.specular, vh);
    specOut = D * vis * F * nl * atten;

    if (m.lightModel == SHADINGMODELID_SKIN || m.lightModel == SHADINGMODELID_SUBSURFACE) {
        float wrap = saturate((dot(N, L) + 0.45f) / 1.45f);
        float3 sssTint = max(m.customDataB, float3(0.95f, 0.35f, 0.22f));
        diffOut += sssTint * wrap * (1.0f - nl) * m.customDataA * 0.35f * shadow;
    } else if (m.lightModel == SHADINGMODELID_CLOTH) {
        float invR = 1.0f / max(roughness, 0.07f);
        float sin2h = max(1.0f - nh * nh, 1e-4f);
        float dCloth = (2.0f + invR) * pow(sin2h, 0.5f * invR) * (0.5f * INV_PI);
        float visCloth = 1.0f / max(4.0f * (nl + nv - nl * nv), 1e-4f);
        specOut = dCloth * visCloth * max(m.customDataB, m.specular) * nl * atten;
    } else if (m.lightModel == SHADINGMODELID_CLEAR_COAT) {
        float ccRough = lerp(0.1f, 0.01f, m.customDataA);
        float ccA2 = max(ccRough * ccRough * ccRough * ccRough, 1e-4f);
        float ccDenom = nh * nh * (ccA2 - 1.0f) + 1.0f;
        float ccD = ccA2 / max(PI * ccDenom * ccDenom, 1e-6f);
        float ccF = 0.04f + 0.96f * pow5(1.0f - vh);
        specOut += (ccD * 0.25f * ccF * m.customDataA) * nl * atten;
    } else if (m.lightModel == SHADINGMODELID_CEL) {
        float celBand = smoothstep(0.35f, 0.40f, nl * shadow);
        diffOut = celBand * INV_PI;
    }
}

// ============================================================================
// Vertex Shaders
// ============================================================================
struct FullscreenVSIn {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
};
struct FullscreenVSOut {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

FullscreenVSOut FullscreenVS(FullscreenVSIn i) {
    FullscreenVSOut o;
    o.pos = float4(i.pos.xy, 0.0f, 1.0f);
    o.uv = i.uv;
    return o;
}

struct MeshVSIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};
struct MeshVSOut {
    float4 pos : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 viewPos : TEXCOORD1;
    float3 viewNormal : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

MeshVSOut MeshVS(MeshVSIn i) {
    MeshVSOut o;
    float4 wp = mul(float4(i.pos, 1.0f), MatWorld);
    float4 vp = mul(wp, MatView);
    o.pos = mul(vp, MatProj);
    o.worldPos = wp.xyz;
    o.viewPos = vp.xyz;
    float3 wn = mul(float4(i.normal, 0.0f), MatWorld).xyz;
    o.viewNormal = normalize(mul(float4(wn, 0.0f), MatView).xyz);
    o.uv = i.uv;
    return o;
}

MeshVSOut OutlineVS(MeshVSIn i) {
    MeshVSOut o;
    float3 extruded = i.pos + normalize(i.normal) * Param0.w;
    float4 wp = mul(float4(extruded, 1.0f), MatWorld);
    float4 vp = mul(wp, MatView);
    o.pos = mul(vp, MatProj);
    o.worldPos = wp.xyz;
    o.viewPos = vp.xyz;
    o.viewNormal = i.normal;
    o.uv = i.uv;
    return o;
}

// ============================================================================
// STAGE 1: Passes 1 - 8
// ============================================================================

// 1a. Forward Sky Background (Analytic Dome OR Equirectangular RGBM HDR Skybox)
float3 RotateDirY(float3 d, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return float3(d.x * c + d.z * s, d.y, -d.x * s + d.z * c);
}

float2 DirToEquirectUv(float3 d) {
    float u = atan2(d.x, d.z) * (0.5f * INV_PI) + 0.5f;
    float v = acos(clamp(d.y, -1.0f, 1.0f)) * INV_PI;
    return float2(u, v);
}

float3 SampleEquirectHdr(Texture2D envTex, float3 worldDir, float maxRange, float rotation, float exposure) {
    float3 rd = RotateDirY(normalize(worldDir), rotation);
    float4 rgbm = envTex.SampleLevel(SampLinearWrap, DirToEquirectUv(rd), 0);
    return rgbm.rgb * (rgbm.a * maxRange) * exposure;
}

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

// Screen-space cotangent frame (Mikkelsen / Christian Schuler) for TBN normal & parallax mapping
// Works on every PMD/PMX mesh without requiring precomputed vertex tangents.
float3x3 ComputeCotangentFrame(float3 N, float3 p, float2 uv) {
    float3 dp1 = ddx(p);
    float3 dp2 = ddy(p);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = rsqrt(max(dot(T, T), dot(B, B)) + 1e-8f);
    return float3x3(T * invmax, B * invmax, N);
}

float2 ApplyParallaxMapping(float2 uv, float3 viewPos, float3 viewN, float scale) {
    if (scale <= 0.0f)
        return uv;
    float3x3 tbn = ComputeCotangentFrame(viewN, viewPos, uv);
    float3 V = normalize(-viewPos);
    float3 tanV = float3(dot(V, tbn[0]), dot(V, tbn[1]), max(abs(dot(V, tbn[2])), 0.15f));
    float2 curUv = uv;
    float2 deltaUv = (tanV.xy / tanV.z) * scale * 0.25f;
    float curLayer = 0.0f;
    [unroll]
    for (int s = 0; s < 4; ++s) {
        float h = Tex6.SampleLevel(SampLinearWrap, curUv, 0).r;
        if (curLayer < (1.0f - h)) {
            curUv -= deltaUv;
            curLayer += 0.25f;
        }
    }
    return curUv;
}

GBufferOut BuildGBufferPixel(MeshVSOut i, bool isAlphaPass) {
    float3 baseN = normalize(i.viewNormal);
    float2 uv = ApplyParallaxMapping(i.uv, i.viewPos, baseN, Param5.y);
    float4 baseTex = Tex0.SampleLevel(SampLinearWrap, uv, 0);
    float alpha = baseTex.a * Param0.w;
    if (!isAlphaPass) {
        clip(alpha - 0.999f);
    } else {
        clip(alpha - 0.01f);
        if (alpha > 0.999f)
            clip(-1.0f);
    }
    float3 albedoSrgb = saturate(baseTex.rgb * Param0.rgb);
    float3 n = baseN;
    if (Param4.x > 0.0f) {
        float3 nm = Tex1.SampleLevel(SampLinearWrap, uv, 0).xyz * 2.0f - 1.0f;
        nm.xy *= Param4.x;
        nm = normalize(nm);
        float3x3 tbn = ComputeCotangentFrame(baseN, i.viewPos, uv);
        n = normalize(mul(nm, tbn));
    }
    float smoothness = saturate(Param1.x);
    if (Param4.y > 0.5f) {
        float rSample = Tex2.SampleLevel(SampLinearWrap, uv, 0).r;
        smoothness = saturate(1.0f - rSample);
    }
    float metalness = saturate(Param1.y);
    if (Param4.z > 0.5f) {
        metalness = saturate(Tex3.SampleLevel(SampLinearWrap, uv, 0).r);
    }
    float customA = saturate(Param1.z);
    int modelId = (int)(Param1.w + 0.5f);
    float3 linearAlbedo = srgb2linear(albedoSrgb);
    float3 f0 = lerp(Param2.rgb, linearAlbedo, metalness);
    float emissiveIntensity = Param2.w;
    float3 customB = Param3.yzw;
    if (Param5.x > 0.5f) {
        float3 emTex = Tex5.SampleLevel(SampLinearWrap, uv, 0).rgb;
        float emLum = dot(emTex, float3(0.299f, 0.587f, 0.114f));
        if (emLum > 0.01f) {
            modelId = SHADINGMODELID_EMISSIVE;
            emissiveIntensity = max(emissiveIntensity, 1.0f) * emLum;
            customB = emTex;
        }
    }
    float visibility = saturate(Param3.x);
    if (Param4.w > 0.5f) {
        visibility *= saturate(Tex4.SampleLevel(SampLinearWrap, uv, 0).r);
    }

    GBufferOut o;
    o.mrt0 = float4(albedoSrgb, smoothness);
    o.mrt1 = float4(EncodeNormal(n), customA);
    if (modelId == SHADINGMODELID_DEFAULT)
        o.mrt2 = float4(f0, 0.0f);
    else
        o.mrt2 = float4(f0.x, customB);
    float packedModel = isAlphaPass
        ? ((float)modelId + saturate(alpha) * MAX_FRACTIONAL_8_BIT)
        : ((float)modelId + MAX_FRACTIONAL_8_BIT);
    o.mrt3 = float4(max(i.viewPos.z, 0.01f), emissiveIntensity, visibility, packedModel);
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

// 10. SSDO Horizon Occlusion & Bent Normal + Blur (Shader/PostProcessOcclusion.fxsub)
float4 SSDOPassPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb2 = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float visMask = Tex2.SampleLevel(SampPoint, i.uv, 0).r;
    if (gb4.x <= 0.0f)
        return float4(0.5f, 0.5f, 0.0f, 1.0f);

    float3 N = DecodeNormal(gb2.xyz);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 P = float3(ndc.x * Param1.x, ndc.y * Param1.y, 1.0f) * gb4.x;

    float radius = Param0.x / max(gb4.x, 1.0f);
    float bias = Param0.y;
    float aoScale = Param0.z;
    float occ = 0.0f;
    float3 bent = N;

    float2 dirs[8] = {
        float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
        float2(0.7071f, 0.7071f), float2(-0.7071f, 0.7071f),
        float2(0.7071f, -0.7071f), float2(-0.7071f, -0.7071f)
    };
    [unroll]
    for (int k = 0; k < 8; ++k) {
        float scale = (0.35f + 0.65f * (fmod((float)k, 4.0f) + 1.0f) * 0.25f);
        float2 suv = saturate(i.uv + dirs[k] * radius * scale);
        float sd = Tex1.SampleLevel(SampPoint, suv, 0).x;
        float valid = step(0.001f, sd);
        float2 sNdc = float2(suv.x * 2.0f - 1.0f, 1.0f - suv.y * 2.0f);
        float3 sP = float3(sNdc.x * Param1.x, sNdc.y * Param1.y, 1.0f) * max(sd, 0.001f);
        float3 diff = sP - P;
        float dist = length(diff);
        float3 dir = diff / max(dist, 1e-4f);
        float falloff = saturate(1.0f - dist / max(Param0.w, 0.1f));
        float contrib = max(0.0f, dot(N, dir) - bias) * falloff * valid;
        occ += contrib;
        bent -= dir * contrib * 0.35f;
    }
    float ao = saturate(1.0f - (occ / 8.0f) * aoScale * visMask);
    bent = normalize(bent);
    return float4(bent * 0.5f + 0.5f, ao);
}

float4 SSDOBilateralBlurPS(FullscreenVSOut i) : SV_TARGET0 {
    float4 center = Tex0.SampleLevel(SampPoint, i.uv, 0);
    float centerDepth = Tex1.SampleLevel(SampPoint, i.uv, 0).x;
    if (centerDepth <= 0.0f)
        return center;
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float4 sum = 0.0f;
    float wsum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k) {
        float2 uv = saturate(i.uv + stepUv * (float)k);
        float4 s = Tex0.SampleLevel(SampPoint, uv, 0);
        float d = Tex1.SampleLevel(SampPoint, uv, 0).x;
        float w = weights[k + 2] * exp(-abs(d - centerDepth) * Param0.z);
        sum += s * w;
        wsum += w;
    }
    return sum / max(wsum, 1e-5f);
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

    float shadow = Tex4.SampleLevel(SampPoint, i.uv, 0).r;
    float4 ssdoSample = Tex5.SampleLevel(SampPoint, i.uv, 0);
    float3 bentN = normalize(ssdoSample.xyz * 2.0f - 1.0f);
    float ssao = min(ssdoSample.w, m.visibility);
    float ssdoTerm = pow(saturate(1.0f - saturate(dot(bentN, L)) * 0.35f), max(Param2.z, 0.01f));
    float sunShadow = shadow * ssdoTerm;

    float3 sunDiff, sunSpec;
    EvaluateSurfaceBRDF(m, m.normal, L, V, sunShadow, sunDiff, sunSpec);
    float3 sunColor = Param1.rgb * Param0.w;
    float3 diffuse = sunDiff * sunColor + Param3.rgb * (1.0f - sunShadow);
    float3 specular = sunSpec * sunColor;

    float3 iblDiff, iblSpec;
    SampleIBLYcbcr(Tex6, i.uv, ViewportParams.xy, iblDiff, iblSpec);
    float envShadow = lerp(1.0f, min(shadow, saturate(dot(m.normal, L) * 3.0f)), Param1.w);
    diffuse += iblDiff * ssao * envShadow;
    specular += iblSpec * SpecularOcclusion(abs(dot(m.normal, V)) + 1e-5f, ssao, m.smoothness) * (envShadow * envShadow * envShadow);

    diffuse += Tex7.SampleLevel(SampPoint, i.uv, 0).rgb;
    specular += Tex8.SampleLevel(SampPoint, i.uv, 0).rgb;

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
        EvaluateSurfaceBRDF(ma, ma.normal, L, V, shadow, sunD, sunS);
        float3 alphaLit = (sunD * ma.albedo + sunS) * (Param1.rgb * Param0.w);
        float3 iblD, iblS;
        SampleIBLYcbcr(Tex9, i.uv, ViewportParams.xy, iblD, iblS);
        alphaLit += iblD * ma.albedo + iblS;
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
    float4 edge = Tex1.SampleLevel(SampPoint, i.uv, 0);
    return float4(lerp(shaded.rgb, edge.rgb, edge.a * Param0.x), shaded.a);
}

// 14. Screen-Space Reflections (Shader/PostProcessSSR.fxsub)
float4 SSRConeTracePS(FullscreenVSOut i) : SV_TARGET0 {
    float4 gb1 = Tex1.SampleLevel(SampPoint, i.uv, 0);
    float4 gb2 = Tex2.SampleLevel(SampPoint, i.uv, 0);
    float4 gb3 = Tex3.SampleLevel(SampPoint, i.uv, 0);
    float4 gb4 = Tex4.SampleLevel(SampPoint, i.uv, 0);
    if (gb4.x <= 0.0f || gb1.w < Param0.z)
        return 0.0f;

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param1.x, ndc.y * Param1.y, 1.0f) * m.linearDepth;
    float3 V = normalize(-viewPos);
    float3 R = reflect(-V, m.normal);
    if (R.z <= -0.8f)
        return 0.0f;

    float stepLen = Param0.x;
    float thickness = Param0.y;
    float3 F = FresnelSchlick(m.specular, saturate(dot(m.normal, V)));
    float3 p = viewPos + m.normal * 0.03f;
    float4 best = 0.0f;
    [unroll]
    for (int s = 1; s <= 8; ++s) {
        p += R * stepLen * (1.0f + 0.30f * (float)s);
        float4 clipP = mul(float4(p, 1.0f), MatAux0);
        float invW = 1.0f / max(clipP.w, 1e-4f);
        float2 suv = float2(clipP.x * invW * 0.5f + 0.5f, 0.5f - clipP.y * invW * 0.5f);
        float inB = step(0.05f, p.z) * step(0.0f, suv.x) * step(suv.x, 1.0f) * step(0.0f, suv.y) * step(suv.y, 1.0f);
        float2 cUv = saturate(suv);
        float sceneZ = Tex4.SampleLevel(SampPoint, cUv, 0).x;
        float hit = inB * step(0.001f, sceneZ) * step(sceneZ, p.z) * step(p.z - sceneZ, thickness) * step(best.a, 0.0001f);
        float2 edge = saturate(min(cUv, 1.0f - cUv) * 10.0f);
        float fade = edge.x * edge.y * (1.0f - (float)s * 0.125f);
        float3 hitColor = Tex0.SampleLevel(SampLinear, cUv, 0).rgb;
        best = lerp(best, float4(hitColor * F, fade * m.smoothness * Param0.w), hit);
    }
    return best;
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
    float smoothness = Tex3.SampleLevel(SampPoint, i.uv, 0).w;
    float4 ssrSharp = Tex1.SampleLevel(SampLinear, i.uv, 0);
    float4 ssrBlur = Tex2.SampleLevel(SampLinear, i.uv, 0);
    float4 ssr = lerp(ssrBlur, ssrSharp, saturate(smoothness));
    return float4(base.rgb * (1.0f - ssr.a) + ssr.rgb * ssr.a, base.a);
}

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
