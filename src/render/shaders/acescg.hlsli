// Shared CPU / shader color-space boundary for the reference path tracer.
//
// The integrator's RGB working space is ACEScg: ACES AP1 primaries with the
// ACES D60 white point, Bradford-adapted from the linear sRGB D65 values that
// enter the reference API. Scene colors, material/texture modulation and the
// film are ACEScg. The 48-band basis in spectral_table.hlsli is fitted on
// linear sRGB, so ToSpectrum/ToFilm apply this exact change of primaries and
// keep the reconstructed spectra unchanged.
//
// The matrices are M_srgb_to_XYZ(D65), Bradford D65->D60, and
// M_XYZ(D60)_to_AP1, combined. Rows sum to one, so neutral RGB is unchanged.
#ifndef MDS_ACESCG_HLSLI
#define MDS_ACESCG_HLSLI

#ifdef __cplusplus
#define MDS_ACESCG_INLINE inline
#else
#define MDS_ACESCG_INLINE
#endif

MDS_ACESCG_INLINE SpectralVector MdsRgb(float r, float g, float b) {
#ifdef __cplusplus
    return SpectralVector{r, g, b};
#else
    return float3(r, g, b);
#endif
}

// Linear sRGB (Rec.709, D65) -> ACEScg (AP1, D60).
MDS_ACESCG_INLINE SpectralVector SrgbLinearToAcescg(SpectralVector c) {
    return MdsRgb(c[0] * 0.613161185f + c[1] * 0.339469531f + c[2] * 0.047369173f,
                  c[0] * 0.070204929f + c[1] * 0.916347781f + c[2] * 0.013447497f,
                  c[0] * 0.020622986f + c[1] * 0.109584476f + c[2] * 0.869792355f);
}

// ACEScg (AP1, D60) -> linear sRGB (Rec.709, D65).
MDS_ACESCG_INLINE SpectralVector AcescgToSrgbLinear(SpectralVector c) {
    return MdsRgb(c[0] * 1.704866636f + c[1] * -0.621629500f + c[2] * -0.083236835f,
                  c[0] * -0.130264030f + c[1] * 1.140807098f + c[2] * -0.010543321f,
                  c[0] * -0.024010933f + c[1] * -0.128990431f + c[2] * 1.153001600f);
}

#undef MDS_ACESCG_INLINE
#endif // MDS_ACESCG_HLSLI
