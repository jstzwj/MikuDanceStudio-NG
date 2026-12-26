// Shared by the CPU integrator, FXC and DXC. Spectra are relative to D65.
// ToSpectrum/ToFilm exchange ACEScg RGB with the integrator. The 48-band basis
// below is fitted on linear sRGB; the include applies the exact ACEScg change
// of primaries so the reconstructed spectra stay unchanged.
#define MDS_RT_RGB 0
#define MDS_RT_SINGLE 1
#define MDS_RT_HERO 2
#define MDS_RT_FULL 3
#ifndef MDS_RT_SPECTRAL_MODE
#define MDS_RT_SPECTRAL_MODE MDS_RT_HERO
#endif

#ifdef __cplusplus
using SpectralVector = Float3;
using uint = std::uint32_t;
#else
#define SpectralVector float3
#endif

#include "acescg.hlsli"

static const uint SpectralBands = 48;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_FULL
static const uint SpectralPaths = SpectralBands;
#else
static const uint SpectralPaths = 1;
#endif

#if MDS_RT_SPECTRAL_MODE != MDS_RT_RGB
#include "spectral_table.hlsli"
#endif

// A randomly shifted additive sequence samples the quantized packet CDF.
// The odd increment permutes all 24-bit values over a complete cycle.
uint FirstBand(uint pixelSeed, uint sampleIndex) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    uint shift = pixelSeed ^ ((sampleIndex >> 24) * 0x9e3779b9u);
#else
    uint shift = pixelSeed ^ ((sampleIndex / SpectralBands) * 0x9e3779b9u);
#endif
    shift ^= shift >> 16;
    shift *= 0x7feb352du;
    shift ^= shift >> 15;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    uint draw = ((shift >> 8) + sampleIndex * 10368889u) & 0xffffffu;
    uint lo = 0, hi = HeroPacketCount - 1u;
    while (lo < hi) {
        uint mid = lo + (hi - lo) / 2u;
        if (draw < HeroPacketCdf[mid]) hi = mid;
        else lo = mid + 1u;
    }
    return 3u * lo;
#else
    return (shift % SpectralBands + (19u * (sampleIndex % SpectralBands))) % SpectralBands;
#endif
}

uint PacketBand(uint first, uint lane) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    return HeroBands[first + lane];
#else
    return first;
#endif
}

SpectralVector ToSpectrum(SpectralVector rgb, uint first) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    return rgb;
#else
    // The basis is linear-sRGB parameterized; evaluate it for the ACEScg
    // working-space color.
    const SpectralVector srgb = AcescgToSrgbLinear(rgb);
    SpectralVector value;
    for (uint lane = 0; lane < 3; ++lane) {
        SpectralVector b = SpectralBasis[PacketBand(first, lane)];
        value[lane] = srgb[0]*b[0] + srgb[1]*b[1] + srgb[2]*b[2];
    }
    return value;
#endif
}

SpectralVector ToFilm(SpectralVector value, uint first) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    return value;
#else
    SpectralVector result;
    for (uint c = 0; c < 3; ++c) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
        result[c] = 0;
        for (uint lane = 0; lane < 3; ++lane) {
            uint band = PacketBand(first, lane);
            result[c] += value[lane] * SpectralSensor[band][c] * HeroWeights[first / 3u][lane];
        }
#else
        result[c] = value[0]*SpectralSensor[first][c];
#endif
    }
    return SrgbLinearToAcescg(result);
#endif
}

#ifndef __cplusplus
// Hybrid inputs are linear sRGB. Evaluate the same D65 basis and sensor as
// ToSpectrum / ToFilm, integrating all bands at once for a stable RGB result.
// A scalar extinction times (1 - albedo) commutes with the basis projection.
float3 FilterGlassLight(float3 incident, float3 opticalDepth) {
    float low = min(opticalDepth.r, min(opticalDepth.g, opticalDepth.b));
    float high = max(opticalDepth.r, max(opticalDepth.g, opticalDepth.b));
    if (high - low < 1e-5f)
        return incident * exp(-low);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    float3 transmitted = SrgbLinearToAcescg(incident) * exp(-SrgbLinearToAcescg(opticalDepth));
    return max(AcescgToSrgbLinear(transmitted), 0.f);
#else
    float3 sum = 0.f;
    [loop]
    for (uint band = 0u; band < SpectralBands; ++band) {
        float3 basis = SpectralBasis[band];
        float sampleLight = dot(incident, basis) * exp(-dot(opticalDepth, basis));
        sum += SpectralSensor[band] * sampleLight;
    }
    return max(sum / float(SpectralBands), 0.f);
#endif
}
#endif

float GlassIor(float nd, float abbe, uint first) {
#if MDS_RT_SPECTRAL_MODE != MDS_RT_RGB
    if (abbe > 0.0f && nd > 1.0f) {
        // Two-term Cauchy fit to the d, F and C Fraunhofer lines (micrometres).
        float lambda = 0.380f + (float(PacketBand(first, 0)) + 0.5f) * (0.400f / SpectralBands);
        float b = (nd-1.0f) / (abbe * (1.0f/(0.48613f*0.48613f) - 1.0f/(0.65627f*0.65627f)));
        return nd + b * (1.0f/(lambda*lambda) - 1.0f/(0.58756f*0.58756f));
    }
#endif
    return nd;
}
