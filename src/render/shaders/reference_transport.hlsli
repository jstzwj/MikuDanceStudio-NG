float3 Attenuate(float3 sigma, float distance) {
    return exp(-sigma*distance);
}
float3 OffsetOrigin(float3 p, float3 n, float3 direction) {
    return p+n*(dot(n,direction) < 0.f ? -0.0001f : 0.0001f);
}

// Optional direct-light comparisons for the historical glass-shadow models.
struct GlassVisibility {
    float3 transmission;
    bool crossedGlass;
};
GlassVisibility DiagnosticVisibility(PT_SCENE float3 origin, float3 dir, float distance,
                                    uint seed, uint first, uint mode) {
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
        bool entering = dot(entry.normal,dir)<0.f;
        float ior = GlassIor(entry.ior,entry.abbe,first);
        float thickness = min(0.05f,afterEntry);
        float advance = entry.distance+epsilon;
        float surfaceTransmission = 1.f;
        if (entering) {
            PtVertex exitHit;
            bool paired = IntersectVertex(PT_ARGS entry.position+dir*epsilon,dir,seed,exitHit)
                          && exitHit.distance+epsilon<afterEntry;
            if (paired) {
                // An intervening opaque or nested front face cannot be consumed as an exit.
                if (!exitHit.glass || dot(exitHit.normal,dir)<=0.f) break;
                thickness = exitHit.distance+epsilon;
                advance += thickness;
            }
            if (mode==2u) {
                float cosEntry = -dot(entry.normal,dir);
                surfaceTransmission = 1.f-InterfaceFresnel(cosEntry,ior);
                if (paired) {
                    surfaceTransmission *= 1.f-InterfaceFresnel(dot(exitHit.normal,dir),1.f/ior);
                    float3 inside = refract(dir,entry.normal,1.f/ior);
                    if (dot(inside,inside)==0.f) break;
                    PtVertex opticalExit;
                    if (IntersectVertex(PT_ARGS entry.position+inside*epsilon,inside,seed,opticalExit)
                        && opticalExit.glass && dot(opticalExit.normal,inside)>0.f)
                        thickness = opticalExit.distance+epsilon;
                }
            }
        } else {
            thickness = entry.distance;
            if (mode==2u)
                surfaceTransmission = 1.f-InterfaceFresnel(dot(entry.normal,dir),1.f/ior);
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

struct PtFilmSample {
    float3 rgb;
    bool covered;
};
PtFilmSample Integrate(PT_SCENE PtLighting lights, float3 origin, float3 dir, uint rng, uint first) {
    PtFilmSample filmSample;
    filmSample.rgb = float3(0,0,0);
    filmSample.covered = false;
    float3 sum = float3(0,0,0), weight = float3(1,1,1), sigma = float3(0,0,0);
    float lastPdf = 0.f;
    float3 previous = origin;
    float etaScale = 1.f;
    uint opaque = 0, glass = 0;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    bool dispersed = false;
#endif
    PT_LOOP for (;;) {
        PtVertex hit;
        if (!IntersectVertex(PT_ARGS origin,dir,rng,hit)) {
            if (!filmSample.covered && lights.transparent) break;
            float3 env = Environment(PT_ARGS dir);
            float solidAngle = 2.f*PT_PI*lights.sunWidth;
            if (solidAngle > 0.f && dot(dir,lights.sunDirection) >= 1.f-lights.sunWidth) {
                float mis = lastPdf == 0.f ? 1.f : lastPdf/(lastPdf+1.f/solidAngle);
                env += lights.sunEnergy*(mis/solidAngle);
            }
            if (!filmSample.covered) filmSample.rgb = env;
            else sum += weight*ToSpectrum(env,first)*Attenuate(sigma,1e30f);
            break;
        }
        bool primary = !filmSample.covered;
        filmSample.covered = true;
        bool entering = dot(dir,hit.normal) < 0.f;
        float3 normal = entering ? hit.normal : -hit.normal;
        float3 glassSigma = (float3(1,1,1)-saturate(ToSpectrum(hit.color,first)))*
                            ToSpectrum(hit.extinction,first);
        // A camera can start inside an absorbing dielectric.
        if (primary && hit.glass && !entering) sigma = glassSigma;
        weight = weight*Attenuate(sigma,hit.distance);
        if (primary && max(sigma[0],max(sigma[1],sigma[2])) == 0.f)
            filmSample.rgb = hit.emission;
        else {
            float mis = 1.f;
            if (lastPdf > 0.f && lights.emitterArea > 0.f) {
                float areaCos = lights.emitterArea*abs(dot(normal,dir));
                float3 delta = hit.position-previous;
                float numerator = lastPdf*areaCos;
                mis = numerator/(numerator+dot(delta,delta));
            }
            sum += weight*ToSpectrum(hit.emission,first)*mis;
        }
        if (hit.glass ? glass >= lights.glassLimit : opaque >= lights.opaqueLimit) break;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
        if (hit.glass && !dispersed && hit.abbe > 0.f && hit.ior > 1.f) {
            filmSample.rgb += ToFilm(sum,first);
            sum = float3(0,0,0);
            weight = float3(3.f*weight[0],0,0);
            dispersed = true;
        }
#endif
        float ior = hit.glass ? GlassIor(hit.ior,hit.abbe,first) : hit.ior;
        float eta = hit.glass && !entering ? 1.f/ior : ior;
        PtBsdf bsdf = MakeBsdf(ToSpectrum(hit.color,first),hit.smoothness,hit.metallic,
                               hit.roughness,eta,hit.glass);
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
            BsdfValue value = EvaluateBsdf(bsdf,wo,ToLocal(frame,wi));
            if (value.pdf <= 0.f) continue;
            float3 shadowOrigin = OffsetOrigin(hit.position,normal,wi);
            float3 shadowDir = light == 0 ? normalize(target-shadowOrigin) : wi;
            float farT = light == 0 ? length(target-shadowOrigin)-0.0001f : distance;
            float mis = lightPdf == 0.f ? 1.f : lightPdf/(lightPdf+value.pdf);
            float3 visibility = float3(1,1,1);
            if (lights.shadowMode!=0u) {
                GlassVisibility diagnostic = DiagnosticVisibility(PT_ARGS shadowOrigin,shadowDir,farT,rng,first,lights.shadowMode);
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
        if (opaque+glass >= 3) {
            float survival = min(0.95f,importance);
            if (Random01(rng) >= survival) break;
            weight = weight/survival;
        }
        lastPdf = bs.pdf;
        previous = hit.position;
        dir = normalize(ToWorld(frame,bs.wi));
        origin = OffsetOrigin(hit.position,normal,dir);
    }
    filmSample.rgb += ToFilm(sum,first);
    return filmSample;
}
