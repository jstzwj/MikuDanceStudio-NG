// Trace pilot light paths to discover facet sequences for solar caustics.
namespace mikudancestudio::rt {
// Estimate lighting contrast solely to decide whether extra shadow paths pay
// for themselves. This decision never changes the radiance of a source.
inline bool HasConcentratedLight(const RtScene& scene) {
    const auto peak = [](const Float3& rgb) { return *std::max_element(rgb.begin(), rgb.end()); };
    const auto& sky = scene.sky;
    float fill = peak(scene.backgroundColor);
    float brightest = 0;
    if (scene.useSky) {
        fill = sky.intensity * (peak(sky.zenith) + peak(sky.horizon) + peak(sky.ground)) / 3.f;
        if (sky.environmentTexture >= 0 &&
            size_t(sky.environmentTexture) < scene.environments.size()) {
            const auto& map = scene.environments[sky.environmentTexture];
            const uint64_t count = uint64_t(map.width) * map.height;
            if (count && count <= map.rgb.size() / 3) {
                double sum = 0, weights = 0;
                for (unsigned y = 0; y < map.height; ++y) {
                    const double rowWeight = std::sin(3.141592653589793 * (y + .5) / map.height);
                    for (unsigned x = 0; x < map.width; ++x) {
                        const auto i = 3 * (size_t(y) * map.width + x);
                        float value =
                            sky.intensity * std::max({map.rgb[i], map.rgb[i + 1], map.rgb[i + 2]});
                        brightest = std::max(brightest, value);
                        sum += rowWeight * value;
                    }
                    weights += rowWeight * map.width;
                }
                fill = float(sum / weights);
            }
        }
    }
    if (sky.sunIntensity > 0 && sky.sunAngularRadius > 0) {
        const float halfSine = std::sin(.5f * std::min(sky.sunAngularRadius, 3.14159265f));
        const float power = sky.sunIntensity * peak(sky.sunColor);
        brightest = std::max(brightest, power / (12.56637061f * halfSine * halfSine));
        fill += power / 12.56637061f;
    }
    for (const auto& material : scene.materials)
        brightest = std::max(brightest, peak(material.emission) * material.emissionScale);
    return brightest > 8.f * fill;
}

struct CausticCatalogue {
    using Key = std::array<uint32_t, 4>;
    struct Entry {
        Key chain;
        unsigned hits, cumulative;
        Float3 incoming;
        bool curved;
        Float3 anchor{}, gradientX{}, gradientY{};
        std::array<float, 4> axes{};
    };
    struct Range {
        unsigned begin = 0, count = 0, total = 0;
    };
    unsigned grid = 0;
    Float3 minimum{}, scale{};
    std::vector<Range> cells;
    std::vector<Entry> entries;
    unsigned connectionSamples = 0;
    unsigned Cell(Float3 p) const {
        unsigned id = 0;
        for (unsigned k = 0; k < 3; ++k)
            id = id * grid +
                 unsigned(std::clamp((p[k] - minimum[k]) * scale[k], 0.f, float(grid - 1)));
        return id;
    }
};

inline bool IdealMaterial(const RtMaterial& m) {
    return m.transmission > .5f ? m.roughness < .01f : m.smoothness >= 1.f;
}

// Imported normals may all have the opposite orientation to triangle winding.
inline Float3 BoundaryNormal(const RtTriangle& tri, Float3 winding) {
    using namespace detail;
    return Dot(winding, Add(tri.normal[0], Add(tri.normal[1], tri.normal[2]))) < 0.f
               ? Mul(winding, -1.f)
               : winding;
}

inline Float3 ShadingNormal(const RtTriangle& tri, float u, float v, Float3 boundary) {
    using namespace detail;
    const auto n =
        Add(Add(Mul(tri.normal[0], 1.f - u - v), Mul(tri.normal[1], u)), Mul(tri.normal[2], v));
    return Dot(n, n) >= 1e-12f && Dot(n, boundary) > 0.f ? Normalize(n) : boundary;
}

// Same hemisphere checks as SpecularNormal in the shared transport integrator.
inline Float3 PilotNormal(const RtTriangle& tri, float u, float v, Float3 boundary, Float3 ray,
                          bool inside, bool glass, float invEta) {
    using namespace detail;
    auto n = ShadingNormal(tri, u, v, boundary);
    if (inside) {
        n = Mul(n, -1.f);
        boundary = Mul(boundary, -1.f);
    }
    if (Dot(ray, n) >= 0.f || Dot(Reflect(ray, n), boundary) <= 0.f ||
        (glass && Dot(Refract(ray, n, invEta), boundary) > 0.f))
        return boundary;
    return n;
}

// A constant facet normal is required by the closed-form solar connection.
// A mesh without usable vertex normals continues to use flat optics.
inline bool SmoothOptics(const RtTriangle& tri) {
    using namespace detail;
    const auto face = Normalize(
        Cross(Sub(tri.position[1], tri.position[0]), Sub(tri.position[2], tri.position[0])));
    bool tilted = false;
    for (const auto& n : tri.normal) {
        const float n2 = Dot(n, n);
        const auto tangent = Cross(face, n);
        tilted |= Dot(tangent, tangent) > n2 * 1e-10f;
    }
    return tilted;
}

// Differentiate the direction reaching the sun along one observed sequence.
// Supporting planes extend past their facet edges here. The estimator checks
// the actual triangles and visibility when it samples this proposal.
inline void FitSolarBeam(const RtScene& scene, CausticCatalogue::Entry& entry) {
    using namespace detail;
    const auto basis = [](Float3 n) {
        auto x = Normalize(Cross(std::abs(n[2]) < .9f ? Float3{0, 0, 1} : Float3{0, 1, 0}, n));
        return std::array<Float3, 2>{x, Cross(n, x)};
    };
    const auto trace = [&](Float3 p, Float3 ray) {
        for (auto code : entry.chain) {
            if (!code)
                break;
            const auto& t = scene.triangles[(code - 1) / 2];
            auto a = Sub(t.position[1], t.position[0]), b = Sub(t.position[2], t.position[0]);
            auto plane = Cross(a, b), q = Cross(ray, b), rel = Sub(p, t.position[0]);
            float det = Dot(a, q);
            if (std::abs(det) < 1e-10f)
                return Float3{};
            float u = Dot(rel, q) / det, v = Dot(ray, Cross(rel, a)) / det;
            p = Add(t.position[0], Add(Mul(a, u), Mul(b, v)));
            const auto boundary = BoundaryNormal(t, Normalize(plane));
            const bool inside = Dot(boundary, ray) > 0;
            const auto& mat = scene.materials[t.material];
            const float eta = inside ? mat.ior : 1.f / mat.ior;
            const auto n = PilotNormal(t, u, v, boundary, ray, inside, mat.transmission > .5f, eta);
            ray = Normalize((code - 1) & 1 ? Refract(ray, n, eta) : Reflect(ray, n));
            if (Dot(ray, ray) == 0)
                break;
        }
        return ray;
    };
    const auto d = entry.incoming;
    const auto input = basis(d);
    const auto sun = Normalize(scene.sky.sunDirection);
    const auto output = basis(sun);
    const auto center = trace(entry.anchor, d);
    if (!(Dot(center, sun) >= .99f))
        return;
    constexpr float eps = .00025f;
    const auto derivative = [&](Float3 p, Float3 w) {
        return Mul(Sub(trace(p, w), center), 1.f / eps);
    };
    auto dx = derivative(entry.anchor, Normalize(Add(d, Mul(input[0], eps))));
    auto dy = derivative(entry.anchor, Normalize(Add(d, Mul(input[1], eps))));
    float a = Dot(dx, output[0]), b = Dot(dy, output[0]), c = Dot(dx, output[1]),
          e = Dot(dy, output[1]);
    float det = a * e - b * c;
    if (!(std::abs(det) > 1e-5f) || !std::isfinite(det))
        return;
    for (unsigned k = 0; k < 3; ++k) {
        auto p = entry.anchor;
        p[k] += eps;
        auto change = derivative(p, d);
        float x = Dot(change, output[0]), y = Dot(change, output[1]);
        entry.gradientX[k] = (b * y - e * x) / det;
        entry.gradientY[k] = (c * x - a * y) / det;
        if (!std::isfinite(entry.gradientX[k]) || !std::isfinite(entry.gradientY[k])) {
            entry.gradientX = entry.gradientY = {};
            return;
        }
    }
    const float radius = 2.f * std::sin(std::min(scene.sky.sunAngularRadius, 1.5f));
    entry.axes = {e * radius / det, -b * radius / det, -c * radius / det, a * radius / det};
}

inline CausticCatalogue BuildCatalogue(const RtScene& scene,
                                       const detail::Bvh* prepared = nullptr) {
    using namespace detail;
    CausticCatalogue table;
    if (std::none_of(scene.materials.begin(), scene.materials.end(), IdealMaterial) ||
        !HasConcentratedLight(scene))
        return table;
    table.connectionSamples = 8;
    if (scene.sky.sunIntensity <= 0 || scene.sky.sunAngularRadius <= 0 || scene.triangles.empty())
        return table;
    const Float3 sunlight = Mul(Normalize(scene.sky.sunDirection), -1.f);
    struct Source {
        unsigned triangle;
        double cumulative;
    };
    std::vector<Source> sources;
    double total = 0;
    Float3 lo = scene.triangles.front().position[0], hi = lo;
    for (unsigned i = 0; i < scene.triangles.size(); ++i) {
        const auto& tri = scene.triangles[i];
        for (const auto& p : tri.position)
            for (unsigned k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        if (!IdealMaterial(scene.materials[tri.material]))
            continue;
        const float projected =
            std::abs(Dot(sunlight, Cross(Sub(tri.position[1], tri.position[0]),
                                         Sub(tri.position[2], tri.position[0]))));
        if (projected > 0)
            sources.push_back({i, total += projected});
    }
    if (sources.empty() || !std::isfinite(total))
        return table;
    const size_t trials = std::clamp(sources.size(), size_t(32), size_t(4096)) * 64;
    // Scale spatial resolution with the pilot budget so sparse scenes retain
    // observations near cell boundaries.
    table.grid = std::clamp(unsigned(std::cbrt(double(trials) / 8.) + .5), 4u, 32u);
    table.minimum = lo;
    for (unsigned k = 0; k < 3; ++k)
        table.scale[k] = hi[k] > lo[k] ? table.grid / (hi[k] - lo[k]) : 0;
    table.cells.resize(table.grid * table.grid * table.grid);
    struct Observation {
        unsigned hits = 0;
        Float3 direction{}, anchor{};
        bool curved = false;
    };
    std::vector<std::map<CausticCatalogue::Key, Observation>> observations(table.cells.size());
    Bvh trainingBvh;
    if (!prepared)
        trainingBvh.Build(scene);
    const Bvh& bvh = prepared ? *prepared : trainingBvh;
    uint32_t rng = 0xc793b0d1u;
    for (size_t trial = 0; trial < trials; ++trial) {
        double pick = Random01(rng) * total;
        unsigned id =
            std::lower_bound(sources.begin(), sources.end(), pick, [](const Source& s, double x) {
                return s.cumulative < x;
            })->triangle;
        const auto& t = scene.triangles[id];
        float r = std::sqrt(Random01(rng)), v = Random01(rng);
        Float3 p = Add(t.position[0], Add(Mul(Sub(t.position[1], t.position[0]), r * (1 - v)),
                                          Mul(Sub(t.position[2], t.position[0]), r * v)));
        float u = r * (1 - v);
        v *= r;
        Float3 dir = sunlight;
        Hit blocker;
        if (bvh.Intersect({Sub(p, Mul(dir, .0002f)), Mul(dir, -1)}, blocker, WangHash(rng)))
            continue;
        CausticCatalogue::Key chain{};
        bool curved = false;
        for (unsigned depth = 0; depth < chain.size(); ++depth) {
            const auto& tri = scene.triangles[id];
            const auto& m = scene.materials[tri.material];
            const bool smooth = SmoothOptics(tri);
            curved |= smooth;
            const auto boundary =
                BoundaryNormal(tri, Normalize(Cross(Sub(tri.position[1], tri.position[0]),
                                                    Sub(tri.position[2], tri.position[0]))));
            const bool inside = Dot(dir, boundary) > 0.f;
            const auto n = inside ? Mul(boundary, -1.f) : boundary;
            const float eta = inside ? m.ior : 1.f / m.ior;
            const auto optical =
                smooth ? PilotNormal(tri, u, v, boundary, dir, inside, m.transmission > .5f, eta)
                       : n;
            Float3 transmitted = Refract(dir, optical, eta);
            // Training only selects families of paths. Both branches retain
            // exploration even at small normal-incidence Fresnel reflectance.
            bool transmit =
                m.transmission > .5f && Dot(transmitted, transmitted) > 0 && Random01(rng) < .8f;
            std::move_backward(chain.begin(), chain.end() - 1, chain.end());
            chain[0] = 1 + 2 * id + unsigned(transmit);
            dir = Normalize(transmit ? transmitted : Reflect(dir, optical));
            const Float3 start = Add(p, Mul(n, Dot(n, dir) < 0 ? -.0001f : .0001f));
            Hit h;
            if (!bvh.Intersect({start, dir}, h, WangHash(rng)))
                break;
            p = Add(start, Mul(dir, h.t));
            id = h.triangle;
            u = h.u;
            v = h.v;
            if (!IdealMaterial(scene.materials[scene.triangles[id].material])) {
                auto& obs = observations[table.Cell(p)][chain];
                ++obs.hits;
                if (obs.hits == 1) {
                    obs.direction = Mul(dir, -1);
                    obs.anchor = p;
                }
                obs.curved = curved;
                break;
            }
        }
    }
    for (unsigned cell = 0; cell < table.cells.size(); ++cell) {
        auto& range = table.cells[cell];
        range.begin = unsigned(table.entries.size());
        for (const auto& entry : observations[cell]) {
            const auto& obs = entry.second;
            range.total += obs.hits;
            table.entries.push_back(
                {entry.first, obs.hits, range.total, obs.direction, obs.curved, obs.anchor});
            if (obs.curved) {
                // Curved proposals trace actual intersections at each wavelength.
                // Spend the remaining time on independent camera paths.
                table.connectionSamples = 1;
                FitSolarBeam(scene, table.entries.back());
            }
        }
        range.count = unsigned(table.entries.size()) - range.begin;
    }
    return table;
}
} // namespace mikudancestudio::rt
