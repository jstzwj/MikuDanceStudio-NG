float3 Attenuate(float3 sigma, float distance) {
    return exp(-sigma*distance);
}
float3 OffsetOrigin(float3 p, float3 n, float3 direction) {
    return p+n*(dot(n,direction) < 0.f ? -0.0001f : 0.0001f);
}

uint ChainEvent(PtChain k,uint i) {
    return i==0 ? k.a : (i==1 ? k.b : (i==2 ? k.c : k.d));
}
bool ChainLess(PtChain a,PtChain b) {
    if (a.a!=b.a) return a.a<b.a;
    if (a.b!=b.b) return a.b<b.b;
    if (a.c!=b.c) return a.c<b.c;
    return a.d<b.d;
}
struct PtHistory {
    PtRange cell; PtChain chain; uint length;
    float3 receiver, direction; float receiverPdf;
};
PtHistory EmptyHistory() {
#ifdef __cplusplus
    return {};
#else
    return (PtHistory)0;
#endif
}
PtHistory AppendEvent(PtHistory h,uint code) {
    if (h.cell.count == 0) return h;
    if (h.length==0) h.chain.a=code;
    else if (h.length==1) h.chain.b=code;
    else if (h.length==2) h.chain.c=code;
    else if (h.length==3) h.chain.d=code;
    else h.cell.count=0;
    ++h.length;
    return h;
}
// A partition of unity on the *discrete facet sequence*. Both proposals use
// the same weight, even for dispersive materials or a partially trained cell.
float SolarConnectionWeight(float pmf,float sunWidth) {
    return pmf/(pmf+sunWidth);
}
uint FindEntry(PT_SCENE PtRange cell,PtChain key) {
    uint lo=cell.begin, end=lo+cell.count, hi=end;
    PT_LOOP while (lo<hi) {
        uint mid=lo+(hi-lo)/2;
        if (ChainLess(CatalogueEntry(PT_ARGS mid).key,key)) lo=mid+1; else hi=mid;
    }
    return lo;
}
// Uniform sampling on a parallelogram in the tangent plane has a known
// solid-angle density even when the pilot prediction is inaccurate.
float BeamDensity(PtEntry e,float3 p,float3 wi) {
    PtFrame basis=MakeFrame(e.incoming);
    float cosine=dot(basis.z,wi), det=e.a*e.d-e.b*e.c;
    if (cosine<=0.f || abs(det)<1e-12f) return 0.f;
    float3 offset=p-e.anchor;
    float x=dot(wi,basis.x)/cosine-dot(e.gradientX,offset);
    float y=dot(wi,basis.y)/cosine-dot(e.gradientY,offset);
    if (abs(e.d*x-e.b*y)>abs(det) || abs(e.a*y-e.c*x)>abs(det)) return 0.f;
    return 1.f/(4.f*abs(det)*cosine*cosine*cosine);
}
float OrdinarySunWeight(PT_SCENE PtHistory h,float sunWidth) {
    uint i=FindEntry(PT_ARGS h.cell,h.chain);
    if (i==h.cell.begin+h.cell.count) return 1.f;
    PtEntry e=CatalogueEntry(PT_ARGS i);
    if (ChainLess(h.chain,e.key)) return 1.f;
    float pmf=float(e.hits)/float(h.cell.total);
    if (e.curved) {
        float q=pmf*BeamDensity(e,h.receiver,h.direction);
        return h.receiverPdf/(h.receiverPdf+q);
    }
    return 1.f-SolarConnectionWeight(pmf,sunWidth);
}
PtEntry PickEntry(PT_SCENE PtRange cell,float selector) {
    uint lo=cell.begin, hi=lo+cell.count-1;
    uint pick=uint(selector*float(cell.total));
    PT_LOOP while(lo<hi) {
        uint mid=lo+(hi-lo)/2;
        if (CatalogueEntry(PT_ARGS mid).cumulative<=pick) lo=mid+1; else hi=mid;
    }
    return CatalogueEntry(PT_ARGS lo);
}

// Optional direct-light comparisons for the historical glass-shadow models.
struct GlassVisibility {
    float3 transmission;
    bool crossedGlass;
};
GlassVisibility DiagnosticVisibility(PT_SCENE float3 origin, float3 dir, float distance,
                                    uint seed, uint first, uint iorSlot, uint mode) {
    GlassVisibility result;
    result.transmission = float3(1,1,1);
    result.crossedGlass = false;
    const float epsilon = 0.0001f;
    PT_LOOP for (uint step=0;step<8;++step) {
        PtVertex entry;
        if (!IntersectVertex(PT_ARGS origin,dir,seed,entry) || entry.distance>=distance)
            return result;
        if (!entry.glass) break;
        result.crossedGlass = true;
        float afterEntry = distance-entry.distance;
        bool entering = dot(entry.geometricNormal,dir)<0.f;
        float ior = GlassIor(entry.ior,entry.abbe,iorSlot);
        float thickness = min(0.05f,afterEntry);
        float advance = entry.distance+epsilon;
        float surfaceTransmission = 1.f;
        if (entering) {
            PtVertex exitHit;
            bool paired = IntersectVertex(PT_ARGS entry.position+dir*epsilon,dir,seed,exitHit)
                          && exitHit.distance+epsilon<afterEntry;
            if (paired) {
                // An intervening opaque or nested front face cannot be consumed as an exit.
                if (!exitHit.glass || dot(exitHit.geometricNormal,dir)<=0.f) break;
                thickness = exitHit.distance+epsilon;
                advance += thickness;
            }
            if (mode==2u) {
                float cosEntry = -dot(entry.geometricNormal,dir);
                surfaceTransmission = 1.f-InterfaceFresnel(cosEntry,ior);
                if (paired) {
                    surfaceTransmission *= 1.f-InterfaceFresnel(dot(exitHit.geometricNormal,dir),1.f/ior);
                    float3 inside = refract(dir,entry.geometricNormal,1.f/ior);
                    if (dot(inside,inside)==0.f) break;
                    PtVertex opticalExit;
                    if (IntersectVertex(PT_ARGS entry.position+inside*epsilon,inside,seed,opticalExit)
                        && opticalExit.glass && dot(opticalExit.geometricNormal,inside)>0.f)
                        thickness = opticalExit.distance+epsilon;
                }
            }
        } else {
            thickness = entry.distance;
            if (mode==2u)
                surfaceTransmission = 1.f-InterfaceFresnel(dot(entry.geometricNormal,dir),1.f/ior);
        }
        float3 tint = saturate(ToSpectrum(entry.color,first));
        // Use RGB for this empirical baseline so a wavelength's absorption does
        // not depend on which other wavelengths happen to share its packet.
        float baseline = mode==2u ? 0.1f*(1.f-saturate(min(entry.color[0],min(entry.color[1],entry.color[2])))) : 0.f;
        float3 density = (float3(1,1,1)-tint*(1.f-baseline))*ToSpectrum(entry.extinction,first);
        result.transmission = result.transmission*Attenuate(density,thickness)*surfaceTransmission;
        origin += dir*advance;
        distance -= advance;
        if (distance<=0.f) return result;
    }
    result.transmission = float3(0,0,0);
    return result;
}

#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
// Resume the other two wavelengths at the first dispersive interface. The
// common camera prefix, including emission at this interface, is counted once.
struct DispersionVertex {
    PtVertex hit;
    float3 dir, weight, sigma;
    float etaScale;
    PtHistory history;
    uint rng, opaque, glass;
};
#endif

struct PtFilmSample {
    float3 rgb;
    float3 solarCaustic;
    bool covered;
};

bool IsSpecularChainVertex(PtBsdf b) {
    return b.alpha == 0.f && (b.glass || b.glossy == 1.f);
}
// The geometric normal classifies media and offsets rays. Only use the
// interpolated optical normal when both scattering events stay on their
// geometric side. This also handles silhouettes and malformed authored normals.
float3 SpecularNormal(PtVertex hit, float3 dir, float3 geometric, bool entering, PtBsdf bsdf) {
    float3 n = entering ? hit.shadingNormal : -hit.shadingNormal;
    if (dot(dir,n)>=0.f || dot(reflect(dir,n),geometric)<=0.f) return geometric;
    if (bsdf.glass && dot(refract(dir,n,1.f/bsdf.eta),geometric)>0.f) return geometric;
    return n;
}
struct PtSpecularStep {
    float3 terminal, solar, weight, direction;
    PtVertex next;
    bool continues, transmitted;
};
// Sum the endpoint radiance over the discrete Fresnel branches. One live
// endpoint continues the random walk, sampled conditional on hitting geometry.
PtSpecularStep SpecularStep(PT_SCENE PtLighting lights, PtVertex hit, float3 n, float3 dir,
                            PtBsdf bsdf, bool entering, float3 sigma, float3 glassSigma,
                            uint first, uint seed, float choice, PtHistory history) {
#ifdef __cplusplus
    PtSpecularStep step{};
#else
    PtSpecularStep step = (PtSpecularStep)0;
#endif
    float cosine = saturate(-dot(dir,n));
    float f = bsdf.glass ? InterfaceFresnel(cosine,bsdf.eta) : 1.f;
    float liveMass = 0.f;
    PT_LOOP for (uint event=0; event<2; ++event) {
        bool transmit = event != 0;
        float mass = transmit ? 1.f-f : f;
        if (mass <= 0.f) continue;
        float3 wi = transmit ? refract(dir,n,1.f/bsdf.eta) : reflect(dir,n);
        if (dot(wi,wi) == 0.f) continue;
        wi = normalize(wi);
        float scale = transmit ? 1.f/(bsdf.eta*bsdf.eta) : 1.f;
        float3 factor = bsdf.glass ? float3(scale,scale,scale) : ReflectionColor(bsdf,cosine);
        float3 medium = transmit ? (entering ? glassSigma : float3(0,0,0)) : sigma;
        PtVertex endpoint;
        uint coverageSeed = seed ^ ((event+1)*0x9e3779b9u);
        bool surface = IntersectVertex(PT_ARGS OffsetOrigin(hit.position,hit.geometricNormal,wi),wi,coverageSeed,endpoint);
        float3 beta = factor*mass*Attenuate(medium,surface ? endpoint.distance : 1e30f);
        if (surface) {
            step.terminal += beta*ToSpectrum(endpoint.emission,first);
            liveMass += mass;
            if (!step.continues || choice >= f) {
                step.next = endpoint;
                step.continues = true;
                step.transmitted = transmit;
                step.direction = wi;
                step.weight = factor;
            }
        } else {
            step.terminal += beta*ToSpectrum(Environment(PT_ARGS wi),first);
            if (lights.sunWidth > 0.f && dot(wi,lights.sunDirection) >= 1.f-lights.sunWidth) {
                PtHistory end = AppendEvent(history,1u+2u*hit.primitiveId+uint(transmit));
                float mis = OrdinarySunWeight(PT_ARGS end,lights.sunWidth);
                step.solar += beta*ToSpectrum(lights.sunEnergy*(mis/(2.f*PT_PI*lights.sunWidth)),first);
            }
        }
    }
    step.weight = step.weight*liveMass;
    return step;
}
// A direction changes by the same amount everywhere on a planar facet.
// Propagate a sampled solar direction through the catalogue normals, then
// verify all intersections from the receiver and evaluate the actual materials.
float3 ConnectSolarDisk(PT_SCENE PtLighting lights, PtRange cell, PtVertex receiver, PtBsdf bsdf,
                        PtFrame frame, float3 geometric, float3 wo, float3 sigma, float3 pathWeight,
                        uint opaque, uint glass, uint first, uint seed, float selector, uint nSamples) {
    PtEntry entry=PickEntry(PT_ARGS cell,selector);
    float pmf=float(entry.hits)/float(cell.total);
    float h=Random01(seed)*lights.sunWidth, phi=2.f*PT_PI*Random01(seed);
    float r=sqrt(h*(2.f-h));
    float3 sun=normalize(ToWorld(MakeFrame(lights.sunDirection),float3(r*cos(phi),r*sin(phi),1.f-h)));
    float3 result=float3(0,0,0);
    uint lanes=1;
    PtFace firstFace=CatalogueFace(PT_ARGS (entry.key.a-1u)/2u);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    PT_LOOP for(uint j=0;j<4;++j) {
        uint code=ChainEvent(entry.key,j);
        if (code==0) break;
        PtFace face=CatalogueFace(PT_ARGS (code-1u)/2u);
        if (face.abbe>0.f && face.ior>1.f) { lanes=3; break; }
    }
#endif
    PT_LOOP for(uint lane=0;lane<lanes;++lane) {
        uint slot=first;
        float3 beta=pathWeight;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
        if (lanes>1) beta=float3(lane==0?beta[0]:0.f,lane==1?beta[1]:0.f,lane==2?beta[2]:0.f);
        slot=first+lane;
#endif
        if (max(beta[0],max(beta[1],beta[2]))<=0.f) continue;
        float3 ray=-sun;
        float jacobian=1.f;
        PT_LOOP for(uint j=0;j<4 && !entry.curved;++j) {
            uint code=ChainEvent(entry.key,3u-j);
            if (code==0) continue;
            uint bits=code-1u;
            PtFace face=CatalogueFace(PT_ARGS bits/2u);
            float3 n=face.normal;
            bool entering=dot(ray,n)<0.f;
            if (!entering) n=-n;
            if ((bits&1u)==0u) ray=normalize(reflect(ray,n));
            else {
                float ior=GlassIor(face.ior,face.abbe,slot);
                float invEta=entering ? 1.f/ior : ior;
                float cosI=-dot(ray,n);
                ray=refract(ray,n,invEta);
                if (dot(ray,ray)==0.f) { jacobian=0.f; break; }
                ray=normalize(ray);
                float cosT=abs(dot(ray,n));
                if (cosT==0.f) { jacobian=0.f; break; }
                jacobian*=invEta*invEta*cosI/cosT;
            }
        }
        if (jacobian<=0.f) continue;
        ray=-ray;
        float beamPdf=0.f;
        if (entry.curved) {
            PtFrame basis=MakeFrame(entry.incoming);
            float3 offset=receiver.position-entry.anchor;
            float x=2.f*Random01(seed)-1.f, y=2.f*Random01(seed)-1.f;
            ray=normalize(basis.z+basis.x*(dot(entry.gradientX,offset)+entry.a*x+entry.b*y)
                                 +basis.y*(dot(entry.gradientY,offset)+entry.c*x+entry.d*y));
            beamPdf=BeamDensity(entry,receiver.position,ray);
            if (beamPdf<=0.f) continue;
        }
        float3 start=OffsetOrigin(receiver.position,receiver.geometricNormal,ray);
        // Reject directions well outside the proposed facet before tracing a
        // full scene ray. Near edges the regular visibility test decides.
        float3 crossDir=cross(ray,firstFace.edge2);
        float det=dot(firstFace.edge1,crossDir);
        float3 rel=start-firstFace.corner;
        float u=dot(rel,crossDir), v=dot(ray,cross(rel,firstFace.edge1));
        float tol=1e-5f*(abs(det)+length(rel)*(length(firstFace.edge1)+length(firstFace.edge2)));
        if (det<0.f) { det=-det; u=-u; v=-v; }
        if (u < -tol || v < -tol || u+v>det+tol) continue;
        if (dot(geometric,ray)<=0.f) continue;
        BsdfValue value=EvaluateBsdf(bsdf,wo,ToLocal(frame,ray));
        if (value.pdf<=0.f) continue;
        beta=beta*value.energy;
        float3 medium=sigma;
        uint rng=seed, ng=glass, no=opaque;
        bool valid=true;
        PT_LOOP for(uint j=0;j<4;++j) {
            uint code=ChainEvent(entry.key,j);
            if (code==0) break;
            uint bits=code-1u;
            PtVertex hit;
            if (!IntersectVertex(PT_ARGS start,ray,rng,hit) || hit.primitiveId!=bits/2u) { valid=false; break; }
            if (hit.glass ? ng>=lights.glassLimit : no>=lights.opaqueLimit) { valid=false; break; }
            bool entering=dot(ray,hit.geometricNormal)<0.f;
            float3 n=entering ? hit.geometricNormal : -hit.geometricNormal;
            float ior=hit.glass ? GlassIor(hit.ior,hit.abbe,slot) : hit.ior;
            float eta=hit.glass && !entering ? 1.f/ior : ior;
            if (entry.curved) {
                PtBsdf optical=MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                                        hit.roughness,eta,hit.glass);
                n=SpecularNormal(hit,ray,n,entering,optical);
            }
            float cosine=saturate(-dot(ray,n));
            float fresnel=InterfaceFresnel(cosine,eta);
            beta=beta*Attenuate(medium,hit.distance);
            if ((bits&1u)!=0u) {
                ray=refract(ray,n,1.f/eta);
                if (dot(ray,ray)==0.f) { valid=false; break; }
                beta=beta*((1.f-fresnel)/(eta*eta));
                medium=entering ? (float3(1,1,1)-saturate(ToSpectrum(hit.color,first)))*
                                   ToSpectrum(hit.extinction,first) : float3(0,0,0);
            } else {
                ray=reflect(ray,n);
                if (hit.glass) beta=beta*fresnel;
                else {
                    PtBsdf mirror=MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                                           hit.roughness,eta,false);
                    beta=beta*ReflectionColor(mirror,cosine);
                }
            }
            ray=normalize(ray);
            start=OffsetOrigin(hit.position,hit.geometricNormal,ray);
            if (hit.glass) ++ng; else ++no;
        }
        if (valid && (!entry.curved || dot(ray,lights.sunDirection)>=1.f-lights.sunWidth) &&
            !Blocked(PT_ARGS start,ray,1e30f,rng)) {
            float scale=entry.curved ? 1.f/((2.f*PT_PI*lights.sunWidth)*(value.pdf+pmf*beamPdf))
                                     : jacobian*SolarConnectionWeight(pmf,lights.sunWidth)/pmf;
            result+=beta*ToSpectrum(lights.sunEnergy,first)*Attenuate(medium,1e30f)*(scale/float(nSamples));
        }
    }
    return result;
}

// Rank solar caustics from complete camera samples. Scaling the signed peak as
// one vector preserves its chromaticity, including negative spectral RGB.
struct PreviewPeaks {
    float3 largest;
    float runnerUp;
};
float SampleMagnitude(float3 rgb) {
    return max(abs(rgb[0]),max(abs(rgb[1]),abs(rgb[2])));
}
PreviewPeaks TrackPreviewSample(PreviewPeaks peaks, float3 rgb) {
    float magnitude = SampleMagnitude(rgb);
    float largest = SampleMagnitude(peaks.largest);
    if (magnitude > largest) {
        peaks.largest = rgb;
        peaks.runnerUp = largest;
    } else peaks.runnerUp = max(peaks.runnerUp,magnitude);
    return peaks;
}
float3 PreviewDisplaySum(PreviewPeaks peaks, float3 sum, uint samples) {
    float largest = SampleMagnitude(peaks.largest);
    float limit = 4.f*peaks.runnerUp;
    if (samples >= 8 && largest > limit)
        return sum - peaks.largest*(1.f-limit/largest);
    return sum;
}
PtFilmSample Integrate(PT_SCENE PtLighting lights, float3 origin, float3 dir, uint rng, uint first) {
    PtFilmSample filmSample;
    filmSample.rgb = float3(0,0,0);
    filmSample.solarCaustic = float3(0,0,0);
    filmSample.covered = false;
    float3 sum = float3(0,0,0), weight = float3(1,1,1), sigma = float3(0,0,0);
    float lastPdf = 0.f;
    float3 previous = origin;
    float etaScale = 1.f;
    PtHistory history=EmptyHistory();
    uint opaque = 0, glass = 0;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
#ifdef __cplusplus
    DispersionVertex split{};
#else
    DispersionVertex split = (DispersionVertex)0;
#endif
    uint laneCount = 1;
    PT_LOOP for (uint lane = 0; lane < laneCount; ++lane) {
        bool resume = lane != 0;
#else
    {
#endif
        PtVertex nextHit;
        bool prefetched = false;
        PT_LOOP for (;;) {
            PtVertex hit;
            bool emissionAccounted = prefetched;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            if (resume) {
                hit = split.hit;
                dir = split.dir;
                weight = split.weight;
                sigma = split.sigma;
                etaScale = split.etaScale;
                history = split.history;
                rng = split.rng;
                opaque = split.opaque;
                glass = split.glass;
            } else
#endif
            if (prefetched) {
                hit = nextHit;
                prefetched = false;
            } else if (!IntersectVertex(PT_ARGS origin,dir,rng,hit)) {
                if (!filmSample.covered && lights.transparent) break;
                float3 env = Environment(PT_ARGS dir);
                float solidAngle = 2.f*PT_PI*lights.sunWidth;
                if (solidAngle > 0.f && dot(dir,lights.sunDirection) >= 1.f-lights.sunWidth) {
                    float mis = lastPdf == 0.f ? 1.f : lastPdf/(lastPdf+1.f/solidAngle);
                    float3 solar = lights.sunEnergy*(mis/solidAngle);
                    env += solar;
                    if (lights.trackSolarCaustics && glass > 0 && lastPdf == 0.f)
                        filmSample.solarCaustic += ToFilm(weight*ToSpectrum(solar,first)*
                                                          Attenuate(sigma,1e30f),first);
                }
                if (!filmSample.covered) filmSample.rgb = env;
                else sum += weight*ToSpectrum(env,first)*Attenuate(sigma,1e30f);
                break;
            }
            bool primary = !filmSample.covered;
            bool entering = dot(dir,hit.geometricNormal) < 0.f;
            float3 geometric = entering ? hit.geometricNormal : -hit.geometricNormal;
            float3 glassSigma = (float3(1,1,1)-saturate(ToSpectrum(hit.color,first)))*
                                ToSpectrum(hit.extinction,first);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            if (!resume)
#endif
            {
                filmSample.covered = true;
                // A camera can start inside an absorbing dielectric.
                if (primary && hit.glass && !entering) sigma = glassSigma;
                weight = weight*Attenuate(sigma,hit.distance);
                if (primary && max(sigma[0],max(sigma[1],sigma[2])) == 0.f)
                    filmSample.rgb = hit.emission;
                else if (!emissionAccounted) {
                    float mis = 1.f;
                    if (lastPdf > 0.f && lights.emitterArea > 0.f) {
                        float areaCos = lights.emitterArea*abs(dot(geometric,dir));
                        float3 delta = hit.position-previous;
                        float numerator = lastPdf*areaCos;
                        mis = numerator/(numerator+dot(delta,delta));
                    }
                    sum += weight*ToSpectrum(hit.emission,first)*mis;
                }
                if (hit.glass ? glass >= lights.glassLimit : opaque >= lights.opaqueLimit) break;
            }
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            bool splitHere = laneCount == 1 && hit.glass && hit.abbe > 0.f && hit.ior > 1.f;
            if (splitHere) {
                split.hit = hit;
                split.dir = dir;
                split.weight = weight;
                split.sigma = sigma;
                split.etaScale = etaScale;
                split.history = history;
                split.rng = rng;
                split.opaque = opaque;
                split.glass = glass;
                laneCount = 3;
            }
            if (splitHere || resume) {
                weight = float3(lane == 0 ? weight[0] : 0.f,
                                lane == 1 ? weight[1] : 0.f,
                                lane == 2 ? weight[2] : 0.f);
                resume = false;
            }
            uint iorSlot = first + lane;
#else
            uint iorSlot = first;
#endif
            float ior = hit.glass ? GlassIor(hit.ior,hit.abbe,iorSlot) : hit.ior;
            float eta = hit.glass && !entering ? 1.f/ior : ior;
            PtBsdf bsdf = MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                                   hit.roughness,eta,hit.glass);
            float3 normal = entering ? hit.shadingNormal : -hit.shadingNormal;
            if (IsSpecularChainVertex(bsdf))
                normal = SpecularNormal(hit,dir,geometric,entering,bsdf);
            else if (dot(normal,dir)>=0.f)
                normal = geometric;
            PtFrame frame = MakeFrame(normal);
            float3 wo = ToLocal(frame,-dir);
            // Both proposals use solid-angle density. Delta events have no
            // competing continuous density. An intervening interface is a vertex.
            PT_LOOP for (uint light = 0; light < 2; ++light) {
                float3 wi, incident;
                float lightPdf, distance = 1e30f;
                float3 target = hit.position;
                if (light == 0) {
                    if (lights.emitterArea <= 0.f) continue;
                    PtLightSample ls = SampleLight(PT_ARGS hit.position,rng);
                    if (ls.projectedArea <= 0.f) continue;
                    target = ls.position;
                    float3 delta = target-hit.position;
                    distance = length(delta);
                    if (distance <= 0.f) continue;
                    wi = delta/distance;
                    lightPdf = distance*distance/ls.projectedArea;
                    incident = ls.radiance/lightPdf;
                } else {
                    if (max(lights.sunEnergy[0],max(lights.sunEnergy[1],lights.sunEnergy[2])) <= 0.f) continue;
                    wi = lights.sunDirection;
                    lightPdf = 0.f;
                    if (lights.sunWidth > 0.f) {
                        float h = Random01(rng)*lights.sunWidth;
                        float r = sqrt(h*(2.f-h)), phi = 2.f*PT_PI*Random01(rng);
                        wi = ToWorld(MakeFrame(wi),float3(r*cos(phi),r*sin(phi),1.f-h));
                        lightPdf = 1.f/(2.f*PT_PI*lights.sunWidth);
                    }
                    incident = lights.sunEnergy;
                }
                if (dot(geometric,wi)*dot(normal,wi)<=0.f) continue;
                BsdfValue value = EvaluateBsdf(bsdf,wo,ToLocal(frame,wi));
                if (value.pdf <= 0.f) continue;
                float3 shadowOrigin = OffsetOrigin(hit.position,hit.geometricNormal,wi);
                float3 shadowDir = light == 0 ? normalize(target-shadowOrigin) : wi;
                float farT = light == 0 ? length(target-shadowOrigin)-0.0001f : distance;
                float mis = lightPdf == 0.f ? 1.f : lightPdf/(lightPdf+value.pdf);
                float3 visibility = float3(1,1,1);
                if (lights.shadowMode!=0u) {
                    GlassVisibility diagnostic = DiagnosticVisibility(PT_ARGS shadowOrigin,shadowDir,farT,rng,first,iorSlot,lights.shadowMode);
                    visibility = diagnostic.transmission;
                    if (diagnostic.crossedGlass) mis = 1.f;
                } else if (Blocked(PT_ARGS shadowOrigin,shadowDir,farT,rng)) continue;
                float3 segmentSigma = sigma;
                if (hit.glass && dot(normal,wi)<0.f)
                    segmentSigma = entering ? glassSigma : float3(0,0,0);
                sum += weight*value.energy*visibility*ToSpectrum(incident,first)*Attenuate(segmentSigma,distance)*mis;
            }
            float u = Random01(rng), v = Random01(rng), choice = Random01(rng);
            BsdfSample bs = SampleBsdf(bsdf,wo,u,v,choice);
            if (lights.connectionSamples != 0u && IsSpecularChainVertex(bsdf)) {
                PtSpecularStep step = SpecularStep(PT_ARGS lights,hit,normal,dir,bsdf,entering,
                                                   sigma,glassSigma,first,rng,choice,history);
                sum += weight*(step.terminal+step.solar);
                if (lights.trackSolarCaustics)
                    filmSample.solarCaustic += ToFilm(weight*step.solar,first);
                if (!step.continues) break;
                history=AppendEvent(history,1u+2u*hit.primitiveId+uint(step.transmitted));
                nextHit = step.next;
                prefetched = true;
                bs.wi = ToLocal(frame,step.direction);
                bs.weight = step.weight;
                bs.pdf = 0.f;
            } else {
                history = EmptyHistory();
                if (lights.connectionSamples != 0u && lights.sunWidth > 0.f && !bsdf.glass && bsdf.glossy < .5f) {
                    PtRange cell=CatalogueCell(PT_ARGS hit.position);
                    if (cell.count!=0) {
                        uint guideSeed = rng ^ 0x7f4a7c15u;
                        uint nSamples = min(cell.count, lights.connectionSamples);
                        float phase = Random01(guideSeed);
                        float3 connection = float3(0,0,0);
                        PT_LOOP for (uint attempt=0; attempt<nSamples; ++attempt) {
                            float selector = (float(attempt)+phase)/float(nSamples);
                            uint pathSeed = WangHash(guideSeed);
                            connection += ConnectSolarDisk(PT_ARGS lights,cell,hit,bsdf,frame,geometric,wo,sigma,
                                weight,opaque+1,glass,first,pathSeed,selector,nSamples);
                        }
                        sum+=connection;
                        if (lights.trackSolarCaustics) filmSample.solarCaustic+=ToFilm(connection,first);
                        if (bs.pdf>0.f) {
                            history.cell=cell;
                            history.receiver=hit.position;
                            history.direction=normalize(ToWorld(frame,bs.wi));
                            history.receiverPdf=bs.pdf;
                        }
                    }

                }
            }
            dir = normalize(ToWorld(frame,bs.wi));
            if (dot(geometric,dir)*bs.wi[2]<=0.f) break;
            weight = weight*bs.weight;
            if (hit.glass) {
                ++glass;
                if (bs.wi[2]<0.f) {
                    sigma = entering ? glassSigma : float3(0,0,0);
                    etaScale *= eta*eta;
                }
            } else ++opaque;
            float importance = max(weight[0],max(weight[1],weight[2]))*etaScale;
            if (importance <= 0.f) break;
            // A dim path inside clear glass may still exit toward a small, bright
            // source. Repeated roulette at lossless interfaces gives the rare
            // survivors large weights. Defer it there, with a bound for closed optics.
            if (opaque+glass >= 3 && (!IsSpecularChainVertex(bsdf) || opaque+glass >= 32u)) {
                float survival = min(0.95f,importance);
                if (lights.connectionSamples != 0u) survival = max(.65f,survival);
                if (Random01(rng) >= survival) break;
                weight = weight/survival;
            }
            lastPdf = bs.pdf;
            previous = hit.position;
            origin = OffsetOrigin(hit.position,hit.geometricNormal,dir);
        }
    }
    filmSample.rgb += ToFilm(sum,first);
    return filmSample;
}
