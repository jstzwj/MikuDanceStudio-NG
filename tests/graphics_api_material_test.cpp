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
    std::printf("graphics_api_material: line %d: %s\n", line, what);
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
        std::printf("graphics_api_material skipped: model/assets not found\n");
        return 77;
    }

    std::ifstream modelFile(modelPath, std::ios::binary);
    if (!modelFile)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &modelFile, document))
        return Fail(__LINE__, "parse model");

    format::VmdDocument motion;
    motion.hasCameraSection = false;
    for (const auto& morph : document.pmx.morphs) {
        if (morph.header.type != 8) // PMX material morph
            continue;
        std::string utf8, encoded;
        if (morph.names[0].empty() ||
            !text::DecodeUtf16Le(morph.names[0].data(), morph.names[0].size(), utf8) ||
            !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
            continue;
        format::VmdMorphKey first, second;
        std::memcpy(first.name.data(), encoded.data(), encoded.size());
        second.name = first.name;
        second.frame = 30;
        second.value = 1;
        motion.morphs.push_back(first);
        motion.morphs.push_back(second);
    }
    if (motion.morphs.empty()) {
        std::printf("graphics_api_material skipped: no material morphs\n");
        return 77;
    }

    const auto temp = std::filesystem::temp_directory_path() / "mds_material.vmd";
    std::FILE* file = std::fopen(temp.string().c_str(), "wb");
    if (!file)
        return Fail(__LINE__, "create vmd");
    const bool wrote = format::WriteVmd(file, motion);
    std::fclose(file);
    CHECK(wrote);

    GraphicsSceneDesc description;
    description.modelPath = modelPath;
    description.modelMotionPath = temp;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    std::filesystem::remove(temp);
    if (!scene) {
        std::printf("graphics_api_material load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_material skipped: %s\n", reason.c_str());
        return 77;
    }

    CHECK(scene->Seek(0, reason));
    SceneFrame first;
    CHECK(scene->Build(first, reason));
    RenderTargetReadback a;
    CHECK(Render(*host, first, a, reason));
    CHECK(scene->Seek(30, reason));
    SceneFrame second;
    CHECK(scene->Build(second, reason));
    RenderTargetReadback b;
    CHECK(Render(*host, second, b, reason));
    CHECK(a.bytes.size() == b.bytes.size());
    CHECK(a.bytes != b.bytes);
    std::printf("graphics_api_material passed (material_morphs=%zu, bytes=%zu)\n",
                motion.morphs.size() / 2, a.bytes.size());
    return 0;
}
