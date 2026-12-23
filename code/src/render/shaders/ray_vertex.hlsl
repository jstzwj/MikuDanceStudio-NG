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

// Per-pixel motion vector vertex shader.
// When Param5.z > 0.5 (dynamic/skinned/morphed mesh), the previous frame's
// local-space position is packed into i.normal; otherwise i.pos is reused.
// MatAux0 = prevWorld, MatAux1 = prevViewProj, MatAux2 = prevView.
MeshVSOut MotionVectorVS(MeshVSIn i) {
    MeshVSOut o;
    float4 currWp = mul(float4(i.pos, 1.0f), MatWorld);
    float4 currVp = mul(currWp, MatView);
    o.pos = mul(currVp, MatProj);

    float3 prevLocal = (Param5.z > 0.5f) ? i.normal : i.pos;
    float4 prevWp = mul(float4(prevLocal, 1.0f), MatAux0);
    float4 prevClip = mul(prevWp, MatAux1);
    float prevViewZ = mul(prevWp, MatAux2).z;

    o.worldPos = float3(prevClip.xy, prevClip.w);
    o.viewPos = float3(prevViewZ, o.pos.w, 0.0f);
    o.viewNormal = float3(0.0f, 0.0f, 1.0f);
    o.uv = i.uv;
    return o;
}
