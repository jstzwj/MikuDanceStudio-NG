float3 Attenuate(float3 sigma, float distance) {
    return exp(-sigma*distance);
}
float3 OffsetOrigin(float3 p, float3 n, float3 direction) {
    return p+n*(dot(n,direction) < 0.f ? -0.0001f : 0.0001f);
}

// The host sorts first by patch sequence (including each event bit), then
// by actual facet sequence. Only the latter is used to shoot a pilot beam.
uint PatchEvent(PT_SCENE uint code) {
    if (code==0u) return 0u;
    uint bits=code-1u;
    return 1u+(OpticalPatch(PT_ARGS bits/2u)&~1u)+(bits&1u);
}
bool ChainLess(PT_SCENE PtChain a,PtChain b) {
    for(uint i=0;i<ChainCapacity;++i) {
        uint x=ChainEvent(a,i), y=ChainEvent(b,i);
        if (x==y) continue;
        x=PatchEvent(PT_ARGS x); y=PatchEvent(PT_ARGS y);
        if (x!=y) return x<y;
    }
    return false;
}
struct PtHistory {
    PtRange cell; PtChain chain; uint length;
    float3 receiver, direction; float receiverPdf, opticalMass; bool hasDirectionGuide;
};
PtHistory EmptyHistory() {
#ifdef __cplusplus
    PtHistory h{};
#else
    PtHistory h=(PtHistory)0;
#endif
    h.opticalMass=1.f;
    return h;
}
PtHistory AppendEvent(PtHistory h,uint code,float mass) {
    if (h.cell.count == 0) return h;
    h.opticalMass*=mass;
    if (h.length>=ChainCapacity) { h.cell.count=0; return h; }
    uint4 row=h.length<4u ? h.chain.head : (h.length<8u ? h.chain.middle : h.chain.tail);
    // FXC would require unrolling the entire ray walk for an indexed write.
    uint k=h.length&3u;
    if (k==0u) row[0]=code;
    if (k==1u) row[1]=code;
    if (k==2u) row[2]=code;
    if (k==3u) row[3]=code;
    if (h.length<4u) h.chain.head=row;
    else if (h.length<8u) h.chain.middle=row;
    else h.chain.tail=row;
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
        if (ChainLess(PT_ARGS CatalogueEntry(PT_ARGS mid).key,key)) lo=mid+1; else hi=mid;
    }
    return lo;
}
// The geometric normal classifies media and offsets rays. Only use the
// interpolated optical normal when both events stay on their geometric side.
bool UsesShadingNormal(float3 dir,float3 geometric,float3 shading,bool glass,float eta) {
    return dot(dir,shading)<0.f && dot(reflect(dir,shading),geometric)>0.f &&
           (!glass || dot(refract(dir,shading,1.f/eta),geometric)<=0.f);
}
// Shoot through the supporting planes used by FitSolarBeam. This is only a
// proposal: verification uses actual intersections, media and wavelength.
float3 ShootBeam(PT_SCENE PtChain chain,float3 p,float3 ray) {
    PT_LOOP for(uint j=0u;j<ChainCapacity;++j) {
        uint code=ChainEvent(chain,j);
        if (code==0u) break;
        uint bits=code-1u;
        PtFace face=CatalogueFace(PT_ARGS bits/2u);
        float3 q=cross(ray,face.edge2), rel=p-face.corner;
        float det=dot(face.edge1,q);
        if (abs(det)<1e-10f) return float3(0,0,0);
        float u=dot(rel,q)/det, v=dot(ray,cross(rel,face.edge1))/det;
        p=face.corner+face.edge1*u+face.edge2*v;
        bool inside=dot(ray,face.normal)>0.f;
        float eta=inside ? 1.f/face.ior : face.ior;
        float3 n=inside ? -face.normal : face.normal;
        float3 shading=CatalogueShading(PT_ARGS bits/2u,u,v,face.normal);
        if (inside) shading=-shading;
        if (UsesShadingNormal(ray,n,shading,face.glass,eta)) n=shading;
        ray=(bits&1u)!=0u ? refract(ray,n,1.f/eta) : reflect(ray,n);
        if (dot(ray,ray)==0.f) return ray;
        ray=normalize(ray);
    }
    return ray;
}
// Clip the beam's sampling domain to the first facet projected into its
// tangent plane. A projective triangle with all corners in front is convex,
// so its two coordinate extrema occur at corners. At the horizon retain
// the whole beam. Both MIS evaluations use this same proposal.
struct BeamWindow { float xmin,xmax,ymin,ymax,dx,dy; };
BeamWindow ProjectBeam(PT_SCENE PtEntry e,PtFace face,float3 p,PtFrame basis,float det,PtLighting lights) {
    BeamWindow w; w.xmin=w.ymin=-1.f; w.xmax=w.ymax=1.f;
    w.dx=dot(e.gradientX,p-e.anchor); w.dy=dot(e.gradientY,p-e.anchor);
    if (abs(det)<1e-12f) { w.xmax=w.xmin; return w; }
    // Eliminate the intermediate specular vertices by shooting the prescribed
    // reflection/refraction sequence. Solve the two remaining sun constraints
    // in the receiver tangent plane before drawing any random coordinates.
    float radius=2.f*sqrt(lights.sunWidth*(2.f-lights.sunWidth));
    PtFrame sun=MakeFrame(lights.sunDirection);
    float a=e.a,b=e.b,c=e.c,d=e.d;
    float dx=w.dx,dy=w.dy,prevX=0.f,prevY=0.f;
    float best=1e30f;
    uint steps=e.key.head[2]!=0u ? 4u : 1u;
    PT_LOOP for (uint step=0u;step<steps;++step) {
        float3 ray=normalize(basis.z+basis.x*dx+basis.y*dy);
        float3 outDir=ShootBeam(PT_ARGS e.key,p,ray);
        if (!(dot(outDir,lights.sunDirection)>.99f && radius>0.f)) break;
        float x=dot(outDir,sun.x)/radius, y=dot(outDir,sun.y)/radius;
        float error=x*x+y*y;
        if (!(error<best)) break;
        if (step>0u) {
            // Inverse Broyden update, B += (s - B*y) y^T / dot(y,y).
            float u=x-prevX,v=y-prevY,denom=u*u+v*v;
            if (denom>1e-10f) {
                float sx=(dx-w.dx-a*u-b*v)/denom;
                float sy=(dy-w.dy-c*u-d*v)/denom;
                a+=sx*u; b+=sx*v; c+=sy*u; d+=sy*v;
            }
        }
        w.dx=dx; w.dy=dy; best=error;
        if (steps>1u && (error<.0025f || step+1u==steps)) break;
        prevX=x; prevY=y;
        dx-=a*x+b*y; dy-=c*x+d*y;
        if (steps==1u) { w.dx=dx; w.dy=dy; }
    }
    // A pilot facet's bounds would truncate valid directions on its neighbors.
    if ((OpticalPatch(PT_ARGS (e.key.head[0]-1u)/2u)&1u)!=0u) return w;
    float xmin=1.f,xmax=-1.f,ymin=1.f,ymax=-1.f;
    for (uint i=0u;i<3u;++i) {
        float3 v=face.corner-p;
        if (i==1u) v+=face.edge1;
        if (i==2u) v+=face.edge2;
        float z=dot(v,basis.z);
        if (z<=1e-6f) return w;
        float x=dot(v,basis.x)/z-w.dx, y=dot(v,basis.y)/z-w.dy;
        float u=(e.d*x-e.b*y)/det, t=(e.a*y-e.c*x)/det;
        xmin=min(xmin,u); xmax=max(xmax,u); ymin=min(ymin,t); ymax=max(ymax,t);
    }
    w.xmin=max(-1.f,xmin); w.xmax=min(1.f,xmax);
    w.ymin=max(-1.f,ymin); w.ymax=min(1.f,ymax);
    return w;
}
float BeamDensity(PT_SCENE PtEntry e,PtFace face,float3 p,float3 wi,PtLighting lights) {
    PtFrame basis=MakeFrame(e.incoming);
    float cosine=dot(basis.z,wi), det=e.a*e.d-e.b*e.c;
    if (cosine<=0.f || abs(det)<1e-12f) return 0.f;
    BeamWindow w=ProjectBeam(PT_ARGS e,face,p,basis,det,lights);
    float x=dot(wi,basis.x)/cosine-w.dx;
    float y=dot(wi,basis.y)/cosine-w.dy;
    float u=(e.d*x-e.b*y)/det, v=(e.a*y-e.c*x)/det;
    if (w.xmin>=w.xmax || w.ymin>=w.ymax || u<w.xmin || u>w.xmax || v<w.ymin || v>w.ymax) return 0.f;
    return 1.f/((w.xmax-w.xmin)*(w.ymax-w.ymin)*abs(det)*cosine*cosine*cosine);
}
// Sum every proposal that can generate this optical path. For the sampled
// beam use its forward PDF to avoid roundoff at a window boundary.
float BeamMixture(PT_SCENE PtRange cell,PtEntry entry,float3 p,float3 wi,
                  PtLighting lights,float sampledPdf) {
    float q=0.f;
    PT_LOOP for (uint i=entry.familyBegin;i<entry.familyEnd;++i) {
        PtEntry e=CatalogueEntry(PT_ARGS i);
        float pdf=sampledPdf;
        if (sampledPdf<=0.f || e.cumulative!=entry.cumulative)
            pdf=BeamDensity(PT_ARGS e,CatalogueFace(PT_ARGS (e.key.head[0]-1u)/2u),p,wi,lights);
        q+=float(e.hits)/float(cell.total)*pdf;
    }
    return q;
}
float OrdinarySunWeight(PT_SCENE PtHistory h,PtLighting lights) {
    uint i=FindEntry(PT_ARGS h.cell,h.chain);
    if (i==h.cell.begin+h.cell.count) return 1.f;
    PtEntry e=CatalogueEntry(PT_ARGS i);
    if (ChainLess(PT_ARGS h.chain,e.key)) return 1.f;
    float pmf=float(e.hits)/float(h.cell.total);
    if (e.curved) {
        float q=BeamMixture(PT_ARGS h.cell,e,h.receiver,h.direction,lights,0.f);
        float density=h.receiverPdf*h.opticalMass;
        return q>0.f ? density/(density+q) : 1.f;
    }
    return 1.f-SolarConnectionWeight(pmf,lights.sunWidth);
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

// Uniform solid angle over the apparent disk of a pilot footprint. Sampling
// and density evaluation use the same receiver, including inside the sphere.
struct PtCone { float3 axis; float width; };
PtCone ReceiverCone(PtLobe lobe, float3 position) {
    float3 delta=lobe.center-position;
    float d2=dot(delta,delta), r2=lobe.radius*lobe.radius;
    PtCone c;
    c.axis=d2>0.f ? delta/sqrt(d2) : float3(0,0,1);
    float s2=r2/max(d2,1e-20f);
    c.width=d2<=r2 ? 2.f : max(.00125f,s2/(1.f+sqrt(max(0.f,1.f-s2))));
    if (lobe.width<c.width) {
        c.axis=lobe.direction;
        c.width=lobe.width;
    }
    return c;
}
float GuidePdf(PT_SCENE PtRange guide,float3 position,float3 wi) {
    float pdf=0.f;
    PT_LOOP for(uint i=0;i<guide.count;++i) {
        PtLobe lobe=GuideLobe(PT_ARGS guide.begin+i);
        PtCone cone=ReceiverCone(lobe,position);
        if (dot(wi,cone.axis)>=1.f-cone.width)
            pdf+=lobe.probability/(2.f*PT_PI*cone.width);
    }
    return pdf;
}
// Only paths that actually reach the solar disk need the competing density.
float SolarCameraWeight(PT_SCENE PtHistory history,PtLighting lights) {
    float ordinary=OrdinarySunWeight(PT_ARGS history,lights);
    if (!history.hasDirectionGuide) return ordinary;
    PtRange guide=DirectionGuide(PT_ARGS history.receiver);
    float q=GuidePdf(PT_ARGS guide,history.receiver,history.direction);
    return ordinary/(1.f+q*ordinary/history.receiverPdf);
}
float3 SampleGuide(PT_SCENE PtRange guide,float3 position,float selector,float u,float v) {
    PtLobe lobe=GuideLobe(PT_ARGS guide.begin);
    PT_LOOP for(uint i=1;i<guide.count && selector>=lobe.probability;++i) {
        selector-=lobe.probability;
        lobe=GuideLobe(PT_ARGS guide.begin+i);
    }
    PtCone cone=ReceiverCone(lobe,position);
    float h=u*cone.width, r=sqrt(h*(2.f-h)), phi=2.f*PT_PI*v;
    return ToWorld(MakeFrame(cone.axis),float3(r*cos(phi),r*sin(phi),1.f-h));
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

// The optical state belongs to a ray segment. Reflection keeps both media;
// transmission crosses the oriented boundary. An IOR of zero denotes air.
struct PtMedium { float3 sigma; float nd, abbe; uint materialId; };
PtMedium AirMedium() {
    PtMedium m; m.sigma=float3(0,0,0); m.nd=0.f; m.abbe=0.f; m.materialId=0xffffffffu; return m;
}
PtMedium InteriorMedium(PtVertex hit,uint first) {
    PtMedium m;
    m.sigma=(float3(1,1,1)-saturate(ToSpectrum(hit.color,first)))*ToSpectrum(hit.extinction,first);
    m.nd=hit.ior; m.abbe=hit.abbe; m.materialId=hit.materialId; return m;
}
float MediumIor(PtMedium m,uint slot) {
    return m.nd>0.f ? GlassIor(m.nd,m.abbe,slot) : 1.f;
}
bool Dispersive(PtMedium medium) {
    return medium.abbe>0.f && medium.nd>1.f;
}
// Follow oriented crossings through closed, nested volumes. Skipping balanced
// entry/exit pairs leaves the first exit of the volume containing the origin.
PtMedium ContainingMedium(PT_SCENE float3 origin,float3 dir,uint first,uint seed) {
    uint entered=0u;
    PT_LOOP for (;;) {
        PtVertex hit;
        if (!IntersectVertex(PT_ARGS origin,dir,seed,hit)) return AirMedium();
        if (hit.glass) {
            if (dot(dir,hit.geometricNormal)<0.f) ++entered;
            else if (entered==0u) return InteriorMedium(hit,first);
            else --entered;
        }
        origin=OffsetOrigin(hit.position,hit.geometricNormal,dir);
    }
}
// The immediately enclosing medium is cached for the common two-layer case.
// On a deeper unwind, recover an evicted ancestor from the geometry. This
// keeps per-ray storage constant without imposing a nesting or bounce limit.
struct PtMedia { PtMedium current, parent; uint depth; };
PtMedia ExteriorMedia() {
    PtMedia m; m.current=AirMedium(); m.parent=m.current; m.depth=0u; return m;
}
static const uint UnknownDepth=0xffffffffu;
PtMedia SensorMedia(PT_SCENE float3 p,float3 ray,uint first,uint seed) {
    PtMedia m=ExteriorMedia();
    if (InsideGlassBounds(PT_ARGS p)) {
        m.current=ContainingMedium(PT_ARGS p,ray,first,seed);
        if (m.current.nd>0.f) { m.depth=UnknownDepth; m.parent.nd=-1.f; }
    }
    return m;
}
PtMedium AcrossBoundary(PT_SCENE PtMedia media,PtVertex hit,bool entering,float3 ray,uint first,uint seed) {
    if (!hit.glass) return media.current;
    if (entering) return InteriorMedium(hit,first);
    // Only a matching exit changes the active medium. Crossing a buried
    // boundary in overlapping volumes leaves the more recent medium active.
    if (media.current.materialId!=hit.materialId) return media.current;
    if (media.depth<=1u) return AirMedium();
    if (media.parent.nd>=0.f) return media.parent;
    return ContainingMedium(PT_ARGS OffsetOrigin(hit.position,hit.geometricNormal,ray),ray,first,seed);
}
float InterfaceEta(PtMedia media,PtMedium target,PtVertex hit,uint slot) {
    if (!hit.glass) return hit.ior;
    // The ratios must telescope even for open or self-intersecting meshes.
    return MediumIor(target,slot)/MediumIor(media.current,slot);
}
PtMedia CrossBoundary(PtMedia media,PtMedium target,PtVertex hit,bool entering) {
    if (!entering && media.current.materialId!=hit.materialId) {
        if (media.parent.nd>0.f && media.parent.materialId==hit.materialId) {
            if (media.depth!=UnknownDepth) --media.depth;
            media.parent.nd=-1.f;
        }
        return media;
    }
    if (target.nd==0.f) return ExteriorMedia();
    if (entering) {
        media.parent=media.current;
        if (media.depth!=UnknownDepth) ++media.depth;
    } else {
        media.parent.nd=-1.f;
        if (media.depth!=UnknownDepth) --media.depth;
    }
    media.current=target;
    return media;
}

#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
// Resume the other two wavelengths at the first dispersive interface. The
// common camera prefix, including emission at this interface, is counted once.
struct DispersionVertex {
    PtVertex hit;
    float3 dir, weight; PtMedia media;
    float etaScale;
    PtHistory history;
    uint rng, opaque, glass;
    bool particlePrefix;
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
// From event 32 onward the product of these probabilities telescopes
// to (32 / (depth + 1))^2. Even a trapped ray has finite expected work.
float OpticalSurvival(uint depth) {
    float ratio=float(depth)/(float(depth)+1.f);
    return ratio*ratio;
}
float3 SpecularNormal(PtVertex hit,float3 dir,float3 geometric,bool entering,PtBsdf bsdf) {
    float3 shading=entering ? hit.shadingNormal : -hit.shadingNormal;
    return UsesShadingNormal(dir,geometric,shading,bsdf.glass,bsdf.eta) ? shading : geometric;
}
struct PtOpticalEvent { float3 direction; float cosine, mass; bool transmit; };
// Sample the adjoint contribution of one normal. Fresnel reflectance is
// invariant on reversing a ray. Its branch probability cancels the event
// mass, and the radiance eta-squared cancels Snell's solid-angle Jacobian.
PtOpticalEvent AdjointCandidate(float3 dir,float3 geometric,float3 shading,PtBsdf bsdf,
                                bool smooth,bool flat,float fresnelSample) {
    PtOpticalEvent e;
    float3 n=smooth ? shading : geometric;
    float incident=-dot(dir,n);
    e.mass=0.f; e.cosine=incident; e.direction=n; e.transmit=false;
    if (incident<=0.f) return e;
    e.transmit=bsdf.glass && fresnelSample>=InterfaceFresnel(incident,bsdf.eta);
    e.direction=e.transmit ? refract(dir,n,1.f/bsdf.eta) : reflect(dir,n);
    float side=e.transmit ? -1.f : 1.f;
    e.cosine=side*dot(e.direction,n);
    float projectedOut=side*dot(e.direction,geometric);
    if (projectedOut<=0.f || e.cosine<=0.f) return e;
    if (flat) { e.mass=1.f; return e; }
    if (e.transmit) bsdf.eta=1.f/bsdf.eta;
    if (UsesShadingNormal(-e.direction,geometric*side,shading*side,bsdf.glass,bsdf.eta)==smooth)
        e.mass=(incident/(-dot(dir,geometric)))*(projectedOut/e.cosine);
    return e;
}
// The camera's direction-dependent normal choice can map two distinct
// camera directions to one light direction. Sample their weighted sum.
PtOpticalEvent SampleAdjointOptics(float3 dir,float3 geometric,float3 shading,PtBsdf bsdf,
                                   float fresnelSample,float normalSample) {
    float3 difference=shading-geometric;
    bool flat=dot(difference,difference)==0.f;
    PtOpticalEvent face=AdjointCandidate(dir,geometric,shading,bsdf,false,flat,fresnelSample);
    if (flat) return face;
    PtOpticalEvent smooth=AdjointCandidate(dir,geometric,shading,bsdf,true,false,fresnelSample);
    float sum=face.mass+smooth.mass;
    if (normalSample*sum<face.mass) smooth=face;
    smooth.mass=sum;
    return smooth;
}
float SpotProfile(PtSpot spot,float cosine) {
    if (cosine<spot.outerCos) return 0.f;
    if (cosine>=spot.innerCos) return 1.f;
    float t=(cosine-spot.outerCos)/(spot.innerCos-spot.outerCos);
    return t*t*(3.f-2.f*t);
}

// A punctual source has zero solid angle at a delta interface. Resolve its
// highlight with a finite angular lobe while retaining the sharp transmitted ray.
float GlassSpotResponse(float3 dir,float3 normal,float3 wi) {
    float alignment=dot(reflect(dir,normal),wi);
    float reflected=saturate(alignment), transmitted=saturate(-alignment);
    float glint=.12f*pow(reflected,14.f)+.04f*pow(transmitted,10.f);
    return abs(dot(normal,wi))*(.003f+glint);
}

bool ParticleReceiver(PtVertex hit,PtBsdf b) {
    return !b.glass && (b.alpha>0.f || b.glossy==0.f);
}
// Flux particles sample the solar disk and a perpendicular disk enclosing all
// ideal optics. Splat each visible continuous vertex using the camera's
// projected-area Jacobian. The callback adds signed linear spectral estimates.
// Connect a solar light subpath to the first continuous camera vertex seen
// through glass. Nearby pairs stay with the camera estimator, bounding the
// inverse-square geometry factor of the connection in scene-relative units.
struct PtConnection { bool active; PtFrame frame; PtBsdf bsdf; float3 normal,wo; };
bool ConnectableDistance(float squaredDistance,float opticalRadius) {
    return squaredDistance>opticalRadius*opticalRadius*.01f;
}
float3 TraceParticleBand(PT_SCENE PtLighting lights,PtCamera camera,uint rng,uint first,
                         PtConnection connection,bool fromSpot,float bandWeight) {
    float3 result=float3(0,0,0);
    float3 origin,dir,flux;
    float radius=lights.opticalRadius,remaining=1e30f;
    if (fromSpot) {
        // One uniformly chosen lamp, sampled uniformly in solid angle.
        uint id=min(uint(Random01(rng)*float(lights.spotCount)),lights.spotCount-1u);
        PtSpot spot=LoadSpot(PT_ARGS id);
        float width=1.f-spot.outerCos;
        float h=Random01(rng)*width;
        float angle=2.f*PT_PI*Random01(rng),r=sqrt(h*(2.f-h));
        origin=spot.position;
        dir=normalize(ToWorld(MakeFrame(spot.direction),float3(r*cos(angle),r*sin(angle),1.f-h)));
        float invPdf=2.f*PT_PI*width*float(lights.spotCount);
        flux=ToSpectrum(spot.intensity,first)*(SpotProfile(spot,1.f-h)*invPdf);
        if (spot.range>0.f) remaining=spot.range;
    } else {
        float h=Random01(rng)*lights.sunWidth;
        float angle=2.f*PT_PI*Random01(rng), r=sqrt(h*(2.f-h));
        float3 sun=normalize(ToWorld(MakeFrame(lights.sunDirection),float3(r*cos(angle),r*sin(angle),1.f-h)));
        PtFrame plane=MakeFrame(sun);
        r=radius*sqrt(Random01(rng)); angle=2.f*PT_PI*Random01(rng);
        origin=lights.opticalCenter+sun*lights.launchDistance+(plane.x*cos(angle)+plane.y*sin(angle))*r;
        dir=-sun;
        flux=ToSpectrum(lights.sunEnergy,first)*(PT_PI*radius*radius);
    }
    flux=flux*bandWeight;
    PtMedia media=ExteriorMedia();
    bool choseLane=false;
    uint slot=first;
    PT_LOOP for(uint depth=0;;++depth) {
        PtVertex hit;
        if (!IntersectVertex(PT_ARGS origin,dir,rng,hit)) return result;
        remaining-=hit.distance;
        if (remaining<=0.f) return result;
        flux=flux*Attenuate(media.current.sigma,hit.distance);
        bool entering=dot(dir,hit.geometricNormal)<0.f;
        float3 geometric=entering ? hit.geometricNormal : -hit.geometricNormal;
        PtMedium target=AcrossBoundary(PT_ARGS media,hit,entering,dir,first,rng);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
        if (!choseLane && hit.glass && (Dispersive(media.current) || Dispersive(target) || (hit.abbe>0.f && hit.ior>1.f))) {
            uint lane=min(2u,uint(Random01(rng)*3.f));
            flux=float3(lane==0?3.f*flux[0]:0.f,lane==1?3.f*flux[1]:0.f,lane==2?3.f*flux[2]:0.f);
            slot=first+lane;
            choseLane=true;
        }
#endif
        float eta=InterfaceEta(media,target,hit,slot);
        PtBsdf b=MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,hit.roughness,eta,hit.glass);
        if (IsSpecularChainVertex(b)) {
            float3 shading=entering ? hit.shadingNormal : -hit.shadingNormal;
            float fresnelSample=b.glass ? Random01(rng) : 0.f;
            float normalSample=Random01(rng);
            PtOpticalEvent event=SampleAdjointOptics(dir,geometric,shading,b,fresnelSample,normalSample);
            if (event.mass<=0.f) return result;
            flux=flux*event.mass;
            if (!b.glass) flux=flux*ReflectionColor(b,event.cosine);
            if (event.transmit) media=CrossBoundary(media,target,hit,entering);
            dir=normalize(event.direction);
        } else {
            if (depth==0 || !ParticleReceiver(hit,b)) return result;
            float3 shading=entering ? hit.shadingNormal : -hit.shadingNormal;
            if (dot(shading,dir)>=0.f) return result;
            PtFrame f=MakeFrame(shading);
            float3 delta=hit.position-camera.eye;
            float z=dot(delta,camera.forward);
            if (connection.active) {
                float d2=dot(delta,delta);
                if (ConnectableDistance(d2,radius)) {
                    float distance=sqrt(d2);
                    float3 toEye=-delta/distance;
                    float projected=dot(geometric,toEye);
                    if (projected>0.f && dot(shading,toEye)>0.f && dot(connection.normal,-toEye)>0.f) {
                        BsdfValue a=EvaluateBsdf(connection.bsdf,connection.wo,ToLocal(connection.frame,-toEye));
                        BsdfValue bValue=EvaluateBsdf(b,ToLocal(f,toEye),ToLocal(f,-dir));
                        float3 originB=OffsetOrigin(hit.position,geometric,toEye);
                        float3 targetA=OffsetOrigin(camera.eye,connection.normal,-toEye);
                        float3 segment=targetA-originB;
                        float segmentLength=length(segment);
                        if (a.pdf>0.f && bValue.pdf>0.f && segmentLength>0.f &&
                            !Blocked(PT_ARGS originB,segment/segmentLength,segmentLength,rng)) {
                            result+=flux*bValue.energy*a.energy*Attenuate(media.current.sigma,distance)*
                                    (projected/(d2*abs(dot(geometric,dir))));
                        }
                    }
                }
            } else if (z>0.f) {
                float scale=camera.halfHeight*(camera.orthographic ? 1.f : z);
                float x=.5f+.5f*dot(delta,camera.right)/(scale*camera.aspect);
                float y=.5f-.5f*dot(delta,camera.up)/scale;
                if (x>=0.f && x<1.f && y>=0.f && y<1.f) {
                    float3 toCamera=camera.orthographic ? -camera.forward : -normalize(delta);
                    float cosOut=dot(geometric,toCamera);
                    if (cosOut>0.f && dot(shading,toCamera)>0.f) {
                        float3 wi=ToLocal(f,-dir);
                        BsdfValue response=EvaluateBsdf(b,ToLocal(f,toCamera),wi);
                        float distance=camera.orthographic ? z : length(delta);
                        if (response.pdf>0.f && !Blocked(PT_ARGS OffsetOrigin(hit.position,geometric,toCamera),
                                                         toCamera,distance-.0001f,rng)) {
                            float jacobian=cosOut/(4.f*camera.aspect*scale*scale);
                            if (!camera.orthographic) jacobian*=distance/z;
                            DepositParticle(PT_ARGS x,y,ToFilm(flux*response.energy*
                                Attenuate(media.current.sigma,distance)*(jacobian/abs(dot(geometric,dir))),first));
                        }
                    }
                }
            }
            float u=Random01(rng),v=Random01(rng),choice=Random01(rng);
            BsdfSample step=SampleBsdf(b,ToLocal(f,-dir),u,v,choice);
            flux=flux*step.weight;
            float3 wi=normalize(ToWorld(f,step.wi));
            if (dot(wi,geometric)<=0.f || step.wi[2]<=0.f) return result;
            flux=flux*(dot(wi,geometric)*abs(dot(dir,shading))/(step.wi[2]*abs(dot(dir,geometric))));
            dir=wi;
        }
        if (max(flux[0],max(flux[1],flux[2]))<=0.f) return result;
        if ((!IsSpecularChainVertex(b) && depth>=3u) || depth>=31u) {
            float survival=IsSpecularChainVertex(b) ? OpticalSurvival(depth+1u) : .8f;
            if (Random01(rng)>=survival) return result;
            flux=flux/survival;
        }
        origin=OffsetOrigin(hit.position,hit.geometricNormal,dir);
    }
}
void TraceLightParticle(PT_SCENE PtLighting lights,PtCamera camera,uint rng,uint first) {
#ifdef __cplusplus
    PtConnection lens{};
#else
    PtConnection lens=(PtConnection)0;
#endif
    PT_LOOP for (uint source=lights.traceSolarParticles ? 0u : 1u;
                 source<=(lights.spotCount>0u ? 1u : 0u);++source) {
        uint seed=source==0u ? rng : rng^0x8f3d72b5u;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_FULL
        PT_LOOP for (uint band=0; band<SpectralBands; ++band)
            TraceParticleBand(PT_ARGS lights,camera,seed,band,lens,source==1u,1.f/float(SpectralBands));
#else
        TraceParticleBand(PT_ARGS lights,camera,seed,first,lens,source==1u,1.f);
#endif
    }
}
struct PtSpecularStep {
    float3 terminal, solar, weight, direction;
    float branchMass;
    PtVertex next;
    bool continues, transmitted;
};
// Sum the endpoint radiance over the discrete Fresnel branches. One live
// endpoint continues the random walk, sampled conditional on hitting geometry.
PtSpecularStep SpecularStep(PT_SCENE PtLighting lights, PtVertex hit, float3 n, float3 dir,
                            PtBsdf bsdf, bool entering, float3 sigma, float3 transmittedSigma,
                            uint first, uint seed, float choice, PtHistory history, bool particlePrefix) {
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
        float3 medium = transmit ? transmittedSigma : sigma;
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
                step.branchMass = mass;
                step.direction = wi;
                step.weight = factor;
            }
        } else {
            step.terminal += beta*ToSpectrum(Environment(PT_ARGS wi),first);
            if (lights.sunWidth > 0.f && dot(wi,lights.sunDirection) >= 1.f-lights.sunWidth) {
                PtHistory end = AppendEvent(history,1u+2u*hit.primitiveId+uint(transmit),mass);
                if (particlePrefix) continue;
                float mis=SolarCameraWeight(PT_ARGS end,lights);
                step.solar += beta*ToSpectrum(lights.sunEnergy*(mis/(2.f*PT_PI*lights.sunWidth)),first);
            }
        }
    }
    step.weight = step.weight*liveMass;
    return step;
}
// A second direction proposal integrates only the solar term reached through
// ideal interfaces. All other lighting keeps its original camera samples.
float3 GuidedSolarRadiance(PT_SCENE PtLighting lights, PtVertex receiver, float3 direction,
                           float3 weight,PtMedia media,uint first,uint seed,PtHistory history) {
    float3 sum=float3(0,0,0);
    uint slot=first;
    bool dispersed=false;
    float3 origin=OffsetOrigin(receiver.position,receiver.geometricNormal,direction);
    PT_LOOP for(uint depth=0;;++depth) {
        PtVertex hit;
        if (!IntersectVertex(PT_ARGS origin,direction,seed,hit)) break;
        bool entering=dot(direction,hit.geometricNormal)<0.f;
        PtMedium target=AcrossBoundary(PT_ARGS media,hit,entering,direction,first,seed);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
        if (!dispersed && hit.glass && (Dispersive(media.current) || Dispersive(target) || (hit.abbe>0.f && hit.ior>1.f))) {
            float total=weight[0]+weight[1]+weight[2];
            if (total<=0.f) break;
            float pick=Random01(seed)*total;
            uint lane=pick<weight[0] ? 0u : (pick<weight[0]+weight[1] ? 1u : 2u);
            weight=float3(lane==0u ? total : 0.f,lane==1u ? total : 0.f,lane==2u ? total : 0.f);
            slot=first+lane;
            dispersed=true;
        }
#endif
        float eta=InterfaceEta(media,target,hit,slot);
        PtBsdf b=MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,hit.roughness,eta,hit.glass);
        if (!IsSpecularChainVertex(b)) break;
        weight=weight*Attenuate(media.current.sigma,hit.distance);
        float3 boundary=entering ? hit.geometricNormal : -hit.geometricNormal;
        float3 n=SpecularNormal(hit,direction,boundary,entering,b);
        float co=saturate(-dot(n,direction));
        float f=b.glass ? InterfaceFresnel(co,eta) : 1.f;
        float3 reflected=reflect(direction,n);
        float3 transmitted=b.glass ? refract(direction,n,1.f/eta) : float3(0,0,0);
        // Marginalize the last Fresnel decision. Test visibility only for
        // directions that lie on the disk; all other paths need one traversal.
        PT_LOOP for (uint event=0u;event<2u;++event) {
            bool transmission=event!=0u;
            float mass=transmission ? 1.f-f : f;
            if (mass<=0.f) continue;
            float3 wi=transmission ? transmitted : reflected;
            if (dot(wi,wi)==0.f) continue;
            wi=normalize(wi);
            if (dot(wi,lights.sunDirection)<1.f-lights.sunWidth) continue;
            uint shadowSeed=seed^((event+1u)*0x9e3779b9u);
            if (Blocked(PT_ARGS OffsetOrigin(hit.position,hit.geometricNormal,wi),wi,1e30f,shadowSeed)) continue;
            PtHistory end=AppendEvent(history,1u+2u*hit.primitiveId+event,mass);
            float mis=SolarCameraWeight(PT_ARGS end,lights);
            float3 factor=b.glass ? float3(1,1,1) : ReflectionColor(b,co);
            if (transmission) factor=factor/(eta*eta);
            float3 absorption=Attenuate(transmission ? target.sigma : media.current.sigma,1e30f);
            sum+=weight*factor*absorption*ToSpectrum(lights.sunEnergy,first)*
                 (mass*mis/(2.f*PT_PI*lights.sunWidth));
        }
        bool transmit=b.glass && Random01(seed)>=f;
        history=AppendEvent(history,1u+2u*hit.primitiveId+uint(transmit),transmit ? 1.f-f : f);
        if (transmit) {
            direction=transmitted;
            if (dot(direction,direction)==0.f) break;
            weight=weight/(eta*eta);
            media=CrossBoundary(media,target,hit,entering);
        } else {
            direction=reflected;
            if (!b.glass) weight=weight*ReflectionColor(b,co);
        }
        if (depth>=31u) {
            float survival=OpticalSurvival(depth+1u);
            if (Random01(seed)>=survival) break;
            weight=weight/survival;
        }
        direction=normalize(direction);
        origin=OffsetOrigin(hit.position,hit.geometricNormal,direction);
    }
    return sum;
}
float3 SampleSolarDirections(PT_SCENE PtLighting lights,PtRange guide,PtVertex receiver,
                             PtBsdf bsdf,PtFrame frame,float3 geometric,float3 wo,float3 weight,
                             PtMedia media,uint first,uint seed) {
    PtHistory history=EmptyHistory();
    if (bsdf.glossy<.5f) history.cell=CatalogueCell(PT_ARGS receiver.position);
    history.hasDirectionGuide=true;
    history.receiver=receiver.position;
    float selector=Random01(seed),u=Random01(seed),v=Random01(seed);
    float3 wi=SampleGuide(PT_ARGS guide,receiver.position,selector,u,v);
    if (dot(geometric,wi)<=0.f) return float3(0,0,0);
    BsdfValue value=EvaluateBsdf(bsdf,wo,ToLocal(frame,wi));
    if (value.pdf<=0.f) return float3(0,0,0);
    history.direction=wi;
    history.receiverPdf=value.pdf;
    uint pathSeed=WangHash(seed);
    return GuidedSolarRadiance(PT_ARGS lights,receiver,wi,weight*value.energy/value.pdf,
                               media,first,pathSeed,history);
}
// A direction changes by the same amount everywhere on a planar facet.
// Propagate a sampled solar direction through the catalogue normals, then
// verify all intersections from the receiver and evaluate the actual materials.
float3 ConnectSolarDisk(PT_SCENE PtLighting lights, PtRange cell, PtRange guide, PtVertex receiver, PtBsdf bsdf,
                        PtFrame frame, float3 geometric, float3 wo, PtMedia media, float3 pathWeight,
                        uint opaque, uint glass, uint first, uint seed, float selector, uint nSamples) {
    PtEntry entry=PickEntry(PT_ARGS cell,selector);
    float pmf=float(entry.hits)/float(cell.total);
    float h=Random01(seed)*lights.sunWidth, phi=2.f*PT_PI*Random01(seed);
    float r=sqrt(h*(2.f-h));
    float3 sun=normalize(ToWorld(MakeFrame(lights.sunDirection),float3(r*cos(phi),r*sin(phi),1.f-h)));
    float3 result=float3(0,0,0);
    uint lanes=1;
    PtFace firstFace=CatalogueFace(PT_ARGS (entry.key.head[0]-1u)/2u);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    PT_LOOP for(uint j=0;j<ChainCapacity;++j) {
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
        // Reverse the known planar sequence starting
        // at the solar disk, in air. Its inverse uses the same relative IOR
        // as the physical walk from the receiver.
        float indices[ChainCapacity+1]; indices[0]=1.f; uint nesting=0u;
        PT_LOOP for(uint j=0;j<ChainCapacity && !entry.curved;++j) {
            uint code=ChainEvent(entry.key,ChainCapacity-1u-j);
            if (code==0) continue;
            uint bits=code-1u;
            PtFace face=CatalogueFace(PT_ARGS bits/2u);
            float3 n=face.normal;
            bool entering=dot(ray,n)<0.f;
            if (!entering) n=-n;
            if ((bits&1u)==0u) ray=normalize(reflect(ray,n));
            else {
                float ior=GlassIor(face.ior,face.abbe,slot);
                float incident=nesting>0u ? indices[nesting] : (entering ? 1.f : ior);
                if (entering) { ++nesting; indices[nesting]=ior; }
                else if (nesting>0u) --nesting;
                float invEta=incident/indices[nesting];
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
            float det=entry.a*entry.d-entry.b*entry.c;
            BeamWindow w=ProjectBeam(PT_ARGS entry,firstFace,receiver.position,basis,det,lights);
            if (w.xmin>=w.xmax || w.ymin>=w.ymax) continue;
            float x=w.xmin+(w.xmax-w.xmin)*Random01(seed);
            float y=w.ymin+(w.ymax-w.ymin)*Random01(seed);
            ray=normalize(basis.z+basis.x*(w.dx+entry.a*x+entry.b*y)
                                 +basis.y*(w.dy+entry.c*x+entry.d*y));
            float cosine=dot(basis.z,ray);
            beamPdf=1.f/((w.xmax-w.xmin)*(w.ymax-w.ymin)*abs(det)*cosine*cosine*cosine);
            if (beamPdf<=0.f) continue;
        }
        float3 receiverDirection=ray;
        float3 start=OffsetOrigin(receiver.position,receiver.geometricNormal,ray);
        // Reject directions well outside the proposed facet before tracing a
        // full scene ray. Near edges the regular visibility test decides.
        float3 crossDir=cross(ray,firstFace.edge2);
        float det=dot(firstFace.edge1,crossDir);
        float3 rel=start-firstFace.corner;
        float u=dot(rel,crossDir), v=dot(ray,cross(rel,firstFace.edge1));
        float tol=1e-5f*(abs(det)+length(rel)*(length(firstFace.edge1)+length(firstFace.edge2)));
        if (det<0.f) { det=-det; u=-u; v=-v; }
        if ((u < -tol || v < -tol || u+v>det+tol) &&
            (OpticalPatch(PT_ARGS (entry.key.head[0]-1u)/2u)&1u)==0u) continue;
        if (dot(geometric,ray)<=0.f) continue;
        BsdfValue value=EvaluateBsdf(bsdf,wo,ToLocal(frame,ray));
        if (value.pdf<=0.f) continue;
        beta=beta*value.energy;
        PtMedia along=media;
        uint rng=seed, ng=glass, no=opaque;
        bool valid=true;
        float opticalMass=1.f;
        PT_LOOP for(uint j=0;j<ChainCapacity;++j) {
            uint code=ChainEvent(entry.key,j);
            if (code==0) break;
            uint bits=code-1u;
            PtVertex hit;
            if (!IntersectVertex(PT_ARGS start,ray,rng,hit)) { valid=false; break; }
            if (hit.primitiveId!=bits/2u &&
                OpticalPatch(PT_ARGS hit.primitiveId)!=OpticalPatch(PT_ARGS bits/2u)) { valid=false; break; }
            if (hit.glass ? ng>=lights.glassLimit : no>=lights.opaqueLimit) { valid=false; break; }
            bool entering=dot(ray,hit.geometricNormal)<0.f;
            float3 n=entering ? hit.geometricNormal : -hit.geometricNormal;
            PtMedium target=AcrossBoundary(PT_ARGS along,hit,entering,ray,first,rng);
            float eta=InterfaceEta(along,target,hit,slot);
            if (entry.curved) {
                PtBsdf optical=MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                                        hit.roughness,eta,hit.glass);
                n=SpecularNormal(hit,ray,n,entering,optical);
            }
            float cosine=saturate(-dot(ray,n));
            float fresnel=InterfaceFresnel(cosine,eta);
            if (hit.glass) opticalMass*=(bits&1u)!=0u ? 1.f-fresnel : fresnel;
            beta=beta*Attenuate(along.current.sigma,hit.distance);
            if ((bits&1u)!=0u) {
                ray=refract(ray,n,1.f/eta);
                if (dot(ray,ray)==0.f) { valid=false; break; }
                beta=beta*((1.f-fresnel)/(eta*eta));
                along=CrossBoundary(along,target,hit,entering);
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
            float q=GuidePdf(PT_ARGS guide,receiver.position,receiverDirection);
            float density=value.pdf*opticalMass;
            float beam=entry.curved ? BeamMixture(PT_ARGS cell,entry,receiver.position,receiverDirection,
                                                  lights,beamPdf) : 0.f;
            float ordinary=entry.curved ? density/(density+beam) : 1.f-SolarConnectionWeight(pmf,lights.sunWidth);
            float share=1.f/(1.f+q*ordinary/value.pdf);
            float scale=entry.curved ? 1.f/((2.f*PT_PI*lights.sunWidth)*(density+beam))
                                     : jacobian*SolarConnectionWeight(pmf,lights.sunWidth)/pmf;
            result+=beta*ToSpectrum(lights.sunEnergy,first)*Attenuate(along.current.sigma,1e30f)*(share*scale/float(nSamples));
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
// Keep the first few diffuse bounces more often. Fade the square-root
// survival rule back to throughput roulette as the remaining path grows.
float ScatterSurvival(float importance,uint depth,bool concentratedLight) {
    float energy=saturate(importance);
    float early=saturate((9.f-float(depth))/6.f);
    float survival=energy+early*(sqrt(energy)-energy);
    float floorProbability=concentratedLight ? .65f : .05f;
    return max(floorProbability,min(.95f+.05f*early,survival));
}

PtFilmSample Integrate(PT_SCENE PtLighting lights, float3 origin, float3 dir, uint rng, uint first,
                       ReferencePath samples) {
    PtFilmSample filmSample;
    filmSample.rgb = float3(0,0,0);
    filmSample.solarCaustic = float3(0,0,0);
    filmSample.covered = false;
    float3 sum = float3(0,0,0), weight = float3(1,1,1);
#ifdef __cplusplus
    float3 cameraFilter = float3(1,1,1), cameraLight = float3(0,0,0);
    if (ctx.cameraLayers)
        ResolveCameraLayers(ctx,origin,dir,WangHash(rng),cameraFilter,cameraLight);
#endif
    PtMedia media=SensorMedia(PT_ARGS origin,dir,first,rng^0xb0798b13u);
    float lastPdf = 0.f;
    float3 previous = origin;
    float etaScale = 1.f;
    PtHistory history=EmptyHistory();
    uint opaque = 0, glass = 0;
    bool particlePrefix=lights.traceSolarParticles;
    bool fromConnection=false;
    float3 connectionPosition=origin;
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
                media = split.media;
                etaScale = split.etaScale;
                history = split.history;
                rng = split.rng;
                opaque = split.opaque;
                glass = split.glass;
                particlePrefix=split.particlePrefix;
                // A resumed vertex is glass. It cannot be the opaque endpoint
                // of a connection started by the preceding wavelength lane.
                fromConnection=false;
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
                                                          Attenuate(media.current.sigma,1e30f),first);
                }
                if (!filmSample.covered) filmSample.rgb = env;
                else sum += weight*ToSpectrum(env,first)*Attenuate(media.current.sigma,1e30f);
                break;
            }
            bool primary = !filmSample.covered;
            bool entering = dot(dir,hit.geometricNormal) < 0.f;
            float3 geometric = entering ? hit.geometricNormal : -hit.geometricNormal;
            PtMedium transmittedMedium=AcrossBoundary(PT_ARGS media,hit,entering,dir,first,rng);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            if (!resume)
#endif
            {
                filmSample.covered = true;
                // A camera can start inside an absorbing dielectric.
                if (primary && hit.glass && !entering && media.current.nd==0.f) {
                    media.current=InteriorMedium(hit,first); media.depth=1u;
                }
                weight = weight*Attenuate(media.current.sigma,hit.distance);
                if (primary && max(media.current.sigma[0],max(media.current.sigma[1],media.current.sigma[2])) == 0.f)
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
            bool splitHere = laneCount == 1 && hit.glass && (Dispersive(media.current) || Dispersive(transmittedMedium) || (hit.abbe>0.f && hit.ior>1.f));
            if (splitHere) {
                split.hit = hit;
                split.dir = dir;
                split.weight = weight;
                split.media = media;
                split.etaScale = etaScale;
                split.history = history;
                split.rng = rng;
                split.opaque = opaque;
                split.glass = glass;
                split.particlePrefix=particlePrefix;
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
            float eta=InterfaceEta(media,transmittedMedium,hit,iorSlot);
            PtBsdf bsdf = MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                                   hit.roughness,eta,hit.glass);
            float3 normal = entering ? hit.shadingNormal : -hit.shadingNormal;
            if (IsSpecularChainVertex(bsdf))
                normal = SpecularNormal(hit,dir,geometric,entering,bsdf);
            else if (dot(normal,dir)>=0.f)
                normal = geometric;
            PtFrame frame = MakeFrame(normal);
            float3 wo = ToLocal(frame,-dir);
            if (lights.emitterArea>0.f && !bsdf.glass && bsdf.glossy<1.f) {
                float3 moment=IndirectDirection(PT_ARGS hit.primitiveId);
                float3 tangent=float3(dot(moment,frame.x),dot(moment,frame.y),0.f);
                // Suppress weak or mostly normal-incidence pilot moments.
                bsdf.guide=tangent*saturate((length(tangent)-.15f)*8.f);
            }
            if (fromConnection) {
                float3 delta=hit.position-connectionPosition;
                particlePrefix=ParticleReceiver(hit,bsdf) &&
                    dot(entering ? hit.shadingNormal : -hit.shadingNormal,dir)<0.f &&
                    ConnectableDistance(dot(delta,delta),lights.opticalRadius);
                fromConnection=false;
            }
            PtRange guide;
            guide.begin=guide.count=guide.total=0u;
            if (lights.traceSolarParticles && glass>0u && opaque==0u && !particlePrefix && !bsdf.glass &&
                (bsdf.alpha>0.f || bsdf.glossy==0.f))
            {
                guide=DirectionGuide(PT_ARGS hit.position);
                PtConnection link;
                link.active=true; link.frame=frame; link.bsdf=bsdf; link.wo=wo; link.normal=geometric;
                PtCamera sensor;
                sensor.eye=hit.position; sensor.right=sensor.up=sensor.forward=float3(0,0,0);
                sensor.halfHeight=sensor.aspect=1.f; sensor.orthographic=true;
                uint lightSeed=rng^0xc49f673bu;
                WangHash(lightSeed);
                float3 solar=weight*TraceParticleBand(PT_ARGS lights,sensor,lightSeed,first,link,false,1.f);
                sum+=solar;
                if (lights.trackSolarCaustics) filmSample.solarCaustic+=ToFilm(solar,first);
                fromConnection=true; connectionPosition=hit.position;
            }
            uint depth=opaque+glass;
            WangHash(rng);
            // Both proposals use solid-angle density. Delta events have no
            // competing continuous density. An intervening interface is a vertex.
            PT_LOOP for (uint light = 0; light < 2u+lights.spotCount; ++light) {
                float3 wi, incident;
                float lightPdf, distance = 1e30f;
                float3 target = hit.position;
                bool castShadow=true;
                if (light == 0) {
                    if (lights.emitterArea <= 0.f) continue;
                    PtLightSample ls = SampleLight(PT_ARGS hit.position,
                        ReferencePathSample(samples,depth,0u),ReferencePathSample(samples,depth,1u),
                        ReferencePathSample(samples,depth,2u));
                    if (ls.projectedArea <= 0.f) continue;
                    target = ls.position;
                    float3 delta = target-hit.position;
                    distance = length(delta);
                    if (distance <= 0.f) continue;
                    wi = delta/distance;
                    lightPdf = distance*distance/ls.projectedArea;
                    incident = ls.radiance/lightPdf;
                } else if (light==1u) {
                    if (max(lights.sunEnergy[0],max(lights.sunEnergy[1],lights.sunEnergy[2])) <= 0.f) continue;
                    wi = lights.sunDirection;
                    lightPdf = 0.f;
                    if (lights.sunWidth > 0.f) {
                        float h = ReferencePathSample(samples,depth,3u)*lights.sunWidth;
                        float r = sqrt(h*(2.f-h)), phi = 2.f*PT_PI*ReferencePathSample(samples,depth,4u);
                        wi = ToWorld(MakeFrame(wi),float3(r*cos(phi),r*sin(phi),1.f-h));
                        lightPdf = 1.f/(2.f*PT_PI*lights.sunWidth);
                    }
                    incident = lights.sunEnergy;
                } else {
                    PtSpot spot=LoadSpot(PT_ARGS light-2u);
                    target=spot.position;
                    float3 delta=target-hit.position;
                    distance=length(delta);
                    if (distance<=.0001f || (spot.range>0.f && distance>=spot.range)) continue;
                    wi=delta/distance;
                    float profile=SpotProfile(spot,-dot(wi,spot.direction));
                    if (profile<=0.f) continue;
                    incident=spot.intensity*(profile/(distance*distance));
                    lightPdf=0.f;
                    castShadow=spot.castShadow;
                }
                if (dot(geometric,wi)*dot(normal,wi)<=0.f) continue;
                BsdfValue value = EvaluateBsdf(bsdf,wo,ToLocal(frame,wi));
                if (light>=2u && hit.glass && IsSpecularChainVertex(bsdf)) {
                    float highlight=GlassSpotResponse(dir,normal,wi);
                    value.energy=float3(highlight,highlight,highlight);
                    value.pdf=1.f;
                }
                if (value.pdf <= 0.f) continue;
                float3 shadowOrigin = OffsetOrigin(hit.position,hit.geometricNormal,wi);
                float3 shadowDir = light == 1 ? wi : normalize(target-shadowOrigin);
                float farT = light == 1 ? distance : length(target-shadowOrigin)-0.0001f;
                float mis = lightPdf == 0.f ? 1.f : lightPdf/(lightPdf+value.pdf);
                float3 visibility = float3(1,1,1);
                if (castShadow && lights.shadowMode!=0u) {
                    GlassVisibility diagnostic = DiagnosticVisibility(PT_ARGS shadowOrigin,shadowDir,farT,rng,first,iorSlot,lights.shadowMode);
                    visibility = diagnostic.transmission;
                    if (diagnostic.crossedGlass) mis = 1.f;
                } else if (castShadow && Blocked(PT_ARGS shadowOrigin,shadowDir,farT,rng)) continue;
                float3 segmentSigma = media.current.sigma;
                if (hit.glass && dot(normal,wi)<0.f)
                    segmentSigma = transmittedMedium.sigma;
                sum += weight*value.energy*visibility*ToSpectrum(incident,first)*Attenuate(segmentSigma,distance)*mis;
            }
            float u = ReferencePathSample(samples,depth,5u);
            float v = ReferencePathSample(samples,depth,6u);
            float choice = ReferencePathSample(samples,depth,7u);
            BsdfSample bs = SampleBsdf(bsdf,wo,u,v,choice);
            if (lights.connectionSamples != 0u && IsSpecularChainVertex(bsdf)) {
                particlePrefix=particlePrefix && opaque>0;
                PtSpecularStep step = SpecularStep(PT_ARGS lights,hit,normal,dir,bsdf,entering,
                                                   media.current.sigma,transmittedMedium.sigma,first,rng,choice,history,particlePrefix);
                sum += weight*(step.terminal+step.solar);
                if (lights.trackSolarCaustics)
                    filmSample.solarCaustic += ToFilm(weight*step.solar,first);
                if (!step.continues) break;
                history=AppendEvent(history,1u+2u*hit.primitiveId+uint(step.transmitted),step.branchMass);
                nextHit = step.next;
                prefetched = true;
                bs.wi = ToLocal(frame,step.direction);
                bs.weight = step.weight;
                bs.pdf = 0.f;
            } else {
                particlePrefix=particlePrefix && ParticleReceiver(hit,bsdf) &&
                    dot(entering ? hit.shadingNormal : -hit.shadingNormal,dir)<0.f;
                history = EmptyHistory();
                if (guide.count!=0u) {
                    uint guideSeed=rng^0x9bd48cf3u;
                    float3 solar=SampleSolarDirections(PT_ARGS lights,guide,hit,bsdf,frame,geometric,wo,weight,media,first,guideSeed);
                    sum+=solar;
                    if (lights.trackSolarCaustics) filmSample.solarCaustic+=ToFilm(solar,first);
                    if (bs.pdf>0.f) {
                        history.hasDirectionGuide=true;
                        history.receiver=hit.position;
                        history.direction=normalize(ToWorld(frame,bs.wi));
                        history.receiverPdf=bs.pdf;
                    }
                }
                if (!particlePrefix && lights.connectionSamples != 0u && lights.sunWidth > 0.f && !bsdf.glass && bsdf.glossy < .5f) {
                    PtRange cell=CatalogueCell(PT_ARGS hit.position);
                    if (cell.count!=0) {
                        uint guideSeed = rng ^ 0x7f4a7c15u;
                        uint nSamples = min(cell.count,lights.connectionSamples);
                        float phase = Random01(guideSeed);
                        float3 connection = float3(0,0,0);
                        PT_LOOP for (uint attempt=0; attempt<nSamples; ++attempt) {
                            float selector = (float(attempt)+phase)/float(nSamples);
                            uint pathSeed = WangHash(guideSeed);
                            connection += ConnectSolarDisk(PT_ARGS lights,cell,guide,hit,bsdf,frame,geometric,wo,media,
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
            fromConnection=fromConnection && bs.pdf>0.f;
            dir = normalize(ToWorld(frame,bs.wi));
            if (dot(geometric,dir)*bs.wi[2]<=0.f) break;
            weight = weight*bs.weight;
            if (hit.glass) {
                ++glass;
                if (bs.wi[2]<0.f) {
                    media=CrossBoundary(media,transmittedMedium,hit,entering);
                    etaScale *= eta*eta;
                }
            } else ++opaque;
            float importance = max(weight[0],max(weight[1],weight[2]))*etaScale;
            if (importance <= 0.f) break;
            // A dim path inside clear glass may still exit toward a small, bright
            // source. Repeated roulette at lossless interfaces gives the rare
            // survivors large weights. Defer it there, with a bound for closed optics.
            if (opaque+glass >= 3 && (!IsSpecularChainVertex(bsdf) || opaque+glass >= 32u)) {
                float survival = IsSpecularChainVertex(bsdf) ? OpticalSurvival(opaque+glass) :
                    ScatterSurvival(importance,opaque+glass,lights.connectionSamples!=0u);
                if (ReferencePathSample(samples,depth,8u) >= survival) break;
                weight = weight/survival;
            }
            lastPdf = bs.pdf;
            previous = hit.position;
            origin = OffsetOrigin(hit.position,hit.geometricNormal,dir);
        }
    }
    filmSample.rgb += ToFilm(sum,first);
#ifdef __cplusplus
    if (ctx.cameraLayers) {
        filmSample.rgb = cameraLight + cameraFilter * filmSample.rgb;
        filmSample.solarCaustic = cameraFilter * filmSample.solarCaustic;
    }
#endif
    return filmSample;
}

// A pilot follows the same random branch coordinates as the camera, holding
// them fixed as the sensor position moves. It predicts angles, never energy.
float3 ProbeGlint(PT_SCENE PtCamera camera,float3 offset,ReferencePath samples,
                  uint first,uint seed) {
    float3 origin=camera.orthographic ? camera.eye+offset*camera.halfHeight : camera.eye;
    float3 dir=camera.orthographic ? camera.forward : normalize(camera.forward+offset*camera.halfHeight);
    PtMedia media=SensorMedia(PT_ARGS origin,dir,first,seed^0xb0798b13u);
    PT_LOOP for (uint depth=0u;depth<ChainCapacity;++depth) {
        PtVertex hit;
        if (!IntersectVertex(PT_ARGS origin,dir,seed,hit))
            return depth>0u ? dir : float3(0,0,0);
        bool entering=dot(dir,hit.geometricNormal)<0.f;
        PtMedium target=AcrossBoundary(PT_ARGS media,hit,entering,dir,first,seed);
        float eta=InterfaceEta(media,target,hit,first);
        PtBsdf b=MakeBsdf(hit.color,hit.smoothness,hit.metallic,hit.roughness,eta,hit.glass);
        if (!IsSpecularChainVertex(b)) return float3(0,0,0);
        float3 boundary=entering ? hit.geometricNormal : -hit.geometricNormal;
        float3 n=SpecularNormal(hit,dir,boundary,entering,b);
        float f=hit.glass ? InterfaceFresnel(saturate(-dot(n,dir)),eta) : 1.f;
        if (ReferencePathSample(samples,depth,7u)>=f) {
            dir=refract(dir,n,1.f/eta);
            if (dot(dir,dir)==0.f) return float3(0,0,0);
            media=CrossBoundary(media,target,hit,entering);
        } else dir=reflect(dir,n);
        dir=normalize(dir);
        origin=OffsetOrigin(hit.position,hit.geometricNormal,dir);
    }
    return dir;
}

// Conditional slice of the subpixel manifold. The fixed coordinate, branch
// sequence and pilot seed are independent of the free camera coordinate.
struct GlintSlice { float low, width; };
GlintSlice LocateGlint(PT_SCENE PtLighting lights,PtCamera camera,float3 base,float3 axis,
                       ReferencePath samples,uint first,uint seed) {
    GlintSlice slice;
    slice.low=0.f; slice.width=0.f;
    float radius=sqrt(lights.sunWidth*(2.f-lights.sunWidth));
    float t=.5f,previous=0.f;
    float3 last=float3(0,0,0);
    PT_LOOP for (uint iteration=0u;iteration<4u;++iteration) {
        float3 outDir=ProbeGlint(PT_ARGS camera,base+axis*t,samples,first,seed);
        if (!(dot(outDir,lights.sunDirection)>.98f)) break;
        float next=.53125f;
        if (iteration>0u) {
            float3 slope=(outDir-last)/(t-previous);
            float speed2=dot(slope,slope);
            if (!(speed2>16.f*radius*radius)) break;
            float3 residual=lights.sunDirection-outDir;
            next=t+dot(residual,slope)/speed2;
            float halfWidth=max(.0001f,1.5f*radius/sqrt(speed2));
            if (!(next>-halfWidth && next<1.f+halfWidth)) break;
            float3 miss=residual-slope*(next-t);
            if (dot(miss,miss)<4.f*radius*radius) {
                slice.low=max(0.f,next-halfWidth);
                slice.width=min(1.f,next+halfWidth)-slice.low;
            }
            next=saturate(next);
            if (abs(next-t)<.0001f) break;
        }
        previous=t; last=outDir; t=next;
    }
    return slice;
}

// Disintegrate the solar tail over a small film block, keeping the random
// transport parameters fixed. Conditional on them, the transition from i
// to j has probability g(j)/sum(g), where g is the unsigned excess. Thus
// summing the seeds' g(i) reproduces each signed RGB tail at its own pixel.
PtFilmSample TraceSensor(PT_SCENE PtLighting lights,PtCamera camera,uint width,uint height,
                         uint x,uint y,float jx,float jy,uint rng,uint first,bool redistribute,
                         uint pixelSeed,uint sampleIndex) {
    ReferencePath samples;
    samples.key=ReferenceMix32(pixelSeed);
    samples.index=sampleIndex;
    const uint side=8u, count=side*side;
    const float threshold=8.f;
    uint layout=rng^0x1bbcdc18u;
    WangHash(layout);
    uint sx=layout&(side-1u), sy=(layout>>8u)&(side-1u);
    int bx=int(x)-int((x+sx)&(side-1u)), by=int(y)-int((y+sy)&(side-1u));
    uint own=uint(int(y)-by)*side+uint(int(x)-bx);
    uint visits=1u;
    float3 tails[side*side];
    float seedMass=0.f, total=0.f;
    PtFilmSample base;
    base.rgb=base.solarCaustic=float3(0,0,0);
    base.covered=false;
    if (redistribute) lights.trackSolarCaustics=true;
    PT_LOOP for(uint k=0;k<visits;++k) {
        uint n=(own+k)&(count-1u);
        int px=bx+int(n%side), py=by+int(n/side);
        tails[k]=float3(0,0,0);
        if (px<0 || py<0 || uint(px)>=width || uint(py)>=height) continue;
        float nx=(float(px)+jx)/float(width)*2.f-1.f;
        float ny=1.f-(float(py)+jy)/float(height)*2.f;
        float3 offset=camera.right*(nx*camera.aspect)+camera.up*ny;
        GlintSlice slice;
        slice.low=0.f; slice.width=0.f;
        // Pick slices independently of low Sobol index bits, which encode
        // the camera strata. Share the schedule across redistribution visits.
        uint schedule=ReferenceMix32(samples.key^(sampleIndex*0x9e3779b9u)^0xd5b970afu);
        bool horizontal=(schedule&4u)==0u;
        float freeCoord=horizontal ? jx : jy;
        float3 axis=horizontal ? camera.right*(2.f*camera.aspect/float(width)) :
                                camera.up*(-2.f/float(height));
        if ((schedule&3u)==0u && lights.connectionSamples>0u && lights.sunWidth>0.f &&
            !lights.transparent && dot(lights.sunEnergy,lights.sunEnergy)>0.f) {
            float nx0=(float(px)+(horizontal ? 0.f : jx))/float(width)*2.f-1.f;
            float ny0=1.f-(float(py)+(horizontal ? jy : 0.f))/float(height)*2.f;
            float3 baseOffset=camera.right*(nx0*camera.aspect)+camera.up*ny0;
            slice=LocateGlint(PT_ARGS lights,camera,baseOffset,axis,samples,first,rng);
        }
        PtFilmSample path;
        path.rgb=path.solarCaustic=float3(0,0,0);
        path.covered=false;
        // Balance a uniform sample with an additional conditional strip draw.
        // Both have weight width/(1+width) inside, and only the uniform
        // sample covers the complement. Keep all non-solar terms and alpha
        // on the original camera sequence.
        PtLighting sensorLights=lights;
        if (slice.width>0.f) sensorLights.trackSolarCaustics=true;
        PT_LOOP for (uint draw=0u;draw<(slice.width>0.f ? 2u : 1u);++draw) {
            float3 sensorOffset=offset;
            if (draw!=0u) {
                uint extraSeed=ReferenceMix32(samples.key^0x673a5471u^sampleIndex);
                float coord=slice.low+slice.width*float(extraSeed>>8u)*(1.f/16777216.f);
                sensorOffset+=axis*(coord-freeCoord);
            }
            float3 origin=camera.orthographic ? camera.eye+sensorOffset*camera.halfHeight : camera.eye;
            float3 dir=camera.orthographic ? camera.forward : normalize(camera.forward+sensorOffset*camera.halfHeight);
            PtFilmSample value=Integrate(PT_ARGS sensorLights,origin,dir,rng,first,samples);
            bool inside=freeCoord>=slice.low && freeCoord<slice.low+slice.width;
            float mis=draw!=0u || inside ? slice.width/(1.f+slice.width) : 1.f;
            if (draw==0u) {
                path.rgb=value.rgb-value.solarCaustic*(1.f-mis);
                path.covered=value.covered;
            } else path.rgb+=value.solarCaustic*mis;
            path.solarCaustic+=value.solarCaustic*mis;
        }
        float magnitude=SampleMagnitude(path.solarCaustic);
        if (k==0u) {
            base=path;
            if (!redistribute || magnitude<=threshold) return base;
            seedMass=magnitude-threshold;
            base.rgb=(path.rgb-path.solarCaustic)+path.solarCaustic*(threshold/magnitude);
            visits=count;
        }
        if (magnitude>threshold) {
            tails[k]=path.solarCaustic*((magnitude-threshold)/magnitude);
            total+=magnitude-threshold;
        }
    }
    float scale=seedMass/(total*float(SpectralPaths));
    PT_LOOP for(uint k=0;k<count;++k) {
        if (SampleMagnitude(tails[k])==0.f) continue;
        uint n=(own+k)&(count-1u);
        float px=float(bx+int(n%side))+.5f, py=float(by+int(n/side))+.5f;
        DepositParticle(PT_ARGS px/float(width),py/float(height),tails[k]*scale);
    }
    return base;
}
