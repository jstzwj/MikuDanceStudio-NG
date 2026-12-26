// MikuDanceStudio-NG Portable Ray-MMD Shader Suite (HLSL SM6.0 / SPIR-V 1.3)
// Mirrors Ray-MMD 1.5.2 (Shader/*, Main/*, Materials/*, Shadow/*, Skybox/*, Lighting/*, Fog/*, Outline/*)
// and matches MikuDanceStudio DX9 A/B oracle equations bit-for-bit within FP16/FP32 rounding.
//
// Shared cbuffer declarations, texture/sampler register bindings, vertex/interpolator structs,
// and shared math/PBR/BRDF/color helpers.

#ifndef MDS_RAY_COMMON_HLSLI
#define MDS_RAY_COMMON_HLSLI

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

// Frame-level constants for the forward transparent pass. Kept in a second
// constant buffer so the per-draw b0 layout used by every other pass is
// unchanged. Mirrors `RayFrameConstants` in ray_render_passes.hpp.
cbuffer RayFrameConstants : register(b1) {
    row_major float4x4 CascadeViewProj[4];
    float4 SunDirIntensity;      // xyz = sun direction (view space), w = intensity
    float4 SunColorParams;       // rgb = sun color, w = environment shadow strength
    float4 CascadeSplits;        // x..w = view-space cascade far distances
    float4 ShadowParams;         // x = near bias, y = far bias, z = tap texel, w = unused
    float4 IblSky;               // rgb = sky radiance color, w = intensity
    float4 IblGround;            // rgb = ground radiance color
    float4 SkyZenith;            // analytic sky zenith color
    float4 SkyHorizon;           // analytic sky horizon color
    float4 SkyGround;            // analytic sky ground color
    float4 SkyParams;            // x = skybox max range, y = rotation, z = exposure
    float4 FogParams;            // x = density, y = height falloff, z = base height, w = max distance
    float4 FogColor;             // rgb = fog color, w = Mie strength
    float4 FogSun;               // xyz = sun direction (world), w = Mie G
    float4 LightPosRange[4];     // xyz = light position (view), w = range
    float4 LightColorType[4];    // rgb = color * intensity, w = light type
    float4 LightDirCone[4];      // xyz = light direction (view), w = outer cone cos
    float4 LightParams[4];       // x = area radius, y = rect half height, z = inner cone, w = IES
    float4 LightFlags[4];        // x = enabled, y = tile + 1 or zero, z = bias, w = tile size
    row_major float4x4 LightShadowViewProj;
    float4 LightShadowParams;    // reserved for b1 layout compatibility
    float4 TransparentMisc;      // x = tanHalfFovX, y = tanHalfFovY, z = fog enabled, w = glass mode (1 mask, 2 traced)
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
Texture2D Tex12 : register(t12);
Texture2D Tex13 : register(t13);
Texture2D Tex14 : register(t14);
Texture2D Tex15 : register(t15);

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
    float glossyWeight;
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
    material.glossyWeight = saturate(buffer3.w);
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
        material.glossyWeight = 0.0f;
        material.customDataB = buffer3.yzw;
        if (material.lightModel == SHADINGMODELID_EMISSIVE)
            material.customDataA = buffer4.y;
    }
}

float SmoothnessToRoughness(float smoothness) {
    return max(1.0f - smoothness * smoothness, 0.045f);
}

bool UsesPackedBsdf(MaterialParam m) {
    return m.lightModel == SHADINGMODELID_DEFAULT && m.customDataA > 0.5f;
}

// Apply the same finite-lobe grazing response to the packed probe and
// its traced replacement. Legacy MMD probes use full Schlick Fresnel.
float3 ReflectionFresnel(MaterialParam m, float nv, bool probe) {
    float grazing = 1.0f - SmoothnessToRoughness(m.smoothness);
    if (UsesPackedBsdf(m))
        grazing *= m.glossyWeight;
    else if (probe)
        grazing = 1.0f;
    return m.specular + (max(grazing, m.specular) - m.specular) * pow5(1.0f - saturate(nv));
}

float3 FresnelSchlick(float3 f0, float vh) {
    return f0 + (1.0f - f0) * pow5(saturate(1.0f - vh));
}

// Model the accessible hemisphere as a cone whose projected area is
// the AO visibility. Test each light against this aperture separately.
float DirectionalVisibility(float ao, float nl) {
    // Weight the cone test by occluded area. At grazing incidence a
    // nearly open pixel must not flip to black due to 8-bit AO noise.
    float cosine = saturate(nl);
    return saturate(ao + cosine * cosine);
}

// Screen AO belongs to the opaque receiver. Transparent fragments can
// use it only where their depth agrees within a few FP16 depth steps.
float LayerVisibility(float material, float depth, float opaqueDepth, float ao) {
    float dz = abs(opaqueDepth - depth) / max(depth, 1e-4f);
    return min(material, lerp(ao, 1.0f, smoothstep(0.001f, 0.004f, dz)));
}

float SpecularOcclusion(float nv, float ao, float smoothness) {
    return saturate(pow(max(nv + ao, 1e-4f), exp2(-16.0f * (1.0f - smoothness) - 1.0f)) - 1.0f + ao);
}

// Match RayComputeAnalyticLightShadowMatrix. A spot uses one tile. Omni faces
// are ordered +X,-X,+Y,-Y,+Z,-Z. Keep the PCF footprint inside its own tile.
float AnalyticShadow(Texture2D atlas, float3 toLight, float range, float4 dirCone,
                     int type, int tile, float bias, int size) {
    uint width, height;
    atlas.GetDimensions(width, height);
    float3 delta = mul(float4(-toLight, 0.0f), MatAux0).xyz;
    float3 axis;
    float scale = 1.0f;
    if (type == 1 || size == 0) {
        axis = normalize(mul(float4(dirCone.xyz, 0.0f), MatAux0).xyz);
        if (type == 1) {
            float angle = clamp(acos(clamp(dirCone.w, 0.05f, 0.995f)), 0.175f, 1.2f);
            scale = rcp(tan(angle));
        }
        // Standalone single-projection passes can supply a preallocated target.
        if (size == 0)
            size = int(width);
    } else {
        float3 a = abs(delta);
        int k = a.x >= max(a.y, a.z) ? 0 : (a.y >= a.z ? 1 : 2);
        axis = k == 0 ? float3(1,0,0) : (k == 1 ? float3(0,1,0) : float3(0,0,1));
        bool negative = dot(delta, axis) < 0.0f;
        axis = negative ? -axis : axis;
        tile += 2 * k + (negative ? 1 : 0);
    }
    float z = dot(delta, axis);
    // PSSMCascadePS stores normalized linear view Z, including for perspective lights.
    float depth = (z - 0.25f) / (max(2.0f, range) - 0.25f);
    if (depth <= 0.0f || depth > 1.0f)
        return 1.0f;
    float3 up = abs(axis.y) < 0.98f ? float3(0,1,0) : float3(1,0,0);
    float3 right = normalize(cross(up, axis));
    float2 uv = 0.5f + float2(dot(delta, right), -dot(delta, cross(axis, right))) * (0.5f * scale / z);
    if (any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    int columns = max(int(width) / size, 1);
    int2 origin = int2(tile % columns, tile / columns) * size;
    float2 pixel = uv * size - 0.5f;
    int2 center = int2(floor(pixel + 0.5f));
    float blocked = 0.0f;
    // Separable quadratic B-spline weights vary continuously under motion.
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 tap = center + int2(x, y);
            float2 d = abs(pixel - tap);
            float2 w = 0.5f * (1.5f - d) * (1.5f - d);
            w -= max(0.5f - d, 0.0f) * max(0.5f - d, 0.0f) * 1.5f;
            float caster = atlas.Load(int3(origin + clamp(tap, 0, size - 1), 0)).r;
            if (caster > 0.0f && caster < depth - bias)
                blocked += w.x * w.y;
        }
    }
    return saturate(1.0f - blocked);
}

void EvaluateSurfaceBRDF(MaterialParam m, float3 N, float3 L, float3 V, float shadow, float solidAngle, out float3 diffOut, out float3 specOut) {
    float3 H = (L + V) * rsqrt(max(dot(L + V, L + V), 1e-10f));
    float nl = saturate(dot(N, L));
    float nv = abs(dot(N, V)) + 1e-5f;
    float nh = saturate(dot(N, H));
    float vh = saturate(dot(V, H));
    float roughness = SmoothnessToRoughness(m.smoothness);
    float a2 = roughness * roughness;
    // Filter the GGX peak over the half-vector footprint of a finite cell.
    a2 = max(a2 * a2 + solidAngle * (0.25f * INV_PI), 1e-4f);

    float fd90 = 0.5f + 2.0f * vh * vh * roughness;
    float burley = (1.0f + (fd90 - 1.0f) * pow5(1.0f - nl)) * (1.0f + (fd90 - 1.0f) * pow5(1.0f - nv)) * INV_PI;
    float atten = saturate(shadow);
    diffOut = burley * nl * atten;

    float dDenom = (nh * nh * (a2 - 1.0f) + 1.0f);
    float D = a2 / max(PI * dDenom * dDenom, 1e-6f);
    float gv = nl * sqrt(nv * (nv - nv * a2) + a2);
    float gl = nv * sqrt(nl * (nl - nl * a2) + a2);
    float vis = 0.5f / max(gv + gl, 1e-5f);
    float3 F = FresnelSchlick(m.specular, vh);
    specOut = D * vis * F * nl * atten;

    float3 wrapped = 0.0f;
    if (m.lightModel == SHADINGMODELID_SKIN || m.lightModel == SHADINGMODELID_SUBSURFACE) {
        float wrap = saturate((dot(N, L) + 0.45f) / 1.45f);
        float3 sssTint = max(m.customDataB, float3(0.95f, 0.35f, 0.22f));
        wrapped = DirectionalVisibility(m.visibility, wrap) * sssTint * wrap * (1.0f - nl) * m.customDataA * 0.35f * shadow;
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

    float micro = DirectionalVisibility(m.visibility, nl);
    diffOut = diffOut * micro + wrapped;
    specOut *= micro;
}

void EvaluateSurfaceBRDF(MaterialParam m, float3 N, float3 L, float3 V, float shadow,
                         out float3 diffOut, out float3 specOut) {
    EvaluateSurfaceBRDF(m, N, L, V, shadow, 0.0f, diffOut, specOut);
}

struct FullscreenVSIn {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
};

struct FullscreenVSOut {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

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

// Shared per-fragment material sample used by the deferred G-Buffer and by the
// forward transparent pass, so both shade identical surface inputs.
struct SurfaceSample {
    float3 albedoSrgb;
    float3 normal; // view space
    float3 f0;
    float3 customB;
    float smoothness;
    float glossyWeight;
    float customA;
    float emissiveIntensity;
    float visibility;
    float alpha;
    int modelId;
};

SurfaceSample SampleSurface(MeshVSOut i, bool isAlphaPass) {
    SurfaceSample s;
    float3 baseN = normalize(i.viewNormal);
    float2 uv = ApplyParallaxMapping(i.uv, i.viewPos, baseN, Param5.y);
    if (!isAlphaPass && MatAux3[0].x > 0.0f)
        uv = frac(uv) * MatAux3[0].xy + MatAux3[0].zw;
    float4 baseTex = Tex0.SampleLevel(SampLinearWrap, uv, 0);
    if (!isAlphaPass && MatAux3[0].x > 0.0f)
        baseTex.a = 1.0f;
    s.alpha = baseTex.a * Param0.w;
    if (!isAlphaPass) {
        clip(s.alpha - 0.999f);
    } else {
        clip(s.alpha - 0.01f);
        // The alpha/forward layer normally rejects opaque coverage: opaque
        // materials belong to the deferred G-Buffer. Additive ("Add") layers
        // are light, not coverage, so they stay in the forward pass even with
        // full material alpha.
        if (s.alpha > 0.999f && Param5.z < 0.5f)
            clip(-1.0f);
    }
    s.albedoSrgb = saturate(baseTex.rgb * Param0.rgb);
    if (Param5.w > 0.5f) {
        // PMX sphere mapping uses the geometric view normal. Tint alpha is the
        // strength of the effect, independent of the material's coverage.
        float2 sphereUv = baseN.xy * float2(0.5f, -0.5f) + 0.5f;
        float3 sphere = Tex14.SampleLevel(SampLinearWrap, sphereUv, 0).rgb;
        float4 tint = MatAux4[0], bias = MatAux4[1];
        float weight = tint.w + bias.w;
        float3 effect = (sphere * tint.rgb + bias.rgb) * weight;
        s.albedoSrgb = saturate(Param5.w > 1.5f ? s.albedoSrgb + effect
                                               : s.albedoSrgb * (effect + (1.0f - weight)));
    }
    float3 n = baseN;
    if (Param4.x > 0.0f) {
        float3 nm = Tex1.SampleLevel(SampLinearWrap, uv, 0).xyz * 2.0f - 1.0f;
        nm.xy *= Param4.x;
        nm = normalize(nm);
        float3x3 tbn = ComputeCotangentFrame(baseN, i.viewPos, uv);
        n = normalize(mul(nm, tbn));
    }
    s.normal = n;
    s.smoothness = saturate(Param1.x);
    if (Param4.y > 0.5f) {
        float rSample = Tex2.SampleLevel(SampLinearWrap, uv, 0).r;
        s.smoothness = saturate(1.0f - rSample);
    }
    float metalness = saturate(Param1.y);
    if (Param4.z > 0.5f) {
        metalness = saturate(Tex3.SampleLevel(SampLinearWrap, uv, 0).r);
    }
    s.customA = saturate(Param1.z);
    s.modelId = (int)(Param1.w + 0.5f);
    float3 linearAlbedo = srgb2linear(s.albedoSrgb);
    // Packed .x materials use the same three-way mixture as MakeBsdf:
    // diffuse dielectric, glossy dielectric and conductor. Ordinary MMD
    // materials use the metalness workflow with a separate dielectric F0.
    bool packed = s.modelId == SHADINGMODELID_DEFAULT && s.customA > 0.5f;
    float dielectricGloss = packed ? s.smoothness : 1.0f;
    s.glossyWeight = packed ? lerp(metalness, 1.0f, s.smoothness) : metalness;
    s.f0 = lerp(Param2.rgb * dielectricGloss, linearAlbedo, metalness);
    s.emissiveIntensity = Param2.w;
    s.customB = Param3.yzw;
    if (Param5.x > 0.5f) {
        float3 emTex = Tex5.SampleLevel(SampLinearWrap, uv, 0).rgb;
        float emLum = dot(emTex, float3(0.299f, 0.587f, 0.114f));
        if (emLum > 0.01f) {
            s.modelId = SHADINGMODELID_EMISSIVE;
            s.emissiveIntensity = max(s.emissiveIntensity, 1.0f) * emLum;
            s.customB = emTex;
        }
    }
    s.visibility = saturate(Param3.x);
    if (Param4.w > 0.5f) {
        s.visibility *= saturate(Tex4.SampleLevel(SampLinearWrap, uv, 0).r);
    }
    return s;
}

#endif // MDS_RAY_COMMON_HLSLI
