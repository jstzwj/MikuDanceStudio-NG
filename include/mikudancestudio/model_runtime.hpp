#pragma once
#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/cpu_model_state.hpp"
#include "mikudancestudio/cpu_morph.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include "mikudancestudio/vpd_format.hpp"
#include <memory>
#include <string>
#include <utility>

namespace mikudancestudio::runtime {
inline constexpr const char* SupportedCapabilities[]{"pmd-runtime",
                                                     "pmx-2.0-utf16le",
                                                     "basic-bone-hierarchy",
                                                     "cp932-motion-name-decoding",
                                                     "vmd-model-and-ik-tracks",
                                                     "vpd-pose",
                                                     "integer-frame-seek",
                                                     "bdef1",
                                                     "bdef2",
                                                     "bdef4",
                                                     "sdef",
                                                     "vertex-morph",
                                                     "bone-group-uv-material-morph",
                                                     "append-or-fixed-axis-bones",
                                                     "scene-ik-physics",
                                                     "pmm-camera-light-shadow-gravity",
                                                     "external-parent",
                                                     "static-x-text-binary-mszip"};
inline constexpr const char* UnsupportedCapabilities[]{
    "qdef", "pmx-2.1", "pmx-utf8", "animated-or-framed-x", "rendering", "mme"};
// ModelInstance is a kinematic host; SceneRuntime owns the shared Bullet world,
// playback state and inter-model bindings. Unsupported features fail at import.
struct ModelDisplayEntry {
    bool morph = false;
    std::uint32_t index = 0;
};
struct ModelDisplayGroup {
    // Stable roles: 0=root, 1=display/IK, 2=facial, 3=source-defined group.
    unsigned role = 3;
    std::array<std::string, 2> names;
    std::vector<ModelDisplayEntry> entries;
};
struct BoneEditingInfo {
    cpu_bone::BoneType type = cpu_bone::BoneType::RotateMove;
    std::uint16_t flags = 0;
    bool hasRigidBody = false;
    int tailBone = -1;
    cpu_math::Vec3 tailPosition{}; // Absolute rest-space PMX tail endpoint.
};
class ModelResource final {
public:
    static bool Create(const format::ModelDocument&, std::shared_ptr<const ModelResource>&,
                       std::string& reason);
    const format::PmxDocument& Document() const { return document_; }
    const std::vector<std::string>& BoneNames() const { return boneNames_; }
    const std::vector<std::string>& MorphNames() const { return morphNames_; }
    const std::vector<ModelDisplayGroup>& DisplayGroups() const { return displayGroups_; }
    const std::vector<BoneEditingInfo>& EditingBones() const { return editingBones_; }
    const std::vector<cpu_model::IkChain>& EditingIkChains() const { return chains_; }
    std::uint32_t DisplayRootBone() const { return displayRoot_; }
    std::uint32_t CameraCenterBone() const { return cameraCenter_; }
    std::vector<std::int32_t> IkBoneIndices() const {
        std::vector<std::int32_t> result;
        for (const auto& chain : chains_)
            result.push_back(chain.boneIndex);
        return result;
    }
    format::ModelKind SourceKind() const { return sourceKind_; }
    const format::PmdDocument* PmdSource() const { return pmdSource_.get(); }
    const std::array<std::array<char, 100>, 10>& PmdToonNames() const { return pmdToonNames_; }

private:
    friend class ModelInstance;
    friend class MotionClip;
    friend class ModelTimeline;
    friend class ModelEvaluation;
    format::PmxDocument document_;
    std::shared_ptr<const format::PmdDocument> pmdSource_;
    format::ModelKind sourceKind_ = format::ModelKind::Pmx;
    std::array<std::array<char, 100>, 10> pmdToonNames_{};
    std::vector<cpu_model::Bone> skeleton_;
    std::vector<cpu_model::IkChain> chains_;
    std::vector<std::string> boneNames_, morphNames_;
    std::vector<ModelDisplayGroup> displayGroups_;
    std::vector<BoneEditingInfo> editingBones_;
    std::uint32_t displayRoot_ = 0;
    std::uint32_t cameraCenter_ = 0;
    std::vector<std::size_t> order_;
    std::vector<int> layers_;
    ModelResource() = default;
};
class MotionClip final {
public:
    static bool Create(std::shared_ptr<const ModelResource>, const format::VmdDocument&,
                       std::shared_ptr<const MotionClip>&, std::string& reason);
    static bool Create(std::shared_ptr<const ModelResource>, const format::VpdDocument&,
                       std::shared_ptr<const MotionClip>&, std::string& reason,
                       std::vector<std::size_t>* matchedBones = nullptr);
    const std::vector<std::string>& Warnings() const { return warnings_; }
    const std::vector<std::vector<format::PmmBoneKey>>& BoneTracks() const { return bones_; }
    const std::vector<std::vector<format::VmdMorphKey>>& MorphTracks() const { return morphs_; }
    const std::vector<format::PmmDisplayKey>& DisplayTrack() const { return displays_; }

private:
    friend class ModelInstance;
    friend class ModelTimeline;
    std::shared_ptr<const ModelResource> resource_;
    std::vector<std::vector<format::PmmBoneKey>> bones_;
    std::vector<std::vector<format::VmdMorphKey>> morphs_;
    std::vector<std::string> warnings_;
    std::vector<format::PmmDisplayKey> displays_;
    MotionClip() = default;
};
struct BonePose {
    cpu_math::Vec3 translation{}, worldPosition{};
    cpu_math::Quaternion rotation{0, 0, 0, 1};
    cpu_math::Matrix local{}, skin{};
    cpu_math::Matrix world{}; // Published parent-space basis for editor transforms.
};
struct VertexPose {
    cpu_math::Vec3 position{}, normal{};
    std::array<float, 2> uv{};
    std::array<std::array<float, 4>, 4> additionalUv{};
};
struct MaterialPose {
    format::MaterialData material;
    std::array<float, 4> textureTint{1, 1, 1, 1}, sphereTint{1, 1, 1, 1}, toonTint{1, 1, 1, 1};
    // Separate additive/multiplicative pools preserve the FX9 pixel formula.
    std::array<float, 4> textureAdd{}, sphereAdd{}, toonAdd{};
};
struct ModelSnapshot {
    // Process-unique publication identity. Frame numbers alone cannot identify
    // edited/paused poses or a replacement ModelInstance at the same frame.
    std::uint64_t publication = 0;
    std::uint32_t frame = 0;
    std::vector<BonePose> bones;
    std::vector<float> morphWeights;
    std::vector<VertexPose> vertices;
    std::vector<MaterialPose> materials;
};
// One unpublished CPU evaluation. A scene can solve all models before physics,
// synchronize one shared world, then solve after physics and publish once.
class ModelEvaluation {
public:
    cpu_model::Model View();
    const std::shared_ptr<const ModelResource>& Resource() const { return resource_; }
    bool SetBindings(const std::vector<cpu_model::Binding>&, std::string&);
    bool SetIk(const std::vector<std::uint8_t>&, std::string&);
    bool Solve(bool afterPhysics, cpu_model::Model* const* slots, int physicsMode,
               std::string& reason);
    bool Finish(std::string& reason);
    std::vector<cpu_model::Bone>& Bones() { return bones_; }
    const ModelSnapshot& Snapshot() const { return snapshot_; }

private:
    friend class ModelInstance;
    std::shared_ptr<const ModelResource> resource_;
    ModelSnapshot snapshot_;
    std::vector<cpu_model::Bone> bones_;
    std::vector<cpu_model::IkChain> chains_;
    std::vector<cpu_model::Binding> bindings_;
    std::vector<format::PmxVertexData> vertices_;
    std::vector<std::array<float, 7>> morphPose_;
    std::vector<cpu_deform::BoneMorphState> boneMorphs_;
    std::vector<cpu_deform::MaterialPool> additive_, multiplicative_;
    bool prepared_ = false, beforeSolved_ = false, afterSolved_ = false, finished_ = false;
    bool Initialize(std::string& reason);
};
class ModelInstance final {
public:
    explicit ModelInstance(std::shared_ptr<const ModelResource> resource)
        : resource_(std::move(resource)) {}
    // Binding checks resource identity. Failed binding/seek preserves old state.
    bool BindMotion(std::shared_ptr<const MotionClip>, std::string& reason);
    bool Seek(std::uint32_t frame, std::string& reason);
    bool Prepare(std::uint32_t frame, ModelEvaluation&, std::string& reason) const;
    bool PreparePose(std::uint32_t frame, const std::vector<format::PmmEvaluatedBone>&,
                     const std::vector<float>& morphs, ModelEvaluation&, std::string& reason) const;
    // Reuses caller-owned unpublished storage. On rejection the scratch is
    // invalidated; the instance's published snapshot always remains untouched.
    bool PreparePoseReusing(std::uint32_t frame, const std::vector<format::PmmEvaluatedBone>&,
                            const std::vector<float>& morphs, ModelEvaluation& scratch,
                            std::string& reason) const;
    bool Publish(ModelEvaluation&&, std::string& reason);
    const ModelSnapshot& Snapshot() const { return snapshot_; }

private:
    friend class SceneRuntime;
    std::shared_ptr<const ModelResource> resource_;
    std::shared_ptr<const MotionClip> motion_;
    ModelSnapshot snapshot_;
};
}
