#include "pt_sampling.hlsli"
#include "reference_spectrum.hlsli"

#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#else
#define BIND(n)
#endif
// Immutable scene rows are shared by inline ray query and compute BVH traversal.
BIND(0) StructuredBuffer<float4> scene : register(t0);
BIND(1) RWStructuredBuffer<uint> film : register(u0);
BIND(2) cbuffer DispatchParams : register(b0) {
    uint2 tileOrigin;
    uint tileWidth, sampleStart;
    uint sampleCount, tileHeight, filmPixels;
};
#ifdef MDS_RAY_QUERY
BIND(3) RaytracingAccelerationStructure world : register(t1);
#endif

struct Hit {
    uint triangleId;
    float distance;
    float2 bary;
};
static const uint Miss = 0xffffffffu;
uint TriangleRow(uint id) { return asuint(scene[10].x) + id * 7; }

Hit Closest(float3 origin, float3 direction, float nearT, float farT) {
    Hit hit;
    hit.triangleId = Miss;
    hit.distance = farT;
    hit.bary = 0;
#ifdef MDS_RAY_QUERY
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = nearT;
    ray.TMax = farT;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(world, RAY_FLAG_FORCE_OPAQUE, 255, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        hit.triangleId = query.CommittedPrimitiveIndex();
        hit.distance = query.CommittedRayT();
        hit.bary = query.CommittedTriangleBarycentrics();
    }
#else
    float3 inv = 1.0 / (sign(direction) * max(abs(direction), 1e-20) + (direction == 0) * 1e-20);
    uint nodes = asuint(scene[10].w);
    uint count = asuint(scene[11].x);
    [loop] for (uint i = 0; i < count;) {
        float4 lo = scene[nodes + 2 * i], hi = scene[nodes + 2 * i + 1];
        float3 a = (lo.xyz - origin) * inv, b = (hi.xyz - origin) * inv;
        float3 t0 = min(a, b), t1 = max(a, b);
        if (max(nearT, max(t0.x, max(t0.y, t0.z))) > min(hit.distance, min(t1.x, min(t1.y, t1.z)))) {
            i = asuint(hi.w); // first node after this subtree
            continue;
        }
        ++i;
        uint id = asuint(lo.w);
        if (id == Miss) continue;
        uint base = TriangleRow(id);
        float3 p = scene[base].xyz;
        float3 e1 = scene[base + 2].xyz - p, e2 = scene[base + 4].xyz - p;
        float3 h = cross(direction, e2);
        float det = dot(e1, h);
        if (abs(det) < 1e-9) continue;
        float3 d = origin - p, q = cross(d, e1);
        float u = dot(d, h) / det, v = dot(direction, q) / det, t = dot(e2, q) / det;
        if (u >= 0 && v >= 0 && u + v <= 1 && t >= nearT && t < hit.distance) {
            hit.triangleId = id;
            hit.distance = t;
            hit.bary = float2(u, v);
        }
    }
#endif
    return hit;
}

int Wrap(int x, int n) { return (x % n + n) % n; }
float4 Texel(uint4 info, int2 p) {
    uint pixel = Wrap(p.y, int(info.z)) * info.y + Wrap(p.x, int(info.y));
    uint packed = asuint(scene[info.x + pixel / 4])[pixel % 4];
    float4 rgba = float4(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255, packed >> 24) / 255.0;
    rgba.rgb = lerp(rgba.rgb / 12.92, pow((rgba.rgb + 0.055) / 1.055, 2.4), step(0.04045, rgba.rgb));
    return rgba;
}
float MaterialCoverage(uint mat, uint4 info, float2 uv) {
    float coverage = scene[mat + 5].w;
    if (info.y != 0)
        coverage *= Texel(info, int2(frac(uv) * float2(info.yz))).a;
    return saturate(coverage);
}
float4 SampleMaterial(uint mat, float2 uv) {
    uint4 info = asuint(scene[mat + 4]);
    float4 c = float4(scene[mat].rgb, MaterialCoverage(mat, info, uv));
    if (info.y != 0) {
        float2 p = frac(uv) * float2(info.yz) - 0.5;
        int2 base = int2(floor(p));
        float2 f = frac(p);
        float3 rgb = lerp(lerp(Texel(info, base).rgb, Texel(info, base + int2(1,0)).rgb, f.x),
                          lerp(Texel(info, base + int2(0,1)).rgb, Texel(info, base + 1).rgb, f.x), f.y);
        c.rgb *= rgb;
    }
    int2 checker = int2(floor(uv * scene[mat + 6].w));
    if (info.w && ((checker.x + checker.y) & 1)) c.rgb *= scene[mat + 6].rgb;
    return c;
}
float3 EnvTexel(uint4 env, int2 p) {
    return scene[env.y + clamp(p.y, 0, int(env.w)-1) * env.z + Wrap(p.x, int(env.z))].rgb;
}
float3 Sky(float3 d) {
    if (scene[5].w == 0) return scene[7].rgb;
    uint4 env = asuint(scene[11]);
    if (env.z > 0) {
        float2 p = float2(0.5 + atan2(d.x,-d.z)/(2*PT_PI), 0.5 - asin(clamp(d.y,-1,1))/PT_PI)
                 * float2(env.zw) - 0.5;
        int2 base = int2(floor(p));
        float2 f = frac(p);
        return min(8, lerp(lerp(EnvTexel(env,base), EnvTexel(env,base+int2(1,0)), f.x),
                           lerp(EnvTexel(env,base+int2(0,1)), EnvTexel(env,base+1), f.x), f.y)) * scene[4].w;
    }
    return scene[4].w * lerp(scene[5].rgb, d.y >= 0 ? scene[4].rgb : scene[6].rgb,
                             pow(abs(d.y), d.y >= 0 ? 0.55 : 0.45));
}
struct Surface { float3 normal; float4 color; uint material; };
Surface GetSurface(Hit hit) {
    uint base = TriangleRow(hit.triangleId);
    float3 w = float3(1 - hit.bary.x - hit.bary.y, hit.bary);
    Surface s;
    float2 uv = 0;
    float3 n = 0;
    [unroll] for (uint i=0; i<3; ++i) {
        float4 p = scene[base + i*2], normal = scene[base + i*2+1];
        uv += w[i] * float2(p.w, normal.w);
        n += w[i] * normal.xyz;
    }
    if (dot(n,n) < 1e-12) n = cross(scene[base+2].xyz-scene[base].xyz, scene[base+4].xyz-scene[base].xyz);
    s.normal = normalize(n);
    s.material = asuint(scene[10].z) + asuint(scene[base+6].x) * 7;
    s.color = SampleMaterial(s.material, uv);
    return s;
}
// Coverage is stochastic on primary, secondary and shadow rays.
Hit CoveredHit(float3 origin, float3 dir, float farT, inout uint rng, out Surface surface) {
    float nearT = 1e-4;
    surface = (Surface)0;
    [loop] for (;;) {
        Hit h = Closest(origin, dir, nearT, farT);
        if (h.triangleId == Miss) return h;
        surface = GetSurface(h);
        uint coverageSeed = rng ^ (h.triangleId * 0x9e3779b9u);
        if (surface.color.a >= 1 || Random01(coverageSeed) < surface.color.a) return h;
        nearT = max(h.distance + 1e-5, asfloat(asuint(h.distance) + 1));
        if (nearT >= farT) { h.triangleId = Miss; return h; }
    }
}
float3 Shadow(float3 origin, float3 dir, float distance, uint rng, out bool crossedGlass, uint first) {
    crossedGlass = false;
    float3 visibility = 1;
    [loop] for (uint i=0;i<8 && distance>1e-4;++i) {
        Surface surface;
        Hit hit = CoveredHit(origin,dir,distance,rng,surface);
        if (hit.triangleId == Miss) return visibility;
        uint mat=surface.material;
        if (scene[mat+2].z<=0.5) return 0;
        crossedGlass = true;
        // Refracted optical thickness + Fresnel transmission, matching the CPU
        // reference. Visibility still follows the straight shadow segment; the
        // refraction only corrects the transmitted colour and thickness.
        float3 n = dot(surface.normal,dir)<0 ? surface.normal : -surface.normal;
        bool entering = dot(surface.normal,dir)<0;
        float ior = GlassIor(scene[mat+2].y, scene[mat+3].w, first);
        float n1 = entering ? 1.0 : ior, n2 = entering ? ior : 1.0;
        float entryFresnel = FresnelDielectric(n1,n2,dir,n);
        if (entryFresnel>=1.0-1e-4) return 0;
        visibility *= 1.0-entryFresnel;

        Surface straightExitSurface;
        Hit straightExit=CoveredHit(origin+(hit.distance+0.001)*dir,dir,4,rng,straightExitSurface);
        float straightThickness = straightExit.triangleId==Miss ? 0.05 : straightExit.distance;
        if (straightExit.triangleId!=Miss) {
            float3 exitN = dot(straightExitSurface.normal,dir)>0
                               ? -straightExitSurface.normal
                               : straightExitSurface.normal;
            float exitFresnel = FresnelDielectric(ior,1.0,dir,exitN);
            if (exitFresnel>=1.0-1e-4) return 0;
            visibility *= 1.0-exitFresnel;
        }

        float3 refracted = refract(dir,n,n1/n2);
        if (dot(refracted,refracted)<1e-8) return 0;
        Surface refractedExitSurface;
        Hit refractedExit=CoveredHit(origin+(hit.distance+0.001)*refracted,refracted,4,rng,
                                     refractedExitSurface);
        float opticalThickness = refractedExit.triangleId==Miss
                                     ? straightThickness
                                     : refractedExit.distance;
        float3 tint=saturate(ToSpectrum(scene[mat].rgb,first));
        float3 extinction=ToSpectrum(scene[mat+3].rgb,first);
        float colorfulness=1.0-min(tint.r,min(tint.g,tint.b));
        float baseline=0.10*saturate(colorfulness);
        float3 density=((1-tint)+baseline*tint)*max(0,extinction);
        visibility *= exp(-density*opticalThickness);
        float advance=hit.distance+straightThickness+0.002;
        distance-=advance;
        origin+=dir*advance;
    }
    return visibility;
}

float3 SampleEmitter(float3 pos,float3 n,float diffuseChance,inout uint rng,uint first) {
    uint start=asuint(scene[14].x), count=asuint(scene[14].y);
    float total=scene[14].z;
    float area=Random01(rng)*total;
    uint lo=0, hi=count-1;
    [loop] while (lo<hi) {
        uint mid=lo+(hi-lo)/2;
        if (scene[start+mid].y<area) lo=mid+1; else hi=mid;
    }
    uint tri=TriangleRow(asuint(scene[start+lo].x));
    float r=sqrt(Random01(rng)), v=Random01(rng);
    float3 e1=scene[tri+2].xyz-scene[tri].xyz, e2=scene[tri+4].xyz-scene[tri].xyz;
    float3 delta=scene[tri].xyz+r*((1-v)*e1+v*e2)-pos;
    float dist2=dot(delta,delta);
    if (dist2<1e-8) return 0;
    float dist=sqrt(dist2);
    float3 dir=delta/dist;
    float cosines=max(0,dot(n,dir))*abs(dot(dir,normalize(cross(e1,e2))));
    if (cosines<=0 || dist<=0.001) return 0;
    uint m=asuint(scene[10].z)+asuint(scene[tri+6].x)*7;
    float3 bary = float3(1-r, r*(1-v), r*v);
    float2 uv = 0;
    [unroll] for (uint i=0; i<3; ++i)
        uv += bary[i] * float2(scene[tri+i*2].w, scene[tri+i*2+1].w);
    float coverage = MaterialCoverage(m, asuint(scene[m+4]), uv);
    if (coverage <= 0) return 0;
    float3 shadow = delta - n*0.0015;
    bool crossedGlass;
    float3 visibility = Shadow(pos+n*0.0015, normalize(shadow), length(shadow)-0.001, rng, crossedGlass, first);
    float projectedArea = cosines * total;
    float competingPdf = crossedGlass ? 0 : diffuseChance * projectedArea;
    float contribution = coverage * projectedArea / (dist2*PT_PI + competingPdf);
    return ToSpectrum(scene[m+1].rgb * scene[m+1].w,first) * visibility * contribution;
}
float4 Trace(float3 origin, float3 dir, uint rng, uint first) {
    float3 sum = 0, weight = 1;
    float3 directRgb = 0;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    float3 beforeDispersion = 0;
    bool heroOnly = false;
#endif
    uint opaque = 0, glass = 0;
    uint4 limits = asuint(scene[13]);
    bool covered = false, specular = true;
    float diffusePdf = 0;
    [loop] for (uint bounce=0; bounce<=limits.x+limits.y; ++bounce) {
        Surface s;
        Hit h = CoveredHit(origin, dir, 1e30, rng, s);
        if (h.triangleId == Miss) {
            if (covered) sum += weight * ToSpectrum(Sky(dir),first);
            else if (scene[7].w == 0) directRgb = Sky(dir);
            break;
        }
        float3 pos = origin + h.distance * dir;
        uint m = s.material;
        float4 bsdf = scene[m+2];
        float3 emission = scene[m+1].rgb * scene[m+1].w;
        if (!covered) directRgb = emission;
        emission = ToSpectrum(emission,first);
        if (covered && ((specular && max(weight.x,max(weight.y,weight.z)) <= 2) || (!limits.w && !asuint(scene[14].y))))
            sum += weight * emission;
        else if (!specular && diffusePdf > 0 && any(emission > 1e-6)) {
            uint tri = TriangleRow(h.triangleId);
            float3 normal = normalize(cross(scene[tri+2].xyz - scene[tri].xyz, scene[tri+4].xyz - scene[tri].xyz));
            float scaledPdf = diffusePdf * scene[14].z * abs(dot(dir, normal));
            sum += weight * emission * (scaledPdf / (h.distance*h.distance + scaledPdf));
        }
        covered = true;
        float3 albedo = ToSpectrum(s.color.rgb,first);
        bool entering = dot(dir,s.normal) < 0;
        float3 n = entering ? s.normal : -s.normal;
        bool frosted=false;
        if (bsdf.z>0.5 && bsdf.w>0.02) frosted=Random01(rng)<min(0.5,1.2*bsdf.w);
        if (bsdf.z > 0.5 && !frosted) {
            if (glass++ >= limits.y) break;
            float3 micro = n;
            if (bsdf.w>0) micro=normalize(n+bsdf.w*RandomUnitVector(rng));
            float ior = GlassIor(bsdf.y,scene[m+3].w,first);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            if (!heroOnly && scene[m+3].w>0 && bsdf.y>1) {
                beforeDispersion=sum;
                weight.yz=0;
                heroOnly=true;
            }
#endif
            float n1 = entering ? 1 : ior, n2 = entering ? ior : 1;
            float f = FresnelDielectric(n1,n2,dir,micro);
            float3 refracted = refract(dir,micro,n1/n2);
            bool transmit = dot(refracted,refracted)>1e-8 && Random01(rng)>f;
            if (!entering) weight *= exp(-(1-saturate(albedo))*h.distance*max(0,ToSpectrum(scene[m+3].rgb,first)));
            dir = normalize(transmit ? refracted : reflect(dir,micro));
            origin = pos + (transmit ? -n : n)*0.0015;
            specular = true;
        } else {
            if (opaque++ >= limits.x) break;
            float smoothness = scene[m].w;
            float p = lerp(bsdf.x,1,FresnelSchlick(1,bsdf.y,dir,n)*smoothness);
            if (asuint(scene[14].y)) sum+=weight*albedo*SampleEmitter(pos,n,1-p,rng,first);
            [loop] for (uint light=0; light<=limits.w; ++light) {
                float3 L, intensity;
                float farT = 1e30;
                if (light == 0) {
                    if (scene[8].w <= 0) continue;
                    L = normalize(scene[8].xyz);
                    intensity = scene[9].rgb * scene[8].w;
                } else {
                    uint l = limits.z + (light-1)*5;
                    float3 delta = scene[l].xyz + Random01(rng)*scene[l+1].xyz + Random01(rng)*scene[l+2].xyz - pos;
                    float dist2 = max(1e-8,dot(delta,delta));
                    farT = sqrt(dist2)-0.002;
                    L = delta*rsqrt(dist2);
                    float cosLight = -dot(L,scene[l+4].xyz);
                    if (scene[l+4].w > 0) cosLight = abs(cosLight);
                    intensity = scene[l+3].rgb * scene[l+3].w * max(0,cosLight)/dist2;
                }
                float cosine = dot(n,L);
                if (cosine <= 0 || farT <= 0 || !any(intensity>0)) continue;
                bool crossedGlass;
                sum += weight*albedo*ToSpectrum(intensity,first)*Shadow(pos+n*0.0015,L,farT,rng,crossedGlass,first)*(cosine/PT_PI);
            }
            specular = Random01(rng) < p;
            float3 diffuse = normalize(n+RandomUnitVector(rng));
            dir = specular ? normalize(lerp(diffuse,reflect(dir,n),smoothness)) : diffuse;
            diffusePdf = (1-p) * saturate(dot(n, dir)) / PT_PI;
            float f0=(1-bsdf.y)/(1+bsdf.y);
            weight *= specular ? lerp(f0*f0,albedo,bsdf.x)/max(0.001,p) : albedo/max(0.001,1-p);
            weight=min(weight,32);
            origin = pos+n*0.0015;
        }
        float keep = max(weight.x,max(weight.y,weight.z));
        if (keep < 1) {
            if (keep <= 0 || Random01(rng) > keep) break;
            weight /= keep;
        }
    }
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    if (heroOnly) sum.x = beforeDispersion.x + 3*(sum.x-beforeDispersion.x);
#endif
    return float4(directRgb + ToFilm(sum,first),covered ? 1 : 0);
}

[numthreads(8,8,1)]
void ReferenceCS(uint3 id : SV_DispatchThreadID) {
    if (id.x>=tileWidth || id.y>=tileHeight) return;
    uint2 pixel = id.xy + tileOrigin;
    uint4 image = asuint(scene[12]);
    uint index = id.y*tileWidth + id.x;
    float4 sum = 0;
    if (filmPixels) index = pixel.y * image.x + pixel.x;
    // Packed display pixels come first so a preview needs only one RGBA8 readback.
    uint radiance = (filmPixels ? filmPixels : tileWidth * tileHeight) + index * 4;
    if (sampleStart) {
        [unroll] for (uint c=0; c<4; ++c) sum[c] = asfloat(film[radiance+c]);
    }
    // A dynamic dispatch loop also keeps FXC from specializing the entire
    // integrator for every one of the 48 fixed quadrature bands.
    float4 integral = 0;
    [loop] for (uint path=0; path<sampleCount*SpectralPaths; ++path) {
        uint s = sampleStart + path/SpectralPaths;
        uint band = path%SpectralPaths;
        uint rng = (pixel.x*1973u + pixel.y*9277u + (s+image.w)*26699u)|1u;
        float jx = Random01(rng), jy = Random01(rng);
        float2 ndc = ((float2(pixel)+float2(jx,jy))/float2(image.xy)*2-1)*float2(1,-1);
        float3 offset = scene[2].xyz*(ndc.x*scene[2].w) + scene[3].xyz*ndc.y;
        float ortho = scene[1].w;
        float3 dir = ortho>0 ? scene[1].xyz : normalize(scene[1].xyz+offset*scene[0].w);
        uint start = FirstBand((pixel.x*1973u + pixel.y*9277u + image.w*26699u)|1u,s);
        integral += Trace(scene[0].xyz + offset*ortho,dir,rng,SpectralPaths==1 ? start : band);
        if (band+1==SpectralPaths) {
            sum += integral / float(SpectralPaths);
            integral = 0;
        }
    }
    uint completed = sampleStart + sampleCount;
    if (filmPixels || completed < image.z) {
        [unroll] for (uint c=0; c<4; ++c) film[radiance+c] = asuint(sum[c]);
    }
    if (!filmPixels && completed < image.z) return;
    if (filmPixels || completed == image.z) {
        float3 x = max(0,sum.rgb * scene[3].w / (scene[7].w ? max(1,sum.a) : float(completed)));
        if (scene[6].w) x = saturate((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14));
        x = saturate(x);
        x = lerp(12.92*x,1.055*pow(x,1.0/2.4)-0.055,step(0.0031308,x));
        sum = round(saturate(float4(x,scene[7].w ? sum.a/completed : 1))*255);
    }
    uint4 rgba = uint4(sum);
    film[index] = rgba.x | (rgba.y << 8) | (rgba.z << 16) | (rgba.w << 24);
}
