#include "mikudancestudio/scene_session.hpp"
#include "mikudancestudio/pmm_edit.hpp"
#include "mikudancestudio/gravity_registration.hpp"
#include "mikudancestudio/bone_key_selection.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace mikudancestudio::format {
namespace {
struct Bytes {
    std::vector<std::uint8_t> data;
    std::size_t offset = 0;
};
int ReadBytes(void* context, void* destination, std::size_t length) {
    auto& bytes = *static_cast<Bytes*>(context);
    const auto count = std::min(length, bytes.data.size() - bytes.offset);
    if (count)
        std::memcpy(destination, bytes.data.data() + bytes.offset, count);
    bytes.offset += count;
    return static_cast<int>(count);
}
bool AppendBytes(void* context, const void* source, std::size_t length) {
    auto& bytes = *static_cast<Bytes*>(context);
    const auto* first = static_cast<const std::uint8_t*>(source);
    bytes.data.insert(bytes.data.end(), first, first + length);
    return true;
}
bool PmdLayout(const ModelDocument& model, PmmModelLayout& layout) {
    if (model.kind != ModelKind::Pmd)
        return false;
    layout.boneCount = static_cast<std::uint32_t>(model.pmd.bones.size());
    layout.morphCount = static_cast<std::uint32_t>(model.pmd.morphs.size());
    layout.ikCount = static_cast<std::uint32_t>(model.pmd.ikChains.size());
    return true;
}
struct ModelResolver {
    ResolveSceneModel resolve = nullptr;
    void* context = nullptr;
    std::vector<std::pair<std::uint8_t, ModelDocument>> loaded;
};
bool ResolveV1(void* context, std::uint8_t slot, const std::array<char, 20>&,
               const std::array<char, 256>& path, PmmModelLayout& layout) {
    auto& resolver = *static_cast<ModelResolver*>(context);
    if (!resolver.resolve)
        return false;
    ModelDocument model;
    if (!resolver.resolve(resolver.context, slot, path, model) || !PmdLayout(model, layout))
        return false;
    resolver.loaded.emplace_back(slot, std::move(model));
    return true;
}
bool ResolveStoredV1(void* context, std::uint8_t slot, const std::array<char, 20>&,
                     const std::array<char, 256>&, PmmModelLayout& layout) {
    const auto& session = *static_cast<const SceneSession*>(context);
    const auto& scene = session.Document();
    const auto& models = session.Models();
    for (std::size_t i = 0; i < scene.models.size(); ++i)
        if (scene.models[i].slot == slot && models[i])
            return PmdLayout(*models[i], layout);
    return false;
}
PmmSceneEvaluation CurrentPose(const PmmSceneDocument& scene) {
    PmmSceneEvaluation pose;
    pose.frame = static_cast<std::uint32_t>(scene.timeline.currentFrame);
    pose.lightState = scene.lightState;
    pose.selfShadowMode = scene.selfShadowMode;
    pose.selfShadowDistance = scene.physicsInterval;
    pose.gravity = {scene.physics.gravityNoiseEnabled, scene.physics.gravityNoise,
                    scene.physics.gravityMagnitude, scene.physics.gravityDirection};
    std::copy_n(scene.cameraState.begin(), 3, pose.camera.position.begin());
    std::copy_n(scene.cameraState.begin() + 6, 3, pose.camera.rotation.begin());
    pose.camera.distance = scene.cameraState[5];
    pose.camera.fov = scene.envelope.settings.cameraFov;
    pose.camera.perspective = scene.cameraPerspective;
    if (scene.envelope.header.version == PmmVersion::V2) {
        pose.camera.parentModel = scene.appearance.cameraParentModel;
        pose.camera.parentBone = scene.appearance.cameraParentBone;
    } else if (!scene.cameraKeys.dense.empty()) {
        pose.camera.parentModel = scene.cameraKeys.dense[0].parentModel;
        pose.camera.parentBone = scene.cameraKeys.dense[0].parentBone;
    }
    pose.accessories.reserve(scene.accessories.size());
    for (const auto& accessory : scene.accessories) {
        PmmEvaluatedAccessory value;
        value.slot = accessory.slot;
        value.visible = accessory.state.visible;
        value.shadowEnabled = accessory.state.shadowEnabled;
        value.opacity = accessory.state.opacity;
        value.scale = accessory.state.scale;
        value.parentModel = accessory.state.parentModel;
        value.parentBone = accessory.state.parentBone;
        value.position = accessory.state.position;
        value.rotation = accessory.state.rotation;
        pose.accessories.push_back(value);
    }
    pose.models.reserve(scene.models.size());
    for (const auto& model : scene.models) {
        PmmEvaluatedModel evaluated;
        evaluated.slot = model.slot;
        evaluated.visible = model.selection.loadComplete;
        evaluated.morphValues = model.morphPose;
        evaluated.ikEnabled = model.ikPose;
        evaluated.selectors.resize(model.rigidCount);
        for (std::size_t i = 0; i < model.rigidPose.size(); ++i) {
            const auto& saved = model.rigidPose[i].values;
            evaluated.selectors[i] = {saved[2], saved[3], std::uint32_t(saved[0]),
                                      std::uint32_t(saved[1])};
        }
        evaluated.bones.reserve(model.bonePose.size());
        for (const auto& saved : model.bonePose) {
            PmmEvaluatedBone bone;
            std::copy_n(saved.components.begin(), 3, bone.translation.begin());
            std::copy_n(saved.components.begin() + 3, 4, bone.rotation.begin());
            bone.physicsDisabled = saved.flags[0];
            evaluated.bones.push_back(bone);
        }
        pose.models.push_back(std::move(evaluated));
    }
    return pose;
}
void StoreGlobalPose(PmmSceneDocument& scene, const PmmSceneEvaluation& pose) {
    scene.timeline.currentFrame = static_cast<std::int32_t>(pose.frame);
    scene.lightState = pose.lightState;
    scene.selfShadowMode = pose.selfShadowMode;
    scene.physicsInterval = pose.selfShadowDistance;
    scene.physics.gravityNoiseEnabled = pose.gravity.noiseEnabled;
    scene.physics.gravityNoise = pose.gravity.noise;
    scene.physics.gravityMagnitude = pose.gravity.acceleration;
    scene.physics.gravityDirection = pose.gravity.direction;
    std::copy(pose.camera.position.begin(), pose.camera.position.end(), scene.cameraState.begin());
    std::copy(pose.camera.rotation.begin(), pose.camera.rotation.end(),
              scene.cameraState.begin() + 6);
    scene.cameraState[5] = pose.camera.distance;
    scene.cameraPerspective = pose.camera.perspective;
    scene.envelope.settings.cameraFov = pose.camera.fov;
    scene.appearance.cameraParentModel = pose.camera.parentModel;
    scene.appearance.cameraParentBone = pose.camera.parentBone;
    for (std::size_t i = 0; i < scene.accessories.size(); ++i) {
        auto& state = scene.accessories[i].state;
        const auto& value = pose.accessories[i];
        state.visible = value.visible;
        state.shadowEnabled = value.shadowEnabled;
        state.opacity = value.opacity;
        state.scale = value.scale;
        state.parentModel = value.parentModel;
        state.parentBone = value.parentBone;
        state.position = value.position;
        state.rotation = value.rotation;
    }
}
void StorePose(PmmSceneDocument& scene, const PmmSceneEvaluation& pose) {
    StoreGlobalPose(scene, pose);
    for (std::size_t m = 0; m < scene.models.size(); ++m) {
        auto& model = scene.models[m];
        const auto& evaluated = pose.models[m];
        for (std::size_t i = 0; i < model.bonePose.size(); ++i) {
            auto& current = model.bonePose[i];
            const auto& bone = evaluated.bones[i];
            std::copy(bone.translation.begin(), bone.translation.end(), current.components.begin());
            std::copy(bone.rotation.begin(), bone.rotation.end(), current.components.begin() + 3);
            current.flags[0] = bone.physicsDisabled != 0;
        }
        model.morphPose = evaluated.morphValues;
        model.ikPose = evaluated.ikEnabled;
        model.selection.loadComplete = evaluated.visible;
        for (std::size_t i = 0; i < model.rigidPose.size(); ++i) {
            const auto& ref = evaluated.selectors.at(i);
            model.rigidPose[i].values = {std::int32_t(ref.windowStart), std::int32_t(ref.windowEnd),
                                         ref.linkedModel, ref.linkedBone};
        }
    }
}
}

bool SceneSession::Load(ReadPmmBytesResult read, void* readContext, ResolveSceneModel resolveModel,
                        void* modelContext, SceneSession& output) {
    if (!read)
        return false;
    SceneSession candidate;
    ModelResolver resolver{resolveModel, modelContext, {}};
    if (!ReadPmmSceneDocument(read, readContext, ResolveV1, &resolver, candidate.scene_) ||
        candidate.scene_.timeline.currentFrame < 0)
        return false;
    candidate.models_.resize(candidate.scene_.models.size());
    if (candidate.scene_.envelope.header.version == PmmVersion::V1) {
        for (std::size_t i = 0; i < candidate.models_.size(); ++i) {
            const auto slot = candidate.scene_.models[i].slot;
            const auto found =
                std::find_if(resolver.loaded.begin(), resolver.loaded.end(),
                             [slot](const auto& item) { return item.first == slot; });
            if (found == resolver.loaded.end())
                return false;
            candidate.models_[i] = std::move(found->second);
        }
    } else if (resolveModel) {
        for (std::size_t i = 0; i < candidate.models_.size(); ++i) {
            ModelDocument model;
            const auto& source = candidate.scene_.models[i];
            if (!resolveModel(modelContext, source.slot, source.path, model) ||
                model.kind == ModelKind::Unknown)
                return false;
            candidate.models_[i] = std::move(model);
        }
    }
    // Native successful load refreshes the self-shadow panel from its track,
    // independently of the saved master switch. Create() instead retains a
    // session's current unregistered mode through ordinary editing.
    if (!candidate.scene_.selfShadowKeys.dense.empty() &&
        !EvaluatePmmSelfShadowTrack(
            candidate.scene_.selfShadowKeys, unsigned(candidate.scene_.timeline.currentFrame),
            candidate.scene_.selfShadowMode, candidate.scene_.physicsInterval))
        return false;
    candidate.pose_ = CurrentPose(candidate.scene_);
    candidate.loaded_ = true;
    output = std::move(candidate);
    return true;
}

bool SceneSession::Create(const PmmSceneDocument& document, SceneSession& output,
                          std::string& reason) {
    SceneSession next;
    if (!RebuildPmmV2(document, next.scene_, reason))
        return false;
    next.pose_ = CurrentPose(next.scene_);
    next.models_.resize(next.scene_.models.size());
    next.loaded_ = true;
    output = std::move(next);
    return true;
}

bool SceneSession::SetRuntimeAppliedLight(const std::array<float, 6>& light) {
    if (!loaded_)
        return false;
    for (auto value : light)
        if (!std::isfinite(value))
            return false;
    runtimeAppliedLight_ = light;
    return true;
}
bool SceneSession::SetRuntimeAppliedCamera(const PmmEvaluatedCamera& camera) {
    if (!loaded_ || !std::isfinite(camera.distance) || !std::isfinite(camera.fov) ||
        camera.perspective > 1)
        return false;
    for (auto value : camera.position)
        if (!std::isfinite(value))
            return false;
    for (auto value : camera.rotation)
        if (!std::isfinite(value))
            return false;
    runtimeAppliedCamera_ = camera;
    return true;
}

bool SceneSession::SetViewCamera(const PmmEvaluatedCamera& camera,
                                 const std::array<float, 2>& offsets) {
    if (!loaded_ || !std::isfinite(camera.distance) || !std::isfinite(camera.fov) ||
        camera.fov < 1 || camera.fov > 179 || camera.perspective > 1 || camera.parentModel < -1 ||
        camera.parentModel > 254 ||
        !std::all_of(camera.position.begin(), camera.position.end(),
                     [](float v) { return std::isfinite(v); }) ||
        !std::all_of(camera.rotation.begin(), camera.rotation.end(),
                     [](float v) { return std::isfinite(v); }) ||
        !std::isfinite(offsets[0]) || !std::isfinite(offsets[1]))
        return false;
    if (camera.parentModel >= 0) {
        const auto model =
            std::find_if(scene_.models.begin(), scene_.models.end(),
                         [&](const auto& m) { return m.slot == camera.parentModel; });
        if (model == scene_.models.end() || camera.parentBone < -1 ||
            std::size_t(std::max(0, camera.parentBone)) >= model->bonePose.size())
            return false;
    }
    pose_.camera = camera;
    if (playing_)
        playback_.pose.camera = camera;
    std::copy(camera.position.begin(), camera.position.end(), scene_.cameraState.begin());
    std::copy(camera.rotation.begin(), camera.rotation.end(), scene_.cameraState.begin() + 6);
    std::copy(offsets.begin(), offsets.end(), scene_.cameraState.begin() + 3);
    scene_.cameraState[5] = camera.distance;
    scene_.envelope.settings.cameraFov = camera.fov;
    scene_.cameraPerspective = camera.perspective;
    scene_.appearance.cameraParentModel = camera.parentModel;
    scene_.appearance.cameraParentBone = camera.parentBone;
    return true;
}

bool SceneSession::SetPicturePlacement(std::int32_t x, std::int32_t y, float scale) {
    if (!loaded_ || !std::isfinite(scale))
        return false;
    scene_.picture.offsetX = x;
    scene_.picture.offsetY = y;
    scene_.picture.scale = scale;
    return true;
}
bool SceneSession::SetViewBasis(const std::array<float, 16>& basis, bool suppressed) {
    if (!loaded_ ||
        !std::all_of(basis.begin(), basis.end(), [](float v) { return std::isfinite(v); }))
        return false;
    scene_.appearance.cameraAttachmentBasis = basis;
    scene_.appearance.suppressCameraTransform = suppressed;
    return true;
}
bool SceneSession::SetFollowCamera(bool enabled, const PmmEvaluatedCamera& camera,
                                   const std::array<float, 2>& offsets,
                                   const std::array<float, 16>& basis, bool suppressed) {
    PmmViewRefresh refresh;
    refresh.camera = camera;
    refresh.offsets = offsets;
    refresh.basis = basis;
    refresh.suppressed = suppressed;
    refresh.reloadGlobals = enabled;
    if (!RefreshEditorView(refresh))
        return false;
    scene_.appearance.followCamera = enabled;
    return true;
}
bool SceneSession::RefreshEditorView(const PmmViewRefresh& refresh) {
    const auto& basis = refresh.basis;
    if (!loaded_ ||
        !std::all_of(basis.begin(), basis.end(), [](float v) { return std::isfinite(v); }))
        return false;
    if (refresh.editorModel && *refresh.editorModel != 255 &&
        std::none_of(scene_.models.begin(), scene_.models.end(),
                     [&](const auto& m) { return m.slot == *refresh.editorModel; }))
        return false;
    PmmSceneEvaluation global;
    if (refresh.reloadGlobals) {
        const auto frame = scene_.timeline.currentFrame;
        if (frame < 0 ||
            !EvaluatePmmLightTrack(scene_.lightKeys, frame, PmmLightInterpolation::FrameSeek,
                                   global.lightState) ||
            !EvaluatePmmSelfShadowTrack(scene_.selfShadowKeys, frame, global.selfShadowMode,
                                        global.selfShadowDistance) ||
            !EvaluatePmmGravityTrack(scene_.gravityKeys, frame, global.gravity, true))
            return false;
        global.accessories.reserve(scene_.accessories.size());
        for (const auto& accessory : scene_.accessories) {
            PmmEvaluatedAccessory value;
            if (!EvaluatePmmAccessoryTrack(accessory.keyRecords, accessory.slot, frame, value))
                return false;
            global.accessories.push_back(value);
        }
    }
    // SetViewCamera validates parent references and every camera component
    // before mutation. All other fallible work above has already completed.
    if (!SetViewCamera(refresh.camera, refresh.offsets))
        return false;
    scene_.appearance.cameraAttachmentBasis = basis;
    scene_.appearance.suppressCameraTransform = refresh.suppressed;
    if (refresh.reloadGlobals) {
        pose_.lightState = global.lightState;
        pose_.selfShadowMode = global.selfShadowMode;
        pose_.selfShadowDistance = global.selfShadowDistance;
        pose_.gravity = global.gravity;
        pose_.accessories = std::move(global.accessories);
        StoreGlobalPose(scene_, pose_);
    } else if (refresh.defaultLight) {
        pose_.lightState = {.602f, .602f, .602f, -.5f, -1, .5f};
        StoreGlobalPose(scene_, pose_);
    }
    if (refresh.editorModel) {
        const auto slot = *refresh.editorModel;
        scene_.envelope.settings.options[0] = slot == 255;
        if (slot != 255)
            scene_.envelope.selectedModelSlot = slot;
        scene_.timeline.editMode = slot == 255 ? 2 : 0;
    }
    if (playing_) {
        playback_.pose.camera = pose_.camera;
        playback_.pose.lightState = pose_.lightState;
        playback_.pose.selfShadowMode = pose_.selfShadowMode;
        playback_.pose.selfShadowDistance = pose_.selfShadowDistance;
        playback_.pose.gravity = pose_.gravity;
        playback_.pose.accessories = pose_.accessories;
    }
    return true;
}
bool SceneSession::PrepareEditorView(std::uint8_t model, bool playing, bool& changed) {
    changed = false;
    if (!loaded_)
        return false;
    const bool cameraMode = model == 255;
    const bool cameraView =
        cameraMode ||
        (scene_.appearance.followCamera &&
         (playing || (pose_.camera.parentModel >= 0 && model == pose_.camera.parentModel)));
    auto camera = pose_.camera;
    std::array<float, 2> offsets{scene_.cameraState[3], scene_.cameraState[4]};
    if (cameraView && camera.parentModel >= 0) {
        offsets = {camera.position[0], camera.position[1]};
        camera.distance = camera.position[2];
    }
    const auto previous = scene_.cameraState;
    if (!SetViewCamera(camera, offsets))
        return false;
    changed = previous != scene_.cameraState;
    if ((cameraMode || scene_.appearance.followCamera) &&
        (camera.parentModel < 0 || scene_.appearance.suppressCameraTransform)) {
        const std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        changed = changed || scene_.appearance.cameraAttachmentBasis != identity;
        scene_.appearance.cameraAttachmentBasis = identity;
    }
    return true;
}

bool SceneSession::Seek(std::uint32_t frame, PmmSceneApplication application) {
    if (!loaded_ || frame > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        return false;
    PmmSceneEvaluation evaluated;
    if (!EvaluatePmmSceneFrame(scene_, frame, evaluated))
        return false;
    // Windows seek stores the double-fraction light result, while playback
    // uses float-fraction arithmetic. Rendering observes those few ULP.
    if (!EvaluatePmmLightTrack(scene_.lightKeys, frame, PmmLightInterpolation::FrameSeek,
                               evaluated.lightState))
        return false;
    if (!application.globals) {
        evaluated.camera = pose_.camera;
        evaluated.lightState = pose_.lightState;
        evaluated.selfShadowMode = pose_.selfShadowMode;
        evaluated.selfShadowDistance = pose_.selfShadowDistance;
        evaluated.gravity = pose_.gravity;
    }
    if (!application.accessories)
        evaluated.accessories = pose_.accessories;
    StorePose(scene_, evaluated);
    pose_ = std::move(evaluated);
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::StartPlayback(PmmSceneApplication application) {
    if (!loaded_)
        return false;
    PmmScenePlaybackState started = playback_;
    started.pose = pose_;
    if (!StartPmmScenePlayback(scene_, started, application))
        return false;
    playback_ = std::move(started);
    pose_ = playback_.pose;
    StorePose(scene_, pose_);
    playing_ = true;
    return true;
}

bool SceneSession::Advance(float seconds, PmmSceneApplication application) {
    if (!loaded_ || !playing_)
        return false;
    PmmScenePlaybackState advanced = playback_;
    if (!AdvancePmmScenePlayback(scene_, seconds, advanced, application))
        return false;
    playback_ = std::move(advanced);
    pose_ = playback_.pose;
    StorePose(scene_, pose_);
    return true;
}

bool SceneSession::KinematicWorld(std::uint8_t slot,
                                  std::vector<std::optional<std::array<float, 16>>>& world) const {
    if (!loaded_)
        return false;
    for (std::size_t index = 0; index < scene_.models.size(); ++index)
        if (scene_.models[index].slot == slot && models_[index] && index < pose_.models.size() &&
            pose_.models[index].slot == slot)
            return EvaluatePmmKinematicWorld(*models_[index], pose_.models[index], world);
    return false;
}

bool SceneSession::CameraAttachmentPoint(std::array<float, 3>& point) const {
    if (!loaded_ || pose_.camera.parentModel < 0 || pose_.camera.parentModel > 255)
        return false;
    const auto slot = static_cast<std::uint8_t>(pose_.camera.parentModel);
    std::vector<std::optional<PmmWorldMatrix>> world;
    if (!KinematicWorld(slot, world))
        return false;
    for (std::size_t index = 0; index < scene_.models.size(); ++index)
        if (scene_.models[index].slot == slot && models_[index])
            return PmmAttachedBonePoint(*models_[index], world, pose_.camera.parentBone, point);
    return false;
}

bool SceneSession::AccessoryWorld(std::uint8_t slot, PmmWorldMatrix& world) const {
    if (!loaded_)
        return false;
    const auto accessory =
        std::find_if(pose_.accessories.begin(), pose_.accessories.end(),
                     [slot](const PmmEvaluatedAccessory& pose) { return pose.slot == slot; });
    if (accessory == pose_.accessories.end())
        return false;
    if (accessory->parentModel < 0)
        return PmmAccessoryWorld(*accessory, nullptr, nullptr, world);
    if (accessory->parentModel > 255)
        return false;
    const auto modelSlot = static_cast<std::uint8_t>(accessory->parentModel);
    std::vector<std::optional<PmmWorldMatrix>> bones;
    if (!KinematicWorld(modelSlot, bones))
        return false;
    for (std::size_t index = 0; index < scene_.models.size(); ++index)
        if (scene_.models[index].slot == modelSlot && models_[index])
            return PmmAccessoryWorld(*accessory, &*models_[index], &bones, world);
    return false;
}

bool SceneSession::ReplaceRuntimeModelTracks(std::uint8_t slot, PmmKeyTrack<PmmBoneKey> bones,
                                             PmmKeyTrack<PmmMorphKey> morphs,
                                             PmmKeyTrack<PmmDisplayKey> displays) {
    if (!loaded_)
        return false;
    const auto found =
        std::find_if(scene_.models.begin(), scene_.models.end(),
                     [slot](const PmmSceneModel& model) { return model.slot == slot; });
    if (found == scene_.models.end() || bones.dense.size() != found->layout.boneCount ||
        morphs.dense.size() != found->layout.morphCount || displays.dense.size() != 1)
        return false;
    auto& model = *found;
    auto oldBones = std::move(model.boneKeys);
    auto oldMorphs = std::move(model.morphKeys);
    auto oldDisplays = std::move(model.displayKeys);
    model.boneKeys = std::move(bones);
    model.morphKeys = std::move(morphs);
    model.displayKeys = std::move(displays);
    PmmSceneEvaluation checked;
    if (!EvaluatePmmSceneFrame(scene_, pose_.frame, checked)) {
        model.boneKeys = std::move(oldBones);
        model.morphKeys = std::move(oldMorphs);
        model.displayKeys = std::move(oldDisplays);
        return false;
    }
    model.bones.sparse = static_cast<std::uint32_t>(model.boneKeys.sparse.size());
    model.morphs.sparse = static_cast<std::uint32_t>(model.morphKeys.sparse.size());
    model.displays.sparse = static_cast<std::uint32_t>(model.displayKeys.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::ReplaceRuntimeCameraTrack(PmmKeyTrack<PmmCameraKey> camera) {
    if (!loaded_ || camera.dense.size() != 1)
        return false;
    auto old = std::move(scene_.cameraKeys);
    scene_.cameraKeys = std::move(camera);
    PmmEvaluatedCamera checked;
    if (!EvaluatePmmCameraTrack(scene_.cameraKeys, pose_.frame, PmmCameraInterpolation::Seek,
                                checked)) {
        scene_.cameraKeys = std::move(old);
        return false;
    }
    scene_.camera.sparse = static_cast<std::uint32_t>(scene_.cameraKeys.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::ReplaceRuntimeLightTrack(PmmKeyTrack<PmmLightKey> light) {
    if (!loaded_ || light.dense.size() != 1 || scene_.lightKeys.dense.empty())
        return false;
    std::array<float, 6> checked;
    if (!EvaluatePmmLightTrack(light, pose_.frame, PmmLightInterpolation::FrameSeek, checked))
        return false;
    scene_.lightKeys = std::move(light);
    scene_.light.sparse = static_cast<std::uint32_t>(scene_.lightKeys.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::ReplaceRuntimeAccessoryTrack(std::uint8_t slot,
                                                PmmKeyTrack<PmmAccessoryKey> accessory) {
    if (!loaded_ || accessory.dense.size() != 1)
        return false;
    const auto found =
        std::find_if(scene_.accessories.begin(), scene_.accessories.end(),
                     [slot](const PmmSceneAccessory& item) { return item.slot == slot; });
    if (found == scene_.accessories.end())
        return false;
    auto old = std::move(found->keyRecords);
    found->keyRecords = std::move(accessory);
    PmmEvaluatedAccessory checked;
    if (!EvaluatePmmAccessoryTrack(found->keyRecords, slot, pose_.frame, checked)) {
        found->keyRecords = std::move(old);
        return false;
    }
    found->keys.sparse = static_cast<std::uint32_t>(found->keyRecords.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::ReplaceRuntimeSelfShadowTrack(PmmKeyTrack<PmmSelfShadowKey> shadow) {
    if (!loaded_ || shadow.dense.size() != 1 || scene_.selfShadowKeys.dense.empty())
        return false;
    auto old = std::move(scene_.selfShadowKeys);
    scene_.selfShadowKeys = std::move(shadow);
    std::uint8_t mode = 0;
    float distance = 0;
    if (!EvaluatePmmSelfShadowTrack(scene_.selfShadowKeys, pose_.frame, mode, distance)) {
        scene_.selfShadowKeys = std::move(old);
        return false;
    }
    scene_.selfShadow.sparse = static_cast<std::uint32_t>(scene_.selfShadowKeys.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::ReplaceRuntimeGravityTrack(PmmKeyTrack<PmmGravityKey> gravity) {
    if (!loaded_ || gravity.dense.size() != 1 || scene_.gravityKeys.dense.empty())
        return false;
    auto old = std::move(scene_.gravityKeys);
    scene_.gravityKeys = std::move(gravity);
    PmmEvaluatedGravity checked;
    if (!EvaluatePmmGravityTrack(scene_.gravityKeys, pose_.frame, checked)) {
        scene_.gravityKeys = std::move(old);
        return false;
    }
    scene_.gravity.sparse = static_cast<std::uint32_t>(scene_.gravityKeys.sparse.size());
    runtimeTracksChanged_ = true;
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::Edit(const std::function<void(PmmSceneDocument&)>& change) {
    if (!loaded_ || runtimeTracksChanged_ || !change)
        return false;
    PmmSceneDocument edited = scene_;
    change(edited);
    Bytes bytes;
    const auto v1 = scene_.envelope.header.version == PmmVersion::V1;
    if (!WritePmmSceneDocument(AppendBytes, &bytes, edited, v1 ? ResolveStoredV1 : nullptr,
                               v1 ? this : nullptr))
        return false;
    PmmSceneDocument checked;
    if (!ReadPmmSceneDocument(ReadBytes, &bytes, v1 ? ResolveStoredV1 : nullptr,
                              v1 ? this : nullptr, checked) ||
        checked.timeline.currentFrame < 0 || !PreservePmmSessionState(edited, checked))
        return false;
    scene_ = std::move(checked);
    pose_ = CurrentPose(scene_);
    playback_ = {};
    playing_ = false;
    return true;
}

bool SceneSession::SelectPhysicsOnKeys(std::uint8_t slot,
                                       const std::vector<std::uint8_t>& physical) {
    if (!loaded_)
        return false;
    for (auto& model : scene_.models) {
        if (model.slot != slot)
            continue;
        std::map<std::uint32_t, std::uint32_t> channels;
        if (physical.size() != model.boneKeys.dense.size() ||
            !PmmRecordChannels(model.boneKeys, channels))
            return false;
        std::map<std::uint32_t, PmmBoneKey*> records;
        for (unsigned i = 0; i < model.boneKeys.dense.size(); ++i)
            records.emplace(i, &model.boneKeys.dense[i]);
        for (auto& key : model.boneKeys.sparse)
            records.emplace(unsigned(key.index), &key.value);
        const auto clear = [](auto& track) {
            for (auto& key : track.dense)
                key.allocated = 0;
            for (auto& key : track.sparse)
                key.value.allocated = 0;
            for (auto& entry : track.unused)
                entry.second.allocated = 0;
        };
        clear(model.boneKeys);
        clear(model.morphKeys);
        clear(model.displayKeys);
        cpu_bone::MarkPhysicsOnKeys(
            unsigned(physical.size()), [&](unsigned bone) { return physical[bone] != 0; },
            [&](unsigned index) -> PmmBoneKey& { return *records.at(index); });
        return true;
    }
    return false;
}

bool SceneSession::SetGravity(const PmmEvaluatedGravity& value) {
    if (!loaded_ || value.noiseEnabled > 1 || !std::isfinite(value.acceleration) ||
        !std::all_of(value.direction.begin(), value.direction.end(),
                     [](float f) { return std::isfinite(f); }))
        return false;
    scene_.physics.gravityMagnitude = value.acceleration;
    scene_.physics.gravityDirection = value.direction;
    scene_.physics.gravityNoise = value.noise;
    scene_.physics.gravityNoiseEnabled = value.noiseEnabled;
    pose_.gravity = value;
    playback_.pose.gravity = value;
    return true;
}

bool SceneSession::RegisterGravity(std::string& reason) {
    if (!loaded_ || runtimeTracksChanged_ || scene_.timeline.currentFrame < 0) {
        reason = "gravity-registration-unavailable";
        return false;
    }
    auto next = scene_;
    PmmKeyPools pools{{PmmKeyKind::Camera, 255},
                      {PmmKeyKind::Light, 255},
                      {PmmKeyKind::Shadow, 255},
                      {PmmKeyKind::Gravity, 255}};
    for (const auto& accessory : next.accessories)
        pools.emplace(PmmKeyKind::Accessory, accessory.slot);
    if (!SetPmmSelectedKeys(next, 255, {}, pools) || next.gravityKeys.dense.size() != 1) {
        reason = "gravity-registration-invalid-tracks";
        return false;
    }
    auto& track = next.gravityKeys;
    if (std::any_of(track.sparse.begin(), track.sparse.end(),
                    [](const auto& key) { return key.index < 1 || key.index >= 10000; }) ||
        (!track.unused.empty() && track.unused.rbegin()->first >= 10000)) {
        reason = "gravity-registration-invalid-tracks";
        return false;
    }
    std::map<unsigned, PmmGravityKey> records = track.unused;
    records[0] = track.dense[0];
    for (const auto& key : track.sparse)
        records[unsigned(key.index)] = key.value;
    const auto& gravity = pose_.gravity;
    auto maximum = std::uint32_t(next.timeline.lastRegisteredFrame);
    if (!cpu_keyframe::RegisterGravityCurrent(
            unsigned(next.timeline.currentFrame),
            [&](unsigned i) { return records.count(i) ? records.at(i).frame : 0u; },
            [&](unsigned i) -> auto& { return records[i]; },
            [&](auto& key) {
                key.acceleration = gravity.acceleration;
                key.direction = gravity.direction;
                key.noise = gravity.noise;
                key.noiseEnabled = gravity.noiseEnabled;
                key.selected = 1;
            },
            maximum)) {
        // The original dialog clears selection and dirties the scene before
        // reporting a full pool. Preserve that completed part of the command.
        scene_ = std::move(next);
        reason = "gravity-key-capacity";
        return false;
    }
    track.dense[0] = records.at(0);
    track.sparse.clear();
    track.unused.clear();
    for (const auto& [index, key] : records)
        if (index) {
            if (key.frame)
                track.sparse.push_back({std::int32_t(index), 0, key});
            else
                track.unused[index] = key;
        }
    next.timeline.lastRegisteredFrame = std::int32_t(maximum);
    PmmSceneDocument rebuilt;
    if (!RebuildPmmV2(next, rebuilt, reason))
        return false;
    scene_ = std::move(rebuilt);
    // Insertion invalidates only the gravity track cursor. Retain playback,
    // all evaluated poses and every unrelated cursor/physics object.
    playback_.gravity = {};
    reason.clear();
    return true;
}

bool SceneSession::Save(WritePmmBytes write, void* context) const {
    if (!loaded_ || runtimeTracksChanged_ || !write)
        return false;
    Bytes bytes;
    const auto v1 = scene_.envelope.header.version == PmmVersion::V1;
    if (!WritePmmSceneDocument(AppendBytes, &bytes, scene_, v1 ? ResolveStoredV1 : nullptr,
                               v1 ? const_cast<SceneSession*>(this) : nullptr, v1))
        return false;
    return write(context, bytes.data.data(), bytes.data.size());
}
}
