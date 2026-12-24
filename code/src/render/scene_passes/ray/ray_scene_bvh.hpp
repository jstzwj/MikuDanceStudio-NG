#pragma once
// Minimal binary BVH over an indexed triangle mesh, used by the RayPT path
// tracer when the device has no inline ray query. The layout matches what
// ray_pt_passes.hlsl walks in its MDS_RAY_QUERY-less branch:
//
//   node i: [2*i + 0] = (min.xyz, first triangle or subtree end as uint bits)
//           [2*i + 1] = (max.xyz, triangle count as uint bits, zero for interiors)
// Nodes are in preorder. The first child follows its parent; on a miss skip
// directly to the first node after the subtree, without a per-ray stack.
//   triangle records follow the nodes, packed as uint4(id, i0, i1, i2).
//   RayPT reads the id. Hybrid traversal also uses the three vertex indices.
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
    std::uint32_t firstOrEnd = 0;
    std::uint32_t count = 0;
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

    void Build(std::uint32_t begin, std::uint32_t end) {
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
            node.firstOrEnd = std::uint32_t(triangleIds.size());
            node.count = count;
            for (std::uint32_t i = begin; i < end; ++i)
                triangleIds.push_back(order[i]);
            return;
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
        // Preserve the previous LIFO traversal's right-before-left tie breaking.
        Build(mid, end);
        Build(begin, mid);
        nodes[index].firstOrEnd = std::uint32_t(nodes.size());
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
    result.triangleIdOffset = result.nodeCount * 2;
    result.data.reserve(std::size_t(result.triangleIdOffset) * 4 + state.triangleIds.size() * 4);
    const auto writeUint = [&](std::uint32_t bits) {
        result.data.emplace_back();
        std::memcpy(&result.data.back(), &bits, sizeof(bits));
    };
    for (const auto& node : state.nodes) {
        result.data.push_back(node.min[0]);
        result.data.push_back(node.min[1]);
        result.data.push_back(node.min[2]);
        writeUint(node.firstOrEnd);
        result.data.push_back(node.max[0]);
        result.data.push_back(node.max[1]);
        result.data.push_back(node.max[2]);
        writeUint(node.count);
    }
    for (std::uint32_t id : state.triangleIds) {
        writeUint(id);
        for (std::size_t corner = 0; corner < 3; ++corner)
            writeUint(indices[std::size_t(id) * 3 + corner]);
    }
    return result;
}

// The triangle order and escape indices stay fixed while vertices deform.
// Reverse preorder visits both children before their parent. The first child's
// escape index (or its immediate successor for a leaf) locates its sibling.
inline void RefitSceneBvh(SceneBvh& tree, const std::vector<float>& positions,
                          const std::vector<std::uint32_t>& indices) {
    const auto readUint = [](const float& word) {
        std::uint32_t value;
        std::memcpy(&value, &word, sizeof(value));
        return value;
    };
    const detail::BvhBuildState mesh{positions, indices, {}, {}, {}};
    const float* triangleIds = tree.data.data() + tree.triangleIdOffset * 4u;
    for (std::uint32_t i = tree.nodeCount; i > 0; --i) {
        float* node = tree.data.data() + (i - 1u) * 8u;
        const auto count = readUint(node[7]);
        if (count) {
            const auto first = readUint(node[3]);
            mesh.TriangleBounds(readUint(triangleIds[first * 4u]), node, node + 4);
            for (std::uint32_t t = 1; t < count; ++t) {
                float lo[3], hi[3];
                mesh.TriangleBounds(readUint(triangleIds[(first + t) * 4u]), lo, hi);
                for (int axis = 0; axis < 3; ++axis) {
                    node[axis] = std::min(node[axis], lo[axis]);
                    node[4 + axis] = std::max(node[4 + axis], hi[axis]);
                }
            }
        } else {
            const float* left = node + 8;
            const float* right =
                readUint(left[7]) ? left + 8 : tree.data.data() + readUint(left[3]) * 8u;
            for (int axis = 0; axis < 3; ++axis) {
                node[axis] = std::min(left[axis], right[axis]);
                node[4 + axis] = std::max(left[4 + axis], right[4 + axis]);
            }
        }
    }
}

} // namespace mikudancestudio::ray
