#include "mikudancestudio/ray_render_passes.hpp"
#include "ray_builtin_hlsl.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace mikudancestudio::ray {

using namespace mikudancestudio::graphics;

namespace {

constexpr std::uint32_t kStageVS = 1u;
constexpr std::uint32_t kStagePS = 2u;
constexpr std::uint32_t kStageVSPS = 3u;

template <std::size_t N> std::vector<std::uint8_t> WordsToBytes(const std::uint32_t (&words)[N]) {
    std::vector<std::uint8_t> out(N * sizeof(std::uint32_t));
    std::memcpy(out.data(), words, out.size());
    return out;
}

// SPIR-V modules are optional: DX11/DX12 and formats-only builds compile the
// embedded HLSL and leave the Vulkan/Metal module empty.
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#define MDS_RAY_SPIRV(name) WordsToBytes(rhi::spirv::name)
#else
#define MDS_RAY_SPIRV(name) std::vector<std::uint8_t>()
#endif

// CORTAO occluder lookup, adapted from Daniel Isheden's MIT reference
// generator (res/licenses/CORTAO/LICENSE). Pack a 32^3 table in a 2D RGBA8
// texture so every raster backend can fetch 32 direction bits in one load.
constexpr unsigned kCortaoSize = 32;

std::vector<std::uint8_t> MakeCortaoTable() {
    constexpr unsigned plane = kCortaoSize * kCortaoSize;
    std::vector<std::uint8_t> table(plane * kCortaoSize * 4u);
    for (unsigned ray = 0; ray < 32; ++ray) {
        // Cosine-weighted spiral shared with CORTAOPS.
        const float angle = 2.39996323f * ray;
        const float r = std::sqrt((ray + 0.5f) / 32.f);
        const float dx = r * std::cos(angle);
        const float dy = r * std::sin(angle);
        const float dz = std::sqrt(1.f - r * r);
        const auto bit = static_cast<std::uint8_t>(1u << (ray % 8));
        unsigned closest = 0;
        float best = -1.f;
        for (unsigned cell = 0; cell < plane; ++cell) {
            const float x = (cell % kCortaoSize + 0.5f) * (2.f / kCortaoSize) - 1.f;
            const float y = (cell / kCortaoSize + 0.5f) * (2.f / kCortaoSize) - 1.f;
            const float z = 1.f - x * x - y * y;
            if (z <= 0.f)
                continue;
            const float cosine = 2.f * std::sqrt(z) * (x * dx + y * dy) + (2.f * z - 1.f) * dz;
            if (cosine > best) {
                best = cosine;
                closest = cell;
            }
            for (unsigned layer = 0; layer < kCortaoSize; ++layer) {
                const float radius = (layer + 0.5f) / kCortaoSize;
                if (cosine > 1.f - radius * radius)
                    table[(layer * plane + cell) * 4u + ray / 8u] |= bit;
            }
        }
        // Keep the smallest circles representable after angular quantization.
        for (unsigned layer = 0; layer < kCortaoSize; ++layer)
            table[(layer * plane + closest) * 4u + ray / 8u] |= bit;
    }
    return table;
}

std::vector<ShaderVertexInput> FullscreenInputs() {
    return {
        {"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
        {"TEXCOORD", 0, 1, 24, ShaderVertexFormat::Float2},
    };
}

std::vector<ShaderVertexInput> MeshInputs() {
    return {
        {"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
        {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
        {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2},
    };
}

ShaderBinding ConstBinding(std::uint32_t stages) {
    ShaderBinding b;
    b.kind = ShaderBindingKind::Constants;
    b.slot = 0;
    b.stages = stages;
    b.bytes = static_cast<std::uint32_t>(sizeof(RayPassConstants));
    return b;
}

ShaderBinding FrameConstBinding(std::uint32_t stages) {
    ShaderBinding b;
    b.kind = ShaderBindingKind::Constants;
    b.slot = 1;
    b.stages = stages;
    b.bytes = static_cast<std::uint32_t>(sizeof(RayFrameConstants));
    return b;
}

ShaderBinding TexBinding(std::uint32_t slot) {
    ShaderBinding b;
    b.kind = ShaderBindingKind::Texture;
    b.slot = slot;
    b.stages = kStagePS;
    return b;
}

ShaderBinding SampBinding(std::uint32_t slot) {
    ShaderBinding b;
    b.kind = ShaderBindingKind::Sampler;
    b.slot = slot;
    b.stages = kStagePS;
    if (slot == 0) {
        b.filter = SamplerFilterMode::Point;
        b.address = SamplerAddressMode::Clamp;
    } else if (slot == 1) {
        b.filter = SamplerFilterMode::Linear;
        b.address = SamplerAddressMode::Clamp;
    } else {
        b.filter = SamplerFilterMode::Linear;
        b.address = SamplerAddressMode::Wrap;
    }
    return b;
}

RasterState FullscreenRaster() {
    RasterState r;
    r.depthTest = false;
    r.depthWrite = false;
    r.alphaBlend = false;
    r.cull = CullMode::None;
    r.colorWriteMask = 0xFu;
    return r;
}

std::string_view HlslBytes(const unsigned char* data, std::size_t size) {
    return {reinterpret_cast<const char*>(data), size};
}

// Pixel entry -> source file. Keep in sync with cmake/RaySpirvShaders.cmake.
// Stage 1 is the fallback because it holds the forward/G-Buffer entries.
enum class PixelSource {
    Stage1,
    Stage2,
    Stage3
};

PixelSource PixelSourceFor(const char* entry) {
    static constexpr const char* kStage2[] = {"SunShadowGenPS",
                                              "ShadowBilateralBlurPS",
                                              "GTAOHorizonPS",
                                              "CORTAOPS",
                                              "GTAOBilateralBlurPS",
                                              "GTAOTemporalPS",
                                              "GTAOHistoryStorePS",
                                              "DeferredOpaquePS",
                                              "SSSSStencilTestPS",
                                              "SSSSBlurPS",
                                              "SSSSAlbedoModulatePS",
                                              "SSSSSpecularAddPS",
                                              "DeferredTransparentPS",
                                              "TransparentForwardPS",
                                              "TransparentCompositePS",
                                              "OutlineCompositePS",
                                              "SSRConeTracePS",
                                              "GaussianBlurPS",
                                              "SSRCombinePS"};
    static constexpr const char* kStage3[] = {"BokehCoCPS",
                                              "BokehHexBlur1PS",
                                              "BokehHexGatherPS",
                                              "EyeLogLumPS",
                                              "EyeAdaptPS",
                                              "GlareDetectionPS",
                                              "StarStreakPS",
                                              "GhostGlareCompPS",
                                              "HDRTonemappingPS",
                                              "AntiAliasingPS",
                                              "SMAAEdgeDetectionPS",
                                              "SMAABlendingWeightPS",
                                              "SMAANeighborhoodBlendPS",
                                              "CopyPS"};
    for (const char* name : kStage2)
        if (std::strcmp(entry, name) == 0)
            return PixelSource::Stage2;
    for (const char* name : kStage3)
        if (std::strcmp(entry, name) == 0)
            return PixelSource::Stage3;
    return PixelSource::Stage1;
}

std::string_view PixelHlsl(const char* entry) {
    switch (PixelSourceFor(entry)) {
    case PixelSource::Stage2:
        return HlslBytes(rhi::hlsl::ray_stage2_hlsl, rhi::hlsl::ray_stage2_hlsl_size);
    case PixelSource::Stage3:
        return HlslBytes(rhi::hlsl::ray_stage3_hlsl, rhi::hlsl::ray_stage3_hlsl_size);
    case PixelSource::Stage1:
        break;
    }
    return HlslBytes(rhi::hlsl::ray_stage1_hlsl, rhi::hlsl::ray_stage1_hlsl_size);
}

} // namespace

// ============================================================================
// Shared Math Helpers (Row-Major LH matching DX9 Oracle & MMD Camera)
// ============================================================================

Matrix4x4 RayIdentityMatrix() {
    Matrix4x4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

Matrix4x4 RayMultiplyMatrix(const Matrix4x4& a, const Matrix4x4& b) {
    Matrix4x4 r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += a.m[row * 4 + k] * b.m[k * 4 + col];
            r.m[row * 4 + col] = s;
        }
    }
    return r;
}

std::array<float, 3> RayNormalize3(const std::array<float, 3>& v) {
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len <= 1e-6f)
        return {0.0f, 1.0f, 0.0f};
    return {v[0] / len, v[1] / len, v[2] / len};
}

std::array<float, 3> RayTransformDir(const std::array<float, 3>& dir, const Matrix4x4& m) {
    return {
        dir[0] * m.m[0] + dir[1] * m.m[4] + dir[2] * m.m[8],
        dir[0] * m.m[1] + dir[1] * m.m[5] + dir[2] * m.m[9],
        dir[0] * m.m[2] + dir[1] * m.m[6] + dir[2] * m.m[10],
    };
}

std::array<float, 3> RayTransformPoint(const std::array<float, 3>& p, const Matrix4x4& m) {
    return {
        p[0] * m.m[0] + p[1] * m.m[4] + p[2] * m.m[8] + m.m[12],
        p[0] * m.m[1] + p[1] * m.m[5] + p[2] * m.m[9] + m.m[13],
        p[0] * m.m[2] + p[1] * m.m[6] + p[2] * m.m[10] + m.m[14],
    };
}

Matrix4x4 RayLookAtLH(const std::array<float, 3>& eye, const std::array<float, 3>& at,
                      const std::array<float, 3>& up) {
    auto cross = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::array<float, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                                    a[0] * b[1] - a[1] * b[0]};
    };
    auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto z = RayNormalize3({at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]});
    auto x = cross(up, z);
    if (dot(x, x) < 1e-6f)
        x = cross({1.0f, 0.0f, 0.0f}, z);
    x = RayNormalize3(x);
    const auto y = cross(z, x);
    Matrix4x4 r = RayIdentityMatrix();
    r.m[0] = x[0];
    r.m[1] = y[0];
    r.m[2] = z[0];
    r.m[3] = 0.0f;
    r.m[4] = x[1];
    r.m[5] = y[1];
    r.m[6] = z[1];
    r.m[7] = 0.0f;
    r.m[8] = x[2];
    r.m[9] = y[2];
    r.m[10] = z[2];
    r.m[11] = 0.0f;
    r.m[12] = -dot(x, eye);
    r.m[13] = -dot(y, eye);
    r.m[14] = -dot(z, eye);
    r.m[15] = 1.0f;
    return r;
}

Matrix4x4 RayPerspectiveFovLH(float fovYRadians, float aspect, float zn, float zf) {
    const float ys = 1.0f / std::tan(fovYRadians * 0.5f);
    const float xs = ys / aspect;
    Matrix4x4 r{};
    r.m[0] = xs;
    r.m[5] = ys;
    r.m[10] = zf / (zf - zn);
    r.m[11] = 1.0f;
    r.m[14] = -zn * zf / (zf - zn);
    return r;
}

Matrix4x4 RayOrthoLH(float width, float height, float zn, float zf) {
    Matrix4x4 r{};
    r.m[0] = 2.0f / width;
    r.m[5] = 2.0f / height;
    r.m[10] = 1.0f / (zf - zn);
    r.m[14] = -zn / (zf - zn);
    r.m[15] = 1.0f;
    return r;
}

Matrix4x4 RayOrthoOffCenterLH(float left, float right, float bottom, float top, float zn,
                              float zf) {
    Matrix4x4 r{};
    const float invW = 1.0f / (std::max)(right - left, 1e-4f);
    const float invH = 1.0f / (std::max)(top - bottom, 1e-4f);
    const float invD = 1.0f / (std::max)(zf - zn, 1e-4f);
    r.m[0] = 2.0f * invW;
    r.m[5] = 2.0f * invH;
    r.m[10] = invD;
    r.m[12] = -(left + right) * invW;
    r.m[13] = -(bottom + top) * invH;
    r.m[14] = -zn * invD;
    r.m[15] = 1.0f;
    return r;
}

namespace {
float HaltonSequence(std::uint32_t index, std::uint32_t base) {
    float f = 1.0f;
    float r = 0.0f;
    std::uint32_t i = index;
    while (i > 0) {
        f /= float(base);
        r += f * float(i % base);
        i /= base;
    }
    return r;
}
} // namespace

std::array<float, 2> RayHaltonJitterUv(std::uint32_t frameIndex, std::uint32_t width,
                                       std::uint32_t height) {
    const std::uint32_t idx = (frameIndex % 16u) + 1u;
    const float jx = (HaltonSequence(idx, 2u) - 0.5f) / float(width ? width : 1u);
    const float jy = (HaltonSequence(idx, 3u) - 0.5f) / float(height ? height : 1u);
    return {jx, jy};
}

Matrix4x4 RayApplyProjectionJitter(const Matrix4x4& proj, const std::array<float, 2>& jitterUv) {
    Matrix4x4 r = proj;
    r.m[8] += jitterUv[0] * 2.0f;
    r.m[9] -= jitterUv[1] * 2.0f;
    return r;
}

bool RayComputeAnalyticLightShadowMatrix(const RayAnalyticLight& light, Matrix4x4& outView,
                                         Matrix4x4& outProj, Matrix4x4& outViewProj) {
    if (!light.enabled || !light.castShadow || light.intensity <= 0.0f)
        return false;
    const auto dir = RayNormalize3(light.worldDirection);
    const std::array<float, 3> at{
        light.worldPosition[0] + dir[0] * 5.0f,
        light.worldPosition[1] + dir[1] * 5.0f,
        light.worldPosition[2] + dir[2] * 5.0f,
    };
    const std::array<float, 3> up = (std::fabs(dir[1]) < 0.98f)
                                        ? std::array<float, 3>{0.0f, 1.0f, 0.0f}
                                        : std::array<float, 3>{1.0f, 0.0f, 0.0f};
    outView = RayLookAtLH(light.worldPosition, at, up);
    const float outerCos = std::clamp(light.outerConeCos, 0.05f, 0.995f);
    const float fovY = (light.type == RayLightType::Spot)
                           ? std::clamp(2.0f * std::acos(outerCos), 0.35f, 2.4f)
                           : 1.5707963f;
    const float farZ = (std::max)(light.range, 2.0f);
    outProj = RayPerspectiveFovLH(fovY, 1.0f, 0.25f, farZ);
    outViewProj = RayMultiplyMatrix(outView, outProj);
    return true;
}

Matrix4x4 RayInverseRigid(const Matrix4x4& v) {
    Matrix4x4 r = RayIdentityMatrix();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i * 4 + j] = v.m[j * 4 + i];
    const float tx = v.m[12], ty = v.m[13], tz = v.m[14];
    r.m[12] = -(r.m[0] * tx + r.m[4] * ty + r.m[8] * tz);
    r.m[13] = -(r.m[1] * tx + r.m[5] * ty + r.m[9] * tz);
    r.m[14] = -(r.m[2] * tx + r.m[6] * ty + r.m[10] * tz);
    return r;
}

void RayComputeSunCascades(const RaySceneInputs& scene, Matrix4x4& outLightView,
                           std::array<Matrix4x4, 4>& outProj,
                           std::array<Matrix4x4, 4>& outViewProj) {
    if (scene.useCustomCascades) {
        outLightView = scene.lightView;
        outProj = scene.cascadeProj;
        outViewProj = scene.cascadeViewProj;
        return;
    }
    const auto sunDir = RayNormalize3(scene.config.sunDirection);
    if (!scene.config.dynamicCascadeFit) {
        const std::array<float, 3> lightAt{0.0f, 8.0f, 0.0f};
        const std::array<float, 3> lightEye{
            lightAt[0] + sunDir[0] * 40.0f,
            lightAt[1] + sunDir[1] * 40.0f,
            lightAt[2] + sunDir[2] * 40.0f,
        };
        outLightView = RayLookAtLH(lightEye, lightAt, {0.0f, 1.0f, 0.0f});
        for (std::size_t c = 0; c < 4; ++c) {
            const float ext =
                scene.config.cascadeExtents[c] > 0.1f ? scene.config.cascadeExtents[c] : 20.0f;
            outProj[c] = RayOrthoLH(ext, ext, scene.shadowNearZ, scene.shadowFarZ);
            outViewProj[c] = RayMultiplyMatrix(outLightView, outProj[c]);
        }
        return;
    }

    // Dynamic camera frustum-fitted 4-cascade PSSM with bounding-sphere texel snapping
    const Matrix4x4 viewInv = RayInverseRigid(scene.camera.view);
    const std::array<float, 3> camPosW = {viewInv.m[12], viewInv.m[13], viewInv.m[14]};
    const std::array<float, 3> lightAnchor{camPosW[0], 0.0f, camPosW[2]};
    const float lightDist = (std::max)(scene.shadowFarZ * 0.5f, 60.0f);
    const std::array<float, 3> lightEye{
        lightAnchor[0] + sunDir[0] * lightDist,
        lightAnchor[1] + sunDir[1] * lightDist,
        lightAnchor[2] + sunDir[2] * lightDist,
    };
    outLightView = RayLookAtLH(lightEye, lightAnchor, {0.0f, 1.0f, 0.0f});

    const float shadowRes = float(std::clamp(scene.config.shadowMapSize, 64u, 4096u));
    const float tanX = (std::max)(scene.camera.tanHalfFovX, 0.05f);
    const float tanY = (std::max)(scene.camera.tanHalfFovY, 0.05f);
    float prevSplit = (std::max)(scene.camera.nearZ, 0.5f);

    for (std::size_t c = 0; c < 4; ++c) {
        const float nextSplit = (scene.config.cascadeSplits[c] > prevSplit + 0.5f)
                                    ? scene.config.cascadeSplits[c]
                                    : (prevSplit + 16.0f * float(1u << c));
        std::array<float, 3> cornersL[8];
        std::array<float, 3> centerL{0.0f, 0.0f, 0.0f};
        int idx = 0;
        for (float z : {prevSplit, nextSplit}) {
            const float hw = z * tanX;
            const float hh = z * tanY;
            for (float sy : {-1.0f, 1.0f}) {
                for (float sx : {-1.0f, 1.0f}) {
                    const std::array<float, 3> wp =
                        RayTransformPoint({sx * hw, sy * hh, z}, viewInv);
                    cornersL[idx] = RayTransformPoint(wp, outLightView);
                    centerL[0] += cornersL[idx][0];
                    centerL[1] += cornersL[idx][1];
                    centerL[2] += cornersL[idx][2];
                    ++idx;
                }
            }
        }
        centerL[0] *= 0.125f;
        centerL[1] *= 0.125f;
        centerL[2] *= 0.125f;
        float radius = 1.0f;
        for (int k = 0; k < 8; ++k) {
            const float dx = cornersL[k][0] - centerL[0];
            const float dy = cornersL[k][1] - centerL[1];
            const float dz = cornersL[k][2] - centerL[2];
            radius = (std::max)(radius, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        // Stabilize cascade radius and snap center to shadow map texel grid (eliminates shimmer)
        radius = std::ceil(radius * 4.0f) * 0.25f;
        const float texelWorld = (2.0f * radius) / shadowRes;
        const float cx = std::floor(centerL[0] / texelWorld) * texelWorld;
        const float cy = std::floor(centerL[1] / texelWorld) * texelWorld;
        outProj[c] = RayOrthoOffCenterLH(cx - radius, cx + radius, cy - radius, cy + radius,
                                         scene.shadowNearZ, scene.shadowFarZ);
        outViewProj[c] = RayMultiplyMatrix(outLightView, outProj[c]);
        prevSplit = nextSplit;
    }
}

// ============================================================================
// RayProgramLibrary
// ============================================================================

RayProgramLibrary::~RayProgramLibrary() {
    Shutdown();
}

void RayProgramLibrary::Shutdown() {
    for (auto m : materials_)
        if (m)
            Graphics::Destroy(m);
    materials_.clear();
    for (auto p : programs_)
        if (p)
            Graphics::Destroy(p);
    programs_.clear();
    if (fullscreenMesh_) {
        Graphics::Destroy(fullscreenMesh_);
        fullscreenMesh_ = {};
    }
    if (whiteTex_) {
        Graphics::Destroy(whiteTex_);
        whiteTex_ = {};
    }
    if (checkerTex_) {
        Graphics::Destroy(checkerTex_);
        checkerTex_ = {};
    }
    if (flatNormalTex_) {
        Graphics::Destroy(flatNormalTex_);
        flatNormalTex_ = {};
    }
    if (ltcTable_) {
        Graphics::Destroy(ltcTable_);
        ltcTable_ = {};
    }
    if (cortaoTable_) {
        Graphics::Destroy(cortaoTable_);
        cortaoTable_ = {};
    }
    if (smaaAreaTex_) {
        Graphics::Destroy(smaaAreaTex_);
        smaaAreaTex_ = {};
    }
    if (smaaSearchTex_) {
        Graphics::Destroy(smaaSearchTex_);
        smaaSearchTex_ = {};
    }
    ready_ = false;
}

bool RayProgramLibrary::Initialize(std::string& reason) {
    if (ready_)
        return true;

    // 1. Fullscreen triangle mesh (PositionNormalUv layout, CW in NDC Y-up)
    {
        struct V {
            float px, py, pz, nx, ny, nz, u, v;
        };
        const V verts[3] = {
            {-1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
            {3.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 2.0f, 0.0f},
            {-1.0f, -3.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 2.0f},
        };
        const std::uint16_t idx[3] = {0, 1, 2};
        MeshDesc md;
        md.layout = VertexLayout::PositionNormalUv;
        md.indexFormat = IndexFormat::UInt16;
        md.vertices = {verts, sizeof(verts)};
        md.indices = {idx, sizeof(idx)};
        fullscreenMesh_ = Graphics::CreateMesh(md, reason);
        if (!fullscreenMesh_)
            return false;
    }

    // 2. Default white (4x4) and checker (64x64) textures matching DX9 oracle
    {
        std::vector<std::uint8_t> white(4 * 4 * 4, 255u);
        TextureDesc td;
        td.width = 4;
        td.height = 4;
        td.format = GraphicsFormat::Rgba8Unorm;
        whiteTex_ = Graphics::CreateTexture(td, {white.data(), white.size()}, reason);
        if (!whiteTex_) {
            Shutdown();
            return false;
        }

        std::vector<std::uint8_t> checker(64 * 64 * 4);
        for (std::uint32_t y = 0; y < 64; ++y) {
            for (std::uint32_t x = 0; x < 64; ++x) {
                const bool hi = (((x >> 3u) + (y >> 3u)) & 1u) == 0;
                const std::size_t o = (std::size_t(y) * 64u + x) * 4u;
                // Matches DX9 oracle 0xFFE6E6E6 (R=230,G=230,B=230) / 0xFF646C78 (R=100,G=108,B=120)
                checker[o + 0] = hi ? 0xE6u : 0x64u;
                checker[o + 1] = hi ? 0xE6u : 0x6Cu;
                checker[o + 2] = hi ? 0xE6u : 0x78u;
                checker[o + 3] = 0xFFu;
            }
        }
        td.width = 64;
        td.height = 64;
        checkerTex_ = Graphics::CreateTexture(td, {checker.data(), checker.size()}, reason);
        if (!checkerTex_) {
            Shutdown();
            return false;
        }

        // Flat tangent-space normal texture (0.5, 0.5, 1.0, 1.0)
        std::vector<std::uint8_t> flatN(4 * 4 * 4);
        for (std::size_t i = 0; i < 16; ++i) {
            flatN[i * 4 + 0] = 128u;
            flatN[i * 4 + 1] = 128u;
            flatN[i * 4 + 2] = 255u;
            flatN[i * 4 + 3] = 255u;
        }
        td.width = 4;
        td.height = 4;
        flatNormalTex_ = Graphics::CreateTexture(td, {flatN.data(), flatN.size()}, reason);
        if (!flatNormalTex_) {
            Shutdown();
            return false;
        }

        // Precomputed SMAA AreaTex LUT (64x64 RG coverage for subpixel edge position u & pattern v)
        std::vector<std::uint8_t> smaaArea(64 * 64 * 4, 0u);
        for (std::uint32_t y = 0; y < 64; ++y) {
            const float v = (float(y) + 0.5f) / 64.0f; // crossing edge pattern factor
            for (std::uint32_t x = 0; x < 64; ++x) {
                const float u = (float(x) + 0.5f) / 64.0f; // normalized position along edge
                const float distFromCenter = std::fabs(u - 0.5f) * 2.0f;
                const float wPos =
                    std::clamp((1.0f - distFromCenter) * 0.5f * (0.4f + 0.6f * v), 0.0f, 0.5f);
                const float wNeg =
                    std::clamp(distFromCenter * 0.5f * (0.4f + 0.6f * v), 0.0f, 0.5f);
                const std::size_t o = (std::size_t(y) * 64u + x) * 4u;
                smaaArea[o + 0] = static_cast<std::uint8_t>(std::lround(wPos * 255.0f));
                smaaArea[o + 1] = static_cast<std::uint8_t>(std::lround(wNeg * 255.0f));
                smaaArea[o + 2] = 0u;
                smaaArea[o + 3] = 255u;
            }
        }
        td.width = 64;
        td.height = 64;
        smaaAreaTex_ = Graphics::CreateTexture(td, {smaaArea.data(), smaaArea.size()}, reason);
        if (!smaaAreaTex_) {
            Shutdown();
            return false;
        }

        // Precomputed SMAA SearchTex LUT (64x16 sub-texel search termination offset)
        std::vector<std::uint8_t> smaaSearch(64 * 16 * 4, 0u);
        for (std::uint32_t y = 0; y < 16; ++y) {
            for (std::uint32_t x = 0; x < 64; ++x) {
                const float active = float(x) / 63.0f;
                const float perp = float(y) / 15.0f;
                const float sub = std::clamp(active * (1.0f - 0.35f * perp), 0.0f, 1.0f);
                const std::size_t o = (std::size_t(y) * 64u + x) * 4u;
                const auto b = static_cast<std::uint8_t>(std::lround(sub * 255.0f));
                smaaSearch[o + 0] = b;
                smaaSearch[o + 1] = b;
                smaaSearch[o + 2] = b;
                smaaSearch[o + 3] = 255u;
            }
        }
        td.width = 64;
        td.height = 16;
        smaaSearchTex_ =
            Graphics::CreateTexture(td, {smaaSearch.data(), smaaSearch.size()}, reason);
        if (!smaaSearchTex_) {
            Shutdown();
            return false;
        }
    }

    {
        static const auto table = MakeCortaoTable();
        TextureDesc desc;
        desc.width = kCortaoSize;
        desc.height = kCortaoSize * kCortaoSize;
        desc.format = GraphicsFormat::Rgba8Unorm;
        cortaoTable_ = Graphics::CreateTexture(desc, {table.data(), table.size()}, reason);
        if (!cortaoTable_) {
            Shutdown();
            return false;
        }
    }

    {
        // Three independently filtered planes (inverse transform, then Fresnel moments).
        static constexpr std::uint8_t pixels[] = {
#include "ray_ltc_ggx.inc"
        };
        constexpr std::uint32_t size = 32;
        static_assert(sizeof(pixels) == size * size * 3 * 4);
        TextureDesc desc;
        desc.width = size;
        desc.height = size * 3;
        desc.format = GraphicsFormat::Rgba8Unorm;
        ltcTable_ = Graphics::CreateTexture(desc, {pixels, sizeof(pixels)}, reason);
        if (!ltcTable_) {
            Shutdown();
            return false;
        }
    }

    const auto fsVsBytes = MDS_RAY_SPIRV(ray_fullscreen_vs);
    const auto meshVsBytes = MDS_RAY_SPIRV(ray_mesh_vs);
    const auto outlineVsBytes = MDS_RAY_SPIRV(ray_outline_vs);

    auto makeProgram = [&](const char* name, const char* vsEntry,
                           const std::vector<std::uint8_t>& vsSpv, bool isMeshVs,
                           const char* psEntry, const std::vector<std::uint8_t>& psSpv,
                           std::uint32_t constStages, std::initializer_list<std::uint32_t> texSlots,
                           std::initializer_list<std::uint32_t> sampSlots, std::uint32_t colorCount,
                           bool frameConstants = false,
                           std::uint32_t frameConstStages = kStagePS) -> ProgramHandle {
        ProgramDesc pd;
        pd.name = name;
        pd.vertex.stage = ShaderStage::Vertex;
        pd.vertex.entry = vsEntry;
        pd.vertex.spirv = vsSpv;
        pd.vertex.hlsl.assign(
            HlslBytes(rhi::hlsl::ray_vertex_hlsl, rhi::hlsl::ray_vertex_hlsl_size));
        pd.pixel.stage = ShaderStage::Pixel;
        pd.pixel.entry = psEntry;
        pd.pixel.spirv = psSpv;
        pd.pixel.hlsl.assign(PixelHlsl(psEntry));
        pd.inputs = isMeshVs ? MeshInputs() : FullscreenInputs();
        if (constStages)
            pd.bindings.push_back(ConstBinding(constStages));
        if (frameConstants)
            pd.bindings.push_back(FrameConstBinding(frameConstStages));
        for (auto t : texSlots)
            pd.bindings.push_back(TexBinding(t));
        for (auto s : sampSlots)
            pd.bindings.push_back(SampBinding(s));
        pd.colorOutputs.assign(colorCount, 4u);
        auto h = Graphics::CreateProgram(pd, reason);
        if (h)
            programs_.push_back(h);
        return h;
    };

    auto makeMat = [&](ProgramHandle prog, const RasterState& raster) -> MaterialHandle {
        if (!prog)
            return {};
        MaterialDesc md;
        md.kind = MaterialKind::Program;
        md.programHandle = prog;
        md.raster = raster;
        auto h = Graphics::CreateMaterial(md, reason);
        if (h)
            materials_.push_back(h);
        return h;
    };

    // === Stage 1 Programs & Materials ===
    {
        auto pSky = makeProgram("ray_forward_sky", "FullscreenVS", fsVsBytes, false, "ForwardSkyPS",
                                MDS_RAY_SPIRV(ray_forward_sky_ps), kStagePS, {0}, {2}, 1);
        matForwardSky_ = makeMat(pSky, FullscreenRaster());

        auto pFwdMesh =
            makeProgram("ray_forward_mesh", "MeshVS", meshVsBytes, true, "ForwardMeshPS",
                        MDS_RAY_SPIRV(ray_forward_mesh_ps), kStageVSPS, {0, 1}, {1, 2}, 1);
        RasterState rMesh;
        rMesh.depthTest = true;
        rMesh.depthWrite = true;
        rMesh.alphaBlend = false;
        rMesh.cull = CullMode::CounterClockwise;
        matForwardMesh_ = makeMat(pFwdMesh, rMesh);
        rMesh.cull = CullMode::None;
        matForwardMeshDouble_ = makeMat(pFwdMesh, rMesh);

        auto pGbOp = makeProgram("ray_gbuffer_opaque", "MeshVS", meshVsBytes, true,
                                 "GBufferOpaquePS", MDS_RAY_SPIRV(ray_gbuffer_opaque_ps),
                                 kStageVSPS, {0, 1, 2, 3, 4, 5, 6, 14}, {2}, 4);
        RasterState rGbOp;
        rGbOp.depthTest = true;
        rGbOp.depthWrite = true;
        rGbOp.alphaBlend = false;
        rGbOp.cull = CullMode::CounterClockwise;
        matGBufferOpaque_ = makeMat(pGbOp, rGbOp);
        rGbOp.cull = CullMode::None;
        matGBufferOpaqueDouble_ = makeMat(pGbOp, rGbOp);

        auto pGbAl = makeProgram("ray_gbuffer_alpha", "MeshVS", meshVsBytes, true, "GBufferAlphaPS",
                                 MDS_RAY_SPIRV(ray_gbuffer_alpha_ps), kStageVSPS,
                                 {0, 1, 2, 3, 4, 5, 6, 14}, {2}, 4);
        RasterState rGbAl;
        rGbAl.depthTest = true;
        rGbAl.depthWrite = false;
        rGbAl.alphaBlend = false;
        rGbAl.cull = CullMode::CounterClockwise;
        matGBufferAlpha_ = makeMat(pGbAl, rGbAl);
        rGbAl.cull = CullMode::None;
        matGBufferAlphaDouble_ = makeMat(pGbAl, rGbAl);

        auto pPssm = makeProgram("ray_pssm_cascade", "MeshVS", meshVsBytes, true, "PSSMCascadePS",
                                 MDS_RAY_SPIRV(ray_pssm_cascade_ps), kStageVSPS, {0}, {2}, 1);
        RasterState rPssm;
        rPssm.depthTest = true;
        rPssm.depthWrite = true;
        rPssm.alphaBlend = false;
        rPssm.cull = CullMode::None;
        matPSSM_ = makeMat(pPssm, rPssm);

        auto pVis = makeProgram("ray_ssao_vis", "MeshVS", meshVsBytes, true, "SSAOVisibilityPS",
                                MDS_RAY_SPIRV(ray_ssao_visibility_ps), kStageVSPS, {0}, {2}, 1);
        matSSAOVis_ = makeMat(pVis, rPssm);

        auto pIbl =
            makeProgram("ray_ibl_probe", "FullscreenVS", fsVsBytes, false, "IBLProbeSinglePS",
                        MDS_RAY_SPIRV(ray_ibl_probe_ps), kStagePS, {0, 1, 2, 3, 4}, {0, 2}, 1);
        matIBL_ = makeMat(pIbl, FullscreenRaster());

        auto pMlOp = makeProgram("ray_multi_light_opaque", "FullscreenVS", fsVsBytes, false,
                                 "MultiLightOpaquePS", MDS_RAY_SPIRV(ray_multi_light_opaque_ps),
                                 kStagePS, {0, 1, 2, 3, 4, 5, 6, 15}, {0, 1}, 2);
        auto pMlAl = makeProgram("ray_multi_light_alpha", "FullscreenVS", fsVsBytes, false,
                                 "MultiLightAlphaPS", MDS_RAY_SPIRV(ray_multi_light_alpha_ps),
                                 kStagePS, {0, 1, 2, 3, 4, 5, 6, 7, 15}, {0, 1}, 1);
        RasterState rAdd = FullscreenRaster();
        rAdd.alphaBlend = true;
        rAdd.sourceBlend = BlendFactor::One;
        rAdd.destinationBlend = BlendFactor::One;
        matMultiLightOpaque_ = makeMat(pMlOp, rAdd);
        matMultiLightAlpha_ = makeMat(pMlAl, rAdd);

        auto pFog =
            makeProgram("ray_volumetric_fog", "FullscreenVS", fsVsBytes, false, "VolumetricFogPS",
                        MDS_RAY_SPIRV(ray_volumetric_fog_ps), kStagePS, {0}, {0}, 1);
        matFog_ = makeMat(pFog, FullscreenRaster());

        auto pOutline = makeProgram("ray_outline", "OutlineVS", outlineVsBytes, true, "OutlinePS",
                                    MDS_RAY_SPIRV(ray_outline_ps), kStageVSPS, {}, {}, 1);
        RasterState rOut;
        rOut.depthTest = true;
        rOut.depthWrite = false;
        rOut.alphaBlend = false;
        rOut.cull = CullMode::Clockwise;
        matOutline_ = makeMat(pOutline, rOut);

        auto pMv = makeProgram("ray_motion_vector", "MotionVectorVS",
                               MDS_RAY_SPIRV(ray_motion_vector_vs), true, "MotionVectorPS",
                               MDS_RAY_SPIRV(ray_motion_vector_ps), kStageVSPS, {0}, {2}, 1);
        RasterState rMv;
        rMv.depthTest = true;
        rMv.depthWrite = false;
        rMv.depthCompare = CompareOp::LessEqual;
        rMv.alphaBlend = false;
        rMv.cull = CullMode::CounterClockwise;
        matMotionVector_ = makeMat(pMv, rMv);
        rMv.cull = CullMode::None;
        matMotionVectorDouble_ = makeMat(pMv, rMv);
    }

    // === Stage 2 Programs & Materials ===
    {
        auto pSunGen =
            makeProgram("ray_sun_shadow_gen", "FullscreenVS", fsVsBytes, false, "SunShadowGenPS",
                        MDS_RAY_SPIRV(ray_sun_shadow_gen_ps), kStagePS, {0, 1, 2, 3, 4, 5}, {0}, 1);
        matSunShadowGen_ = makeMat(pSunGen, FullscreenRaster());

        auto pShBlur = makeProgram("ray_shadow_blur", "FullscreenVS", fsVsBytes, false,
                                   "ShadowBilateralBlurPS", MDS_RAY_SPIRV(ray_shadow_blur_ps),
                                   kStagePS, {0, 1, 2}, {0}, 1);
        matShadowBlur_ = makeMat(pShBlur, FullscreenRaster());

        auto pHorizon = makeProgram("ray_gtao", "FullscreenVS", fsVsBytes, false, "GTAOHorizonPS",
                                    MDS_RAY_SPIRV(ray_gtao_ps), kStagePS, {0, 1}, {0}, 1);
        matGTAO_ = makeMat(pHorizon, FullscreenRaster());
        auto pCortao = makeProgram("ray_cortao", "FullscreenVS", fsVsBytes, false, "CORTAOPS",
                                   MDS_RAY_SPIRV(ray_cortao_ps), kStagePS, {0, 1, 2}, {0}, 1);
        matCortao_ = makeMat(pCortao, FullscreenRaster());
        auto pBilateralBlur =
            makeProgram("ray_gtao_blur", "FullscreenVS", fsVsBytes, false, "GTAOBilateralBlurPS",
                        MDS_RAY_SPIRV(ray_gtao_blur_ps), kStagePS, {0, 1, 2}, {0}, 1);
        matGTAOBlur_ = makeMat(pBilateralBlur, FullscreenRaster());
        auto pTemporal =
            makeProgram("ray_gtao_temporal", "FullscreenVS", fsVsBytes, false, "GTAOTemporalPS",
                        MDS_RAY_SPIRV(ray_gtao_temporal_ps), kStagePS, {0, 1, 2, 3}, {0}, 1);
        matGtaoTemporal_ = makeMat(pTemporal, FullscreenRaster());
        auto pHistoryStore =
            makeProgram("ray_gtao_history", "FullscreenVS", fsVsBytes, false, "GTAOHistoryStorePS",
                        MDS_RAY_SPIRV(ray_gtao_history_ps), kStagePS, {0, 1, 2}, {0}, 1);
        matGtaoHistory_ = makeMat(pHistoryStore, FullscreenRaster());

        auto pDefOp = makeProgram("ray_deferred_opaque", "FullscreenVS", fsVsBytes, false,
                                  "DeferredOpaquePS", MDS_RAY_SPIRV(ray_deferred_opaque_ps),
                                  kStagePS, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15}, {0, 1}, 2);
        matDeferredOpaque_ = makeMat(pDefOp, FullscreenRaster());

        auto pSsssSt =
            makeProgram("ray_ssss_stencil", "FullscreenVS", fsVsBytes, false, "SSSSStencilTestPS",
                        MDS_RAY_SPIRV(ray_ssss_stencil_ps), 0, {0}, {0}, 1);
        RasterState rSt = FullscreenRaster();
        rSt.stencilEnable = true;
        rSt.stencilCompare = CompareOp::Always;
        rSt.stencilPass = StencilOp::Replace;
        rSt.stencilRef = 1;
        rSt.stencilReadMask = 0xFF;
        rSt.stencilWriteMask = 0xFF;
        rSt.colorWriteMask = 0; // Stencil-only write
        matSSSSStencil_ = makeMat(pSsssSt, rSt);

        auto pSsssBlur =
            makeProgram("ray_ssss_blur", "FullscreenVS", fsVsBytes, false, "SSSSBlurPS",
                        MDS_RAY_SPIRV(ray_ssss_blur_ps), kStagePS, {0}, {0}, 1);
        matSSSSBlur_ = makeMat(pSsssBlur, FullscreenRaster());

        auto pSsssAlb =
            makeProgram("ray_ssss_albedo", "FullscreenVS", fsVsBytes, false, "SSSSAlbedoModulatePS",
                        MDS_RAY_SPIRV(ray_ssss_albedo_ps), 0, {0, 1}, {0}, 1);
        RasterState rMul = FullscreenRaster();
        rMul.alphaBlend = true;
        rMul.sourceBlend = BlendFactor::DestinationColor;
        rMul.destinationBlend = BlendFactor::Zero;
        matSSSSAlbedo_ = makeMat(pSsssAlb, rMul);

        auto pSsssSpec =
            makeProgram("ray_ssss_spec", "FullscreenVS", fsVsBytes, false, "SSSSSpecularAddPS",
                        MDS_RAY_SPIRV(ray_ssss_spec_add_ps), 0, {0}, {0}, 1);
        RasterState rAdd = FullscreenRaster();
        rAdd.alphaBlend = true;
        rAdd.sourceBlend = BlendFactor::One;
        rAdd.destinationBlend = BlendFactor::One;
        matSSSSSpecAdd_ = makeMat(pSsssSpec, rAdd);

        auto pDefTr =
            makeProgram("ray_deferred_transparent", "FullscreenVS", fsVsBytes, false,
                        "DeferredTransparentPS", MDS_RAY_SPIRV(ray_deferred_transparent_ps),
                        kStagePS, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, {0, 1}, 1);
        matDeferredTransparent_ = makeMat(pDefTr, FullscreenRaster());

        // Hybrid transparency: forward-shaded transparent draws (premultiplied
        // color + coverage) and their resolve over the opaque scene.
        auto pTransparentFwd = makeProgram(
            "ray_transparent_forward", "MeshVS", meshVsBytes, true, "TransparentForwardPS",
            MDS_RAY_SPIRV(ray_transparent_forward_ps), kStageVSPS,
            {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {0, 1, 2}, 1, true, kStagePS);
        RasterState rTransparent;
        rTransparent.depthTest = true;
        rTransparent.depthWrite = false;
        rTransparent.alphaBlend = true;
        rTransparent.sourceBlend = BlendFactor::One;
        rTransparent.destinationBlend = BlendFactor::InvSourceAlpha;
        rTransparent.cull = CullMode::CounterClockwise;
        matTransparentForward_ = makeMat(pTransparentFwd, rTransparent);
        rTransparent.cull = CullMode::None;
        matTransparentForwardDouble_ = makeMat(pTransparentFwd, rTransparent);

        auto pTransparentComp = makeProgram(
            "ray_transparent_composite", "FullscreenVS", fsVsBytes, false, "TransparentCompositePS",
            MDS_RAY_SPIRV(ray_transparent_composite_ps), kStagePS, {0, 1, 2, 3, 4, 5}, {0}, 1);
        matTransparentComposite_ = makeMat(pTransparentComp, FullscreenRaster());

        auto pOutComp =
            makeProgram("ray_outline_comp", "FullscreenVS", fsVsBytes, false, "OutlineCompositePS",
                        MDS_RAY_SPIRV(ray_outline_composite_ps), kStagePS, {0, 1}, {0}, 1);
        matOutlineComposite_ = makeMat(pOutComp, FullscreenRaster());

        auto pSsrTr =
            makeProgram("ray_ssr_trace", "FullscreenVS", fsVsBytes, false, "SSRConeTracePS",
                        MDS_RAY_SPIRV(ray_ssr_trace_ps), kStagePS, {0, 1, 2, 3, 4}, {0, 1}, 1);
        matSSRTrace_ = makeMat(pSsrTr, FullscreenRaster());

        auto pGauss =
            makeProgram("ray_gaussian_blur", "FullscreenVS", fsVsBytes, false, "GaussianBlurPS",
                        MDS_RAY_SPIRV(ray_gaussian_blur_ps), kStagePS, {0}, {1}, 1);
        matGaussianBlur_ = makeMat(pGauss, FullscreenRaster());

        auto pSsrComb = makeProgram("ray_ssr_combine", "FullscreenVS", fsVsBytes, false,
                                    "SSRCombinePS", MDS_RAY_SPIRV(ray_ssr_combine_ps), kStagePS,
                                    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15}, {0, 1}, 1);
        matSSRCombine_ = makeMat(pSsrComb, FullscreenRaster());
    }

    // === Stage 3 Programs & Materials ===
    {
        auto pCoc = makeProgram("ray_bokeh_coc", "FullscreenVS", fsVsBytes, false, "BokehCoCPS",
                                MDS_RAY_SPIRV(ray_bokeh_coc_ps), kStagePS, {0, 1}, {0}, 1);
        matBokehCoC_ = makeMat(pCoc, FullscreenRaster());

        auto pHex1 =
            makeProgram("ray_bokeh_hex1", "FullscreenVS", fsVsBytes, false, "BokehHexBlur1PS",
                        MDS_RAY_SPIRV(ray_bokeh_hex_blur1_ps), kStagePS, {0}, {1}, 2);
        matBokehHexBlur1_ = makeMat(pHex1, FullscreenRaster());

        auto pHexG =
            makeProgram("ray_bokeh_gather", "FullscreenVS", fsVsBytes, false, "BokehHexGatherPS",
                        MDS_RAY_SPIRV(ray_bokeh_hex_gather_ps), kStagePS, {0, 1, 2}, {0, 1}, 1);
        matBokehHexGather_ = makeMat(pHexG, FullscreenRaster());

        auto pEyeLog = makeProgram("ray_eye_log", "FullscreenVS", fsVsBytes, false, "EyeLogLumPS",
                                   MDS_RAY_SPIRV(ray_eye_log_lum_ps), 0, {0}, {1}, 1);
        matEyeLogLum_ = makeMat(pEyeLog, FullscreenRaster());

        auto pEyeAd = makeProgram("ray_eye_adapt", "FullscreenVS", fsVsBytes, false, "EyeAdaptPS",
                                  MDS_RAY_SPIRV(ray_eye_adapt_ps), kStagePS, {0, 1}, {0, 1}, 1);
        matEyeAdapt_ = makeMat(pEyeAd, FullscreenRaster());

        auto pGlare =
            makeProgram("ray_glare_detect", "FullscreenVS", fsVsBytes, false, "GlareDetectionPS",
                        MDS_RAY_SPIRV(ray_glare_detect_ps), kStagePS, {0}, {1}, 1);
        matGlareDetect_ = makeMat(pGlare, FullscreenRaster());

        auto pStar =
            makeProgram("ray_star_streak", "FullscreenVS", fsVsBytes, false, "StarStreakPS",
                        MDS_RAY_SPIRV(ray_star_streak_ps), kStagePS, {0}, {1}, 1);
        matStarStreak_ = makeMat(pStar, FullscreenRaster());

        auto pGhost =
            makeProgram("ray_ghost_comp", "FullscreenVS", fsVsBytes, false, "GhostGlareCompPS",
                        MDS_RAY_SPIRV(ray_ghost_glare_comp_ps), kStagePS, {0, 1, 2, 3}, {1}, 1);
        matGhostGlareComp_ = makeMat(pGhost, FullscreenRaster());

        auto pTone =
            makeProgram("ray_hdr_tonemap", "FullscreenVS", fsVsBytes, false, "HDRTonemappingPS",
                        MDS_RAY_SPIRV(ray_hdr_tonemap_ps), kStagePS, {0, 1, 2}, {0, 1}, 1);
        matHDRTonemap_ = makeMat(pTone, FullscreenRaster());

        auto pAA = makeProgram("ray_aa", "FullscreenVS", fsVsBytes, false, "AntiAliasingPS",
                               MDS_RAY_SPIRV(ray_aa_ps), kStagePS, {0, 1}, {1}, 1);
        matAA_ = makeMat(pAA, FullscreenRaster());

        auto pSmaaEdge =
            makeProgram("ray_smaa_edge", "FullscreenVS", fsVsBytes, false, "SMAAEdgeDetectionPS",
                        MDS_RAY_SPIRV(ray_smaa_edge_ps), kStagePS, {0}, {0}, 1);
        matSmaaEdge_ = makeMat(pSmaaEdge, FullscreenRaster());

        auto pSmaaWeight =
            makeProgram("ray_smaa_weight", "FullscreenVS", fsVsBytes, false, "SMAABlendingWeightPS",
                        MDS_RAY_SPIRV(ray_smaa_weight_ps), kStagePS, {0, 1, 2}, {0, 1}, 1);
        matSmaaWeight_ = makeMat(pSmaaWeight, FullscreenRaster());

        auto pSmaaBlend = makeProgram("ray_smaa_blend", "FullscreenVS", fsVsBytes, false,
                                      "SMAANeighborhoodBlendPS", MDS_RAY_SPIRV(ray_smaa_blend_ps),
                                      kStagePS, {0, 1}, {0, 1}, 1);
        matSmaaBlend_ = makeMat(pSmaaBlend, FullscreenRaster());

        auto pCopy = makeProgram("ray_copy", "FullscreenVS", fsVsBytes, false, "CopyPS",
                                 MDS_RAY_SPIRV(ray_copy_ps), 0, {0}, {0}, 1);
        matCopy_ = makeMat(pCopy, FullscreenRaster());
    }

    if (!matForwardSky_ || !matGBufferOpaque_ || !matGBufferAlpha_ || !matPSSM_ || !matSSAOVis_ ||
        !matIBL_ || !matMultiLightOpaque_ || !matMultiLightAlpha_ || !matFog_ || !matOutline_ ||
        !matMotionVector_ || !matMotionVectorDouble_ || !matSunShadowGen_ || !matShadowBlur_ ||
        !matGTAO_ || !matCortao_ || !matGTAOBlur_ || !matGtaoTemporal_ || !matGtaoHistory_ ||
        !matDeferredOpaque_ || !matSSSSStencil_ || !matSSSSBlur_ || !matSSSSAlbedo_ ||
        !matSSSSSpecAdd_ || !matDeferredTransparent_ || !matTransparentForward_ ||
        !matTransparentComposite_ || !matOutlineComposite_ || !matSSRTrace_ || !matGaussianBlur_ ||
        !matSSRCombine_ || !matBokehCoC_ || !matBokehHexBlur1_ || !matBokehHexGather_ ||
        !matEyeLogLum_ || !matEyeAdapt_ || !matGlareDetect_ || !matStarStreak_ ||
        !matGhostGlareComp_ || !matHDRTonemap_ || !matAA_ || !matSmaaEdge_ || !matSmaaWeight_ ||
        !matSmaaBlend_ || !matCopy_) {
        Shutdown();
        return false;
    }

    ready_ = true;
    return true;
}

} // namespace mikudancestudio::ray
