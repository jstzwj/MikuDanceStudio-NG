// The preview keeps the display prefix, two histories and filtered ACEScg
// in the worker's existing UAV. Dispatch barriers separate the three stages.
static const uint MotionTrace = 4u, MotionFilter = 5u, MotionDisplay = 6u;
static const uint HistoryStride = 11u;

float MotionLuma(float3 color) {
    return max(0.f, dot(color, float3(.272229f,.674082f,.053689f)));
}
float3 MotionRead3(uint address) {
    return asfloat(uint3(film[address],film[address+1],film[address+2]));
}
void MotionWrite3(uint address,float3 value) {
    film[address]=asuint(value.x);
    film[address+1]=asuint(value.y);
    film[address+2]=asuint(value.z);
}
uint MotionAddress(uint2 p,uint2 size,uint frame) {
    return filmPixels + HistoryStride*((frame&1u)*size.x*size.y+p.y*size.x+p.x);
}
uint FilterAddress(int2 p,uint2 size) {
    uint2 q=uint2(clamp(p,int2(0,0),int2(size)-1));
    return filmPixels+2u*HistoryStride*size.x*size.y+3u*(q.y*size.x+q.x);
}

// Reconstruct the same point on the previous pose. Camera-only updates
// require just four old camera rows, and reuse current world positions.
bool ProjectHistory(uint meta,Hit h,float3 p,out float2 uv,out float depth) {
    if (scene[meta+5].z>0.f) {
        uint v=meta+6u+3u*h.triangleId;
        p=scene[v].xyz*(1.f-h.bary.x-h.bary.y)+scene[v+1].xyz*h.bary.x+scene[v+2].xyz*h.bary.y;
    }
    float3 delta=p-scene[meta].xyz;
    depth=dot(delta,scene[meta+1].xyz);
    float ortho=scene[meta+1].w;
    float halfHeight=ortho>0.f ? ortho : depth*scene[meta].w;
    uv=.5f+.5f*float2(dot(delta,scene[meta+2].xyz)/scene[meta+2].w,
                        -dot(delta,scene[meta+3].xyz))/max(halfHeight,1e-7f);
    return depth>0.f && all(uv>=0.f) && all(uv<1.f);
}

void AccumulateMotion(uint2 pixel,uint2 size,PtCamera camera,float2 jitter,float3 color,uint seed) {
    uint meta=asuint(scene[20].w);
    float4 config=scene[meta+4];
    float2 uv=(float2(pixel)+jitter)/float2(size);
    float3 offset=camera.right*((2.f*uv.x-1.f)*camera.aspect)+camera.up*(1.f-2.f*uv.y);
    float3 origin=camera.orthographic ? camera.eye+offset*camera.halfHeight : camera.eye;
    float3 ray=camera.orthographic ? camera.forward : normalize(camera.forward+offset*camera.halfHeight);
    Surface s;
    Hit h=CoveredHit(origin,ray,1e30f,seed,s);
    float3 normal=0;
    float depth=0, count=1, l=MotionLuma(color);
    float2 moments=float2(l,l*l);
    uint surface=Miss;
    if (h.triangleId!=Miss) {
        uint t=TriangleRow(h.triangleId);
        float3 p=origin+ray*h.distance;
        depth=dot(p-camera.eye,camera.forward);
        normal=CatalogueShading(h.triangleId,h.bary.x,h.bary.y,scene[t+6].yzw);
        if (dot(normal,ray)>0.f) normal=-normal;
        // The front surface only approximates motion behind glass. Limit its
        // lifetime and require closer depth and normal agreement.
        bool specular=scene[s.material+2].z>.5f || scene[s.material].w>=.98f;
        bool stable=s.color.a>=1.f;
        surface=stable ? asuint(scene[t+6].x) : Miss;
        if (specular) {
            config.x=min(config.x,6.f);
            config.y=min(config.y,.02f);
            config.z=max(config.z,.95f);
        }
        float2 prevUv; float prevZ;
        if (sampleStart>0u && stable && ProjectHistory(meta,h,p,prevUv,prevZ) &&
            all(abs(prevUv-uv)<.25f)) {
            uint2 q=min(uint2(prevUv*float2(size)),size-1u);
            uint old=MotionAddress(q,size,sampleStart-1u);
            float z=asfloat(film[old+3]);
            if (film[old+7]==surface && abs(z-prevZ)<=config.y*max(.001f,prevZ) &&
                dot(normal,MotionRead3(old+4))>=config.z) {
                count=min(config.x,asfloat(film[old+10])+1.f);
                float alpha=max(config.w,rcp(count));
                color=lerp(MotionRead3(old),color,alpha);
                float2 history=asfloat(uint2(film[old+8],film[old+9]));
                moments=lerp(history,moments,alpha);
            }
        }
    }
    uint dst=MotionAddress(pixel,size,sampleStart);
    MotionWrite3(dst,color);
    film[dst+3]=asuint(depth);
    MotionWrite3(dst+4,normal);
    film[dst+7]=surface;
    film[dst+8]=asuint(moments.x);
    film[dst+9]=asuint(moments.y);
    film[dst+10]=asuint(count);
}

// One edge-aware reconstruction pass. Never feed the spatial blur back
// into the history, which would widen silhouettes on successive frames.
void FilterMotion(uint2 p,uint2 size) {
    uint center=MotionAddress(p,size,sampleStart);
    float3 color=MotionRead3(center);
    uint id=film[center+7];
    if (id!=Miss) {
        float3 normal=MotionRead3(center+4);
        float z=asfloat(film[center+3]);
        float l=asfloat(film[center+8]);
        float var=max(0.f,asfloat(film[center+9])-l*l);
        float count=asfloat(film[center+10]);
        float sigma=.01f + 4.f*sqrt(var/count)+(l+.1f)/count;
        float weight=4.f;
        color*=weight;
        [loop] for (int j=-1;j<=1;++j) {
            [loop] for (int i=-1;i<=1;++i) {
                int2 q=int2(p)+int2(i,j);
                if ((i==0 && j==0) || any(q<0) || any(q>=int2(size))) continue;
                uint tap=MotionAddress(uint2(q),size,sampleStart);
                if (film[tap+7]!=id) continue;
                float dz=abs(z-asfloat(film[tap+3]))/max(.0001f,z*.02f);
                float dn=1.f-saturate(dot(normal,MotionRead3(tap+4)));
                float dl=abs(l-asfloat(film[tap+8]))/sigma;
                float w=(i==0 || j==0 ? 2.f : 1.f)*exp(-dz-32.f*dn-dl);
                color+=w*MotionRead3(tap);
                weight+=w;
            }
        }
        color/=weight;
    }
    MotionWrite3(FilterAddress(int2(p),size),color);
}
float3 ReconstructMotion(uint2 p,uint2 extent) {
    uint2 size=uint2(scene[asuint(scene[20].w)+5].xy);
    float2 pos=(float2(p)+.5f)*float2(size)/float2(extent)-.5f;
    int2 q=int2(floor(pos));
    float2 f=frac(pos);
    float3 a=lerp(MotionRead3(FilterAddress(q,size)),MotionRead3(FilterAddress(q+int2(1,0),size)),f.x);
    float3 b=lerp(MotionRead3(FilterAddress(q+int2(0,1),size)),MotionRead3(FilterAddress(q+int2(1,1),size)),f.x);
    return lerp(a,b,f.y);
}
