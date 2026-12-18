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
    using Key = std::array<uint32_t, 12>;
    struct Entry {
        Key chain;
        unsigned hits, cumulative;
        Float3 incoming;
        bool curved;
        Float3 anchor{}, gradientX{}, gradientY{};
        std::array<float, 4> axes{};
        unsigned familyBegin = 0, familyEnd = 0;
    };
    struct Range {
        unsigned begin = 0, count = 0, total = 0;
    };
    Float3 glassLow{INFINITY, INFINITY, INFINITY}, glassHigh{-INFINITY, -INFINITY, -INFINITY};
    Float3 opticalCenter{};
    float opticalRadius = 0.f, launchDistance = 0.f;
    unsigned grid = 0;
    Float3 minimum{}, scale{};
    std::vector<Range> cells;
    std::vector<Entry> entries;
    // The low bit marks a shared patch. The other bits hold twice its seed ID.
    std::vector<uint32_t> patches;
    std::vector<Float3> indirect;
    // A lobe encloses the last optical hits of nearby pilot paths. Projecting
    // it from the actual receiver accounts for parallax within a spatial cell.
    struct Lobe {
        Float3 center, direction;
        float radius, width, probability;
    };
    std::vector<Range> guides;
    std::vector<Lobe> lobes;
    unsigned connectionSamples = 0;
    unsigned Cell(Float3 p) const {
        unsigned id = 0;
        for (unsigned k = 0; k < 3; ++k)
            id = id * grid +
                 unsigned(std::clamp((p[k] - minimum[k]) * scale[k], 0.f, float(grid - 1)));
        return id;
    }
    unsigned GuideCell(unsigned cell) const {
        const unsigned side = (grid + 3) / 4;
        return 1 +
               ((cell / grid / grid / 4 * side + cell / grid % grid / 4) * side + cell % grid / 4);
    }
};

inline bool AllowLightParticles(const RtRenderOptions& o) {
    if (std::getenv("MDS_RT_NO_PARTICLES"))
        return false;
    return o.maxOpaqueBounces == UINT32_MAX &&
           o.maxTransparentBounces == UINT32_MAX && !o.legacyGlassShadows &&
           !o.refractedGlassShadows;
}

inline bool IdealMaterial(const RtMaterial& m) {
    if (m.transmission > .5f)
        return m.roughness < .01f || m.ior == 1.f;
    const float smooth = std::clamp(m.smoothness, 0.f, 1.f),
                metal = std::clamp(m.metallic, 0.f, 1.f);
    return 1.f - smooth < .01f && metal + (1.f - metal) * smooth == 1.f;
}

inline bool UseSpotParticles(const RtScene& scene, const RtRenderOptions& o) {
    return !scene.spotLights.empty() && AllowLightParticles(o) &&
           std::any_of(scene.materials.begin(), scene.materials.end(), IdealMaterial);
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

// Grow small connected patches so that a beam can move across a tessellation
// edge. Keep hard edges, separate media and non-manifold edges independent.
inline std::vector<uint32_t> OpticalPatches(const RtScene& scene) {
    using namespace detail;
    struct Edge {
        unsigned count = 0;
        unsigned face[2]{}, start[2]{}, end[2]{};
    };
    std::map<std::array<Float3, 2>, Edge> edges;
    const auto& triangles = scene.triangles;
    std::vector<uint32_t> patches(triangles.size());
    std::vector<Float3> normals(triangles.size());
    for (unsigned i = 0; i < triangles.size(); ++i) {
        patches[i] = 2 * i;
        const auto& t = triangles[i];
        if (!IdealMaterial(scene.materials[t.material]) || !SmoothOptics(t))
            continue;
        const auto winding =
            Cross(Sub(t.position[1], t.position[0]), Sub(t.position[2], t.position[0]));
        normals[i] = BoundaryNormal(t, Normalize(winding));
        for (unsigned k = 0; k < 3; ++k) {
            unsigned a = k, b = (k + 1) % 3;
            if (t.position[b] < t.position[a])
                std::swap(a, b);
            auto& edge = edges[{t.position[a], t.position[b]}];
            const unsigned slot = edge.count++;
            if (slot < 2) {
                edge.face[slot] = i;
                edge.start[slot] = a;
                edge.end[slot] = b;
            }
        }
    }
    std::vector<std::array<unsigned, 3>> neighbors(triangles.size());
    std::vector<unsigned> degree(triangles.size());
    for (const auto& item : edges) {
        const auto& edge = item.second;
        if (edge.count != 2)
            continue;
        const auto i = edge.face[0], j = edge.face[1];
        const auto& a = triangles[i];
        const auto& b = triangles[j];
        const auto continuous = [&](unsigned u, unsigned v) {
            return Dot(Normalize(a.normal[u]), Normalize(b.normal[v])) > .9999f;
        };
        if (i == j || a.material != b.material || Dot(normals[i], normals[j]) < .95f ||
            !continuous(edge.start[0], edge.start[1]) || !continuous(edge.end[0], edge.end[1]))
            continue;
        neighbors[i][degree[i]++] = j;
        neighbors[j][degree[j]++] = i;
    }
    // Limit both the change of orientation and the cost of evaluating overlap
    // between proposals on densely tessellated surfaces.
    for (unsigned i = 0; i < triangles.size(); ++i) {
        if (degree[i] == 0 || (patches[i] & 1u))
            continue;
        std::array<unsigned, 32> queue{i};
        unsigned count = 1;
        for (unsigned k = 0; k < count && count < queue.size(); ++k) {
            const auto face = queue[k];
            for (unsigned e = 0; e < degree[face] && count < queue.size(); ++e) {
                const auto j = neighbors[face][e];
                if ((patches[j] & 1u) || Dot(normals[i], normals[j]) < .9f)
                    continue;
                patches[j] = patches[i] = 2 * i + 1;
                queue[count++] = j;
            }
        }
    }
    return patches;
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

// A frozen first angular moment per receiver. Launch independently of camera
// samples and deposit only after scattering, since NEE already covers emitters.
inline std::vector<Float3> TrainIndirect(const RtScene& scene, const detail::Bvh& bvh) {
    using namespace detail;
    std::vector<std::pair<float, unsigned>> lights;
    float total = 0;
    for (unsigned i = 0; i < scene.triangles.size(); ++i) {
        const auto& t = scene.triangles[i];
        const auto& m = scene.materials[t.material];
        float power = m.emissionScale * *std::max_element(m.emission.begin(), m.emission.end());
        if (power <= 0.f)
            continue;
        auto area = Length(Cross(Sub(t.position[1], t.position[0]), Sub(t.position[2], t.position[0])));
        if (area > 0.f)
            lights.emplace_back(total += area * power * (m.oneSidedEmission ? 1.f : 2.f), i);
    }
    if (lights.empty())
        return {};
    std::vector<Float3> moment(scene.triangles.size());
    std::vector<float> energy(moment.size());
    uint32_t seed = 0xdbf495a1u;
    auto cosine = [&](Float3 n) {
        auto x = Normalize(Cross(std::abs(n[2]) < .9f ? Float3{0, 0, 1} : Float3{0, 1, 0}, n));
        float u = Random01(seed), phi = 6.2831853f * Random01(seed);
        return Add(Mul(n, std::sqrt(1.f - u)), Mul(Add(Mul(x, std::cos(phi)),
                       Mul(Cross(n, x), std::sin(phi))), std::sqrt(u)));
    };
    for (unsigned trial = 0; trial < 16384; ++trial) {
        const float pick = Random01(seed) * total;
        auto light = std::lower_bound(lights.begin(), lights.end(), std::make_pair(pick, 0u));
        const auto& t = scene.triangles[light->second];
        auto a = Sub(t.position[1], t.position[0]), b = Sub(t.position[2], t.position[0]);
        float r = std::sqrt(Random01(seed)), v = Random01(seed);
        auto p = Add(t.position[0], Add(Mul(a, r * (1.f - v)), Mul(b, r * v)));
        auto n = Normalize(Cross(a, b));
        if (!scene.materials[t.material].oneSidedEmission && Random01(seed) < .5f)
            n = Mul(n, -1.f);
        auto dir = cosine(n);
        auto start = Add(p, Mul(n, .0001f));
        Hit first;
        if (!bvh.Intersect({start, dir}, first, WangHash(seed)))
            continue;
        const auto& surface = scene.triangles[first.triangle];
        const auto& m = scene.materials[surface.material];
        if (m.transmission > .5f || IdealMaterial(m))
            continue;
        const float flux = std::clamp((m.albedo[0] + m.albedo[1] + m.albedo[2]) / 3.f, 0.f, 1.f);
        n = Normalize(Cross(Sub(surface.position[1], surface.position[0]),
                            Sub(surface.position[2], surface.position[0])));
        if (Dot(dir, n) > 0.f)
            n = Mul(n, -1.f);
        p = Add(start, Mul(dir, first.t));
        dir = cosine(n);
        Hit receiver;
        if (bvh.Intersect({Add(p, Mul(n, .0001f)), dir}, receiver, WangHash(seed))) {
            auto& sum = moment[receiver.triangle];
            sum = Sub(sum, Mul(dir, flux));
            energy[receiver.triangle] += flux;
        }
    }
    // Shrink sparse estimates and keep at least half the cosine density everywhere.
    for (size_t i = 0; i < moment.size(); ++i)
        moment[i] = Mul(moment[i], .33f / (energy[i] + 32.f));
    return moment;
}

inline CausticCatalogue BuildCatalogue(const RtScene& scene,
                                       const detail::Bvh* prepared = nullptr) {
    using namespace detail;
    CausticCatalogue table;
    Bvh trainingBvh;
    const bool areaLight = std::any_of(scene.materials.begin(), scene.materials.end(), [](const auto& m) {
        return m.emissionScale > 0 && *std::max_element(m.emission.begin(), m.emission.end()) > 0;
    });
    if (areaLight && !scene.triangles.empty()) {
        if (!prepared) {
            trainingBvh.Build(scene);
            prepared = &trainingBvh;
        }
        table.indirect = TrainIndirect(scene, *prepared);
    }
    for (const auto& triangle : scene.triangles) {
        if (scene.materials[triangle.material].transmission <= .5f)
            continue;
        for (const auto& p : triangle.position)
            for (unsigned k = 0; k < 3; ++k) {
                table.glassLow[k] = std::min(table.glassLow[k], p[k]);
                table.glassHigh[k] = std::max(table.glassHigh[k], p[k]);
            }
    }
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
    Float3 opticalLo{INFINITY, INFINITY, INFINITY}, opticalHi{-INFINITY, -INFINITY, -INFINITY};
    for (unsigned i = 0; i < scene.triangles.size(); ++i) {
        const auto& tri = scene.triangles[i];
        for (const auto& p : tri.position)
            for (unsigned k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        if (!IdealMaterial(scene.materials[tri.material]))
            continue;
        for (const auto& p : tri.position)
            for (unsigned k = 0; k < 3; ++k) {
                opticalLo[k] = std::min(opticalLo[k], p[k]);
                opticalHi[k] = std::max(opticalHi[k], p[k]);
            }
        const float projected =
            std::abs(Dot(sunlight, Cross(Sub(tri.position[1], tri.position[0]),
                                         Sub(tri.position[2], tri.position[0]))));
        if (projected > 0)
            sources.push_back({i, total += projected});
    }
    if (sources.empty() || !std::isfinite(total))
        return table;
    table.opticalCenter = Mul(Add(opticalLo, opticalHi), .5f);
    table.opticalRadius = .5f * Length(Sub(opticalHi, opticalLo));
    table.launchDistance = Length(Sub(hi, lo)) + .01f;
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
    table.patches = OpticalPatches(scene);
    // Sort by patch sequence for MIS, retaining each observed facet sequence
    // as a separate local linearization and proposal in the mixture.
    using BeamKey = std::pair<CausticCatalogue::Key, CausticCatalogue::Key>;
    std::vector<std::map<BeamKey, Observation>> observations(table.cells.size());
    struct Footprint {
        Float3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
        std::array<double, 3> incoming{};
        double flux = 0;
        void Add(const Float3& point, Float3 direction, double weight) {
            flux += weight;
            for (unsigned k = 0; k < 3; ++k) {
                low[k] = std::min(low[k], point[k]);
                high[k] = std::max(high[k], point[k]);
                incoming[k] += weight * direction[k];
            }
        }
    };
    const unsigned side = (table.grid + 3) / 4;
    std::vector<std::map<unsigned, Footprint>> footprints(1 + side * side * side);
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
        double flux = 1.;
        uint32_t tail = 0;
        for (unsigned depth = 0;; ++depth) {
            // Keep the tail on its original stream, but train through every
            // catalogue slot before applying roulette to longer guide paths.
            constexpr unsigned tailStart = 8;
            if (depth == tailStart)
                tail = rng ^ 0x69fc3527u;
            auto& walk = depth < tailStart ? rng : tail;
            if (depth >= chain.size()) {
                if (Random01(walk) >= .75f)
                    break;
                flux /= .75;
            }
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
            const bool canTransmit = m.transmission > .5f && Dot(transmitted, transmitted) > 0;
            bool transmit = canTransmit;
            if (canTransmit && eta != 1.f) {
                const float ci = std::abs(Dot(dir, optical)),
                            ct = std::abs(Dot(transmitted, optical));
                const float rs = (eta * ci - ct) / std::max(1e-12f, eta * ci + ct);
                const float rp = (ci - eta * ct) / std::max(1e-12f, ci + eta * ct);
                const float f = .5f * (rs * rs + rp * rp);
                transmit = Random01(walk) < .8f;
                flux *= transmit ? (1. - f) / .8 : f / .2;
            }
            std::move_backward(chain.begin(), chain.end() - 1, chain.end());
            chain[0] = 1 + 2 * id + unsigned(transmit);
            dir = Normalize(transmit ? transmitted : Reflect(dir, optical));
            const Float3 start = Add(p, Mul(n, Dot(n, dir) < 0 ? -.0001f : .0001f));
            Hit h;
            if (!bvh.Intersect({start, dir}, h, WangHash(walk)))
                break;
            const Float3 lastOptic = p;
            p = Add(start, Mul(dir, h.t));
            id = h.triangle;
            u = h.u;
            v = h.v;
            if (!IdealMaterial(scene.materials[scene.triangles[id].material])) {
                const auto cell = table.Cell(p);
                if (flux > 0 && std::isfinite(flux)) {
                    const auto direction = Mul(dir, -1.f);
                    footprints[0][tri.material].Add(lastOptic, direction, flux);
                    footprints[table.GuideCell(cell)][table.Cell(lastOptic)].Add(lastOptic,
                                                                                 direction, flux);
                }
                if (depth >= chain.size())
                    break;
                auto family = chain;
                for (auto& code : family) {
                    if (!code)
                        break;
                    const auto bits = code - 1u;
                    code = 1u + (table.patches[bits / 2] & ~1u) + (bits & 1u);
                }
                auto& obs = observations[cell][{family, chain}];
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
    for (const auto& group : footprints) {
        std::vector<Footprint> ranked;
        for (const auto& item : group)
            ranked.push_back(item.second);
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const Footprint& a, const Footprint& b) { return a.flux > b.flux; });
        if (ranked.size() > 8)
            ranked.resize(8);
        double mass = 0;
        for (const auto& lobe : ranked)
            mass += std::sqrt(lobe.flux);
        table.guides.push_back({unsigned(table.lobes.size()), unsigned(ranked.size()), 0});
        for (const auto& lobe : ranked) {
            Float3 mean{};
            for (unsigned k = 0; k < 3; ++k)
                mean[k] = float(lobe.incoming[k] / lobe.flux);
            const float sinHalf = std::sin(.5f * std::min(scene.sky.sunAngularRadius, 3.14159265f));
            table.lobes.push_back(
                {Mul(Add(lobe.low, lobe.high), .5f), Normalize(mean),
                 .5f * Length(Sub(lobe.high, lobe.low)),
                 std::clamp(6.f * (1.f - Length(mean)) + 8.f * sinHalf * sinHalf, .0001f, 2.f),
                 float(std::sqrt(lobe.flux) / mass)});
        }
    }
    for (unsigned cell = 0; cell < table.cells.size(); ++cell) {
        auto& range = table.cells[cell];
        range.begin = unsigned(table.entries.size());
        const auto& beams = observations[cell];
        for (auto it = beams.begin(); it != beams.end();) {
            const auto& family = it->first.first;
            const auto begin = unsigned(table.entries.size());
            do {
                const auto& obs = it->second;
                range.total += obs.hits;
                table.entries.push_back(
                    {it->first.second, obs.hits, range.total, obs.direction, obs.curved, obs.anchor});
                if (obs.curved) {
                    // Curved proposals trace actual intersections at each wavelength.
                    // Spend the remaining time on independent camera paths.
                    table.connectionSamples = 1;
                    FitSolarBeam(scene, table.entries.back());
                }
                ++it;
            } while (it != beams.end() && it->first.first == family);
            for (auto i = begin; i < table.entries.size(); ++i) {
                table.entries[i].familyBegin = begin;
                table.entries[i].familyEnd = unsigned(table.entries.size());
            }
        }
        range.count = unsigned(table.entries.size()) - range.begin;
    }
    return table;
}
} // namespace mikudancestudio::rt
