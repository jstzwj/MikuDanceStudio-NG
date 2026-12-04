#pragma once

#include "mikudancestudio/cpu_bone_types.hpp"
#include "mikudancestudio/model_sections.hpp"
#include <algorithm>

namespace mikudancestudio::legacy_model {
inline bool Index(std::int32_t index, std::uint32_t count) {
    return index >= 0 && static_cast<std::uint32_t>(index) < count;
}
inline bool OptionalIndex(std::int32_t index, std::uint32_t count) {
    return index == -1 || Index(index, count);
}
inline bool PmdBoneReferences(const format::BoneData& bone, std::uint32_t count) {
    using cpu_bone::BoneType;
    const auto type = static_cast<BoneType>(bone.type);
    // Co-rotate uses tailBone as the source and tailIdx as a percentage.
    // UnderIk also uses tailBone when the fixed-axis twist correction is on.
    const bool needsTail =
        type == BoneType::CoRotate || type == BoneType::FixedAxis ||
        (type == BoneType::UnderIk && (bone.flags & cpu_bone::kBoneFlagFixedAxis) != 0);
    // RotateGrant and UnderIk both dereference tailIdx as a bone index.
    const bool needsTailIndex = type == BoneType::RotateGrant || type == BoneType::UnderIk;
    return OptionalIndex(bone.parent, count) &&
           (needsTail ? Index(bone.tailBone, count) : OptionalIndex(bone.tailBone, count)) &&
           (!needsTailIndex || Index(bone.tailIdx, count));
}
inline bool PmdIkReferences(const format::PmdIkData& ik, std::uint32_t count) {
    return Index(ik.boneIndex, count) && Index(ik.targetBone, count) &&
           std::all_of(ik.links.begin(), ik.links.end(),
                       [count](auto i) { return Index(i, count); });
}
inline bool PmxBoneReferences(const format::BoneData& bone, std::uint32_t count) {
    return OptionalIndex(bone.parent, count) &&
           (!(bone.flags & cpu_bone::kBoneFlagTailIsBone) || OptionalIndex(bone.tailBone, count)) &&
           (!(bone.flags & cpu_bone::kBoneFlagInheritMask) || Index(bone.tailIdx, count)) &&
           (!(bone.flags & cpu_bone::kBoneFlagIk) ||
            (Index(bone.ikTarget, count) && bone.ikLinks.size() <= UINT8_MAX &&
             std::all_of(bone.ikLinks.begin(), bone.ikLinks.end(),
                         [count](const auto& link) { return Index(link.boneIndex, count); })));
}
} // namespace mikudancestudio::legacy_model
