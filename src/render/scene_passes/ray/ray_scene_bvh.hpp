#pragma once
// Minimal binary BVH over an indexed triangle mesh, used by the scheme-3 path
// tracer when the device has no inline ray query. The layout matches what
// ray_pt_passes.hlsl walks in its MDS_RAY_QUERY-less branch:
//
//   node i: [3*i + 0] = (min.xyz, left child index or first triangle as uint bits)
//           [3*i + 1] = (max.xyz, right child index or triangle count as uint bits)
//           [3*i + 2] = (leaf flag, 0, 0, 0)
//   triangle ids follow the nodes, one id per float4 (low word).
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace mikudancestudio::ray {

struct SceneBvh {
    // float4 stream: nodes first, then one float4 per triangle id.
    std::vector<float> data;
    std::uint32_t nodeCount = 0;
    std::uint32_t triangleIdOffset = 0; // in float4 units
};

namespace detail {

struct BvhBuildNode {
    float min[3]{};
    float max[3]{};
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    bool leaf = false;
};

struct BvhBuildState {
    const std::vector<float>& positions;
    const std::vector<std::uint32_t>& indices;
    std::vector<std::uint32_t> order;
    std::vector<BvhBuildNode> nodes;
    std::vector<std::uint32_t> triangleIds;

    void TriangleBounds(std::uint32_t triangle, float* outMin, float* outMax) const {
        const std::uint32_t i0 = indices[triangle * 3 + 0];
        const std::uint32_t i1 = indices[triangle * 3 + 1];
        const std::uint32_t i2 = indices[triangle * 3 + 2];
        for (int axis = 0; axis < 3; ++axis) {
            const float a = positions[i0 * 3 + axis];
            const float b = positions[i1 * 3 + axis];
            const float c = positions[i2 * 3 + axis];
            outMin[axis] = std::min(a, std::min(b, c));
            outMax[axis] = std::max(a, std::max(b, c));
        }
    }

    std::uint32_t Build(std::uint32_t begin, std::uint32_t end) {
        const std::uint32_t index = std::uint32_t(nodes.size());
        nodes.emplace_back();
        float boundsMin[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                              std::numeric_limits<float>::max()};
        float boundsMax[3] = {-std::numeric_limits<float>::max(),
                              -std::numeric_limits<float>::max(),
                              -std::numeric_limits<float>::max()};
        float centroidMin[3] = {std::numeric_limits<float>::max(),
                                std::numeric_limits<float>::max(),
                                std::numeric_limits<float>::max()};
        float centroidMax[3] = {-std::numeric_limits<float>::max(),
                                -std::numeric_limits<float>::max(),
                                -std::numeric_limits<float>::max()};
        for (std::uint32_t i = begin; i < end; ++i) {
            float triMin[3], triMax[3];
            TriangleBounds(order[i], triMin, triMax);
            for (int axis = 0; axis < 3; ++axis) {
                boundsMin[axis] = std::min(boundsMin[axis], triMin[axis]);
                boundsMax[axis] = std::max(boundsMax[axis], triMax[axis]);
                centroidMin[axis] =
                    std::min(centroidMin[axis], 0.5f * (triMin[axis] + triMax[axis]));
                centroidMax[axis] =
                    std::max(centroidMax[axis], 0.5f * (triMin[axis] + triMax[axis]));
            }
        }
        BvhBuildNode& node = nodes[index];
        for (int axis = 0; axis < 3; ++axis) {
            node.min[axis] = boundsMin[axis];
            node.max[axis] = boundsMax[axis];
        }
        const std::uint32_t count = end - begin;
        if (count <= 4) {
            node.leaf = true;
            node.left = std::uint32_t(triangleIds.size());
            node.right = count;
            for (std::uint32_t i = begin; i < end; ++i)
                triangleIds.push_back(order[i]);
            return index;
        }
        int axis = 0;
        for (int candidate = 1; candidate < 3; ++candidate)
            if (centroidMax[candidate] - centroidMin[candidate] >
                centroidMax[axis] - centroidMin[axis])
                axis = candidate;
        const std::uint32_t mid = begin + count / 2;
        std::nth_element(order.begin() + begin, order.begin() + mid, order.begin() + end,
                         [&](std::uint32_t a, std::uint32_t b) {
                             float aMin[3], aMax[3], bMin[3], bMax[3];
                             TriangleBounds(a, aMin, aMax);
                             TriangleBounds(b, bMin, bMax);
                             return 0.5f * (aMin[axis] + aMax[axis]) <
                                    0.5f * (bMin[axis] + bMax[axis]);
                         });
        node.left = Build(begin, mid);
        node.right = Build(mid, end);
        return index;
    }
};

} // namespace detail

inline SceneBvh BuildSceneBvh(const std::vector<float>& positions,
                              const std::vector<std::uint32_t>& indices) {
    SceneBvh result;
    const std::size_t triangleCount = indices.size() / 3;
    if (triangleCount == 0 || positions.size() < 9)
        return result;
    detail::BvhBuildState state{positions, indices, {}, {}, {}};
    state.order.resize(triangleCount);
    for (std::size_t i = 0; i < triangleCount; ++i)
        state.order[i] = std::uint32_t(i);
    state.nodes.reserve(triangleCount * 2);
    state.Build(0, std::uint32_t(triangleCount));
    result.nodeCount = std::uint32_t(state.nodes.size());
    result.triangleIdOffset = result.nodeCount * 3;
    result.data.reserve(std::size_t(result.triangleIdOffset) * 4 + state.triangleIds.size() * 4);
    const auto writeUint = [&](float value, std::uint32_t bits) {
        (void)value;
        std::uint32_t raw = bits;
        float out;
        std::memcpy(&out, &raw, sizeof(out));
        result.data.push_back(out);
    };
    for (const auto& node : state.nodes) {
        result.data.push_back(node.min[0]);
        result.data.push_back(node.min[1]);
        result.data.push_back(node.min[2]);
        writeUint(0.0f, node.left);
        result.data.push_back(node.max[0]);
        result.data.push_back(node.max[1]);
        result.data.push_back(node.max[2]);
        writeUint(0.0f, node.right);
        result.data.push_back(node.leaf ? 1.0f : 0.0f);
        result.data.push_back(0.0f);
        result.data.push_back(0.0f);
        result.data.push_back(0.0f);
    }
    for (std::uint32_t id : state.triangleIds) {
        writeUint(0.0f, id);
        result.data.push_back(0.0f);
        result.data.push_back(0.0f);
        result.data.push_back(0.0f);
    }
    return result;
}

} // namespace mikudancestudio::ray
