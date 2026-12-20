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

// Six vertices, with a fixed nine-dimensional block per vertex. Joe-Kuo
// direction numbers, dimensions 3..56, two 16-bit columns per word (MSB
// first). Regenerate with scipy.stats.qmc.Sobol(56, scramble=False, bits=16)._sv[2:].
static const uint ReferenceDirections[432] = {
    0x8000c000u, 0x60009000u, 0xe8005c00u, 0x8e00c500u, 0x68809cc0u, 0xee605590u, 0x8068c09cu, 0x60ee9055u,
    0x8000c000u, 0x20005000u, 0xf8007400u, 0xa2009300u, 0xd8802540u, 0x59e0e6d0u, 0x7808b40cu, 0x8202c305u,
    0x80004000u, 0x2000b000u, 0xf800dc00u, 0x7a009d00u, 0x5a802fc0u, 0xa160f0b0u, 0xda886fc4u, 0x816240bbu,
    0x80004000u, 0x60003000u, 0xc8002400u, 0x5600fb00u, 0xe0807040u, 0xa8601430u, 0x9ec8df24u, 0xb6d68bbbu,
    0x8000c000u, 0xa000d000u, 0x58009400u, 0x3e00e300u, 0xbe8023c0u, 0x1e20f310u, 0x46786784u, 0x78468467u,
    0x80004000u, 0xa0005000u, 0x88002400u, 0x12002d00u, 0x76809e40u, 0x08206410u, 0xb2287d14u, 0xfea2ba49u,
    0x80004000u, 0xa0005000u, 0x2800d400u, 0x6a007100u, 0x38805840u, 0xea203110u, 0x98a80854u, 0xc22ae525u,
    0x80004000u, 0xe000b000u, 0x98009400u, 0x8a005b00u, 0x3380d9c0u, 0x72203f10u, 0xc1b8a6ecu, 0x538629f5u,
    0x80004000u, 0xa0001000u, 0x08006c00u, 0x9e002300u, 0x5780adc0u, 0x7fa091d0u, 0x4988ced4u, 0x880a2c0fu,
    0x80004000u, 0x20003000u, 0x5800ac00u, 0x96002b00u, 0xd4800940u, 0xe2a05250u, 0x4e28c71cu, 0x629e1267u,
    0x8000c000u, 0xa0005000u, 0xf8008c00u, 0xe2003300u, 0x0f802140u, 0x95a05e70u, 0xd8081c24u, 0xba16ef37u,
    0x8000c000u, 0x60009000u, 0x3800c400u, 0x4200a300u, 0xf180aa40u, 0xfce08510u, 0xe008500cu, 0x58065409u,
    0x80004000u, 0x2000f000u, 0xa8005400u, 0x9a009d00u, 0x1e805cc0u, 0x7d208d10u, 0x248871c4u, 0xeba275dfu,
    0x8000c000u, 0x2000d000u, 0xd800c400u, 0x46008500u, 0xa58076c0u, 0xada06ab0u, 0x2da8aabcu, 0x0daa7ab1u,
    0x80004000u, 0x2000f000u, 0x38001400u, 0xf6006700u, 0x8f805040u, 0x8aa00ff0u, 0x12a8abf4u, 0xfcaa28fbu,
    0x8000c000u, 0x2000f000u, 0x68006400u, 0x36006d00u, 0x4180e040u, 0xd2e09bf0u, 0x0ce852fcu, 0x5b6a2fb3u,
    0x80004000u, 0xa0005000u, 0x9800f400u, 0xae00bb00u, 0xe78095c0u, 0x1c20d030u, 0xdba855f4u, 0xff8221c1u,
    0x8000c000u, 0xe000b000u, 0xb8003c00u, 0xce004100u, 0x218051c0u, 0x09608570u, 0xf2788e9cu, 0x60027003u,
    0x8000c000u, 0xe000d000u, 0x68003c00u, 0x8a005100u, 0xa980ddc0u, 0x5ba039d0u, 0x95f856d4u, 0x0a029103u,
    0x80004000u, 0x6000d000u, 0x38008c00u, 0x7e007100u, 0xc88004c0u, 0x1ba0bb70u, 0x4a98c3bcu, 0xa6026d01u,
    0x8000c000u, 0xa0009000u, 0x08006400u, 0x6a008900u, 0xa580cb40u, 0x1820ad90u, 0xaf8872f4u, 0x25820b43u,
    0x8000c000u, 0x2000d000u, 0x48008c00u, 0xd6003900u, 0xd5803240u, 0xb2a07210u, 0x53d882ccu, 0xcb824743u,
    0x8000c000u, 0x20005000u, 0xd800f400u, 0x3e009500u, 0x8f803d40u, 0xf3202ef0u, 0xadc80a0cu, 0x8b224af3u,
    0x80004000u, 0xa000b000u, 0x9800a400u, 0x7a00d500u, 0x02806040u, 0x51e08870u, 0x8c2847c4u, 0x0be2ad71u,
    0x8000c000u, 0xa0003000u, 0x18003400u, 0x8a009d00u, 0x67808240u, 0x40e060f0u, 0x91482944u, 0x2d62bfb3u,
    0x80004000u, 0xe000d000u, 0x08004c00u, 0x0200b500u, 0x3680c2c0u, 0x14200750u, 0x1bf85034u, 0x48a2ac91u,
    0x8000c000u, 0xe0005000u, 0x68004c00u, 0x7600f700u, 0x3680d740u, 0x87e0ef30u, 0xa3a8d544u, 0x23aa1547u,
    0x80004000u, 0x60009000u, 0xc8007400u, 0x52000300u, 0xeb806f40u, 0x6460daf0u, 0x1798297cu, 0xa59afa7du,
    0x8000c000u, 0xa000d000u, 0xb8000400u, 0x6e009700u, 0xf280edc0u, 0x13605c90u, 0xdb5831e4u, 0x09dacc27u,
    0x8000c000u, 0xe0003000u, 0x6800ec00u, 0x22002b00u, 0x36809d40u, 0x6a201670u, 0x4de8330cu, 0x936a824fu,
    0x8000c000u, 0x20003000u, 0x2800d400u, 0x8a00ff00u, 0x848073c0u, 0x1320c2b0u, 0xfb38361cu, 0x401ae0afu,
    0x80004000u, 0xa0005000u, 0xb8008400u, 0x1a00af00u, 0xbd80dfc0u, 0x14e04350u, 0xda384e1cu, 0x4cda364du,
    0x80004000u, 0xe0007000u, 0x0800f400u, 0xf6008b00u, 0xc9805540u, 0x6720f3f0u, 0x34785744u, 0x1adab1f5u,
    0x80004000u, 0xe0009000u, 0x6800f400u, 0x6200df00u, 0x7980dd40u, 0x76e02cf0u, 0xcfb851ecu, 0xc8da845du,
    0x8000c000u, 0x60005000u, 0x1800dc00u, 0x42003700u, 0x2080f140u, 0x28609490u, 0x8788a83cu, 0x556ae6efu,
    0x8000c000u, 0x2000f000u, 0xf8003400u, 0x6200f500u, 0xa880fcc0u, 0x8e2053f0u, 0xc7789574u, 0xb802d4e5u,
    0x8000c000u, 0xa000f000u, 0xf800ec00u, 0x7e006100u, 0x5c80e6c0u, 0xdda02a70u, 0x933813ccu, 0xd3ce7379u,
    0x8000c000u, 0x2000b000u, 0x58002c00u, 0x9a00f900u, 0x3c80b2c0u, 0xad203a30u, 0x8998448cu, 0x2eea6f81u,
    0x8000c000u, 0x2000b000u, 0xd800ac00u, 0x8e000900u, 0x9e80a1c0u, 0xcaa03370u, 0x9578085cu, 0x24b66a35u,
    0x80004000u, 0xe000f000u, 0xa8002c00u, 0xa2002d00u, 0xda80f940u, 0xec6002b0u, 0x3d48825cu, 0x7d4a6261u,
    0x8000c000u, 0xe0003000u, 0xc8007c00u, 0x82004f00u, 0xbe80edc0u, 0x2160ab70u, 0x7868746cu, 0x1e9afdcbu,
    0x8000c000u, 0x20001000u, 0x98002c00u, 0x0600cd00u, 0x8a801bc0u, 0xffa0ad50u, 0x7af8b3dcu, 0x5b2e1f29u,
    0x80004000u, 0xa0009000u, 0x98005400u, 0x3a009d00u, 0x7e807f40u, 0x1720ab50u, 0x6df896a4u, 0x83d271e1u,
    0x8000c000u, 0xe000b000u, 0x08008400u, 0xb200b900u, 0xbe804fc0u, 0x5560f8f0u, 0xac2866d4u, 0xb30a8bb5u,
    0x8000c000u, 0x60003000u, 0x78002400u, 0x9e004700u, 0x6780f740u, 0xdf20b310u, 0x71688c4cu, 0x3252e5d5u,
    0x8000c000u, 0xe000b000u, 0x78009c00u, 0xee001b00u, 0xcb80c340u, 0xc7a00510u, 0x8868c474u, 0x225a3da1u,
    0x80004000u, 0x60001000u, 0x58007c00u, 0xc200e100u, 0x0d80d7c0u, 0x2aa0f530u, 0x9ba8c0f4u, 0x20c6702fu,
    0x80004000u, 0x20003000u, 0xb800ac00u, 0x7200b100u, 0x0380d2c0u, 0xc1609b90u, 0x4e480b74u, 0x864e3f0bu,
    0x8000c000u, 0xe0007000u, 0x88004400u, 0x4a004700u, 0xdd804240u, 0xc3207710u, 0x75b8966cu, 0x715efc95u,
    0x8000c000u, 0x20005000u, 0xd800fc00u, 0xf600d500u, 0xbf802c40u, 0xeee00970u, 0x19082164u, 0xad6ad313u,
    0x80004000u, 0x60005000u, 0x5800ac00u, 0x6a008500u, 0xfb80a8c0u, 0x8420ae30u, 0x4b08e074u, 0x1086388fu,
    0x8000c000u, 0xa0005000u, 0xe8004400u, 0x5e00ad00u, 0xef806840u, 0x8460fe50u, 0xfd2807f4u, 0x2c62da4fu,
    0x8000c000u, 0x6000b000u, 0x18000400u, 0xda000900u, 0x2280e840u, 0xbc600e30u, 0x7b58378cu, 0x14c2874du,
    0x80004000u, 0x20005000u, 0x88009c00u, 0x2e000500u, 0xab801c40u, 0x6e202510u, 0xfba89404u, 0xf26e0b07u
};

struct ReferencePath {
    uint key, index;
};

inline float ReferencePathSample(ReferencePath path, uint depth, uint slot) {
    const uint dimension = depth * 9u + slot;
    const uint scramble = ReferenceMix32(path.key ^ (0x9e3779b9u * (dimension + 1u)));
    if (depth >= 6u)
        return float(ReferenceMix32(scramble ^ path.index) >> 8u) * (1.f / 16777216.f);
    uint bits = path.index & 65535u;
    uint value = 0u;
    uint column = dimension * 8u;
    while (bits != 0u) {
        uint pair = ReferenceDirections[column++];
        if ((bits & 1u) != 0u) value ^= pair & 0xffff0000u;
        if ((bits & 2u) != 0u) value ^= pair << 16u;
        bits >>= 2u;
    }
    const uint seed = ReferenceMix32(scramble ^ (path.index >> 16u));
    return float(ReferenceOwenScramble(value, seed) >> 8u) * (1.f / 16777216.f);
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
