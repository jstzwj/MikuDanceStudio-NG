#include "pt_sampling.hlsli"
#include "reference_sampler.hlsli"
#include "reference_spectrum.hlsli"
#include "reference_bsdf.hlsli"

#ifdef __spirv__
#define BIND(n) [[vk::binding(n, 0)]]
#else
#define BIND(n)
#endif
// Immutable scene rows are shared by inline ray query and compute BVH traversal.
// D3D registers match the RHI compute slots (slot == register index); SPIR-V
// uses the explicit [[vk::binding]] indices above instead.
BIND(0) StructuredBuffer<float4> scene : register(t0);
BIND(1) RWStructuredBuffer<uint> film : register(u1);
BIND(2) cbuffer DispatchParams : register(b2) {
    uint2 tileOrigin;
    uint tileWidth, sampleStart;
    uint sampleCount, tileHeight, filmPixels, saveLinear;
};
#ifdef MDS_RAY_QUERY
BIND(3) RaytracingAccelerationStructure world : register(t3);
#endif

struct Hit {
    uint triangleId;
    float distance;
    float2 bary;
};
static const uint Miss = 0xffffffffu;
uint TriangleRow(uint id) { return asuint(scene[10].x) + id * 7; }

#ifndef MDS_RAY_QUERY
// Project into ray space with the largest direction component as z.
// Evaluate a shared edge from its two endpoints only. Prevent asymmetric
// multiply-add contraction when the adjacent face reverses the edge.
float3 RayAxes(float3 v,uint major) {
    return major==0u ? v.yzx : (major==1u ? v.zxy : v);
}
float EdgeFunction(float2 a,float2 b) {
    precise float edge=a.x*b.y-a.y*b.x;
    return edge;
}
#endif

Hit Closest(float3 origin, float3 direction, float nearT, float farT, bool anyHit) {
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
    query.TraceRayInline(world, anyHit ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE, 255, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        hit.triangleId = query.CommittedPrimitiveIndex();
        hit.distance = query.CommittedRayT();
        hit.bary = query.CommittedTriangleBarycentrics();
    }
#else
    float3 inv = 1.0 / (sign(direction) * max(abs(direction), 1e-20) + (direction == 0) * 1e-20);
    float3 ad=abs(direction);
    uint major=ad.x>ad.y ? (ad.x>ad.z ? 0u : 2u) : (ad.y>ad.z ? 1u : 2u);
    float3 d=RayAxes(direction,major);
    float2 shear=d.xy/d.z;
    uint nodes = asuint(scene[10].w);
    uint count = asuint(scene[11].x);
    uint bestRank = Miss;
    [loop] for (uint i = 0; i < count;) {
        float4 lo = scene[nodes + 2 * i], hi = scene[nodes + 2 * i + 1];
        float3 a = (lo.xyz - origin) * inv, b = (hi.xyz - origin) * inv;
        float3 t0 = min(a, b), t1 = max(a, b);
        if (max(nearT, max(t0.x, max(t0.y, t0.z))) > min(hit.distance, min(t1.x, min(t1.y, t1.z)))) {
            i = asuint(lo.w) == Miss ? asuint(hi.w) : i + 1;
            continue;
        }
        ++i;
        uint id = asuint(lo.w);
        if (id == Miss) continue;
        uint base = TriangleRow(id);
        float3 p=RayAxes(scene[base].xyz-origin,major);
        float3 q=RayAxes(scene[base+2].xyz-origin,major);
        float3 r=RayAxes(scene[base+4].xyz-origin,major);
        p.xy-=shear*p.z; q.xy-=shear*q.z; r.xy-=shear*r.z;
        float3 weights=float3(EdgeFunction(q.xy,r.xy),EdgeFunction(r.xy,p.xy),EdgeFunction(p.xy,q.xy));
        if (any(weights<0.f) && any(weights>0.f)) continue;
        float det=weights.x+weights.y+weights.z;
        if (det==0.f) continue;
        float t=dot(weights,float3(p.z,q.z,r.z))/(det*d.z);
        if (t >= nearT &&
            (t < hit.distance || (t == hit.distance && hit.triangleId != Miss && asuint(hi.w) < bestRank))) {
            bestRank = asuint(hi.w);
            hit.triangleId = id;
            hit.distance = t;
            hit.bary = weights.yz/det;
            if (anyHit) return hit;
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
    rgba.rgb = SrgbLinearToAcescg(rgba.rgb);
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
struct Surface { float4 color; uint material; };
Surface GetSurface(Hit hit) {
    uint base = TriangleRow(hit.triangleId);
    float3 w = float3(1 - hit.bary.x - hit.bary.y, hit.bary);
    Surface s;
    float2 uv = 0;
    [unroll] for (uint i=0; i<3; ++i) {
        float4 p = scene[base + i*2], normal = scene[base + i*2+1];
        uv += w[i] * float2(p.w, normal.w);
    }
    s.material = asuint(scene[10].z) + asuint(scene[base+6].x) * 7;
    s.color = SampleMaterial(s.material, uv);
    return s;
}
// Coverage is stochastic on primary, secondary and shadow rays.
Hit CoveredHit(float3 origin, float3 dir, float farT, inout uint rng, out Surface surface) {
    float nearT = 1e-4;
    surface = (Surface)0;
    [loop] for (;;) {
        Hit h = Closest(origin, dir, nearT, farT, false);
        if (h.triangleId == Miss) return h;
        surface = GetSurface(h);
        uint coverageSeed = rng ^ (h.triangleId * 0x9e3779b9u);
        if (surface.color.a >= 1 || Random01(coverageSeed) < surface.color.a) return h;
        nearT = max(h.distance + 1e-5, asfloat(asuint(h.distance) + 1));
        if (nearT >= farT) { h.triangleId = Miss; return h; }
    }
}

float3 CatalogueShading(uint id,float u,float v,float3 boundary) {
    uint t=TriangleRow(id);
    float3 n=(1.f-u-v)*scene[t+1].xyz+u*scene[t+3].xyz+v*scene[t+5].xyz;
    return dot(n,n)>=1e-12f && dot(n,boundary)>0.f ? normalize(n) : boundary;
}
bool IntersectVertex(float3 origin,float3 dir,inout uint rng,out PtVertex vertex) {
    vertex=(PtVertex)0;
    Surface s;
    uint seed=WangHash(rng);
    Hit h=CoveredHit(origin,dir,1e30f,seed,s);
    if (h.triangleId==Miss) return false;
    uint t=TriangleRow(h.triangleId), m=s.material;
    vertex.geometricNormal=scene[t+6].yzw;
    vertex.shadingNormal=CatalogueShading(h.triangleId,h.bary.x,h.bary.y,vertex.geometricNormal);
    vertex.primitiveId=h.triangleId;
    vertex.materialId=asuint(scene[t+6].x);
    vertex.position=origin+h.distance*dir;
    vertex.distance=h.distance;
    vertex.color=s.color.rgb;
    float3 winding=cross(scene[t+2].xyz-scene[t].xyz,scene[t+4].xyz-scene[t].xyz);
    vertex.emission=scene[m+5].x && dot(dir,winding)>=0 ? 0 : scene[m+1].rgb*scene[m+1].w;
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
    if (scene[14].w != 0.f)
        return distance > 1e-4f && Closest(origin,dir,1e-4f,distance,true).triangleId!=Miss;
    return CoveredHit(origin,dir,distance,seed,s).triangleId!=Miss;
}
PtLightSample SampleLight(float3 pos,float xi,float u,float v) {
    uint start=asuint(scene[14].x), count=asuint(scene[14].y);
    float total=scene[14].z;
    float area=xi*total;
    uint lo=0, hi=count-1;
    [loop] while (lo<hi) {
        uint mid=lo+(hi-lo)/2;
        if (scene[start+mid].y<area) lo=mid+1; else hi=mid;
    }
    uint t=TriangleRow(asuint(scene[start+lo].x));
    float r=sqrt(u);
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
float3 IndirectDirection(uint id) {
    uint base=asuint(scene[17].w);
    return base==0u ? float3(0,0,0) : scene[base+id].xyz;
}
uint OpticalPatch(uint id) {
    return asuint(scene[asuint(scene[19].w)+id/4u])[id&3u];
}
PtEntry CatalogueEntry(uint i) {
    uint row=asuint(scene[15].z)+(ChainCapacity/4u+6u)*i;
    PtEntry entry;
    entry.key.head=asuint(scene[row]);
    entry.key.middle=asuint(scene[row+1]);
    entry.key.tail=asuint(scene[row+2]);
    row+=2u;
    entry.hits=asuint(scene[row+1].x); entry.cumulative=asuint(scene[row+1].y);
    entry.familyBegin=asuint(scene[row+1].z); entry.familyEnd=asuint(scene[row+1].w);
    entry.incoming=scene[row+2].xyz; entry.curved=scene[row+2].w!=0;
    entry.anchor=scene[row+3].xyz; entry.gradientX=scene[row+4].xyz; entry.gradientY=scene[row+5].xyz;
    entry.a=scene[row+6].x; entry.b=scene[row+6].y; entry.c=scene[row+6].z; entry.d=scene[row+6].w;
    return entry;
}
PtRange DirectionGuide(float3 position) {
    PtRange r = (PtRange)0;
    uint grid=uint(scene[16].w);
    if (!grid) return r;
    uint3 p=uint3(clamp((position-scene[16].xyz)*scene[17].xyz,0.f,float(grid-1)))/4u;
    uint side=(grid+3u)/4u, base=asuint(scene[19].y);
    uint2 range=asuint(scene[base+1u+(p.x*side+p.y)*side+p.z].xy);
    if (!range.y) range=asuint(scene[base].xy);
    r.begin=range.x; r.count=range.y;
    return r;
}
PtLobe GuideLobe(uint i) {
    uint base=asuint(scene[19].z)+3u*i;
    PtLobe l;
    l.center=scene[base].xyz; l.radius=scene[base].w;
    l.direction=scene[base+1].xyz; l.width=scene[base+1].w; l.probability=scene[base+2].x;
    return l;
}
PtFace CatalogueFace(uint id) {
    uint t=TriangleRow(id);
    uint m=asuint(scene[10].z)+asuint(scene[t+6].x)*7;
    PtFace f;
    f.normal=scene[t+6].yzw;
    f.ior=scene[m+2].y; f.abbe=scene[m+3].w;
    f.glass=scene[m+2].z>.5f;
    f.corner=scene[t].xyz; f.edge1=scene[t+2].xyz-f.corner; f.edge2=scene[t+4].xyz-f.corner;
    return f;
}
bool InsideGlassBounds(float3 p) {
    return all(p>scene[20].xyz) && all(p<scene[21].xyz);
}
PtSpot LoadSpot(uint index) {
    uint row=asuint(scene[22].x)+4u*index;
    PtSpot s;
    s.position=scene[row].xyz; s.range=scene[row].w;
    s.direction=scene[row+1].xyz; s.innerCos=scene[row+1].w;
    s.intensity=scene[row+2].rgb; s.outerCos=scene[row+2].w;
    s.castShadow=scene[row+3].x!=0.f;
    return s;
}
uint ParticleOffset() {
    return (asuint(scene[13].w)!=0u ? 9u : 5u)*filmPixels;
}
void DepositParticle(float x,float y,float3 value) {
    uint2 size=asuint(scene[12].xy);
    uint2 pixel=min(uint2(float2(x,y)*size),size-1u);
    uint base=ParticleOffset()+3u*(pixel.y*size.x+pixel.x);
    [unroll] for(uint c=0;c<3;++c) {
        uint previous=film[base+c], found;
        [allow_uav_condition] for(;;) {
            InterlockedCompareExchange(film[base+c],previous,asuint(asfloat(previous)+value[c]),found);
            if(found==previous) break;
            previous=found;
        }
    }
}
#define PT_ARGS
#define PT_LOOP [loop]
#include "reference_transport.hlsli"
PtLighting SceneLighting(bool trackSolarCaustics) {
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
    lights.traceSolarParticles=scene[18].w>0.f && filmPixels!=0u;
    lights.opticalCenter=scene[18].xyz; lights.opticalRadius=scene[18].w; lights.launchDistance=scene[19].x;
    lights.spotCount=asuint(scene[22].y);
    return lights;
}
#include "reference_temporal.hlsli"

[numthreads(8,8,1)]
void ReferenceCS(uint3 id : SV_DispatchThreadID) {
    if (id.x>=tileWidth || id.y>=tileHeight) return;
    uint2 pixel = id.xy + tileOrigin;
    uint4 image = asuint(scene[12]);
    if (saveLinear==MotionFilter) {
        FilterMotion(pixel,uint2(tileWidth,tileHeight));
        return;
    }
    bool motion=saveLinear==MotionTrace;
    bool display=saveLinear==MotionDisplay;
    if (motion) image.xy=uint2(tileWidth,tileHeight);
    if(saveLinear==2u) {
        uint base=ParticleOffset()+3u*(pixel.y*image.x+pixel.x);
        film[base]=0; film[base+1]=0; film[base+2]=0;
        return;
    }
    PtCamera camera;
    camera.eye=scene[0].xyz; camera.forward=scene[1].xyz;
    camera.right=scene[2].xyz; camera.up=scene[3].xyz;
    camera.orthographic=scene[1].w>0.f;
    camera.halfHeight=camera.orthographic ? scene[1].w : scene[0].w;
    camera.aspect=scene[2].w;
    if(saveLinear==3u) {
        uint stream=(pixel.y*image.x+pixel.x)^0x969a349bu; WangHash(stream);
        [loop] for(uint k=0;k<sampleCount;++k) {
            uint idx=sampleStart+k, rng=stream^(image.w+idx)*0x9e3779b9u; WangHash(rng);
            TraceLightParticle(SceneLighting(false),camera,rng,FirstBand(stream^image.w,idx));
        }
    }
    uint index = id.y*tileWidth + id.x;
    float4 sum = 0;
    if (filmPixels) index = pixel.y * image.x + pixel.x;
    // Packed display pixels come first so a preview needs only one RGBA8 readback.
    uint radiance = (filmPixels ? filmPixels : tileWidth * tileHeight) + index * 4;
    bool suppress = !motion && !display && filmPixels != 0 && asuint(scene[13].w) != 0;
    uint peakOffset = 5 * filmPixels + 4 * index;
    PreviewPeaks peaks = (PreviewPeaks)0;
    bool particles=!motion && !display && (scene[18].w>0.f || asuint(scene[22].z)!=0u) && filmPixels!=0u;
    bool resolve=display || (particles && saveLinear!=3u);
    if (!motion && !display && (sampleStart || resolve)) {
        [unroll] for (uint c=0; c<4; ++c) sum[c] = asfloat(film[radiance+c]);
        if (suppress) {
            [unroll] for (uint c=0; c<3; ++c) peaks.largest[c] = asfloat(film[peakOffset+c]);
            peaks.runnerUp = asfloat(film[peakOffset+3]);
        }
    }
    if (display) {
        sum=float4(ReconstructMotion(pixel,image.xy),1.f);
    } else if (resolve) {
        uint base=ParticleOffset()+3u*index;
        [unroll] for(uint c=0;c<3;++c) sum[c]+=asfloat(film[base+c]);
    }
    // A dynamic dispatch loop also keeps FXC from specializing the entire
    // integrator for every one of the 48 fixed quadrature bands.
    float4 integral = 0;
    float3 solarCaustic = 0;
    float2 motionJitter=0;
    PtLighting lights=SceneLighting(suppress);
    if (motion) {
        lights.connectionSamples=0u;
        lights.traceSolarParticles=false;
        lights.opaqueLimit=2u;
        lights.glassLimit=6u;
    }
    [loop] for (uint path=0; path<(resolve ? 0u : sampleCount*SpectralPaths); ++path) {
        uint s = sampleStart + path/SpectralPaths;
        uint band = path%SpectralPaths;
        uint pixelSeed=(pixel.x*1973u+pixel.y*9277u+image.w*26699u)|1u;
        bool redistribute=lights.traceSolarParticles && !suppress && scene[7].w==0.f;
        uint rng=redistribute ? pixelSeed^(s*0x9e3779b9u) : ((pixel.x*1973u+pixel.y*9277u+(s+image.w)*26699u)|1u);
        // Preserve both path streams when replacing their camera draws.
        Random01(rng);
        Random01(rng);
        ReferenceSample2D jitter = ReferenceCameraJitter(pixel.x, pixel.y, s, image.w);
        uint start = FirstBand(pixelSeed,s);
        motionJitter=float2(jitter.x,jitter.y);
        PtFilmSample result=TraceSensor(lights,camera,image.x,image.y,pixel.x,pixel.y,
                                        jitter.x,jitter.y,rng,SpectralPaths==1 ? start : band,
                                        redistribute,pixelSeed,s);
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
    if (motion) {
        AccumulateMotion(pixel,image.xy,camera,motionJitter,sum.rgb,index^sampleStart);
        return;
    }
    uint completed = display ? 1u : sampleStart + sampleCount;
    if (!display && (saveLinear || filmPixels || completed < image.z)) {
        [unroll] for (uint c=0; c<4; ++c) film[radiance+c] = asuint(sum[c]);
    }
    if (!filmPixels && completed < image.z) return;
    if (suppress) {
        [unroll] for (uint c=0; c<3; ++c) film[peakOffset+c] = asuint(peaks.largest[c]);
        film[peakOffset+3] = asuint(peaks.runnerUp);
        sum.rgb = PreviewDisplaySum(peaks, sum.rgb, completed);
    }
    if (saveLinear==3u) return;
    if (filmPixels || completed == image.z) {
        float3 x = AcescgToSrgbLinear(sum.rgb);
        x = max(0, x * scene[3].w / (scene[7].w ? max(1,sum.a) : float(completed)));
        if (scene[6].w) x = saturate((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14));
        x = saturate(x);
        x = lerp(12.92*x,1.055*pow(x,1.0/2.4)-0.055,step(0.0031308,x));
        sum = round(saturate(float4(x,scene[7].w ? sum.a/completed : 1))*255);
    }
    uint4 rgba = uint4(sum);
    film[index] = rgba.x | (rgba.y << 8) | (rgba.z << 16) | (rgba.w << 24);
}
