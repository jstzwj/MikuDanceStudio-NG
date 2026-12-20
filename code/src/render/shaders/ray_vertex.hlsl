// MikuDanceStudio-NG Portable Ray-MMD Vertex Shaders (HLSL SM6.0 / SPIR-V 1.3)

#include "ray_common.hlsli"

// ============================================================================
// Vertex Shaders
// ============================================================================

FullscreenVSOut FullscreenVS(FullscreenVSIn i) {
    FullscreenVSOut o;
    o.pos = float4(i.pos.xy, 0.0f, 1.0f);
    o.uv = i.uv;
    return o;
}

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
