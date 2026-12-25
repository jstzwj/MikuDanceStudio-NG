// Point/spot intensity uses the scene's legacy falloff. Finite emitters are
// specified in radiance. Their weights already include projected solid angle.
float LocalLightFalloff(float3 delta, float range, int type, float4 axis, float inner) {
    float d2 = dot(delta, delta);
    float r2 = d2 / max(range * range, 1e-6f);
    float fade = saturate(1.0f - r2 * r2);
    float a = fade * fade;
    if (type < 2)
        a /= d2 + 1.0f;
    if (type == 1) {
        float cosAngle = dot(-delta, axis.xyz) * rsqrt(max(d2, 1e-8f));
        a *= smoothstep(axis.w, max(inner, axis.w + 1e-5f), cosAngle);
    }
    return a;
}

// Sample the emitter in world space. Neither the tangent frame nor the
// incident direction depends on the camera or the receiver's reflection.
float4 FiniteLightSample(int type, float3 delta, float3 normal, float2 extent, float2 u) {
    float d2 = max(dot(delta, delta), 1e-10f);
    float3 axis = type == 2 ? delta * rsqrt(d2) : normal;
    float3 up = abs(axis.y) < 0.98f ? float3(0,1,0) : float3(1,0,0);
    float3 x = normalize(cross(up, axis));
    float3 y = cross(axis, x);
    if (type == 2) {
        // Uniform solid angle over the visible spherical cap.
        float s2 = saturate(extent.x * extent.x / d2);
        float cap = s2 / (1.0f + sqrt(1.0f - s2));
        float c = 1.0f - cap * u.x;
        float sn, cs;
        sincos(6.283185307f * u.y, sn, cs);
        float3 dir = axis * c + (x * cs + y * sn) * sqrt(saturate(1.0f - c * c));
        return float4(dir, 6.283185307f * cap);
    }

    // Two-sided rectangle. With theta = atan(x/|z|) and s = y/length(P),
    // dOmega = dtheta ds. Even at close range the integral stays bounded.
    float z = dot(delta, axis);
    if (abs(z) < 1e-6f)
        return 0.0f;
    float2 theta = atan((dot(delta, x) + float2(-extent.x, extent.x)) / abs(z));
    float px = abs(z) * tan(lerp(theta.x, theta.y, u.x));
    float r2 = z * z + px * px;
    float2 ends = dot(delta, y) + float2(-extent.y, extent.y);
    float2 heights = ends * rsqrt(r2 + ends * ends);
    float s = lerp(heights.x, heights.y, u.y);
    float3 dir = (z * axis + px * x) * sqrt(saturate(1.0f - s * s) / r2) + y * s;
    return float4(dir, (theta.y - theta.x) * (heights.y - heights.x));
}

#ifdef MDS_RAY_COMMON_HLSLI
void IntegrateLocalLight(MaterialParam m, float3 V, float3 delta, float4 colorType, float4 axis,
                         float2 extent, float falloff, float shadow, out float3 diff, out float3 spec) {
    diff = 0.0f;
    spec = 0.0f;
    if (falloff <= 0.0f || shadow <= 0.0f || dot(delta, delta) < 1e-10f)
        return;
    int type = int(colorType.w);
    if (type < 2) {
        EvaluateSurfaceBRDF(m, m.normal, normalize(delta), V, shadow, diff, spec);
    } else {
        float3 worldDelta = mul(float4(delta, 0.0f), MatAux0).xyz;
        float3 worldAxis = normalize(mul(float4(axis.xyz, 0.0f), MatAux0).xyz);
        // Fixed quadrature avoids frame noise. Offset successive spherical
        // rings so the azimuth samples do not form four radial spokes.
        [loop] for (int k = 0; k < 16; ++k) {
            float2 u = (float2(k / 4, k % 4) + 0.5f) * 0.25f;
            if (type == 2)
                u.y += float(k / 4) * 0.0954915f;
            float4 sampleL = FiniteLightSample(type, worldDelta, worldAxis, max(extent, 0.0f), u);
            float3 L = mul((float3x3)MatAux0, sampleL.xyz);
            float3 d, s;
            float weight = sampleL.w / 16.0f;
            EvaluateSurfaceBRDF(m, m.normal, L, V, shadow, weight, d, s);
            diff += d * weight;
            spec += s * weight;
        }
    }
    diff *= colorType.rgb * falloff;
    spec *= colorType.rgb * falloff;
}
#else
// Secondary Lambertian receivers use four angular cells and one shared
// visibility ray to the centre. Keep the same geometry and radiance units.
float3 EvaluateAnalyticLightsAtHit(float3 hitPos, float3 hitN, float3 hitAlbedo, float hitBias) {
    float3 accum = 0.0f;
    [loop] for (uint li = 0u; li < min(gLightMeta.x, 4u); ++li) {
        float3 delta = gLightPosRange[li].xyz - hitPos;
        float dist = length(delta);
        int type = int(gLightColorType[li].w);
        float falloff = LocalLightFalloff(delta, gLightPosRange[li].w, type, gLightDirOuter[li], gLightAux[li].x);
        if (falloff <= 0.0f || dist < 1e-4f)
            continue;
        float3 L = delta / dist;
        float projected = saturate(dot(hitN, L));
        if (type >= 2) {
            projected = 0.0f;
            [unroll] for (int k = 0; k < 4; ++k) {
                float2 u = (float2(k / 2, k % 2) + 0.5f) * 0.5f;
                if (type == 2)
                    u.y += float(k / 2) * 0.25f;
                float4 sampleL = FiniteLightSample(type, delta, gLightDirOuter[li].xyz, gLightAux[li].yw, u);
                projected += sampleL.w * saturate(dot(hitN, sampleL.xyz)) * 0.25f;
            }
        }
        if (projected <= 0.0f)
            continue;
        float3 visibility = 1.0f;
        if (gLightAux[li].z > 0.5f)
            visibility = LocalLightTransmission(hitPos + hitN * hitBias, L, hitBias, max(dist - hitBias, hitBias));
        accum += visibility * gLightColorType[li].rgb * (projected * falloff);
    }
    return accum * hitAlbedo * 0.31830988618f;
}
#endif
