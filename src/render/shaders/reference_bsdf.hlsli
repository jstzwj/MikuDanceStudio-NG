// Shared CPU / shader implementation. Directions point away from the surface.
// The frame is oriented toward wo. A continuous value is f * abs(cos(theta_i)).
struct PtFrame {
    float3 x, y, z;
};
PtFrame MakeFrame(float3 n) {
    PtFrame f;
    f.z = n;
    f.x = normalize(cross(abs(n[2]) < 0.9f ? float3(0,0,1) : float3(0,1,0), n));
    f.y = cross(n, f.x);
    return f;
}
float3 ToLocal(PtFrame f, float3 w) { return float3(dot(w,f.x), dot(w,f.y), dot(w,f.z)); }
float3 ToWorld(PtFrame f, float3 w) { return f.x*w[0] + f.y*w[1] + f.z*w[2]; }

float InterfaceFresnel(float cosine, float eta) {
    if (eta == 1.f) return 0.f;
    float c = saturate(cosine);
    float sin2 = (1.f-c)*(1.f+c)/(eta*eta);
    if (sin2 >= 1.f) return 1.f;
    float t = sqrt(1.f-sin2);
    float rs = (c-eta*t)/(c+eta*t);
    float rp = (eta*c-t)/(eta*c+t);
    return 0.5f*(rs*rs+rp*rp);
}
float SmithG1(float c, float alpha) {
    if (c <= 0.f) return 0.f;
    return 2.f*c/(c+sqrt(c*c+alpha*alpha*max(0.f,1.f-c*c)));
}
// Isotropic GGX visible-normal sampling (Heitz 2018), in the stretched frame.
float3 VisibleNormal(float3 wo, float alpha, float u, float v) {
    float3 view = normalize(float3(alpha*wo[0],alpha*wo[1],wo[2]));
    PtFrame frame = MakeFrame(view);
    // The first disk axis must lie in the macrosurface plane.
    if (view[0]*view[0]+view[1]*view[1] > 0.f) {
        frame.x = normalize(float3(-view[1],view[0],0));
        frame.y = cross(view,frame.x);
    }
    float r = sqrt(u), phi = 2.f*PT_PI*v;
    float x = r*cos(phi), y = r*sin(phi);
    float blend = 0.5f*(1.f+view[2]);
    y = (1.f-blend)*sqrt(max(0.f,1.f-x*x)) + blend*y;
    float3 h = ToWorld(frame,float3(x,y,sqrt(max(0.f,1.f-x*x-y*y))));
    return normalize(float3(alpha*h[0],alpha*h[1],max(0.f,h[2])));
}

struct PtBsdf {
    float3 albedo;
    float3 guide;
    float alpha, metal, glossy, eta;
    bool glass;
};
PtBsdf MakeBsdf(float3 albedo, float smoothness, float metallic, float roughness,
                float eta, bool glass) {
    PtBsdf b;
    b.albedo = saturate(albedo);
    b.guide = float3(0,0,0);
    b.metal = saturate(metallic);
    b.glossy = b.metal + (1.f-b.metal)*saturate(smoothness);
    float r = glass ? saturate(roughness) : 1.f-saturate(smoothness);
    b.alpha = r < 0.01f || (glass && eta == 1.f) ? 0.f : r*r;
    b.eta = eta;
    b.glass = glass;
    return b;
}
float3 ReflectionColor(PtBsdf b, float cosine) {
    float x = 1.f-saturate(cosine);
    float grazing = x*x*x*x*x;
    float3 one = float3(1,1,1);
    return (b.albedo*(1.f-grazing)+one*grazing)*b.metal +
           one*((b.glossy-b.metal)*InterfaceFresnel(cosine,b.eta));
}
struct BsdfValue {
    float3 energy;
    float pdf;
};
BsdfValue EvaluateBsdf(PtBsdf b, float3 wo, float3 wi) {
    BsdfValue result;
    float co = wo[2], ci = wi[2];
    float diffuse = b.glass ? 0.f : (1.f-b.glossy)*max(0.f,ci)/PT_PI;
    // The conditional azimuth follows the Poisson kernel on the unit circle.
    float guide2=dot(b.guide,b.guide);
    result.pdf = diffuse;
    if (guide2>0.f && diffuse>0.f) {
        float offset2=guide2*(wi[0]*wi[0]+wi[1]*wi[1]);
        result.pdf *= (1.f-offset2)/(1.f+offset2-2.f*dot(b.guide,wi));
    }
    result.energy = b.albedo*diffuse;
    if (co <= 0.f || ci == 0.f || b.alpha == 0.f || (!b.glass && (ci < 0.f || b.glossy == 0.f)))
        return result;
    bool transmit = ci < 0.f;
    float3 hv = wo + wi*(transmit ? b.eta : 1.f);
    if (dot(hv,hv) == 0.f) return result;
    float3 h = normalize(hv);
    if (h[2] < 0.f) h = -h;
    float oh = dot(wo,h), ih = dot(wi,h);
    if (oh <= 0.f || ih*ci <= 0.f) return result;
    float a2 = b.alpha*b.alpha;
    float d = h[0]*h[0] + h[1]*h[1] + a2*h[2]*h[2];
    float visiblePdf = a2/(PT_PI*d*d)*SmithG1(co,b.alpha)*oh/co;
    float g = SmithG1(abs(ci),b.alpha);
    if (b.glass) {
        float f = InterfaceFresnel(oh,b.eta);
        float denom = oh/b.eta + ih;
        result.pdf = transmit ? visiblePdf*(1.f-f)*abs(ih)/(denom*denom) : visiblePdf*f/(4.f*oh);
        float value = result.pdf*g*(transmit ? 1.f/(b.eta*b.eta) : 1.f);
        result.energy = float3(value,value,value);
    } else {
        float reflectionPdf = visiblePdf/(4.f*oh);
        result.pdf += b.glossy*reflectionPdf;
        result.energy += ReflectionColor(b,oh)*(reflectionPdf*g);
    }
    return result;
}

struct BsdfSample {
    float3 wi, weight;
    float pdf; // Zero identifies a discrete (delta) event.
};
BsdfSample SampleBsdf(PtBsdf b, float3 wo, float u, float v, float choice) {
    BsdfSample s;
    s.weight = float3(0,0,0);
    s.pdf = 0.f;
    s.wi = float3(0,0,1);
    if (wo[2] <= 0.f) return s;
    if (b.glass || choice < b.glossy) {
        float3 h = b.alpha > 0.f ? VisibleNormal(wo,b.alpha,u,v) : float3(0,0,1);
        float oh = dot(wo,h);
        bool transmit = b.glass && choice >= InterfaceFresnel(oh,b.eta);
        s.wi = transmit ? refract(-wo,h,1.f/b.eta) : reflect(-wo,h);
        if (transmit ? s.wi[2] >= 0.f : s.wi[2] <= 0.f) return s;
        if (b.alpha == 0.f || b.glass) {
            float g = b.alpha == 0.f ? 1.f : SmithG1(abs(s.wi[2]),b.alpha);
            float scale = transmit ? g/(b.eta*b.eta) : g;
            s.weight = b.glass ? float3(scale,scale,scale) : ReflectionColor(b,oh)/b.glossy;
            if (b.alpha > 0.f) s.pdf = EvaluateBsdf(b,wo,s.wi).pdf;
            return s;
        }
    } else {
        float r = sqrt(u), phi = 2.f*PT_PI*v;
        s.wi = float3(r*cos(phi),r*sin(phi),sqrt(1.f-u));
        // Map azimuth z to (z+g)/(1+conj(g)*z), g=r*guide. This preserves
        // the radial distribution and the ordering of the Sobol samples.
        float guide2=dot(b.guide,b.guide);
        if (guide2>0.f) {
            float scale=(1.f-u*guide2)/(1.f+u*guide2+2.f*dot(b.guide,s.wi));
            float3 warped=b.guide*u+(s.wi+b.guide*u)*scale;
            s.wi=float3(warped[0],warped[1],s.wi[2]);
        }
    }
    BsdfValue sampleValue = EvaluateBsdf(b,wo,s.wi);
    s.pdf = sampleValue.pdf;
    if (s.pdf > 0.f) s.weight = sampleValue.energy/s.pdf;
    return s;
}

// Parameters are evaluated at an actual covered triangle. Surface radiance,
// including radiance from visible emitters, is accumulated in linear units.
struct PtVertex {
    uint primitiveId, materialId;
    float3 position, geometricNormal, shadingNormal, color, emission, extinction;
    float distance, smoothness, metallic, roughness, ior, abbe;
    bool glass;
};
struct PtLightSample {
    float3 position, radiance;
    float projectedArea;
};
struct PtSpot {
    float3 position, direction, intensity;
    float innerCos, outerCos, range;
    bool castShadow;
};
struct PtLighting {
    float3 sunDirection, sunEnergy;
    float sunWidth, emitterArea;
    uint opaqueLimit, glassLimit;
    bool transparent;
    uint shadowMode; // 0 = path transport, 1 = straight tint, 2 = refracted thickness.
    bool trackSolarCaustics;
    uint connectionSamples;
    bool traceSolarParticles;
    float3 opticalCenter; float opticalRadius, launchDistance;
    uint spotCount;
};
static const uint ChainCapacity=12u;
// Match the three packed catalogue rows. FXC cannot dynamically index an
// array copied into a struct inside an unbounded transport loop.
struct PtChain { uint4 head,middle,tail; };
uint ChainEvent(PtChain chain,uint i) {
    if (i<4u) return chain.head[i];
    return i<8u ? chain.middle[i&3u] : chain.tail[i&3u];
}
struct PtRange { uint begin,count,total; };
struct PtLobe { float3 center, direction; float radius, width, probability; };
struct PtEntry {
    PtChain key; uint hits,cumulative,familyBegin,familyEnd; float3 incoming; bool curved;
    float3 anchor,gradientX,gradientY; float a,b,c,d;
};
struct PtFace { float3 normal, corner, edge1, edge2; float ior, abbe; bool glass; };

struct PtCamera {
    float3 eye, forward, right, up;
    float halfHeight, aspect;
    bool orthographic;
};
