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

// Signed projected area of a great-circle arc. Scale cancels in atan2 and
// in the unit edge normal, so vertices need no per-edge normalization.
float LtcEdge(float3 a, float3 b) {
    float3 arc = cross(a, b);
    float sine = max(length(arc), 1e-16f);
    return arc.z * (atan2(sine, dot(a, b)) / sine);
}

float3 HorizonIntersection(float3 a, float3 b) {
    return float3(lerp(a.xy, b.xy, a.z / (a.z - b.z)), 0.0f);
}

// Cutting a convex polygon by a hemisphere creates at most one extra edge.
// Track its endpoints explicitly, including when the first vertex is hidden.
struct LtcBoundary {
    float integral;
    float3 enter;
    float3 leave;
};

bool ClipLtcEdge(inout LtcBoundary boundary, inout float3 a, inout float3 b) {
    if (a.z <= 0.0f && b.z <= 0.0f)
        return false;
    if (a.z <= 0.0f) {
        a = HorizonIntersection(a, b);
        boundary.enter = a;
    } else if (b.z <= 0.0f) {
        b = HorizonIntersection(a, b);
        boundary.leave = b;
    }
    boundary.integral += LtcEdge(a, b);
    return true;
}

void AddWarpedEdge(inout LtcBoundary boundary, float3x3 transform, float3 a, float3 b) {
    float3 u = mul(transform, a);
    float3 v = mul(transform, b);
    ClipLtcEdge(boundary, u, v);
}

// Construct the emitter in world space, then integrate in the receiver's
// frame. Clip first to N.L > 0, then to the transformed cosine hemisphere.
// The two horizons generally differ for a glossy lobe at grazing incidence.
float2 EmitterFormFactors(int type, float3 delta, float3 normal, float2 extent,
                          float3x3 frame, float3x3 inverseLtc, bool smoothLobe) {
    bool sphere = type == 2;
    if (extent.x <= 0.0f || (!sphere && extent.y <= 0.0f))
        return 0.0f;
    float3 axis = sphere ? normalize(delta) : normal;
    if (dot(axis, delta) < 0.0f)
        axis = -axis;
    if (!sphere && dot(axis, delta) < 1e-6f)
        return 0.0f;
    float3 up = abs(axis.y) < 0.98f ? float3(0,1,0) : float3(1,0,0);
    float3 tangent = normalize(cross(up, axis));
    float3 x = mul(frame, tangent);
    float3 y = mul(frame, cross(axis, tangent));
    float3 center = mul(frame, delta);
    float support = sphere ? extent.x : abs(x.z) * extent.x + abs(y.z) * extent.y;
    if (center.z + support <= 0.0f)
        return 0.0f;
    float sinRadius = 0.0f;
    float2 rotation = smoothLobe ? float2(0.92387953f, 0.38268343f)
                                 : float2(0.70710678f, 0.70710678f);
    if (sphere) {
        // Approximate only the silhouette. Compensate the projected area
        // by sqrt(step / sin(step)). Resolve smooth reflections with 16
        // edges, and broad lobes with 8.
        sinRadius = saturate(extent.x / length(delta));
#ifndef MDS_RAY_COMMON_HLSLI
        // A fully visible spherical cap has a closed-form Lambert response.
        float nl = dot(frame[2], axis);
        if (nl >= sinRadius)
            return float2(nl * sinRadius * sinRadius, 0.0f);
#endif
        center = mul(frame, axis) * sqrt(max(1.0f - sinRadius * sinRadius, 1e-8f));
        float radius = sinRadius * (smoothLobe ? 1.01300156f : 1.05390737f);
        x *= radius;
        y *= radius;
    } else {
        x *= extent.x;
        y *= extent.y;
    }

    float3 first = sphere ? center + x : center - x - y;
    float3 prev = first;
    float2 ring = float2(1, 0);
    LtcBoundary diffuse = (LtcBoundary)0;
    LtcBoundary glossy = (LtcBoundary)0;
    int sides = sphere ? (smoothLobe ? 16 : 8) : 4;
    [loop] for (int i = 1; i <= sides; ++i) {
        float3 next = first;
        if (i < sides) {
            if (sphere) {
                ring = ring * rotation.x + float2(-ring.y, ring.x) * rotation.y;
                next = center + ring.x * x + ring.y * y;
            } else {
                next = center + (i == 3 ? -x : x) + (i == 1 ? -y : y);
            }
        }
        float3 a = prev;
        float3 b = next;
        prev = next;
        if (ClipLtcEdge(diffuse, a, b))
            AddWarpedEdge(glossy, inverseLtc, a, b);
    }
    diffuse.integral += LtcEdge(diffuse.leave, diffuse.enter);
    AddWarpedEdge(glossy, inverseLtc, diffuse.leave, diffuse.enter);
    glossy.integral += LtcEdge(glossy.leave, glossy.enter);
    float2 factors = saturate(abs(float2(diffuse.integral, glossy.integral)) * 0.15915494309f);
    if (sphere) {
        float cosine = dot(frame[2], axis);
        if (cosine >= sinRadius)
            factors.x = cosine * sinRadius * sinRadius;
    }
    return factors;
}

float3x3 ReceiverFrame(float3 N, float3 V) {
    float3 T = V - dot(N, V) * N;
    if (dot(T, T) < 1e-8f)
        T = cross(abs(N.y) < 0.98f ? float3(0,1,0) : float3(1,0,0), N);
    T = normalize(T);
    return float3x3(T, cross(N, T), N);
}

#ifdef MDS_RAY_COMMON_HLSLI
// Paired with code/tools/analyze/fit_ray_ltc.py. Sample texel centers inside
// each plane, including at roughness and view-angle endpoints.
float2 GgxLtcUv(float roughness, float nv) {
    float2 coord = float2(saturate((roughness - 0.1f) / 0.9f), sqrt(1.0f - sqrt(nv)));
    return (coord * 31.0f + 0.5f) / float2(32, 96);
}

// Directional albedo for F=1 and F=(1-V.H)^5 before polygon clipping.
float2 GgxEnergy(float2 uv) {
    float4 moments = Tex15.SampleLevel(SampLinear, uv + float2(0, 2.0f / 3.0f), 0);
    return (256.0f * moments.xy + moments.zw) / 257.0f;
}

float3x3 GgxLtc(float roughness, float nv, out float2 amplitude) {
    float2 uv = GgxLtcUv(roughness, nv);
    float4 high = Tex15.SampleLevel(SampLinear, uv, 0);
    float4 low = Tex15.SampleLevel(SampLinear, uv + float2(0, 1.0f / 3.0f), 0);
    float4 p = (256.0f * high + low) / 257.0f;
    float2 energy = GgxEnergy(uv);
    float s, c;
    sincos(p.x * (0.5f * PI), s, c);
    float2 invScale = exp(10.0f - 12.0f * p.yz);
    float shear = p.w * 4.0f - 2.0f;
    float3 rowX = float3(c, 0, s) * invScale.x;
    float3 rowY = float3(0, invScale.y, 0);
    float3 rowZ = float3(-s, 0, c) + shear * rowX;
    // Normalize over the physical hemisphere after clipping. The two
    // moments are integrals with F=1 and F=(1-V.H)^5 respectively.
    float slope = s / invScale.x - c * shear;
    float visible = 0.5f * (1.0f + c * rsqrt(max(c * c + slope * slope, 1e-12f)));
    amplitude = energy / visible;
    return float3x3(rowX, rowY, rowZ);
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

// Use projected weights for the smooth angular variation of the Burley
// term. The form factor itself always comes from the clipped boundary.
float BurleyResponse(int type, float3 delta, float3 axis, float2 extent, float3 N, float3 V,
                     float nv, float roughness, float visibility, float formFactor) {
    float2 sum = 0.0f;
    [unroll] for (int i = 0; i < 4; ++i) {
        float2 u = type == 2 ? float2(0.5f, (i + 0.5f) * 0.25f)
                             : 0.5f + float2(i < 2 ? -1 : 1, (i & 1) ? -1 : 1) * 0.28867513f;
        float4 ray = FiniteLightSample(type, delta, axis, extent, u);
        float nl = saturate(dot(N, ray.xyz));
        float fd = (1.0f + dot(V, ray.xyz)) * roughness - 0.5f;
        float burley = (1.0f + fd * pow5(1.0f - nl)) * (1.0f + fd * pow5(1.0f - nv));
        sum += float2(burley * DirectionalVisibility(visibility, nl), 1) * (nl * ray.w);
    }
    // A sliver crossing the horizon can miss all four modulation samples.
    // Fade to the unmodified cosine response as their support vanishes.
    float support = max(sum.y, formFactor);
    return visibility + (sum.x - visibility * sum.y) / max(support, 1e-10f);
}

void IntegrateLocalLight(MaterialParam m, float3 V, float3 delta, float4 colorType, float4 axis,
                         float2 extent, float falloff, float shadow, bool hasTable,
                         out float3 diff, out float3 spec) {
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
        // Only the isotropic GGX kernel is represented by this fit. Preserve
        // the wrapped, cloth, coat and cel responses, and uncovered pixels
        // in the hybrid glass resolve which shares t15 with the LUT.
        bool fitted = hasTable && m.lightModel != SHADINGMODELID_SKIN &&
                      m.lightModel != SHADINGMODELID_SUBSURFACE && m.lightModel != SHADINGMODELID_CLOTH &&
                      m.lightModel != SHADINGMODELID_CLEAR_COAT && m.lightModel != SHADINGMODELID_CEL;
        [branch] if (fitted) {
            float3 Nw = normalize(mul(float4(m.normal, 0.0f), MatAux0).xyz);
            float3 Vw = normalize(mul(float4(V, 0.0f), MatAux0).xyz);
            float nv = saturate(abs(dot(Nw, Vw)));
            float roughness = SmoothnessToRoughness(m.smoothness);
            float2 amplitude;
            float3x3 inverseLtc = GgxLtc(roughness, nv, amplitude);
            float2 factors = EmitterFormFactors(type, worldDelta, worldAxis, extent,
                                                ReceiverFrame(Nw, Vw), inverseLtc, roughness < 0.5f);
            // The fitted Fresnel moment covers the whole lobe. As the emitter
            // shrinks relative to the GGX width, approach Schlick at its center.
            float3 L = normalize(worldDelta);
            float vh = sqrt(saturate(0.5f + 0.5f * dot(Vw, L)));
            float radius2 = type == 2 ? extent.x * extent.x : dot(extent, extent);
            float aperture2 = radius2 / dot(worldDelta, worldDelta);
            float alpha = max(roughness * roughness, 0.01f);
            float centerWeight = alpha * alpha / (alpha * alpha + aperture2);
            float fresnel = lerp(amplitude.y, pow5(1.0f - vh) * amplitude.x, centerWeight);
            float3 scale = m.specular * amplitude.x + (1.0f - m.specular) * fresnel;
            diff = factors.x * shadow * BurleyResponse(type, worldDelta, worldAxis, extent,
                                                       Nw, Vw, nv, roughness, m.visibility, factors.x);
            spec = factors.y * scale * shadow * DirectionalVisibility(m.visibility, dot(Nw, L));
        } else {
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
    }
    diff *= colorType.rgb * falloff;
    spec *= colorType.rgb * falloff;
}
#else
// Exact unpolarized dielectric Fresnel. A total internal reflection keeps
// both the medium and all surviving path energy.
float InterfaceFresnel(float cosI, float cosT, float eta) {
    float rs = (eta * cosI - cosT) / max(eta * cosI + cosT, 1e-6f);
    float rp = (cosI - eta * cosT) / max(cosI + eta * cosT, 1e-6f);
    return saturate(0.5f * (rs * rs + rp * rp));
}

// The hybrid cache stores albedo times (1 - dielectricGloss). Return
// the missing neutral lobe once, at the secondary ray's incident angle.
float DielectricReturn(float dielectricGloss, float ior, float cosine) {
    if (dielectricGloss <= 0.0f || ior <= 1.0f)
        return 0.0f;
    float eta = rcp(ior);
    float cosT = sqrt(saturate(1.0f - eta * eta * (1.0f - cosine * cosine)));
    return dielectricGloss * InterfaceFresnel(cosine, cosT, eta);
}

// Secondary Lambertian hits share the primary identity LTC and use one
// transmission ray to the emitter center. No fitted GGX table is needed.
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
        float projected = saturate(dot(hitN, L)) * 0.31830988618f;
        if (type >= 2) {
            projected = EmitterFormFactors(type, delta, gLightDirOuter[li].xyz, gLightAux[li].yw,
                                           ReceiverFrame(hitN, L), (float3x3)0, false).x;
        }
        if (projected <= 0.0f)
            continue;
        float3 visibility = 1.0f;
        if (gLightAux[li].z > 0.5f)
            visibility = LocalLightTransmission(hitPos + hitN * hitBias, L, hitBias, max(dist - hitBias, hitBias));
        accum += visibility * gLightColorType[li].rgb * (projected * falloff);
    }
    return accum * hitAlbedo;
}
#endif
