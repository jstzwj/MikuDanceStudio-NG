#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_shader.hpp"
#include <chrono>
#include <stdexcept>
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
// D3D compile targets: a precompiled fxc blob when the build produced one,
// otherwise the same self-contained source compiled at runtime.
#ifdef MDS_REFERENCE_DXBC
// fxc emits the blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "reference_dxbc.hpp"
#else
#include "reference_hlsl.hpp"
#endif
#if defined(MDS_REFERENCE_DXR)
#include "reference_compute_dxil.hpp"
#include "reference_query_dxil.hpp"
#endif
// Hi-Z narrow-phase shader source for the D3D backends.
#include "ray_hiz.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>

#include "area_light_geometry.inl"
#include "reference_bvh.inl"
#include "caustic_catalogue.inl"

namespace mikudancestudio::rt {
namespace {
using Row = std::array<float, 4>;
using Words = std::array<uint32_t, 4>;
// Reference RGB working space; see src/render/shaders/acescg.hlsli.
using SpectralVector = Float3;
#include "../shaders/acescg.hlsli"

inline Float3 WorkingFromSrgb(const Float3& c) {
    return SrgbLinearToAcescg(c);
}

// Both GPU film layouts store ACEScg sums. The public linear film is linear sRGB.
Float3 ReadLinearPixel(const uint32_t* film, unsigned samples) {
    Float3 rgb;
    std::memcpy(rgb.data(), film, 3 * sizeof(float));
    for (auto& channel : rgb)
        channel /= float(samples);
    return AcescgToSrgbLinear(rgb);
}

// Bound work between submissions and cancellation points in dense spectral builds.
constexpr unsigned TileWidth = 256;
#ifdef MDS_RT_DENSE_QUADRATURE
constexpr unsigned TileHeight = 8, SampleBatch = 1, PreviewPixelBudget = 131072 / 48;
#else
constexpr unsigned TileHeight = 64, SampleBatch = 4, PreviewPixelBudget = 131072;
#endif
constexpr size_t BytesPerFilmPixel = sizeof(uint32_t) + sizeof(Row);
constexpr size_t FilmBytes = TileWidth * TileHeight * BytesPerFilmPixel;
Row Bits(Words words) {
    Row row;
    std::memcpy(row.data(), words.data(), sizeof row);
    return row;
}
Row Vector(Float3 v, float w = 0) {
    return {v[0], v[1], v[2], w};
}
Float3 Difference(Float3 a, Float3 b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Float3 Cross(Float3 a, Float3 b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float Dot(Float3 a, Float3 b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Float3 Unit(Float3 a) {
    const float n = std::sqrt(Dot(a, a));
    return n > 1e-10f ? Float3{a[0] / n, a[1] / n, a[2] / n} : Float3{0, 0, 1};
}
uint32_t Offset(size_t n) {
    if (n > UINT32_MAX / sizeof(Row))
        throw std::length_error("GPU reference scene exceeds buffer size");
    return uint32_t(n);
}
constexpr size_t SceneHeaderRows = 23;
struct PackedScene {
    std::vector<Row> rows = std::vector<Row>(SceneHeaderRows);
    std::vector<Float3> vertices;
    bool particles = false;
    unsigned triangleCount = 0;
    size_t sceneEnd = 0;
};
struct Bounds {
    Float3 low, high;
    Bounds() {
        low.fill(std::numeric_limits<float>::max());
        high.fill(-low[0]);
    }
    void Add(Float3 p) {
        for (int c = 0; c < 3; ++c) {
            low[c] = std::min(low[c], p[c]);
            high[c] = std::max(high[c], p[c]);
        }
    }
    void Add(const Bounds& bounds) {
        Add(bounds.low);
        Add(bounds.high);
    }
    double HalfArea() const {
        const double x = double(high[0]) - low[0], y = double(high[1]) - low[1],
                     z = double(high[2]) - low[2];
        return x * y + x * z + y * z;
    }
};
using PrimitiveIt = std::vector<uint32_t>::iterator;

// Preserve the original median tree's depth-first primitive order. A nearest-hit
// tie between overlapping PMM faces must still select the same material.
void OrderPrimitives(const std::vector<Bounds>& bounds, PrimitiveIt first, PrimitiveIt end) {
    if (end - first <= 1)
        return;
    Bounds box;
    for (auto it = first; it != end; ++it)
        box.Add(bounds[*it]);
    const auto extent = Difference(box.high, box.low);
    const auto axis = std::max_element(extent.begin(), extent.end()) - extent.begin();
    auto mid = first + (end - first) / 2;
    std::nth_element(first, mid, end, [&](uint32_t a, uint32_t b) {
        return bounds[a].low[axis] + bounds[a].high[axis] <
               bounds[b].low[axis] + bounds[b].high[axis];
    });
    OrderPrimitives(bounds, first, mid);
    OrderPrimitives(bounds, mid, end);
}

// A binned surface-area heuristic separates small optical parts from broad
// stage triangles. A leaf retains its historical rank to resolve exact ties.
PrimitiveIt SplitPrimitives(const std::vector<Bounds>& bounds, PrimitiveIt first, PrimitiveIt end,
                            unsigned depth) {
    constexpr unsigned bins = 12;
    const auto count = end - first;
    if (count <= 4 || depth >= 48)
        return first + count / 2;
    const auto center = [&](uint32_t id, int axis) {
        return .5 * (double(bounds[id].low[axis]) + bounds[id].high[axis]);
    };
    double best = std::numeric_limits<double>::infinity();
    int bestAxis = 0;
    double split = 0;
    for (int axis = 0; axis < 3; ++axis) {
        double low = center(*first, axis), high = low;
        for (auto it = first + 1; it != end; ++it) {
            const double v = center(*it, axis);
            low = std::min(low, v);
            high = std::max(high, v);
        }
        if (high <= low)
            continue;
        const double scale = bins / (high - low);
        std::array<Bounds, bins> boxes;
        std::array<unsigned, bins> sizes{};
        for (auto it = first; it != end; ++it) {
            const unsigned i = std::min(bins - 1, unsigned((center(*it, axis) - low) * scale));
            boxes[i].Add(bounds[*it]);
            ++sizes[i];
        }
        Bounds right;
        unsigned n = 0;
        std::array<double, bins> rightCost{};
        for (unsigned i = bins - 1; i > 0; --i) {
            if (sizes[i])
                right.Add(boxes[i]);
            n += sizes[i];
            rightCost[i] = n * right.HalfArea();
        }
        Bounds left;
        n = 0;
        for (unsigned i = 0; i + 1 < bins; ++i) {
            if (!sizes[i])
                continue;
            left.Add(boxes[i]);
            n += sizes[i];
            const double cost = n * left.HalfArea() + rightCost[i + 1];
            if (cost < best) {
                best = cost;
                bestAxis = axis;
                split = low + (i + 1) / scale;
            }
        }
    }
    if (std::isfinite(best)) {
        auto mid =
            std::partition(first, end, [&](uint32_t id) { return center(id, bestAxis) < split; });
        if (mid != first && mid != end)
            return mid;
    }
    return first + count / 2;
}
// Preorder BVH. A miss jumps to the first node after the subtree, so threads
// need neither a fixed-depth traversal stack nor a per-ray scratch buffer.
void BuildNode(std::vector<Row>& rows, uint32_t base, const std::vector<Bounds>& bounds,
               const std::vector<uint32_t>& rank, PrimitiveIt first, PrimitiveIt end,
               unsigned depth = 0) {
    Bounds box;
    for (auto it = first; it != end; ++it)
        box.Add(bounds[*it]);
    const size_t node = rows.size();
    rows.push_back(Vector(box.low));
    rows.push_back(Vector(box.high));
    uint32_t id = UINT32_MAX;
    if (end - first == 1)
        id = *first;
    else {
        const auto mid = SplitPrimitives(bounds, first, end, depth);
        BuildNode(rows, base, bounds, rank, first, mid, depth + 1);
        BuildNode(rows, base, bounds, rank, mid, end, depth + 1);
    }
    uint32_t escape = id == UINT32_MAX ? Offset((rows.size() - base) / 2) : rank[id];
    std::memcpy(&rows[node][3], &id, 4);
    std::memcpy(&rows[node + 1][3], &escape, 4);
}

void WriteCameraRows(const RtScene& s, const RtRenderOptions& o, std::vector<Row>& rows) {
    const auto forward = Unit(Difference(s.camera.target, s.camera.eye));
    auto up = s.camera.up;
    if (std::abs(Dot(up, forward)) > 0.999f)
        up = {0, 0, 1};
    const auto right = Unit(Cross(up, forward));
    rows[0] = Vector(s.camera.eye, std::tan(s.camera.fovYRadians / 2));
    rows[1] = Vector(forward, s.camera.orthographicHalfHeight);
    rows[2] = Vector(right, float(o.width) / float(o.height));
    rows[3] = Vector(Unit(Cross(forward, right)), o.exposure);
}

PackedScene Pack(const RtScene& s, const RtRenderOptions& o, bool query, bool motion = false) {
    if (!s.areaLights.empty()) {
        RtScene expanded = s;
        TessellateAreaLights(expanded);
        return Pack(expanded, o, query, motion);
    }
    PackedScene data;
    auto& rows = data.rows;
    WriteCameraRows(s, o, rows);
    rows[4] = Vector(WorkingFromSrgb(s.sky.zenith), s.sky.intensity);
    rows[5] = Vector(WorkingFromSrgb(s.sky.horizon), s.useSky);
    rows[6] = Vector(WorkingFromSrgb(s.sky.ground), o.tonemap);
    rows[7] = Vector(WorkingFromSrgb(s.backgroundColor), o.transparentBackground);
    rows[8] = Vector(s.sky.sunDirection, s.sky.sunIntensity);
    const float halfSine = std::sin(std::clamp(s.sky.sunAngularRadius, 0.f, 3.14159265f) * 0.5f);
    rows[9] = Vector(WorkingFromSrgb(s.sky.sunColor), 2.f * halfSine * halfSine);
    const uint32_t triangles = Offset(rows.size());
    std::vector<Bounds> bounds;
    for (const auto& t : s.triangles) {
        Bounds box;
        for (unsigned i = 0; i < 3; ++i) {
            rows.push_back(Vector(t.position[i], t.uv[i][0]));
            rows.push_back(Vector(t.normal[i], t.uv[i][1]));
            if (query)
                data.vertices.push_back(t.position[i]);
            else
                box.Add(t.position[i]);
        }
        if (!query)
            bounds.push_back(box);
        if (t.material >= s.materials.size())
            throw std::invalid_argument("invalid GPU reference material index");
        const auto winding = detail::Normalize(Cross(Difference(t.position[1], t.position[0]),
                                                     Difference(t.position[2], t.position[0])));
        const auto boundary = BoundaryNormal(t, winding);
        rows.push_back({Bits({t.material, 0, 0, 0})[0], boundary[0], boundary[1], boundary[2]});
    }
    std::vector<Words> textures(s.textures.size());
    std::vector<bool> opaqueTextures(s.textures.size(), true);
    for (size_t i = 0; i < s.textures.size(); ++i) {
        const auto& tex = s.textures[i];
        const auto pixels = uint64_t(tex.width) * tex.height;
        if (!pixels || pixels > tex.rgba.size() / 4)
            continue;
        for (size_t pixel = 0; pixel < pixels; ++pixel) {
            if (tex.rgba[4 * pixel + 3] != 255) {
                opaqueTextures[i] = false;
                break;
            }
        }
        const size_t offset = rows.size();
        textures[i] = {Offset(offset), tex.width, tex.height, 0};
        rows.resize(Offset(offset + (pixels + 3) / 4));
        std::memcpy(rows.data() + offset, tex.rgba.data(), size_t(pixels) * 4);
    }
    const uint32_t materials = Offset(rows.size());
    bool opaqueCoverage = true;
    for (const auto& m : s.materials) {
        opaqueCoverage = opaqueCoverage && m.opacity >= 1.f &&
                         (m.texture < 0 || size_t(m.texture) >= opaqueTextures.size() ||
                          opaqueTextures[m.texture]);
        rows.push_back(Vector(WorkingFromSrgb(m.albedo), m.smoothness));
        rows.push_back(Vector(WorkingFromSrgb(m.emission), m.emissionScale));
        rows.push_back({m.metallic, m.ior, m.transmission, m.roughness});
        rows.push_back(Vector(WorkingFromSrgb(m.extinction), m.abbeNumber));
        Words texture{};
        if (m.texture >= 0 && size_t(m.texture) < textures.size())
            texture = textures[m.texture];
        texture[3] = m.checker;
        rows.push_back(Bits(texture));
        rows.push_back({float(m.oneSidedEmission), 0, 0, m.opacity});
        rows.push_back(Vector(WorkingFromSrgb(m.checkerColor), m.checkerScale));
    }
    const uint32_t nodes = Offset(rows.size());
    if (!bounds.empty()) {
        std::vector<uint32_t> ids(bounds.size());
        std::iota(ids.begin(), ids.end(), 0u);
        OrderPrimitives(bounds, ids.begin(), ids.end());
        std::vector<uint32_t> rank(ids.size());
        for (uint32_t i = 0; i < ids.size(); ++i)
            rank[ids[i]] = i;
        BuildNode(rows, nodes, bounds, rank, ids.begin(), ids.end());
    }
    Words env{Offset((rows.size() - nodes) / 2), Offset(rows.size()), 0, 0};
    const int e = s.sky.environmentTexture;
    if (e >= 0 && size_t(e) < s.environments.size()) {
        const auto& map = s.environments[e];
        const auto count = uint64_t(map.width) * map.height;
        if (count && count <= map.rgb.size() / 3) {
            env[2] = map.width;
            env[3] = map.height;
            for (size_t i = 0; i < count; ++i) {
                const Float3 color =
                    WorkingFromSrgb({map.rgb[3 * i], map.rgb[3 * i + 1], map.rgb[3 * i + 2]});
                rows.push_back({color[0], color[1], color[2], 0});
            }
        }
    }
    const uint32_t emitters = Offset(rows.size());
    float totalArea = 0;
    for (uint32_t id = 0; id < s.triangles.size(); ++id) {
        const auto& tri = s.triangles[id];
        const auto& m = s.materials[tri.material];
        if (*std::max_element(m.emission.begin(), m.emission.end()) * m.emissionScale <= 0.f)
            continue;
        const auto n = Cross(Difference(tri.position[1], tri.position[0]),
                             Difference(tri.position[2], tri.position[0]));
        const float area = 0.5f * std::sqrt(Dot(n, n));
        if (area <= 0.f)
            continue;
        totalArea += area;
        auto entry = Bits({id, 0, 0, 0});
        entry[1] = totalArea;
        rows.push_back(entry);
    }
    rows[14] = Bits({emitters, Offset(rows.size() - emitters), 0, 0});
    rows[14][2] = totalArea;
    rows[14][3] = opaqueCoverage ? 1.f : 0.f;
    const auto catalogue = motion ? CausticCatalogue{} : BuildCatalogue(s);
    rows[20] = Vector(catalogue.glassLow);
    rows[21] = Vector(catalogue.glassHigh);
    const bool particleBuffer = !motion && uint64_t(o.width) * o.height <= UINT32_MAX / 48u;
    const bool solar = particleBuffer && catalogue.opticalRadius > 0.f && AllowLightParticles(o);
    const bool spots = particleBuffer && UseSpotParticles(s, o);
    rows[22] = Bits({Offset(rows.size()), Offset(s.spotLights.size()), uint32_t(spots), 0});
    for (const auto& spot : s.spotLights) {
        rows.push_back(Vector(spot.position, spot.range));
        rows.push_back(Vector(detail::Normalize(spot.direction), spot.innerConeCos));
        rows.push_back(Vector(WorkingFromSrgb(spot.intensity), spot.outerConeCos));
        rows.push_back({float(spot.castShadow), 0, 0, 0});
    }
    rows[15] = Bits({Offset(rows.size()), catalogue.connectionSamples,
                     Offset(rows.size() + catalogue.cells.size()), Offset(catalogue.cells.size())});
    rows[16] = Vector(catalogue.minimum, float(catalogue.grid));
    rows[17] = Vector(catalogue.scale);
    data.particles = solar || spots;
    rows[18] = Vector(catalogue.opticalCenter, solar ? catalogue.opticalRadius : 0.f);
    rows[19][0] = catalogue.launchDistance;
    for (const auto& cell : catalogue.cells)
        rows.push_back(Bits({cell.begin, cell.count, cell.total, 0}));
    for (const auto& entry : catalogue.entries) {
        static_assert(std::tuple_size_v<CausticCatalogue::Key> == 12);
        for (unsigned i = 0; i < entry.chain.size(); i += 4)
            rows.push_back(
                Bits({entry.chain[i], entry.chain[i + 1], entry.chain[i + 2], entry.chain[i + 3]}));
        rows.push_back(Bits({entry.hits, entry.cumulative, entry.familyBegin, entry.familyEnd}));
        rows.push_back(Vector(entry.incoming, float(entry.curved)));
        rows.push_back(Vector(entry.anchor));
        rows.push_back(Vector(entry.gradientX));
        rows.push_back(Vector(entry.gradientY));
        rows.push_back(entry.axes);
    }
    rows[19][1] = Bits({Offset(rows.size()), 0, 0, 0})[0];
    for (const auto& r : catalogue.guides)
        rows.push_back(Bits({r.begin, r.count, 0, 0}));
    rows[19][2] = Bits({Offset(rows.size()), 0, 0, 0})[0];
    for (const auto& l : catalogue.lobes) {
        rows.push_back(Vector(l.center, l.radius));
        rows.push_back(Vector(l.direction, l.width));
        rows.push_back({l.probability, 0, 0, 0});
    }
    rows[19][3] = Bits({Offset(rows.size()), 0, 0, 0})[0];
    for (size_t i = 0; i < catalogue.patches.size(); i += 4) {
        std::array<uint32_t, 4> ids{};
        std::copy_n(catalogue.patches.begin() + i,
                    std::min<size_t>(4, catalogue.patches.size() - i), ids.begin());
        rows.push_back(Bits(ids));
    }
    if (!catalogue.indirect.empty()) {
        rows[17][3] = Bits({Offset(rows.size()), 0, 0, 0})[0];
        for (auto direction : catalogue.indirect)
            rows.push_back(Vector(direction));
    }
    rows[10] = Bits({triangles, Offset(s.triangles.size()), materials, nodes});
    rows[11] = Bits(env);
    rows[12] = Bits({o.width, o.height, o.samples, o.seed});
    rows[13] = Bits({o.maxOpaqueBounces, o.maxTransparentBounces,
                     o.legacyGlassShadows      ? 1u
                     : o.refractedGlassShadows ? 2u
                                               : 0u,
                     uint32_t(o.suppressPreviewFireflies)});
    data.triangleCount = Offset(s.triangles.size());
    data.sceneEnd = Offset(rows.size());
    return data;
}

struct alignas(16) DispatchParams {
    uint32_t x, y, width, start, samples, height, filmPixels = 0, saveLinear = 0;
};
struct Worker {
    bool hiz = false;
    bool interactive = false;
    unsigned stripBudget = std::min(16384u, PreviewPixelBudget);
    bool query = false;
    size_t filmCapacity = 0;
    size_t readbackCapacity = 0;
    std::string name;
    virtual ~Worker() = default;
    virtual void Prepare(const PackedScene&, size_t filmBytes = FilmBytes) = 0;
    virtual void PrepareMotionCamera(const PackedScene& p, size_t filmBytes) {
        Prepare(p, filmBytes);
    }
    virtual void Dispatch(const DispatchParams&) = 0;
    virtual void Read(void* output, size_t count) = 0;
    virtual std::shared_ptr<const rhi::SharedRgbaBuffer> Share(unsigned, unsigned) { return {}; }
};

// One RHI worker serves every backend: Vulkan SPIR-V, D3D11/D3D12 DXBC and
// D3D12 DXIL ray query. No native graphics API is included here.
class RhiWorker final : public Worker {
    rhi::OffscreenBackendDevice backend;
    rhi::ComputeProgramDesc program;
    rhi::ComputeBinding buffers[3]{};
    rhi::ComputeAccelerationStructureBinding acceleration{};
    rhi::Handle blas{};

    static const char* ApiName(rhi::Backend backend) {
        switch (backend) {
        case rhi::Backend::Vulkan:
            return "Vulkan";
        case rhi::Backend::D3D12:
            return "D3D12";
        case rhi::Backend::D3D11:
            return "D3D11";
        case rhi::Backend::D3D9:
            return "D3D9";
        case rhi::Backend::Metal:
            return "Metal";
        default:
            return "null";
        }
    }
    void BuildProgram() {
        using K = rhi::ShaderBindingKind;
        const auto type = backend.device->BackendType();
        const bool vulkan = type == rhi::Backend::Vulkan;
        program.name = hiz ? "Ray Hi-Z" : name;
        program.module.entry = hiz ? "HiZCS" : "ReferenceCS";
        if (hiz) {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
            if (vulkan) {
                const auto* data = reinterpret_cast<const uint8_t*>(rhi::spirv::ray_hiz_cs);
                program.module.spirv.assign(data, data + sizeof(rhi::spirv::ray_hiz_cs));
            }
#endif
#if defined(_WIN32)
            if (!vulkan)
                program.module.hlsl.assign(
                    reinterpret_cast<const char*>(rhi::hlsl::ray_hiz_cs),
                    sizeof(rhi::hlsl::ray_hiz_cs) - 1);
#endif
            if (program.module.spirv.empty() && program.module.hlsl.empty())
                throw std::runtime_error("Ray Hi-Z shader not built");
        } else if (vulkan) {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
            const auto* shader =
                query ? rhi::spirv::reference_query_cs : rhi::spirv::reference_compute_cs;
            const size_t bytes = query ? sizeof(rhi::spirv::reference_query_cs)
                                       : sizeof(rhi::spirv::reference_compute_cs);
            const auto* first = reinterpret_cast<const uint8_t*>(shader);
            program.module.spirv.assign(first, first + bytes);
#else
            throw std::runtime_error("GPU reference renderer: Vulkan SPIR-V not built");
#endif
        } else if (type == rhi::Backend::D3D12 && query) {
#if defined(MDS_REFERENCE_DXR)
            program.module.dxil =
                rhi::SnapshotBytes::CopySealed(reference_query_dxil, sizeof(reference_query_dxil));
#else
            throw std::runtime_error("GPU reference renderer: D3D12 query DXIL not built");
#endif
        } else {
#if defined(_WIN32) && defined(MDS_REFERENCE_DXBC)
            program.module.dxbc =
                rhi::SnapshotBytes::CopySealed(reference_dxbc, sizeof(reference_dxbc));
#elif defined(_WIN32)
            program.module.hlsl.assign(
                    reinterpret_cast<const char*>(rhi::hlsl::reference_cs),
                    sizeof(rhi::hlsl::reference_cs) - 1);
#else
            throw std::runtime_error("GPU reference renderer: D3D shader not built");
#endif
        }
        // Slot == register index: scene rows t0, film u1, params b2, TLAS t3.
        program.bindings = {{K::StorageBuffer, 0, 4},
                            {K::StorageBuffer, 1, 4},
                            {K::Constants, 2, 4, sizeof(DispatchParams)}};
        if (query)
            program.bindings.push_back({K::AccelerationStructure, 3, 4});
        if (!backend.device->PrepareComputeProgram(program))
            throw std::runtime_error(std::string(ApiName(type)) +
                                     " reference pipeline creation failed: " +
                                     backend.device->ShaderDiagnostic());
    }

public:
    RhiWorker(rhi::BackendOptions options, bool allowQuery) {
        options.surface.reset();
        // D3D9 has no compute contract; the editor's D3D11 device is the compat
        // path the native worker used to own.
        if (options.backend == rhi::Backend::D3D9)
            options.backend = rhi::Backend::D3D11;
        backend = rhi::CreateOffscreenBackendDevice(1, 1, options);
        if (!backend)
            throw std::runtime_error(std::string(ApiName(options.backend)) +
                                     " compute device: " + backend.reason);
        const auto caps = backend.device->Features();
        if (!caps.compute)
            throw std::runtime_error(std::string(ApiName(options.backend)) +
                                     " device lacks compute");
        if (options.backend == rhi::Backend::Vulkan && caps.softwareDevice &&
            options.driver != rhi::BackendDriver::Software)
            throw std::runtime_error("Vulkan hardware compute adapter unavailable");
        query = allowQuery && caps.rayQuery && !std::getenv("MDS_RT_DISABLE_RAY_QUERY");
        const char* api = ApiName(options.backend);
        if (caps.softwareDevice) {
            name = std::string("RayTracing (software ") + api + (query ? " Ray Query)" : " compute)");
        } else {
            name = std::string("RayTracing (GPU, ") + api + (query ? " Ray Query)" : " compute)");
        }
    }
    void Prepare(const PackedScene& p, size_t filmBytes) override {
        auto& device = *backend.device;
        if (buffers[0].buffer)
            device.Destroy(buffers[0].buffer);
        buffers[0] = {};
        if (acceleration.accelerationStructure)
            device.Destroy(acceleration.accelerationStructure);
        if (blas)
            device.Destroy(blas);
        blas = {};
        acceleration = {};
        if (query) {
            if (p.vertices.empty())
                throw std::runtime_error("GPU reference query scene has no geometry");
            rhi::AccelerationStructureGeometry mesh{};
            mesh.positions = p.vertices.front().data();
            mesh.vertexCount = uint32_t(p.vertices.size());
            blas = device.CreateBottomLevelAS(&mesh, 1);
            if (!blas)
                throw std::runtime_error("GPU reference BLAS build failed: " +
                                         std::string(device.ShaderDiagnostic()));
            rhi::AccelerationStructureInstance instance{};
            instance.blas = blas;
            acceleration = {3, device.CreateTopLevelAS(&instance, 1)};
            if (!acceleration.accelerationStructure)
                throw std::runtime_error("GPU reference TLAS build failed: " +
                                         std::string(device.ShaderDiagnostic()));
        }
        if (program.name.empty())
            BuildProgram();
        using U = rhi::BufferUsage;
        rhi::BufferDesc rows;
        rows.usage = U::Storage;
        rows.size = p.rows.size() * sizeof(Row);
        rows.stride = sizeof(Row);
        buffers[0] = {0, device.CreateBuffer(rows, p.rows.data())};
        if (filmBytes > filmCapacity) {
            if (buffers[1].buffer)
                device.Destroy(buffers[1].buffer);
            rhi::BufferDesc film;
            film.usage = U::Storage;
            film.size = filmBytes;
            film.stride = sizeof(uint32_t);
            buffers[1] = {1, device.CreateBuffer(film)};
            filmCapacity = filmBytes;
        }
        if (!buffers[2].buffer) {
            rhi::BufferDesc parameters;
            parameters.usage = U::Uniform;
            parameters.size = sizeof(DispatchParams);
            parameters.dynamic = true;
            buffers[2] = {2, device.CreateBuffer(parameters)};
        }
        if (!buffers[0].buffer || !buffers[1].buffer || !buffers[2].buffer)
            throw std::runtime_error(std::string("GPU reference buffer allocation failed: ") +
                                     device.ShaderDiagnostic());
    }
    void Dispatch(const DispatchParams& p) override {
        auto& device = *backend.device;
        if (!device.Upload(buffers[2].buffer, 0, &p, sizeof p))
            throw std::runtime_error("GPU reference parameters upload failed: " +
                                     std::string(device.ShaderDiagnostic()));
        if (interactive && device.Features().asyncCompute) {
            const auto token = device.DispatchComputeAsync(
                program, buffers, 3, nullptr, 0, nullptr, 0, nullptr, 0, (p.width + 7) / 8,
                (p.height + 7) / 8, 1, {}, query ? &acceleration : nullptr, query ? 1 : 0);
            if (!token)
                throw std::runtime_error("GPU reference preview submission failed");
            auto status = device.PollCompute(token);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (status == rhi::CompletionState::Pending) {
                if (std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error(query
                                                 ? "GPU ray-query preview timed out"
                                                 : "GPU compute-BVH preview timed out");
                device.WaitCompute(token, 2);
                status = device.PollCompute(token);
            }
            if (status != rhi::CompletionState::Complete)
                throw std::runtime_error("GPU reference preview fence failed");
            return;
        }
        if (!device.DispatchCompute(program, buffers, 3, nullptr, 0, nullptr, 0, nullptr, 0,
                                    (p.width + 7) / 8, (p.height + 7) / 8, 1,
                                    query ? &acceleration : nullptr, query ? 1 : 0))
            throw std::runtime_error("GPU reference dispatch failed: " +
                                     std::string(device.ShaderDiagnostic()));
    }
    std::shared_ptr<const rhi::SharedRgbaBuffer> Share(unsigned w, unsigned h) override {
        return backend.device->ShareRgba(buffers[1].buffer, w, h);
    }
    void Read(void* output, size_t count) override {
        if (!backend.device->ReadBuffer(buffers[1].buffer, output, count * sizeof(uint32_t)))
            throw std::runtime_error("GPU reference readback failed: " +
                                     std::string(backend.device->ShaderDiagnostic()));
    }
};

std::unique_ptr<Worker> OpenWorker(const rhi::BackendOptions& backend, bool geometry) {
    if (backend.driver == rhi::BackendDriver::Software) {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        // Explicit software Vulkan driver for validating the same SPIR-V in CI.
        if (backend.backend == rhi::Backend::Vulkan)
            return std::make_unique<RhiWorker>(backend, geometry);
#endif
        throw std::runtime_error("GPU ray tracing requires a hardware graphics adapter");
    }
    if (backend.backend == rhi::Backend::D3D12) {
        try {
            return std::make_unique<RhiWorker>(backend, geometry);
        } catch (const std::runtime_error&) {
            // Older D3D12 runtimes can still execute the SM5 BVH shader.
            auto fallback = backend;
            fallback.backend = rhi::Backend::D3D11;
            return std::make_unique<RhiWorker>(fallback, geometry);
        }
    }
    if (backend.backend == rhi::Backend::D3D9 || backend.backend == rhi::Backend::D3D11)
        return std::make_unique<RhiWorker>(backend, geometry);
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    try {
        return std::make_unique<RhiWorker>(backend, geometry);
    } catch (const std::runtime_error&) {
#if defined(_WIN32)
        auto fallback = backend;
        fallback.backend = rhi::Backend::D3D11;
        return std::make_unique<RhiWorker>(fallback, geometry);
#else
        throw;
#endif
    }
#elif defined(_WIN32)
    return std::make_unique<RhiWorker>(backend, geometry);
#else
    throw std::runtime_error("GPU reference renderer requires a compute backend in this build");
#endif
}

// Complete the light pass over the whole sensor before camera tiles consume
// any splats. Each dispatch has the same cancellation/work bound as the preview.
void DispatchFilm(Worker& worker, unsigned w, unsigned h, unsigned start, unsigned batch,
                  bool particles, const std::atomic_bool* cancelled) {
    const auto pass = [&](unsigned mode) {
        for (unsigned y = 0; y < h;) {
            if (cancelled && cancelled->load())
                throw std::runtime_error("reference-render-cancelled");
            // The clear/resolve passes have no path integration. Adapt only
            // trace slices, keeping each pixel's sample range unchanged.
            const bool timed = worker.interactive && mode == (particles ? 3u : 0u);
            const unsigned budget = timed ? worker.stripBudget : PreviewPixelBudget;
            const unsigned rows = unsigned(budget / (uint64_t(w) * batch));
            const unsigned strip = rows >= 8 ? rows / 8 * 8 : std::max(1u, rows);
            const unsigned height = std::min(strip, h - y);
            const auto begin =
                timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            worker.Dispatch({0, y, w, start, batch, height, w * h, mode});
            y += height;
            if (timed && height == strip) {
                const auto elapsed = std::chrono::steady_clock::now() - begin;
                if (elapsed > std::chrono::milliseconds(16))
                    worker.stripBudget = std::max(256u, budget / 2);
                else if (elapsed < std::chrono::milliseconds(6))
                    worker.stripBudget = std::min(PreviewPixelBudget, budget * 2);
            }
        }
    };
    if (particles) {
        pass(2);
        pass(3);
    }
    pass(0);
}
} // namespace

bool DispatchHiZ(const rhi::BackendOptions& options, const std::vector<Row>& rows,
                 unsigned triangles, std::vector<uint32_t>& hidden) {
    if (hidden.empty() || hidden.size() > UINT32_MAX / sizeof(Row) / 2 ||
        rows.size() != 1 + size_t(triangles) * 3 + hidden.size() * 2 ||
        rows.size() > UINT32_MAX / sizeof(Row))
        return false;
    // A worker owns its compute device on the calling RHI thread. Never
    // replace the tracing pipeline or share its history buffers with raster.
    static thread_local std::unique_ptr<Worker> worker;
    static thread_local rhi::BackendOptions current;
    try {
        if (!worker || current.backend != options.backend || current.driver != options.driver ||
            current.vulkanLibrary != options.vulkanLibrary) {
            current = options;
            current.surface.reset();
            worker = OpenWorker(current, false);
            worker->hiz = true;
        }
        PackedScene input;
        input.rows = rows;
        worker->Prepare(input, hidden.size() * sizeof(uint32_t));
        // One workgroup builds and queries the complete hierarchy.
        worker->Dispatch({triangles, unsigned(hidden.size()), 1, 0, 0, 1, 0, 4});
        worker->Read(hidden.data(), hidden.size());
        return true;
    } catch (const std::runtime_error&) {
        worker.reset();
        return false;
    }
}

struct ReferencePreview::GpuState {
    std::unique_ptr<Worker> worker;
    bool hasGeometry = false;
    unsigned width = 0, height = 0;
    // Cached packed scene so a camera-only update can reuse its BVH, texture
    // and environment rows and only rewrite the camera rows.
    PackedScene packed;
    size_t filmBytes = 0;
    unsigned motionWidth = 0, motionHeight = 0, motionFrame = 0;

    void PrepareMotion(const RtRenderOptions& options, const std::array<Row, 4>& previous,
                       const PackedScene* oldGeometry) {
        const uint64_t pixels = uint64_t(width) * height;
        const double scale = std::min(1., std::sqrt(65536. / double(pixels)));
        motionWidth = std::max(1u, unsigned(width * scale));
        motionHeight = std::max(1u, unsigned(height * scale));
        // RGBA8 output, two 11-word surface histories and a filtered RGB image.
        const uint64_t words = pixels + uint64_t(motionWidth) * motionHeight * 25;
        if (words > UINT32_MAX / sizeof(uint32_t))
            throw std::invalid_argument("invalid temporal preview dimensions");
        filmBytes = size_t(words) * sizeof(uint32_t);
        auto& rows = packed.rows;
        rows.resize(packed.sceneEnd);
        rows[20][3] = Bits({Offset(rows.size()), 0, 0, 0})[0];
        rows.insert(rows.end(), previous.begin(), previous.end());
        rows.push_back({float(options.previewHistoryMax), options.previewDepthRel,
                        options.previewNormalDot, options.previewAlphaMin});
        rows.push_back({float(motionWidth), float(motionHeight), oldGeometry ? 1.f : 0.f, 0.f});
        if (oldGeometry) {
            // A posed mesh retains triangle order. Preserve the preceding
            // positions for barycentric motion vectors only on geometry updates.
            for (unsigned i = 0; i < packed.triangleCount; ++i) {
                const size_t t = SceneHeaderRows + 7 * size_t(i);
                if (rows[t + 6][0] != oldGeometry->rows[t + 6][0])
                    motionFrame = 0;
                for (unsigned v = 0; v < 3; ++v)
                    rows.push_back(oldGeometry->rows[t + 2 * v]);
            }
        }
        Offset(rows.size());
    }
};

bool CanAdvanceGpuPreviewCamera(const GpuPreview& preview) {
    return preview.gpu && preview.gpu->worker && preview.gpu->filmBytes != 0;
}

bool AdvanceGpuPreview(GpuPreview& preview, const RtScene* newScene, const RtRenderOptions& options,
                       const rhi::BackendOptions& backend, std::vector<uint8_t>& rgba,
                       std::string& engine, std::string& reason, const std::atomic_bool* cancelled,
                       bool cameraOnly) {
    try {
        const uint64_t pixels = uint64_t(options.width) * options.height;
        if (!pixels || pixels > UINT32_MAX / BytesPerFilmPixel)
            throw std::invalid_argument("invalid GPU preview dimensions");
        if (!preview.gpu)
            preview.gpu = std::make_shared<ReferencePreview::GpuState>();
        auto& state = *preview.gpu;
        preview.sharedFrame.reset();
        auto publish = [&] {
            if (cancelled && cancelled->load())
                throw std::runtime_error("reference-render-cancelled");
            if (preview.requestSharedFrame)
                preview.sharedFrame = state.worker->Share(options.width, options.height);
            if (preview.sharedFrame) {
                rgba.clear();
                return;
            }
            rgba.resize(size_t(pixels) * 4);
            state.worker->Read(rgba.data(), size_t(pixels));
        };
        if (newScene) {
            preview.samples = 0;
            const bool motion = options.previewHistoryMax && !options.transparentBackground;
            std::array<Row, 4> previous{};
            std::copy_n(state.packed.rows.begin(), 4, previous.begin());
            PackedScene oldGeometry;
            if (!motion || state.width != options.width || state.height != options.height)
                state.motionFrame = 0;
            if (cameraOnly) {
                if (!CanAdvanceGpuPreviewCamera(preview) || state.width != options.width ||
                    state.height != options.height || (!motion && state.motionWidth))
                    throw std::runtime_error("reference-camera-scene-missing");
                auto& rows = state.packed.rows;
                const auto& sun = newScene->sky.sunDirection;
                // Match SameSceneGeometry's orbit tolerance. The pilot catalogue
                // needs a rebuild if the world-space light actually moved.
                const auto sameDirection = [](float a, float b) {
                    return std::abs(a - b) <= 1e-4f * std::max({1.f, std::abs(a), std::abs(b)});
                };
                if (!motion && rows[16][3] > 0.f &&
                    !std::equal(sun.begin(), sun.end(), rows[8].begin(), sameDirection))
                    throw std::runtime_error("reference-camera-scene-missing");
                WriteCameraRows(*newScene, options, rows);
                std::copy(sun.begin(), sun.end(), rows[8].begin());
            } else {
                const bool geometry = !newScene->triangles.empty();
                if (!state.worker || geometry != state.hasGeometry) {
                    state.worker = OpenWorker(backend, geometry);
                    state.hasGeometry = geometry;
                    state.motionFrame = 0;
                }
                oldGeometry = std::move(state.packed);
                state.packed = Pack(*newScene, options, state.worker->query, motion);
                if (oldGeometry.triangleCount != state.packed.triangleCount)
                    state.motionFrame = 0;
                // Camera-only requests omit the sidecar's preview settings.
                const auto pixelBytes = BytesPerFilmPixel +
                                        (options.suppressPreviewFireflies ? sizeof(Row) : 0) +
                                        (state.packed.particles ? 3 * sizeof(float) : 0);
                if (pixels > UINT32_MAX / pixelBytes)
                    throw std::invalid_argument("invalid GPU preview dimensions");
                state.filmBytes = size_t(pixels) * pixelBytes;
                state.width = options.width;
                state.height = options.height;
            }
            if (motion) {
                const auto& rows = state.packed.rows;
                if (state.motionFrame &&
                    (previous[1][3] != rows[1][3] || previous[0][3] != rows[0][3] ||
                     previous[1][0] * rows[1][0] + previous[1][1] * rows[1][1] +
                             previous[1][2] * rows[1][2] <
                         .95f))
                    state.motionFrame = 0;
                state.PrepareMotion(options, previous,
                                    state.motionFrame && !cameraOnly ? &oldGeometry : nullptr);
            } else {
                state.motionWidth = state.motionHeight = 0;
            }
            state.worker->interactive = cancelled != nullptr;
            if (cancelled && cancelled->load())
                throw std::runtime_error("reference-render-cancelled");
            if (cameraOnly && motion)
                state.worker->PrepareMotionCamera(state.packed, state.filmBytes);
            else
                state.worker->Prepare(state.packed, state.filmBytes);
        }
        if (!state.worker || state.width != options.width || state.height != options.height)
            throw std::logic_error("missing or resized GPU preview scene");
        if (state.motionWidth) {
            // Worker dispatches publish UAV writes before the next dispatch.
            for (unsigned mode = 4; mode <= 6; ++mode) {
                if (cancelled && cancelled->load())
                    throw std::runtime_error("reference-render-cancelled");
                const unsigned w = mode == 6 ? state.width : state.motionWidth;
                const unsigned h = mode == 6 ? state.height : state.motionHeight;
                state.worker->Dispatch({0, 0, w, state.motionFrame, 1, h, unsigned(pixels), mode});
            }
            publish();
            ++state.motionFrame;
            engine = state.worker->name + " (temporal)";
            reason.clear();
            return true;
        }
        if (!newScene && preview.samples >= ReferencePreview::MaxSamples)
            throw std::logic_error("GPU preview already converged");
        // Start with one path per physical pixel. Keep its radiance as the first
        // sample of the stationary view so refinement never restarts at sample zero.
        const unsigned batch =
            newScene ? 1u : std::min(SampleBatch, ReferencePreview::MaxSamples - preview.samples);
        const auto w = options.width, h = options.height;
        DispatchFilm(*state.worker, w, h, preview.samples, batch, state.packed.particles,
                     cancelled);
        publish();
        preview.samples += batch;
        engine = state.worker->name;
        reason.clear();
        return true;
    } catch (const std::exception& error) {
        // A cancelled strip has finished and its allocator is idle. Keep the
        // compiled device for the replacement pose, discard partial film data.
        if (cancelled && cancelled->load() && preview.gpu && !preview.gpu->motionWidth &&
            std::strcmp(error.what(), "reference-render-cancelled") == 0) {
            preview.gpu->filmBytes = 0;
            preview.gpu->motionFrame = 0;
        } else {
            preview.gpu.reset();
        }
        preview.samples = 0;
        reason = error.what();
        return false;
    }
}

bool RenderRtSceneGpu(const RtScene& scene, const RtRenderOptions& options,
                      const rhi::BackendOptions& backend, std::vector<uint8_t>& rgba,
                      std::string& engine, std::string& reason, const std::atomic_bool* cancelled,
                      std::vector<Float3>* linear) {
    try {
        auto checkCancel = [&] {
            if (cancelled && cancelled->load(std::memory_order_relaxed))
                throw std::runtime_error("reference-render-cancelled");
        };
        checkCancel();
        const auto pixels = uint64_t(options.width) * options.height;
        if (!pixels || pixels > SIZE_MAX / 4 || !options.samples)
            throw std::invalid_argument("invalid GPU reference image dimensions or samples");
        auto worker = OpenWorker(backend, !scene.triangles.empty());
        auto packed = Pack(scene, options, worker->query);
        if (packed.particles) {
            // Still exports use the raw estimator, including when preview suppression is requested.
            packed.rows[13][3] = 0.f;
            worker->Prepare(packed, size_t(pixels) * 8 * sizeof(float));
            for (unsigned start = 0; start < options.samples;) {
                unsigned batch = std::min(SampleBatch, options.samples - start);
                DispatchFilm(*worker, options.width, options.height, start, batch, true, cancelled);
                start += batch;
            }
            std::vector<uint32_t> buffer(size_t(pixels) * (linear ? 5u : 1u));
            worker->Read(buffer.data(), buffer.size());
            rgba.resize(size_t(pixels) * 4);
            std::memcpy(rgba.data(), buffer.data(), rgba.size());
            if (linear) {
                linear->resize(size_t(pixels));
                for (size_t i = 0; i < pixels; ++i)
                    (*linear)[i] = ReadLinearPixel(buffer.data() + pixels + 4 * i, options.samples);
            }
            engine = worker->name;
            reason.clear();
            return true;
        }
        worker->Prepare(packed);
        std::vector<uint8_t> result(size_t(pixels) * 4);
        std::vector<Float3> radiance(linear ? size_t(pixels) : 0);
        std::vector<uint32_t> tile(TileWidth * TileHeight * (linear ? 5u : 1u));
        for (unsigned y = 0; y < options.height;) {
            const auto height = std::min(TileHeight, options.height - y);
            for (unsigned x = 0; x < options.width;) {
                const auto width = std::min(TileWidth, options.width - x);
                for (unsigned s = 0; s < options.samples;) {
                    checkCancel();
                    const auto batch = std::min(SampleBatch, options.samples - s);
                    worker->Dispatch(
                        {x, y, width, s, batch, height, 0, uint32_t(linear != nullptr)});
                    s += batch;
                }
                const size_t count = size_t(width) * height;
                worker->Read(tile.data(), count * (linear ? 5u : 1u));
                for (unsigned row = 0; row < height; ++row) {
                    size_t dest = (size_t(y + row) * options.width + x) * 4;
                    if (linear) {
                        const auto* sums = tile.data() + count + 4 * row * width;
                        for (unsigned col = 0; col < width; ++col)
                            radiance[dest / 4 + col] =
                                ReadLinearPixel(sums + 4 * col, options.samples);
                    }
                    std::memcpy(result.data() + dest, tile.data() + row * width,
                                width * sizeof(uint32_t));
                }
                x += width;
            }
            y += height;
        }
        engine = worker->name;
        rgba.swap(result);
        if (linear)
            linear->swap(radiance);
        reason.clear();
        return true;
    } catch (const std::exception& error) {
        reason = error.what();
        return false;
    }
}
} // namespace mikudancestudio::rt
