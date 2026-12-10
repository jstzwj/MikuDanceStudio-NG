#include "pt_sampling.hlsli"
#include "reference_spectrum.hlsli"
#include "reference_bsdf.hlsli"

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
    uint sampleCount, tileHeight, filmPixels, saveLinear;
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
        return lerp(lerp(EnvTexel(env,base), EnvTexel(env,base+int2(1,0)), f.x),
                           lerp(EnvTexel(env,base+int2(0,1)), EnvTexel(env,base+1), f.x), f.y) * scene[4].w;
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
        n += normal.xyz;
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

bool IntersectVertex(float3 origin,float3 dir,inout uint rng,out PtVertex vertex) {
    vertex=(PtVertex)0;
    Surface s;
    uint seed=WangHash(rng);
    Hit h=CoveredHit(origin,dir,1e30f,seed,s);
    if (h.triangleId==Miss) return false;
    uint t=TriangleRow(h.triangleId), m=s.material;
    float3 n=normalize(cross(scene[t+2].xyz-scene[t].xyz,scene[t+4].xyz-scene[t].xyz));
    vertex.normal=dot(n,s.normal)<0 ? -n : n;
    vertex.opticalNormal=vertex.normal;
    if (asuint(scene[t+6].y)!=0u) {
        float3 shading = (1.f-h.bary.x-h.bary.y)*scene[t+1].xyz +
                         h.bary.x*scene[t+3].xyz + h.bary.y*scene[t+5].xyz;
        if (dot(shading,vertex.normal)>0.f) vertex.opticalNormal=normalize(shading);
    }
    vertex.primitiveId=h.triangleId;
    vertex.position=origin+h.distance*dir;
    vertex.distance=h.distance;
    vertex.color=s.color.rgb;
    vertex.emission=scene[m+5].x && dot(dir,n)>=0 ? 0 : scene[m+1].rgb*scene[m+1].w;
    vertex.extinction=scene[m+3].rgb;
    vertex.smoothness=scene[m].w;
    vertex.metallic=scene[m+2].x;
    vertex.roughness=scene[m+2].w;
    vertex.ior=scene[m+2].y;
    vertex.abbe=scene[m+3].w;
    vertex.glass=scene[m+2].z>0.5;
    return true;
}
float3 Environment(float3 dir) { return Sky(dir); }
bool Blocked(float3 origin,float3 dir,float distance,inout uint rng) {
    Surface s;
    uint seed=WangHash(rng);
    return CoveredHit(origin,dir,distance,seed,s).triangleId!=Miss;
}
PtLightSample SampleLight(float3 pos,inout uint rng) {
    uint start=asuint(scene[14].x), count=asuint(scene[14].y);
    float total=scene[14].z;
    float area=Random01(rng)*total;
    uint lo=0, hi=count-1;
    [loop] while (lo<hi) {
        uint mid=lo+(hi-lo)/2;
        if (scene[start+mid].y<area) lo=mid+1; else hi=mid;
    }
    uint t=TriangleRow(asuint(scene[start+lo].x));
    float r=sqrt(Random01(rng)), v=Random01(rng);
    float3 bary=float3(1-r,r*(1-v),r*v);
    float3 e1=scene[t+2].xyz-scene[t].xyz,e2=scene[t+4].xyz-scene[t].xyz;
    PtLightSample ls;
    ls.position=scene[t].xyz+bary.y*e1+bary.z*e2;
    float cosine=dot(normalize(pos-ls.position),normalize(cross(e1,e2)));
    uint m=asuint(scene[10].z)+asuint(scene[t+6].x)*7;
    ls.projectedArea=total*(scene[m+5].x ? max(0,cosine) : abs(cosine));
    float2 uv=0;
    [unroll] for (uint i=0;i<3;++i) uv+=bary[i]*float2(scene[t+2*i].w,scene[t+2*i+1].w);
    ls.radiance=scene[m+1].rgb*scene[m+1].w*MaterialCoverage(m,asuint(scene[m+4]),uv);
    return ls;
}
#define PT_SCENE
PtRange CatalogueCell(float3 position) {
    PtRange r = (PtRange)0;
    if (asuint(scene[15].w)==0) return r;
    uint grid = uint(scene[16].w);
    uint3 p = uint3(clamp((position-scene[16].xyz)*scene[17].xyz,0.f,float(grid-1)));
    uint3 cell = asuint(scene[asuint(scene[15].x)+(p.x*grid+p.y)*grid+p.z].xyz);
    r.begin=cell.x; r.count=cell.y; r.total=cell.z;
    return r;
}
PtEntry CatalogueEntry(uint i) {
    uint row=asuint(scene[15].z)+7*i;
    uint4 key=asuint(scene[row]);
    PtEntry entry;
    entry.key.a=key.x; entry.key.b=key.y; entry.key.c=key.z; entry.key.d=key.w;
    entry.hits=asuint(scene[row+1].x); entry.cumulative=asuint(scene[row+1].y);
    entry.incoming=scene[row+2].xyz; entry.curved=scene[row+2].w!=0;
    entry.anchor=scene[row+3].xyz; entry.gradientX=scene[row+4].xyz; entry.gradientY=scene[row+5].xyz;
    entry.a=scene[row+6].x; entry.b=scene[row+6].y; entry.c=scene[row+6].z; entry.d=scene[row+6].w;
    return entry;
}
PtFace CatalogueFace(uint id) {
    uint t=TriangleRow(id);
    uint m=asuint(scene[10].z)+asuint(scene[t+6].x)*7;
    float3 n=normalize(cross(scene[t+2].xyz-scene[t].xyz,scene[t+4].xyz-scene[t].xyz));
    PtFace f;
    f.normal=dot(n,scene[t+1].xyz+scene[t+3].xyz+scene[t+5].xyz)<0.f ? -n : n;
    f.ior=scene[m+2].y; f.abbe=scene[m+3].w;
    f.corner=scene[t].xyz; f.edge1=scene[t+2].xyz-f.corner; f.edge2=scene[t+4].xyz-f.corner;
    return f;
}
#define PT_ARGS
#define PT_LOOP [loop]
#include "reference_transport.hlsli"
PtFilmSample Trace(float3 origin,float3 dir,uint rng,uint first,bool trackSolarCaustics) {
    PtLighting lights;
    lights.sunDirection=normalize(scene[8].xyz);
    lights.sunEnergy=scene[9].rgb*scene[8].w;
    lights.sunWidth=scene[9].w;
    lights.emitterArea=scene[14].z;
    lights.opaqueLimit=asuint(scene[13].x);
    lights.glassLimit=asuint(scene[13].y);
    lights.transparent=scene[7].w!=0;
    lights.shadowMode=asuint(scene[13].z);
    lights.trackSolarCaustics=trackSolarCaustics;
    lights.connectionSamples=asuint(scene[15].y);
    return Integrate(lights,origin,dir,rng,first);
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
    bool suppress = filmPixels != 0 && asuint(scene[13].w) != 0;
    uint peakOffset = 5 * filmPixels + 4 * index;
    PreviewPeaks peaks = (PreviewPeaks)0;
    if (sampleStart) {
        [unroll] for (uint c=0; c<4; ++c) sum[c] = asfloat(film[radiance+c]);
        if (suppress) {
            [unroll] for (uint c=0; c<3; ++c) peaks.largest[c] = asfloat(film[peakOffset+c]);
            peaks.runnerUp = asfloat(film[peakOffset+3]);
        }
    }
    // A dynamic dispatch loop also keeps FXC from specializing the entire
    // integrator for every one of the 48 fixed quadrature bands.
    float4 integral = 0;
    float3 solarCaustic = 0;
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
        PtFilmSample result = Trace(scene[0].xyz + offset*ortho,dir,rng,
                                    SpectralPaths==1 ? start : band,suppress);
        integral += float4(result.rgb, result.covered ? 1.f : 0.f);
        if (suppress) solarCaustic += result.solarCaustic;
        if (band+1==SpectralPaths) {
            float4 cameraSample = integral / float(SpectralPaths);
            sum += cameraSample;
            if (suppress) peaks = TrackPreviewSample(peaks, solarCaustic / float(SpectralPaths));
            solarCaustic = 0;
            integral = 0;
        }
    }
    uint completed = sampleStart + sampleCount;
    if (saveLinear || filmPixels || completed < image.z) {
        [unroll] for (uint c=0; c<4; ++c) film[radiance+c] = asuint(sum[c]);
    }
    if (!filmPixels && completed < image.z) return;
    if (suppress) {
        [unroll] for (uint c=0; c<3; ++c) film[peakOffset+c] = asuint(peaks.largest[c]);
        film[peakOffset+3] = asuint(peaks.runnerUp);
        sum.rgb = PreviewDisplaySum(peaks, sum.rgb, completed);
    }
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
