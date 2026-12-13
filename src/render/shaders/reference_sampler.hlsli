// Camera-sample sequence shared by the portable CPU integrator and the GPU
// reference shader.
//
// The pixel jitter uses dimensions 0 and 1 of a Sobol' (0,2)-sequence, each
// Owen-scrambled with a per-pixel key (Laine & Karras 2017, "Practical
// Hash-based Owen Scrambling"). Owen scrambling preserves the digital-net
// property of every 2^k prefix while giving neighbouring pixels independent
// point sets, so the residual error stays noise-like instead of forming a
// fixed pattern.
//
// A sample depends only on (pixel, absolute sample index, seed). Progressive
// film updates that append samples therefore reproduce the earlier samples
// exactly and match a one-shot render with the same seed.
//
// Path decisions and the spectral packet draw keep their stateless Wang hash
// (pt_sampling.hlsli, reference_bvh.inl). The renderers still consume the two
// hash draws that used to produce the camera jitter so a pixel's path random
// stream is unchanged by the sequence switch; an A/B then differs only in
// pixel coverage.

#ifndef MDS_REFERENCE_SAMPLER_HLSLI
#define MDS_REFERENCE_SAMPLER_HLSLI

#ifdef __cplusplus
#include <cstdint>
using uint = std::uint32_t;
#endif

struct ReferenceSample2D {
    float x;
    float y;
};

// Dimension 0 of the Sobol' (0,2)-sequence: van der Corput base 2.
static const uint kReferenceSobolDim0[32] = {
    0x80000000u, 0x40000000u, 0x20000000u, 0x10000000u, 0x08000000u, 0x04000000u,
    0x02000000u, 0x01000000u, 0x00800000u, 0x00400000u, 0x00200000u, 0x00100000u,
    0x00080000u, 0x00040000u, 0x00020000u, 0x00010000u, 0x00008000u, 0x00004000u,
    0x00002000u, 0x00001000u, 0x00000800u, 0x00000400u, 0x00000200u, 0x00000100u,
    0x00000080u, 0x00000040u, 0x00000020u, 0x00000010u, 0x00000008u, 0x00000004u,
    0x00000002u, 0x00000001u,
};

// Dimension 1: the other half of the (0,2)-sequence, direction numbers for the
// primitive polynomial x + 1 (v_i = v_{i-1} ^ (v_{i-1} >> 1)).
static const uint kReferenceSobolDim1[32] = {
    0x80000000u, 0xc0000000u, 0xa0000000u, 0xf0000000u, 0x88000000u, 0xcc000000u,
    0xaa000000u, 0xff000000u, 0x80800000u, 0xc0c00000u, 0xa0a00000u, 0xf0f00000u,
    0x88880000u, 0xcccc0000u, 0xaaaa0000u, 0xffff0000u, 0x80008000u, 0xc000c000u,
    0xa000a000u, 0xf000f000u, 0x88008800u, 0xcc00cc00u, 0xaa00aa00u, 0xff00ff00u,
    0x80808080u, 0xc0c0c0c0u, 0xa0a0a0a0u, 0xf0f0f0f0u, 0x88888888u, 0xccccccccu,
    0xaaaaaaaau, 0xffffffffu,
};

// Low-bias 32-bit finalizer; also derives the per-pixel scramble keys.
inline uint ReferenceMix32(uint v) {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    v ^= v >> 16;
    return v;
}

inline uint ReferenceSobolDim0(uint index) {
    uint v = 0;
    for (uint i = 0; index != 0 && i < 32u; ++i, index >>= 1)
        if (index & 1u)
            v ^= kReferenceSobolDim0[i];
    return v;
}

inline uint ReferenceSobolDim1(uint index) {
    uint v = 0;
    for (uint i = 0; index != 0 && i < 32u; ++i, index >>= 1)
        if (index & 1u)
            v ^= kReferenceSobolDim1[i];
    return v;
}

// Hash-based Owen scramble of a 32-bit fixed-point sample. Bit b of the
// scrambled value is flipped according to the hash of the b most significant
// bits, which is what turns the unscrambled net into a random digital shift.
inline uint ReferenceOwenScramble(uint v, uint seed) {
    if (seed & 1u)
        v ^= 0x80000000u;
    for (uint b = 1u; b < 32u; ++b) {
        const uint mask = 0xffffffffu << (32u - b);
        if (ReferenceMix32((v & mask) ^ seed) & (1u << b))
            v ^= 1u << (31u - b);
    }
    return v;
}

// Camera jitter for one pixel and one absolute sample index.
inline ReferenceSample2D ReferenceCameraJitter(uint px, uint py, uint sampleIndex, uint seed) {
    // Key on the pixel and seed only: a scramble that depended on the film's
    // current sample count would make progressive previews pop when it grows.
    const uint key = ReferenceMix32((px * 1973u + py * 9277u + seed * 26699u) | 1u);
    const uint sx =
        ReferenceOwenScramble(ReferenceSobolDim0(sampleIndex), ReferenceMix32(key ^ 0x68bc21ebu));
    const uint sy =
        ReferenceOwenScramble(ReferenceSobolDim1(sampleIndex), ReferenceMix32(key ^ 0x02e5be93u));

    const float kOneMinusEpsilon = 0.99999994f;
    const float x = float(sx) * 2.3283064365386963e-10f; // 2^-32
    const float y = float(sy) * 2.3283064365386963e-10f;
    ReferenceSample2D s;
    s.x = x < kOneMinusEpsilon ? x : kOneMinusEpsilon;
    s.y = y < kOneMinusEpsilon ? y : kOneMinusEpsilon;
    return s;
}

#endif
