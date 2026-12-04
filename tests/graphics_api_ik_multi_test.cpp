#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_ik_multi: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

int Read(void* context, void* output, std::size_t size) {
    auto& file = *static_cast<std::ifstream*>(context);
    file.read(static_cast<char*>(output), static_cast<std::streamsize>(size));
    return static_cast<int>(file.gcount());
}

std::filesystem::path HomePath(const char* relative) {
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / relative;
    return {};
}

bool Render(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
            std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}

bool IsIkName(const std::string& name) {
    return name.find("IK") != std::string::npos || name.find("ＩＫ") != std::string::npos ||
           name.find("Ik") != std::string::npos;
}

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        model = configured;
    if (model.empty() || !std::filesystem::exists(model) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_ik_multi skipped: model/assets not found\n");
        return 77;
    }

    std::ifstream modelFile(model, std::ios::binary);
    if (!modelFile)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &modelFile, document))
        return Fail(__LINE__, "parse model");

    format::VmdDocument motion;
    motion.hasCameraSection = false;
    format::VmdIkEntry entry;
    for (const auto& bone : document.pmx.bones) {
        std::string utf8, encoded;
        if (bone.names[0].empty() ||
            !text::DecodeUtf16Le(bone.names[0].data(), bone.names[0].size(), utf8) ||
            !IsIkName(utf8) || !text::EncodeCp932(utf8, encoded) || encoded.empty() ||
            encoded.size() >= entry.name.size())
            continue;
        format::VmdIkEntry current;
        std::memcpy(current.name.data(), encoded.data(), encoded.size());
        current.enabled = 0;
        entry = current;
        // The first pass only counts; the actual entries are appended below.
        break;
    }
    if (entry.name[0] == 0) {
        std::printf("graphics_api_ik_multi skipped: no IK bones\n");
        return 77;
    }

    format::VmdIkKey first;
    first.frame = 0;
    first.visible = 1;
    format::VmdIkKey second;
    second.frame = 10;
    second.visible = 1;
    for (const auto& bone : document.pmx.bones) {
        std::string utf8, encoded;
        if (bone.names[0].empty() ||
            !text::DecodeUtf16Le(bone.names[0].data(), bone.names[0].size(), utf8) ||
            !IsIkName(utf8) || !text::EncodeCp932(utf8, encoded) || encoded.empty() ||
            encoded.size() >= entry.name.size())
            continue;
        format::VmdIkEntry off;
        std::memcpy(off.name.data(), encoded.data(), encoded.size());
        off.enabled = 0;
        format::VmdIkEntry on = off;
        on.enabled = 1;
        first.entries.push_back(off);
        second.entries.push_back(on);
        format::VmdBoneKey boneFirst, boneSecond;
        std::memcpy(boneFirst.name.data(), encoded.data(), encoded.size());
        boneSecond.name = boneFirst.name;
        boneFirst.rotation[3] = boneSecond.rotation[3] = 1;
        boneSecond.frame = 10;
        boneSecond.position[0] = 5;
        motion.bones.push_back(boneFirst);
        motion.bones.push_back(boneSecond);
    }
    motion.ik = {first, second};

    const auto temp = std::filesystem::temp_directory_path() / "mds_ik_multi.vmd";
    std::FILE* file = std::fopen(temp.string().c_str(), "wb");
    if (!file)
        return Fail(__LINE__, "create vmd");
    const bool wrote = format::WriteVmd(file, motion);
    std::fclose(file);
    CHECK(wrote);

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.modelMotionPath = temp;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    std::filesystem::remove(temp);
    if (!scene) {
        std::printf("graphics_api_ik_multi load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    CHECK(scene->FrameCount() > 10);
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_ik_multi skipped: %s\n", reason.c_str());
        return 77;
    }

    CHECK(scene->Seek(0, reason));
    SceneFrame firstFrame;
    CHECK(scene->Build(firstFrame, reason));
    RenderTargetReadback a;
    CHECK(Render(*host, firstFrame, a, reason));
    CHECK(scene->Seek(10, reason));
    SceneFrame secondFrame;
    CHECK(scene->Build(secondFrame, reason));
    RenderTargetReadback b;
    CHECK(Render(*host, secondFrame, b, reason));
    CHECK(a.bytes.size() == b.bytes.size());
    CHECK(a.bytes != b.bytes);

    format::VmdDocument offMotion = motion;
    for (auto& entry : offMotion.ik[1].entries)
        entry.enabled = 0;
    const auto offPath = std::filesystem::temp_directory_path() / "mds_ik_multi_off.vmd";
    std::FILE* offFile = std::fopen(offPath.string().c_str(), "wb");
    CHECK(offFile != nullptr);
    CHECK(format::WriteVmd(offFile, offMotion));
    std::fclose(offFile);
    GraphicsSceneDesc offDescription = description;
    offDescription.modelMotionPath = offPath;
    auto offScene = GraphicsScene::Load(offDescription, reason);
    std::filesystem::remove(offPath);
    if (!offScene) {
        std::printf("graphics_api_ik_multi off load: %s\n", reason.c_str());
        return Fail(__LINE__, "off scene load");
    }
    CHECK(offScene->Seek(10, reason));
    SceneFrame offFrame;
    CHECK(offScene->Build(offFrame, reason));
    RenderTargetReadback offReadback;
    CHECK(Render(*host, offFrame, offReadback, reason));
    CHECK(offReadback.bytes.size() == b.bytes.size());
    CHECK(offReadback.bytes != b.bytes);
    std::printf("graphics_api_ik_multi passed (chains=%zu, ik on != off, bytes=%zu)\n",
                first.entries.size(), a.bytes.size());
    return 0;
}
