#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "scene_command_compiler.hpp"
#include "graphics_scene_internal.hpp"
#include "scene_frame_internal.hpp"
#include "graphics_runtime.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include "mikudancestudio/vmd_scene_tracks.hpp"
#include "mikudancestudio/model_runtime.hpp"
#include "mikudancestudio/accessory_resource.hpp"
#include "mikudancestudio/scene_session.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fstream>

namespace rhi = mikudancestudio::rhi;
namespace format = mikudancestudio::format;
namespace runtime = mikudancestudio::runtime;
namespace render = mikudancestudio::render;

namespace mikudancestudio::graphics {
namespace {

int Read(void* context, void* output, std::size_t size) {
    auto& file = *static_cast<std::ifstream*>(context);
    file.read(static_cast<char*>(output), static_cast<std::streamsize>(size));
    return static_cast<int>(file.gcount());
}

bool WriteBytes(void* context, const void* data, std::size_t size) {
    auto* file = static_cast<std::FILE*>(context);
    return std::fwrite(data, 1, size, file) == size;
}

} // namespace

struct GraphicsScene::Impl {
    runtime::SceneRuntime runtime;
    render::SceneRenderSources sources;
    std::unique_ptr<rhi::FileAssetSource> assets;
    render::SceneFrameProducer producer;
    render::SceneRenderSettings settings;
    format::VmdDocument cameraMotion;
    bool hasCameraMotion = false;
    std::shared_ptr<const runtime::MotionClip> modelMotion;
    std::vector<std::shared_ptr<const runtime::MotionClip>> slotMotions;
    std::uint32_t frame = 0;
    std::uint64_t scene = 2;
    std::uint32_t frameCount = 0;
    std::map<std::uint32_t, GraphicsCamera> cameraKeys;
    std::uint32_t baseFrameCount = 0;
    bool playbackRangeSet = false;
    bool playbackLoop = false;
    std::uint32_t manualPlaybackStart = 0, manualPlaybackEnd = 0;
    bool manualPlaybackRange = false;
    double playbackAccumulator = 0;
    std::uint32_t advanceFrameLimit = GraphicsScene::kDefaultAdvanceFrameLimit;
};

namespace {

std::uint64_t NextSceneId() {
    static std::atomic<std::uint64_t> next{2};
    return next.fetch_add(1);
}

std::uint64_t NextRenderSceneId() {
    static std::atomic<std::uint64_t> next{0x8000000000000000ull};
    return next.fetch_add(1);
}

template <class Key> std::uint32_t TrackMaxFrame(const format::PmmKeyTrack<Key>& track) {
    std::uint32_t frame = 0;
    for (const auto& key : track.dense)
        frame = std::max(frame, key.frame + 1);
    for (const auto& key : track.sparse)
        frame = std::max(frame, key.value.frame + 1);
    return frame;
}

template <class Key>
format::PmmKeyTrack<Key> MakePmmTrack(const std::vector<std::vector<Key>>& tracks) {
    format::PmmKeyTrack<Key> track;
    track.dense.resize(tracks.size());
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (tracks[i].empty()) {
            track.dense[i] = {};
            continue;
        }
        // MotionClip keeps a default frame-zero key and may append a VMD key
        // for the same frame. PMM key chains reject duplicate frames, so merge
        // equal-frame records (the VMD record wins) before linking.
        std::vector<Key> keys;
        for (const auto& key : tracks[i]) {
            if (keys.empty() || key.frame > keys.back().frame)
                keys.push_back(key);
            else if (key.frame == keys.back().frame)
                keys.back() = key;
            else
                keys.push_back(key);
        }
        track.dense[i] = keys.front();
        std::vector<std::uint32_t> indices{static_cast<std::uint32_t>(i)};
        for (std::size_t k = 1; k < keys.size(); ++k) {
            format::PmmSparseKey<Key> sparse;
            sparse.index = static_cast<std::int32_t>(tracks.size() + track.sparse.size());
            sparse.value = keys[k];
            track.sparse.push_back(sparse);
            indices.push_back(static_cast<std::uint32_t>(sparse.index));
        }
        for (std::size_t k = 0; k < indices.size(); ++k) {
            Key& key = k == 0 ? track.dense[i] : track.sparse[indices[k] - tracks.size()].value;
            key.previous = k == 0 ? 0 : indices[k - 1];
            key.next = k + 1 < indices.size() ? indices[k + 1] : 0;
        }
    }
    return track;
}

format::PmmKeyTrack<format::PmmCameraKey> MakeCameraTrack(const format::VmdDocument& motion) {
    format::PmmKeyTrack<format::PmmCameraKey> track;
    track.dense.resize(1);
    if (motion.cameras.empty())
        return track;
    std::vector<format::PmmCameraKey> keys(motion.cameras.size());
    for (std::size_t i = 0; i < motion.cameras.size(); ++i)
        format::DecodeVmdSceneKey(motion.cameras[i], keys[i]);
    track.dense[0] = keys.front();
    track.dense[0].previous = 0;
    std::uint32_t previous = 0;
    for (std::size_t i = 1; i < keys.size(); ++i) {
        format::PmmSparseKey<format::PmmCameraKey> sparse;
        sparse.index = static_cast<std::int32_t>(i);
        sparse.value = keys[i];
        sparse.value.previous = previous;
        sparse.value.next = 0;
        if (previous == 0)
            track.dense[0].next = static_cast<std::uint32_t>(i);
        else
            track.sparse[previous - 1].value.next = static_cast<std::uint32_t>(i);
        previous = static_cast<std::uint32_t>(i);
        track.sparse.push_back(sparse);
    }
    if (track.sparse.empty())
        track.dense[0].next = 0;
    else
        track.sparse.back().value.next = 0;
    return track;
}

format::PmmKeyTrack<format::PmmDisplayKey>
MergeDisplayTrack(const format::PmmKeyTrack<format::PmmDisplayKey>& original,
                  const std::vector<format::PmmDisplayKey>& overrides) {
    if (original.dense.empty() || overrides.empty())
        return original;
    const auto base = original.dense.front();
    std::vector<format::PmmDisplayKey> merged;
    for (const auto& source : overrides) {
        format::PmmDisplayKey key = base;
        key.frame = source.frame;
        key.visible = source.visible;
        if (!source.ikEnabled.empty())
            key.ikEnabled = source.ikEnabled;
        merged.push_back(std::move(key));
    }
    return MakePmmTrack(std::vector<std::vector<format::PmmDisplayKey>>{std::move(merged)});
}

bool ApplyPmmMotion(format::SceneSession& session,
                    const std::map<std::uint8_t, format::ModelDocument>& models, std::uint8_t slot,
                    const std::filesystem::path& path, std::string& reason) {
    const auto model = models.find(slot);
    if (model == models.end()) {
        reason = "graphics_scene_pmm_motion_slot_missing";
        return false;
    }
    std::shared_ptr<const runtime::ModelResource> resource;
    if (!runtime::ModelResource::Create(model->second, resource, reason))
        return false;
    std::FILE* motionFile = std::fopen(path.string().c_str(), "rb");
    if (!motionFile) {
        reason = "graphics_scene_motion_open_failed";
        return false;
    }
    format::VmdDocument motion;
    const bool read = format::ReadVmd(motionFile, motion);
    std::fclose(motionFile);
    std::shared_ptr<const runtime::MotionClip> clip;
    if (!read || !runtime::MotionClip::Create(resource, motion, clip, reason))
        return false;
    auto bones = MakePmmTrack(clip->BoneTracks());
    std::vector<std::vector<format::PmmMorphKey>> morphTracks;
    for (const auto& sourceTrack : clip->MorphTracks()) {
        std::vector<format::PmmMorphKey> converted;
        for (const auto& sourceKey : sourceTrack) {
            format::PmmMorphKey key;
            key.frame = sourceKey.frame;
            key.value = sourceKey.value;
            converted.push_back(key);
        }
        morphTracks.push_back(std::move(converted));
    }
    auto morphs = MakePmmTrack(morphTracks);
    format::PmmKeyTrack<format::PmmDisplayKey> displayTrack;
    for (const auto& model : session.Document().models)
        if (model.slot == slot) {
            displayTrack = MergeDisplayTrack(model.displayKeys, clip->DisplayTrack());
            break;
        }
    if (!session.ReplaceRuntimeModelTracks(slot, std::move(bones), std::move(morphs),
                                           std::move(displayTrack))) {
        reason = "graphics_scene_pmm_motion_invalid";
        return false;
    }
    return true;
}

std::uint32_t SceneDocumentFrames(const format::PmmSceneDocument& document) {
    const auto registered = static_cast<std::uint32_t>(
        std::max(0, static_cast<int>(document.timeline.lastRegisteredFrame)));
    std::uint32_t frames = registered + 1;
    frames = std::max(frames, TrackMaxFrame(document.cameraKeys));
    frames = std::max(frames, TrackMaxFrame(document.lightKeys));
    frames = std::max(frames, TrackMaxFrame(document.gravityKeys));
    frames = std::max(frames, TrackMaxFrame(document.selfShadowKeys));
    for (const auto& model : document.models) {
        frames = std::max(frames, TrackMaxFrame(model.boneKeys));
        frames = std::max(frames, TrackMaxFrame(model.morphKeys));
        frames = std::max(frames, TrackMaxFrame(model.displayKeys));
    }
    for (const auto& accessory : document.accessories)
        frames = std::max(frames, TrackMaxFrame(accessory.keyRecords));
    return frames;
}

} // namespace

namespace {

float Ease(double t, const std::uint8_t* curve) {
    const float x1 = curve[0] / 127.0f;
    const float x2 = curve[1] / 127.0f;
    const float y1 = curve[2] / 127.0f;
    const float y2 = curve[3] / 127.0f;
    // x1==y1 and x2==y2 is the identity curve; comparing x1==x2/y1==y2
    // would incorrectly linearize many valid MMD ease curves.
    if (x1 == y1 && x2 == y2)
        return static_cast<float>(t);
    // Solve the cubic Bezier x(u)=t with the same bounded search used by the
    // PMM camera evaluator, then evaluate y(u).
    float u = 0.5f, half = 0.25f;
    for (int i = 0; i < 16; ++i) {
        const float v = 1.0f - u;
        const float v3 = v * 3.0f;
        const float x = (v3 * v * u) * x1 + (v3 * u * u) * x2 + u * u * u;
        if (x == static_cast<float>(t))
            break;
        u = x >= static_cast<float>(t) ? u - half : u + half;
        half *= 0.5f;
    }
    u = std::clamp(u, 0.0f, 1.0f);
    const float v = 1.0f - u;
    const float v3 = v * 3.0f;
    return (v3 * v * u) * y1 + (v3 * u * u) * y2 + u * u * u;
}

bool ValidateCamera(const GraphicsCamera& camera, std::string& reason) {
    if (!std::isfinite(camera.fov) || camera.fov < 1 || camera.fov > 179 ||
        !std::isfinite(camera.distance) || camera.perspective > 1) {
        reason = "graphics_camera_invalid";
        return false;
    }
    for (float value : camera.position)
        if (!std::isfinite(value)) {
            reason = "graphics_camera_invalid";
            return false;
        }
    for (float value : camera.rotation)
        if (!std::isfinite(value)) {
            reason = "graphics_camera_invalid";
            return false;
        }
    return true;
}

format::PmmEvaluatedCamera EvaluateCamera(const format::VmdDocument& motion, std::uint32_t frame,
                                          format::PmmCameraInterpolation mode) {
    const auto& keys = motion.cameras;
    format::PmmEvaluatedCamera camera;
    if (keys.empty())
        return camera;
    const auto upper = std::upper_bound(
        keys.begin(), keys.end(), frame,
        [](std::uint32_t value, const format::VmdCameraKey& key) { return value < key.frame; });
    if (upper == keys.begin())
        frame = keys.front().frame;
    if (upper == keys.end())
        frame = keys.back().frame;
    const auto next = std::upper_bound(
        keys.begin(), keys.end(), frame,
        [](std::uint32_t value, const format::VmdCameraKey& key) { return value < key.frame; });
    const auto right = next == keys.end() ? keys.end() - 1 : next;
    const auto left = next == keys.begin() ? keys.begin() : next - 1;
    if (mode == format::PmmCameraInterpolation::Playback && right->frame - left->frame == 1) {
        frame = left->frame;
    }
    const double span = double(right->frame) - double(left->frame);
    const double t = span > 0 ? std::clamp((double(frame) - left->frame) / span, 0.0, 1.0) : 0.0;
    for (int i = 0; i < 3; ++i) {
        const float eased = Ease(t, right->interpolation[i]);
        camera.position[i] = float(left->eye[i] + (right->eye[i] - left->eye[i]) * eased);
        const float rotationEased = Ease(t, right->interpolation[3]);
        camera.rotation[i] =
            float(left->target[i] + (right->target[i] - left->target[i]) * rotationEased);
    }
    const float distanceEased = Ease(t, right->interpolation[4]);
    const float fovEased = Ease(t, right->interpolation[5]);
    camera.distance = float(left->distance + (right->distance - left->distance) * distanceEased);
    camera.fov = float(left->fov) + (float(right->fov) - float(left->fov)) * fovEased;
    camera.perspective = left->perspective;
    camera.parentModel = -1;
    // MMD camera tracks can contain zero/default FOV keys; treat those as the
    // standard 45-degree fallback instead of failing the whole frame.
    if (!std::isfinite(camera.fov) || camera.fov < 1 || camera.fov > 179)
        camera.fov = 45;
    if (camera.perspective > 1)
        camera.perspective = 0;
    if (!std::isfinite(camera.distance))
        camera.distance = -45;
    return camera;
}

} // namespace

std::unique_ptr<GraphicsScene> GraphicsScene::Load(const GraphicsSceneDesc& description,
                                                   std::string& reason) {
    if (description.assetsDirectory.empty() ||
        !std::filesystem::exists(description.assetsDirectory)) {
        reason = "graphics_scene_assets_missing";
        return nullptr;
    }
    const bool selfContained = description.modelPath.empty() && !description.scenePath.empty();
    if (!selfContained &&
        (description.modelPath.empty() || !std::filesystem::exists(description.modelPath))) {
        reason = "graphics_scene_assets_missing";
        return nullptr;
    }
    format::ModelDocument document;
    if (!selfContained) {
        std::ifstream file(description.modelPath, std::ios::binary);
        if (!file) {
            reason = "graphics_scene_model_open_failed";
            return nullptr;
        }
        if (!format::ReadModelDocument(Read, &file, document)) {
            reason = "graphics_scene_model_parse_failed";
            return nullptr;
        }
    }
    auto impl = std::make_unique<Impl>();
    impl->scene = NextSceneId();
    if (!description.cameraMotionPath.empty()) {
        std::FILE* motion = std::fopen(description.cameraMotionPath.string().c_str(), "rb");
        if (!motion) {
            reason = "graphics_scene_camera_open_failed";
            return nullptr;
        }
        const bool read = format::ReadVmd(motion, impl->cameraMotion);
        std::fclose(motion);
        if (!read || impl->cameraMotion.cameras.empty()) {
            reason = "graphics_scene_camera_parse_failed";
            return nullptr;
        }
        impl->hasCameraMotion = true;
    }
    if (!description.scenePath.empty()) {
        std::ifstream pmm(description.scenePath, std::ios::binary);
        if (!pmm) {
            reason = "graphics_scene_pmm_open_failed";
            return nullptr;
        }
        struct SlotModels {
            std::map<std::uint8_t, format::ModelDocument> documents;
            std::map<std::uint8_t, std::filesystem::path> paths;
            const format::ModelDocument* fallback = nullptr;
            std::filesystem::path sceneDirectory, assetsDirectory;
        } slotModels;
        slotModels.fallback = selfContained ? nullptr : &document;
        slotModels.sceneDirectory = description.scenePath.parent_path();
        slotModels.assetsDirectory = description.assetsDirectory;
        for (std::size_t i = 0; i < description.modelPaths.size(); ++i) {
            const auto& path = description.modelPaths[i];
            if (path.empty())
                continue;
            std::ifstream modelFile(path, std::ios::binary);
            if (!modelFile) {
                reason = "graphics_scene_model_open_failed";
                return nullptr;
            }
            format::ModelDocument slotDocument;
            if (!format::ReadModelDocument(Read, &modelFile, slotDocument)) {
                reason = "graphics_scene_model_parse_failed";
                return nullptr;
            }
            slotModels.documents.emplace(static_cast<std::uint8_t>(i + 1), std::move(slotDocument));
            slotModels.paths.emplace(static_cast<std::uint8_t>(i + 1), path);
        }
        for (const auto& entry : description.modelSlots) {
            if (entry.path.empty() || entry.slot == 0)
                continue;
            if (slotModels.documents.count(entry.slot)) {
                reason = "graphics_scene_model_slot_duplicate";
                return nullptr;
            }
            std::ifstream modelFile(entry.path, std::ios::binary);
            if (!modelFile) {
                reason = "graphics_scene_model_open_failed";
                return nullptr;
            }
            format::ModelDocument slotDocument;
            if (!format::ReadModelDocument(Read, &modelFile, slotDocument)) {
                reason = "graphics_scene_model_parse_failed";
                return nullptr;
            }
            slotModels.documents.emplace(entry.slot, std::move(slotDocument));
            slotModels.paths.emplace(entry.slot, entry.path);
        }
        const auto resolve = [](void* context, std::uint8_t slot, const std::array<char, 256>& path,
                                format::ModelDocument& model) {
            auto& slots = *static_cast<SlotModels*>(context);
            const auto found = slots.documents.find(slot);
            if (found != slots.documents.end()) {
                model = found->second;
                return true;
            }
            if (slots.fallback) {
                model = *slots.fallback;
                return true;
            }
            const std::string raw(path.data());
            if (raw.empty())
                return false;
            std::string decoded;
            if (!text::DecodeCp932(raw, decoded))
                decoded = raw;
            // PMM stores CP932/UTF-16 names; `decoded` is UTF-8. The narrow
            // path constructor would reinterpret those bytes in the host ANSI
            // code page on Windows, so decode explicitly.
            const std::filesystem::path relative = std::filesystem::u8path(decoded);
            std::filesystem::path candidate = relative;
            if (relative.is_relative()) {
                candidate = slots.sceneDirectory / relative;
                if (!std::filesystem::exists(candidate)) {
                    candidate = slots.assetsDirectory / relative;
                }
            }
            std::ifstream modelFile(candidate, std::ios::binary);
            if (!modelFile || !format::ReadModelDocument(Read, &modelFile, model))
                return false;
            slots.documents.emplace(slot, model);
            slots.paths.emplace(slot, candidate);
            return true;
        };
        format::SceneSession session;
        if (!format::SceneSession::Load(Read, &pmm, resolve, &slotModels, session) ||
            !session.Loaded()) {
            reason = "graphics_scene_pmm_parse_failed";
            return nullptr;
        }
        if (session.Document().envelope.header.version == format::PmmVersion::V1)
            session.ConvertV1CameraParents();
        impl->playbackLoop = session.Document().timeline.playbackLoop != 0;
        if (description.enforcePlaybackRange) {
            const auto& timeline = session.Document().timeline;
            impl->playbackRangeSet =
                timeline.playStartFrame >= 0 && timeline.playStopFrame >= timeline.playStartFrame;
        }
        std::map<std::uint8_t, format::ModelDocument> models;
        for (const auto& model : session.Document().models) {
            const auto found = slotModels.documents.find(model.slot);
            models.emplace(model.slot,
                           found == slotModels.documents.end() ? document : found->second);
            const auto path = slotModels.paths.find(model.slot);
            impl->sources.models.emplace(
                model.slot, path == slotModels.paths.end() ? description.modelPath : path->second);
        }
        for (const auto& accessory : session.Document().accessories) {
            const std::string raw(accessory.path.data());
            if (raw.empty())
                continue;
            std::string decoded;
            if (!text::DecodeCp932(raw, decoded))
                decoded = raw;
            std::filesystem::path path = std::filesystem::u8path(decoded);
            if (path.is_relative())
                path = description.scenePath.parent_path() / path;
            impl->sources.accessories.emplace(accessory.slot, std::move(path));
        }
        for (const auto& entry : description.modelMotions) {
            if (entry.path.empty() || entry.slot == 0)
                continue;
            if (!ApplyPmmMotion(session, models, entry.slot, entry.path, reason))
                return nullptr;
        }
        if (!description.modelMotionPath.empty() && models.count(1) &&
            !ApplyPmmMotion(session, models, 1, description.modelMotionPath, reason))
            return nullptr;
        if (impl->hasCameraMotion) {
            auto cameraTrack = MakeCameraTrack(impl->cameraMotion);
            if (!session.ReplaceRuntimeCameraTrack(std::move(cameraTrack))) {
                reason = "graphics_scene_pmm_camera_invalid";
                return nullptr;
            }
        }
        impl->frameCount = SceneDocumentFrames(session.Document());
        if (!impl->runtime.Load(std::move(session), models, reason))
            return nullptr;
    } else {
        if (!impl->runtime.LoadModel(document, reason))
            return nullptr;
        impl->sources.models.emplace(0, description.modelPath);
    }
    impl->assets = std::make_unique<rhi::FileAssetSource>(description.assetsDirectory);
    if (impl->runtime.Session()) {
        for (const auto& item : impl->runtime.Session()->Document().accessories) {
            const auto source = impl->sources.accessories.find(item.slot);
            if (source == impl->sources.accessories.end())
                return nullptr;
            std::ifstream file(source->second, std::ios::binary);
            if (!file) {
                reason = "accessory_source_missing";
                return nullptr;
            }
            std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
            std::shared_ptr<const runtime::AccessoryResource> resource;
            if (!runtime::AccessoryResource::Parse(bytes.data(), bytes.size(), resource, reason))
                return nullptr;
            if (!impl->runtime.AttachAccessory(item.slot, resource, reason))
                return nullptr;
        }
    }
    if (impl->hasCameraMotion && description.scenePath.empty())
        impl->settings.camera =
            EvaluateCamera(impl->cameraMotion, 0, format::PmmCameraInterpolation::Seek);
    if (!impl->producer.Load(impl->runtime, impl->sources, *impl->assets, reason))
        return nullptr;
    impl->settings.width = description.width;
    impl->settings.height = description.height;
    if (!description.modelMotionPath.empty() && !impl->runtime.Session()) {
        std::FILE* motion = std::fopen(description.modelMotionPath.string().c_str(), "rb");
        if (!motion) {
            reason = "graphics_scene_motion_open_failed";
            return nullptr;
        }
        format::VmdDocument document;
        const bool read = format::ReadVmd(motion, document);
        std::fclose(motion);
        std::shared_ptr<const runtime::MotionClip> clip;
        if (!read ||
            !runtime::MotionClip::Create(impl->runtime.Resource(0), document, clip, reason) ||
            !impl->runtime.BindMotion(0, clip, reason))
            return nullptr;
        impl->modelMotion = std::move(clip);
    }
    for (const auto& entry : description.modelMotions) {
        if (entry.path.empty() || entry.slot == 0)
            continue;
        if (impl->runtime.Session())
            continue;
        std::FILE* motion = std::fopen(entry.path.string().c_str(), "rb");
        if (!motion) {
            reason = "graphics_scene_motion_open_failed";
            return nullptr;
        }
        format::VmdDocument document;
        const bool read = format::ReadVmd(motion, document);
        std::fclose(motion);
        std::shared_ptr<const runtime::MotionClip> clip;
        if (!read ||
            !runtime::MotionClip::Create(impl->runtime.Resource(entry.slot), document, clip,
                                         reason) ||
            !impl->runtime.BindMotion(entry.slot, clip, reason))
            return nullptr;
        impl->slotMotions.push_back(std::move(clip));
    }
    if (impl->hasCameraMotion && !impl->cameraMotion.cameras.empty())
        impl->frameCount = impl->cameraMotion.cameras.back().frame + 1;
    if (const auto* session = impl->runtime.Session())
        impl->frameCount =
            std::max(impl->frameCount,
                     static_cast<std::uint32_t>(std::max(
                         0, static_cast<int>(session->Document().timeline.lastRegisteredFrame))) +
                         1);
    for (const auto& clip : impl->slotMotions) {
        for (const auto& track : clip->BoneTracks())
            for (const auto& key : track)
                impl->frameCount = std::max(impl->frameCount, key.frame + 1);
        for (const auto& track : clip->MorphTracks())
            for (const auto& key : track)
                impl->frameCount = std::max(impl->frameCount, key.frame + 1);
        for (const auto& key : clip->DisplayTrack())
            impl->frameCount = std::max(impl->frameCount, key.frame + 1);
    }
    if (impl->modelMotion) {
        for (const auto& track : impl->modelMotion->BoneTracks())
            for (const auto& key : track)
                impl->frameCount = std::max(impl->frameCount, key.frame + 1);
        for (const auto& track : impl->modelMotion->MorphTracks())
            for (const auto& key : track)
                impl->frameCount = std::max(impl->frameCount, key.frame + 1);
        for (const auto& key : impl->modelMotion->DisplayTrack())
            impl->frameCount = std::max(impl->frameCount, key.frame + 1);
    }
    impl->baseFrameCount = impl->frameCount;
    reason.clear();
    return std::unique_ptr<GraphicsScene>(new GraphicsScene(std::move(impl)));
}

GraphicsScene::GraphicsScene(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
}

GraphicsScene::~GraphicsScene() {
    if (!impl_)
        return;
    if (detail::ActiveRuntime()) {
        std::string ignored;
        detail::UnloadSceneGroup(impl_->scene, ignored);
    }
}

bool GraphicsScene::Seek(std::uint32_t frame, std::string& reason) {
    return SeekInternal(frame, reason, true);
}

bool GraphicsScene::SeekInternal(std::uint32_t frame, std::string& reason, bool resetClock) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (impl_->frameCount && frame >= impl_->frameCount) {
        reason = "graphics_scene_frame_out_of_range";
        return false;
    }
    if (impl_->playbackRangeSet) {
        std::uint32_t start = 0, end = 0;
        if (PlaybackRange(start, end) && (frame < start || frame > end)) {
            reason = "graphics_scene_frame_out_of_range";
            return false;
        }
    }
    impl_->frame = frame;
    if (resetClock)
        impl_->playbackAccumulator = 0;
    if (!impl_->runtime.Seek(frame, reason))
        return false;
    if (impl_->hasCameraMotion) {
        impl_->settings.camera =
            EvaluateCamera(impl_->cameraMotion, frame, format::PmmCameraInterpolation::Seek);
    } else if (!impl_->cameraKeys.empty()) {
        auto upper = impl_->cameraKeys.upper_bound(frame);
        auto left =
            upper == impl_->cameraKeys.begin() ? impl_->cameraKeys.begin() : std::prev(upper);
        auto right = upper == impl_->cameraKeys.end() ? std::prev(impl_->cameraKeys.end()) : upper;
        const double span = double(right->first) - double(left->first);
        const double t =
            span > 0 ? std::clamp((double(frame) - left->first) / span, 0.0, 1.0) : 0.0;
        format::PmmEvaluatedCamera camera;
        for (int i = 0; i < 3; ++i) {
            const float positionEase = Ease(t, right->second.interpolation[i].data());
            camera.position[i] =
                float(left->second.position[i] +
                      (right->second.position[i] - left->second.position[i]) * positionEase);
            const float rotationEase = Ease(t, right->second.interpolation[3].data());
            camera.rotation[i] =
                float(left->second.rotation[i] +
                      (right->second.rotation[i] - left->second.rotation[i]) * rotationEase);
        }
        const float distanceEase = Ease(t, right->second.interpolation[4].data());
        const float fovEase = Ease(t, right->second.interpolation[5].data());
        camera.distance = float(left->second.distance +
                                (right->second.distance - left->second.distance) * distanceEase);
        camera.fov = float(left->second.fov + (right->second.fov - left->second.fov) * fovEase);
        camera.perspective = left->second.perspective;
        camera.parentModel = left->second.parentModel;
        camera.parentBone = left->second.parentBone;
        impl_->settings.camera = camera;
    }
    reason.clear();
    return true;
}

bool GraphicsScene::Advance(std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    const std::uint32_t next = impl_->frame + 1;
    if (impl_->playbackRangeSet) {
        std::uint32_t start = 0, end = 0;
        if (PlaybackRange(start, end) && next > end) {
            if (impl_->playbackLoop)
                return SeekInternal(start, reason, false);
            reason = "playback_end_reached";
            return false;
        }
    } else if (impl_->frameCount > 0 && next >= impl_->frameCount) {
        if (impl_->playbackLoop)
            return SeekInternal(0, reason, false);
        reason = "graphics_scene_frame_out_of_range";
        return false;
    }
    return SeekInternal(next, reason, false);
}

bool GraphicsScene::AdvanceTime(double seconds, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (!std::isfinite(seconds) || seconds < 0) {
        reason = "playback_time_invalid";
        return false;
    }
    double fps = 60;
    if (const auto* session = impl_->runtime.Session()) {
        const float configured = session->Document().view.fpsLimit;
        if (configured > 0)
            fps = configured;
    }
    const double total = impl_->playbackAccumulator + seconds * fps;
    const auto frames = static_cast<unsigned>(std::floor(total + 1.0e-9));
    impl_->playbackAccumulator = total - double(frames);
    if (frames == 0) {
        reason = "playback_time_too_short";
        return false;
    }
    if (frames > impl_->advanceFrameLimit) {
        reason = "playback_time_too_long";
        return false;
    }
    for (unsigned i = 0; i < frames; ++i)
        if (!Advance(reason))
            return false;
    reason.clear();
    return true;
}

void GraphicsScene::ResetPlaybackClock() {
    if (impl_)
        impl_->playbackAccumulator = 0;
}

bool GraphicsScene::Build(SceneFrame& frame, std::string& reason) const {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    SceneFrame mainFrame;
    SceneFrame shadowFrame;
    if (!BuildWithShadowGraph(mainFrame, shadowFrame, reason, false))
        return false;
    if (!shadowFrame.Empty())
        mainFrame.AttachShadowFrame(std::move(shadowFrame));
    frame = std::move(mainFrame);
    reason.clear();
    return true;
}

bool GraphicsScene::BuildShadowFrame(SceneFrame& frame, RenderTextureHandle& shadowTarget,
                                     std::string& reason) const {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    rhi::RenderFrame native;
    if (!impl_->producer.BuildShadow(impl_->runtime, impl_->settings, native, reason))
        return false;
    const auto validation = rhi::ValidateRenderFrame(native);
    if (!validation) {
        reason = validation.reason;
        return false;
    }
    frame = detail::SceneFrameAccess::Make(std::move(native), impl_->scene, NextRenderSceneId());
    shadowTarget = RenderTextureHandle{3};
    if (frame.Empty()) {
        reason = "shadow_frame_compile_failed";
        return false;
    }
    reason.clear();
    return true;
}

bool GraphicsScene::BuildLegacy(SceneFrame& frame, std::string& reason) const {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    rhi::RenderFrame native;
    if (!impl_->producer.Build(impl_->runtime, impl_->settings, native, reason))
        return false;
    const auto validation = rhi::ValidateRenderFrame(native);
    if (!validation) {
        reason = validation.reason;
        return false;
    }
    frame = detail::SceneFrameAccess::Make(std::move(native), impl_->scene, NextRenderSceneId());
    return true;
}

bool GraphicsScene::BuildWithShadowGraph(SceneFrame& mainFrame, SceneFrame& shadowFrame,
                                         std::string& reason, bool forceShadow,
                                         bool depthOnly) const {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    auto settings = impl_->settings;
    if (depthOnly) {
        if (auto* runtime = detail::ActiveRuntime(); runtime && runtime->context)
            depthOnly = runtime->context->Info()
                            .QueryFormat(GraphicsFormat::Depth32FloatStencil8, FormatUsage::Sample)
                            .sample;
    }
    settings.depthOnlySelfShadow = depthOnly;
    if (forceShadow) {
        settings.editorModel.reset();
        settings.shadow.mode = 1;
        settings.shadow.mapSize = std::max(settings.shadow.mapSize, 256u);
    }
    const auto scene = NextRenderSceneId();
    rhi::RenderFrame shadowNative;
    if (!impl_->producer.BuildShadow(impl_->runtime, settings, shadowNative, reason, forceShadow,
                                     depthOnly)) {
        if (!forceShadow && reason == "shadow_pass_missing")
            return BuildLegacy(mainFrame, reason);
        return false;
    }
    if (!rhi::ValidateRenderFrame(shadowNative)) {
        reason = "shadow_frame_invalid";
        return false;
    }
    shadowFrame = detail::SceneFrameAccess::Make(std::move(shadowNative), impl_->scene, scene);
    if (shadowFrame.Empty()) {
        reason = "shadow_frame_compile_failed";
        return false;
    }
    settings.externalShadowTarget = 3;
    settings.externalShadowWidth = settings.shadow.mapSize;
    settings.externalShadowHeight = settings.shadow.mapSize;
    rhi::RenderFrame mainNative;
    if (!impl_->producer.Build(impl_->runtime, settings, mainNative, reason))
        return false;
    if (!rhi::ValidateRenderFrame(mainNative)) {
        reason = "main_frame_invalid";
        return false;
    }
    mainFrame = detail::SceneFrameAccess::Make(std::move(mainNative), impl_->scene, scene);
    if (mainFrame.Empty()) {
        reason = "main_frame_compile_failed";
        return false;
    }
    reason.clear();
    return true;
}

bool GraphicsScene::BuildCommandBuffer(CommandBuffer& commands, RenderTextureHandle& target,
                                       std::string& reason) const {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    rhi::RenderFrame native;
    if (!impl_->producer.Build(impl_->runtime, impl_->settings, native, reason))
        return false;
    const auto validation = rhi::ValidateRenderFrame(native);
    if (!validation) {
        reason = validation.reason;
        return false;
    }
    target = RenderTextureHandle{native.finalColor};
    detail::OptimizeRenderFrame(native);
    detail::FrameCommandStream stream;
    detail::ResourceRegistry registry;
    if (!detail::CompileSceneCommands(native, stream, registry, reason))
        return false;
    detail::CommandBufferAccess::AttachCompiledCommands(commands, std::move(stream),
                                                        std::move(registry), impl_->scene,
                                                        NextRenderSceneId(), target);
    reason.clear();
    return true;
}

std::uint64_t GraphicsScene::SceneId() const {
    return impl_ ? impl_->scene : 0;
}

std::uint32_t GraphicsScene::FrameCount() const {
    return impl_ ? impl_->frameCount : 0;
}

bool GraphicsScene::HasFrameRange() const {
    return impl_ && impl_->frameCount > 0;
}

bool GraphicsScene::PlaybackRange(std::uint32_t& start, std::uint32_t& end) const {
    if (!impl_)
        return false;
    if (impl_->manualPlaybackRange) {
        start = impl_->manualPlaybackStart;
        end = impl_->manualPlaybackEnd;
        return true;
    }
    if (!impl_->runtime.Session())
        return false;
    const auto& timeline = impl_->runtime.Session()->Document().timeline;
    if (timeline.playStartFrame < 0 || timeline.playStopFrame < timeline.playStartFrame)
        return false;
    start = static_cast<std::uint32_t>(timeline.playStartFrame);
    end = static_cast<std::uint32_t>(timeline.playStopFrame);
    return true;
}

std::uint32_t GraphicsScene::CurrentFrame() const {
    return impl_ ? impl_->frame : 0;
}

bool GraphicsScene::SetPhysicsMode(unsigned mode, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    return impl_->runtime.SetPhysicsMode(mode, reason);
}

bool GraphicsScene::SetCamera(const GraphicsCamera& camera, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (!ValidateCamera(camera, reason))
        return false;
    format::PmmEvaluatedCamera native;
    std::copy(camera.position.begin(), camera.position.end(), native.position.begin());
    std::copy(camera.rotation.begin(), camera.rotation.end(), native.rotation.begin());
    native.distance = camera.distance;
    native.fov = camera.fov;
    native.perspective = camera.perspective;
    native.parentModel = camera.parentModel;
    native.parentBone = camera.parentBone;
    impl_->cameraKeys.clear();
    impl_->frameCount = impl_->baseFrameCount;
    impl_->settings.camera = native;
    reason.clear();
    return true;
}

bool GraphicsScene::SetCameraKey(std::uint32_t frame, const GraphicsCamera& camera,
                                 std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (!ValidateCamera(camera, reason))
        return false;
    impl_->cameraKeys[frame] = camera;
    impl_->frameCount = std::max(impl_->frameCount, frame + 1);
    reason.clear();
    return true;
}

bool GraphicsScene::RemoveCameraKey(std::uint32_t frame, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (!impl_->cameraKeys.erase(frame)) {
        reason = "camera_key_not_found";
        return false;
    }
    impl_->frameCount = impl_->baseFrameCount;
    if (!impl_->cameraKeys.empty()) {
        const auto last = std::prev(impl_->cameraKeys.end());
        impl_->frameCount = std::max(impl_->frameCount, last->first + 1);
    }
    reason.clear();
    return true;
}

void GraphicsScene::ClearCameraOverride() {
    if (!impl_)
        return;
    impl_->cameraKeys.clear();
    impl_->settings.camera.reset();
    impl_->frameCount = impl_->baseFrameCount;
}

void GraphicsScene::SetPlaybackLoop(bool enabled) {
    if (!impl_)
        return;
    impl_->playbackLoop = enabled;
    if (auto* session = impl_->runtime.Session())
        session->SetPlaybackLoop(enabled);
}

bool GraphicsScene::PlaybackLoop() const {
    return impl_ && impl_->playbackLoop;
}

void GraphicsScene::SetAdvanceFrameLimit(std::uint32_t frames) {
    if (impl_ && frames > 0)
        impl_->advanceFrameLimit = frames;
}

std::uint32_t GraphicsScene::AdvanceFrameLimit() const {
    return impl_ ? impl_->advanceFrameLimit : 0;
}

bool GraphicsScene::HasCameraOverride() const {
    return impl_ && (impl_->settings.camera.has_value() || !impl_->cameraKeys.empty());
}

bool GraphicsScene::HasFixedCamera() const {
    return impl_ && impl_->settings.camera.has_value() && impl_->cameraKeys.empty();
}

bool GraphicsScene::HasCameraKeys() const {
    return impl_ && !impl_->cameraKeys.empty();
}

bool GraphicsScene::ClearCameraKeys() {
    if (!impl_ || impl_->cameraKeys.empty())
        return false;
    impl_->cameraKeys.clear();
    impl_->frameCount = impl_->baseFrameCount;
    return true;
}

bool GraphicsScene::CurrentCamera(GraphicsCamera& camera) const {
    if (!impl_)
        return false;
    const format::PmmEvaluatedCamera* source = nullptr;
    if (impl_->settings.camera)
        source = &*impl_->settings.camera;
    else if (const auto* session = impl_->runtime.Session())
        source = &session->Pose().camera;
    if (!source)
        return false;
    std::copy(source->position.begin(), source->position.end(), camera.position.begin());
    std::copy(source->rotation.begin(), source->rotation.end(), camera.rotation.begin());
    camera.distance = source->distance;
    camera.fov = source->fov;
    camera.perspective = source->perspective;
    camera.parentModel = source->parentModel;
    camera.parentBone = source->parentBone;
    return true;
}

bool GraphicsScene::SetPlaybackRange(std::uint32_t start, std::uint32_t end, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (impl_->frameCount > 0)
        end = std::min(end, impl_->frameCount - 1);
    if (!impl_->runtime.Session()) {
        if (start > end) {
            reason = "playback_range_invalid";
            return false;
        }
        impl_->manualPlaybackStart = start;
        impl_->manualPlaybackEnd = end;
        impl_->manualPlaybackRange = true;
        impl_->playbackRangeSet = true;
        impl_->playbackAccumulator = 0;
        if (impl_->frame < start)
            return SeekInternal(start, reason, false);
        if (impl_->frame > end)
            return SeekInternal(end, reason, false);
        reason.clear();
        return true;
    }
    if (!impl_->runtime.Session()->SetPlaybackRange(start, end, reason))
        return false;
    impl_->playbackRangeSet = true;
    impl_->playbackAccumulator = 0;
    if (impl_->frame < start)
        return SeekInternal(start, reason, false);
    if (impl_->frame > end)
        return SeekInternal(end, reason, false);
    return true;
}

void GraphicsScene::ClearPlaybackRange() {
    if (!impl_)
        return;
    impl_->playbackRangeSet = false;
    impl_->manualPlaybackRange = false;
    impl_->playbackAccumulator = 0;
    if (auto* session = impl_->runtime.Session())
        session->ClearPlaybackRange();
}

bool GraphicsScene::SaveScene(const std::filesystem::path& path, std::string& reason) const {
    if (!impl_ || !impl_->runtime.Session()) {
        reason = "graphics_scene_pmm_required";
        return false;
    }
    if (path.empty()) {
        reason = "graphics_scene_save_empty_path";
        return false;
    }
    errno = 0;
    std::FILE* file = std::fopen(path.string().c_str(), "wb");
    if (!file) {
        switch (errno) {
        case ENOENT:
            reason = "graphics_scene_save_path_not_found";
            break;
        case EISDIR:
            reason = "graphics_scene_save_is_directory";
            break;
        case EACCES:
        case EPERM:
            reason = "graphics_scene_save_permission_denied";
            break;
        case EROFS:
            reason = "graphics_scene_save_read_only";
            break;
        default:
            reason = "graphics_scene_save_open_failed";
            break;
        }
        return false;
    }
    const bool saved = impl_->runtime.Session()->Save(WriteBytes, file);
    const bool flushed = std::fflush(file) == 0 && std::ferror(file) == 0;
    const bool closed = std::fclose(file) == 0;
    if (!saved || !flushed || !closed) {
        reason = "graphics_scene_save_failed";
        return false;
    }
    reason.clear();
    return true;
}

bool GraphicsScene::SetPhysicsFloor(bool enabled, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    impl_->runtime.SetPhysicsFloor(enabled);
    reason.clear();
    return true;
}

bool GraphicsScene::SetFpsLimit(unsigned limit, std::string& reason) {
    if (!impl_) {
        reason = "graphics_scene_not_loaded";
        return false;
    }
    if (!impl_->runtime.Session()) {
        reason = "scene_fps_limit_requires_pmm";
        return false;
    }
    if (!impl_->runtime.SetFrameLimit(limit)) {
        reason = "scene_fps_limit_invalid";
        return false;
    }
    reason.clear();
    return true;
}

namespace detail {

const runtime::SceneRuntime* GraphicsSceneRuntime(const GraphicsScene& scene) {
    return scene.impl_ ? &scene.impl_->runtime : nullptr;
}

format::PmmEvaluatedCamera EvaluateVmdCamera(const format::VmdDocument& motion, std::uint32_t frame,
                                             format::PmmCameraInterpolation mode) {
    return EvaluateCamera(motion, frame, mode);
}

} // namespace detail

} // namespace mikudancestudio::graphics
