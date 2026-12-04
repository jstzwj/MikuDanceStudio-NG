#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include "mikudancestudio/text_encoding.hpp"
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
    std::printf("graphics_api_motion: line %d: %s\n", line, what);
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

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto modelPath = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        modelPath = configured;
    if (modelPath.empty() || !std::filesystem::exists(modelPath) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_motion skipped: model/assets not found\n");
        return 77;
    }

    std::ifstream modelFile(modelPath, std::ios::binary);
    if (!modelFile)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &modelFile, document) || document.pmx.bones.empty()) {
        std::printf("graphics_api_motion skipped: no PMX bones\n");
        return 77;
    }

    format::VmdDocument motion;
    motion.hasCameraSection = false;
    motion.modelName.fill('\0');
    for (const auto& bone : document.pmx.bones) {
        const auto& sourceName = bone.names[0];
        std::string utf8, encoded;
        if (sourceName.empty() ||
            !text::DecodeUtf16Le(sourceName.data(), sourceName.size(), utf8) ||
            !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
            continue;
        format::VmdBoneKey first;
        format::VmdBoneKey second;
        std::memcpy(first.name.data(), encoded.data(), encoded.size());
        second.name = first.name;
        first.frame = 0;
        second.frame = 30;
        first.rotation[3] = second.rotation[3] = 1;
        second.position[1] = 3;
        motion.bones.push_back(first);
        motion.bones.push_back(second);
    }

    const auto temp = std::filesystem::temp_directory_path() /
                      ("mds_graphcs_motion_" + std::to_string(std::rand()) + ".vmd");
    std::FILE* vmd = std::fopen(temp.string().c_str(), "wb");
    if (!vmd)
        return Fail(__LINE__, "create vmd");
    const bool wrote = format::WriteVmd(vmd, motion);
    std::fclose(vmd);
    CHECK(wrote);

    GraphicsSceneDesc description;
    description.modelPath = modelPath;
    description.assetsDirectory = assets;
    description.modelMotionPath = temp;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    std::filesystem::remove(temp);
    if (!scene) {
        std::printf("graphics_api_motion load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }

    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_motion skipped: %s\n", reason.c_str());
        return 77;
    }

    CHECK(scene->Seek(0, reason));
    SceneFrame firstFrame;
    CHECK(scene->Build(firstFrame, reason));
    RenderTargetReadback firstReadback;
    CHECK(Render(*host, firstFrame, firstReadback, reason));

    CHECK(scene->Seek(30, reason));
    SceneFrame secondFrame;
    CHECK(scene->Build(secondFrame, reason));
    RenderTargetReadback secondReadback;
    CHECK(Render(*host, secondFrame, secondReadback, reason));

    CHECK(firstReadback.bytes.size() == secondReadback.bytes.size());
    CHECK(firstReadback.bytes != secondReadback.bytes);
    std::printf("graphics_api_motion passed (bones=%zu, bytes=%zu)\n", motion.bones.size() / 2,
                firstReadback.bytes.size());
    return 0;
}
