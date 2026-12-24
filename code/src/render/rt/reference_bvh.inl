// Shared CPU intersections for camera transport and light-side training rays.
namespace mikudancestudio::rt::detail {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kMaxDistance = 1.0e30f;

inline Float3 Add(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
inline Float3 Sub(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
inline Float3 Mul(const Float3& a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
inline Float3 Mul(const Float3& a, const Float3& b) {
    return {a[0] * b[0], a[1] * b[1], a[2] * b[2]};
}
inline Float3 Div(const Float3& a, float s) {
    const float inv = 1.0f / s;
    return {a[0] * inv, a[1] * inv, a[2] * inv};
}
inline float Dot(const Float3& a, const Float3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Float3 Cross(const Float3& a, const Float3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline float Length(const Float3& a) {
    return std::sqrt(Dot(a, a));
}
inline Float3 Normalize(const Float3& a) {
    const float len = Length(a);
    return len > 1e-20f ? Div(a, len) : Float3{0.0f, 0.0f, 0.0f};
}
inline Float3 Lerp(const Float3& a, const Float3& b, float t) {
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}
inline float MaxComponent(const Float3& a) {
    return (std::max)(a[0], (std::max)(a[1], a[2]));
}
inline float Clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}
inline float Saturate(float v) {
    return Clamp01(v);
}

// Wang hash / random unit vector, identical to the reference _Utils.hlsl.
inline std::uint32_t WangHash(std::uint32_t& seed) {
    seed = (seed ^ 61u) ^ (seed >> 16);
    seed *= 9u;
    seed ^= seed >> 4;
    seed *= 0x27d4eb2du;
    seed ^= seed >> 15;
    return seed;
}
inline float Random01(std::uint32_t& seed) {
    return float(WangHash(seed) >> 8) * (1.f / 16777216.f);
}
inline Float3 Reflect(const Float3& incident, const Float3& normal) {
    return Sub(incident, Mul(normal, 2.0f * Dot(incident, normal)));
}
inline Float3 Refract(const Float3& incident, const Float3& normal, float eta) {
    const float cosI = -Dot(normal, incident);
    const float sinT2 = eta * eta * (1.0f - cosI * cosI);
    if (sinT2 >= 1.0f)
        return {0.0f, 0.0f, 0.0f};
    return Add(Mul(incident, eta), Mul(normal, eta * cosI - std::sqrt(1.0f - sinT2)));
}

struct Ray {
    Float3 origin;
    Float3 direction;
};

struct Hit {
    float t = kMaxDistance;
    std::uint32_t triangle = 0;
    float u = 0.0f, v = 0.0f;
};

struct BvhNode {
    Float3 boundsMin{};
    Float3 boundsMax{};
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    std::uint32_t start = 0;
    std::uint32_t count = 0;
};

class Bvh {
public:
    void Build(const RtScene& scene) {
        scene_ = &scene;
        const auto& triangles = scene.triangles;
        triangles_ = &triangles;
        order_.resize(triangles.size());
        for (std::uint32_t i = 0; i < order_.size(); ++i)
            order_[i] = i;
        centroids_.resize(triangles.size());
        boundsMin_.resize(triangles.size());
        boundsMax_.resize(triangles.size());
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            const auto& t = triangles[i];
            Float3 lo = t.position[0], hi = t.position[0];
            for (int k = 1; k < 3; ++k)
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], t.position[k][c]);
                    hi[c] = (std::max)(hi[c], t.position[k][c]);
                }
            boundsMin_[i] = lo;
            boundsMax_[i] = hi;
            centroids_[i] = Mul(Add(lo, hi), 0.5f);
        }
        nodes_.clear();
        nodes_.reserve(triangles.size() * 2 + 1);
        if (!triangles.empty())
            BuildNode(0, std::uint32_t(triangles.size()));
    }

    bool Empty() const { return triangles_ == nullptr || triangles_->empty(); }

    bool Intersect(const Ray& ray, Hit& hit, std::uint32_t seed = 0,
                   bool cameraLayers = false) const {
        if (nodes_.empty())
            return false;
        float best = hit.t;
        std::uint32_t stack[96];
        int top = 0;
        stack[top++] = 0;
        const Float3 inv{
            ray.direction[0] != 0.0f ? 1.0f / ray.direction[0] : 1e30f,
            ray.direction[1] != 0.0f ? 1.0f / ray.direction[1] : 1e30f,
            ray.direction[2] != 0.0f ? 1.0f / ray.direction[2] : 1e30f,
        };
        bool any = false;
        while (top > 0) {
            const BvhNode& node = nodes_[stack[--top]];
            if (!SlabTest(node, ray, inv, best))
                continue;
            if (node.count == 0) {
                if (top + 2 <= 96) {
                    stack[top++] = node.left;
                    stack[top++] = node.right;
                }
                continue;
            }
            for (std::uint32_t i = 0; i < node.count; ++i) {
                const std::uint32_t index = order_[node.start + i];
                float t = 0.0f, u = 0.0f, v = 0.0f;
                if (TriangleIntersect(ray, (*triangles_)[index], t, u, v) && t > 1e-5f &&
                    t < best && Covered(index, u, v, seed, cameraLayers)) {
                    best = t;
                    hit.t = t;
                    hit.triangle = index;
                    hit.u = u;
                    hit.v = v;
                    any = true;
                }
            }
        }
        return any;
    }

    float Coverage(std::uint32_t index, float u, float v) const {
        const auto& tri = (*triangles_)[index];
        const auto& mat = scene_->materials[tri.material];
        float coverage = mat.opacity;
        if (mat.texture >= 0 && std::size_t(mat.texture) < scene_->textures.size()) {
            const auto& tex = scene_->textures[mat.texture];
            if (tex.width && tex.height &&
                tex.rgba.size() / 4 >= std::size_t(tex.width) * tex.height) {
                auto coord = [&](int c, unsigned size) {
                    const float uv =
                        tri.uv[0][c] * (1.f - u - v) + tri.uv[1][c] * u + tri.uv[2][c] * v;
                    return std::isfinite(uv)
                               ? std::min(size - 1, unsigned((uv - std::floor(uv)) * size))
                               : 0u;
                };
                const auto pixel =
                    std::size_t(coord(1, tex.height)) * tex.width + coord(0, tex.width);
                coverage *= tex.rgba[pixel * 4 + 3] / 255.f;
            }
        }
        return Saturate(coverage);
    }

private:
    bool Covered(std::uint32_t index, float u, float v, std::uint32_t seed,
                 bool cameraLayers) const {
        if (scene_->materials[(*triangles_)[index].material].additive)
            return cameraLayers;
        const float coverage = Coverage(index, u, v);
        if (coverage >= 1.f)
            return true;
        seed ^= index * 0x9e3779b9u;
        return Random01(seed) < coverage;
    }

    static bool SlabTest(const BvhNode& node, const Ray& ray, const Float3& inv, float maxT) {
        float tmin = 0.0f, tmax = maxT;
        for (int c = 0; c < 3; ++c) {
            float t0 = (node.boundsMin[c] - ray.origin[c]) * inv[c];
            float t1 = (node.boundsMax[c] - ray.origin[c]) * inv[c];
            if (t0 > t1)
                std::swap(t0, t1);
            tmin = (std::max)(tmin, t0);
            tmax = (std::min)(tmax, t1);
            if (tmax < tmin)
                return false;
        }
        return true;
    }

    static bool TriangleIntersect(const Ray& ray, const RtTriangle& tri, float& t, float& u,
                                  float& v) {
        const Float3& p0 = tri.position[0];
        const Float3 e1 = Sub(tri.position[1], p0);
        const Float3 e2 = Sub(tri.position[2], p0);
        const Float3 pvec = Cross(ray.direction, e2);
        const float det = Dot(e1, pvec);
        if (std::abs(det) < 1e-12f)
            return false;
        const float invDet = 1.0f / det;
        const Float3 tvec = Sub(ray.origin, p0);
        u = Dot(tvec, pvec) * invDet;
        if (u < -1e-6f || u > 1.0f + 1e-6f)
            return false;
        const Float3 qvec = Cross(tvec, e1);
        v = Dot(ray.direction, qvec) * invDet;
        if (v < -1e-6f || u + v > 1.0f + 1e-6f)
            return false;
        t = Dot(e2, qvec) * invDet;
        return true;
    }

    std::uint32_t BuildNode(std::uint32_t start, std::uint32_t count) {
        const std::uint32_t index = std::uint32_t(nodes_.size());
        nodes_.emplace_back();
        Float3 lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::max()};
        Float3 hi{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                  -std::numeric_limits<float>::max()};
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t tri = order_[start + i];
            for (int c = 0; c < 3; ++c) {
                lo[c] = (std::min)(lo[c], boundsMin_[tri][c]);
                hi[c] = (std::max)(hi[c], boundsMax_[tri][c]);
            }
        }
        nodes_[index].boundsMin = lo;
        nodes_[index].boundsMax = hi;
        if (count <= 4) {
            nodes_[index].start = start;
            nodes_[index].count = count;
            return index;
        }
        Float3 cmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                    std::numeric_limits<float>::max()};
        Float3 cmax{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                    -std::numeric_limits<float>::max()};
        for (std::uint32_t i = 0; i < count; ++i) {
            const Float3& c = centroids_[order_[start + i]];
            for (int k = 0; k < 3; ++k) {
                cmin[k] = (std::min)(cmin[k], c[k]);
                cmax[k] = (std::max)(cmax[k], c[k]);
            }
        }
        int axis = 0;
        if (cmax[1] - cmin[1] > cmax[axis] - cmin[axis])
            axis = 1;
        if (cmax[2] - cmin[2] > cmax[axis] - cmin[axis])
            axis = 2;
        const std::uint32_t mid = count / 2;
        std::nth_element(order_.begin() + start, order_.begin() + start + mid,
                         order_.begin() + start + count, [&](std::uint32_t a, std::uint32_t b) {
                             return centroids_[a][axis] < centroids_[b][axis];
                         });
        const std::uint32_t left = BuildNode(start, mid);
        const std::uint32_t right = BuildNode(start + mid, count - mid);
        nodes_[index].left = left;
        nodes_[index].right = right;
        nodes_[index].count = 0;
        return index;
    }

    const RtScene* scene_ = nullptr;
    const std::vector<RtTriangle>* triangles_ = nullptr;
    std::vector<std::uint32_t> order_;
    std::vector<Float3> centroids_, boundsMin_, boundsMax_;
    std::vector<BvhNode> nodes_;
};

} // namespace mikudancestudio::rt::detail
