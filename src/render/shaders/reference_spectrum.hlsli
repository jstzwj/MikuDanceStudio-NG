// Shared by the CPU integrator, FXC and DXC. Spectra are relative to D65.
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

static const uint SpectralBands = 48;
#if MDS_RT_SPECTRAL_MODE == MDS_RT_FULL
static const uint SpectralPaths = SpectralBands;
#else
static const uint SpectralPaths = 1;
#endif

#if MDS_RT_SPECTRAL_MODE != MDS_RT_RGB
#include "spectral_table.hlsli"
#endif

// Random cyclic shift per pixel and cycle. A stride coprime to 48 visits
// every band once; every 16 hero packets also cover the entire table.
uint FirstBand(uint pixelSeed, uint sampleIndex) {
    uint shift = pixelSeed ^ ((sampleIndex / SpectralBands) * 0x9e3779b9u);
    shift ^= shift >> 16;
    shift *= 0x7feb352du;
    shift ^= shift >> 15;
    return (shift % SpectralBands + 19u * (sampleIndex % SpectralBands)) % SpectralBands;
}

uint PacketBand(uint first, uint lane) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    return (first + lane * (SpectralBands / 3)) % SpectralBands;
#else
    return first;
#endif
}

SpectralVector ToSpectrum(SpectralVector rgb, uint first) {
#if MDS_RT_SPECTRAL_MODE == MDS_RT_RGB
    return rgb;
#else
    SpectralVector value;
    for (uint lane = 0; lane < 3; ++lane) {
        SpectralVector b = SpectralBasis[PacketBand(first, lane)];
        value[lane] = rgb[0]*b[0] + rgb[1]*b[1] + rgb[2]*b[2];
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
        result[c] = (value[0]*SpectralSensor[first][c]
                   + value[1]*SpectralSensor[PacketBand(first, 1)][c]
                   + value[2]*SpectralSensor[PacketBand(first, 2)][c]) / 3.0f;
#else
        result[c] = value[0]*SpectralSensor[first][c];
#endif
    }
    return result;
#endif
}

float GlassIor(float nd, float abbe, uint first) {
#if MDS_RT_SPECTRAL_MODE != MDS_RT_RGB
    if (abbe > 0.0f && nd > 1.0f) {
        // Two-term Cauchy fit to the d, F and C Fraunhofer lines (micrometres).
        float lambda = 0.380f + (float(first) + 0.5f) * (0.400f / SpectralBands);
        float b = (nd-1.0f) / (abbe * (1.0f/(0.48613f*0.48613f) - 1.0f/(0.65627f*0.65627f)));
        return nd + b * (1.0f/(lambda*lambda) - 1.0f/(0.58756f*0.58756f));
    }
#endif
    return nd;
}
