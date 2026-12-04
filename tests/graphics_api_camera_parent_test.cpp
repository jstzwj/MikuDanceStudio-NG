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
    std::printf("graphics_api_camera_parent: line %d: %s\n", line, what);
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
           host.ReadTarget(frame, readback, reason);
}
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_camera_parent skipped: inputs not found\n");
        return 77;
    }
    std::ifstream modelFile(model, std::ios::binary);
    if (!modelFile)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &modelFile, document) || document.pmx.bones.empty())
        return Fail(__LINE__, "parse model");

    std::string utf8, encoded;
    CHECK(text::DecodeUtf16Le(document.pmx.bones.front().names[0].data(),
                              document.pmx.bones.front().names[0].size(), utf8));
    CHECK(text::EncodeCp932(utf8, encoded));
    format::VmdDocument motion;
    motion.hasCameraSection = false;
    format::VmdBoneKey first, second;
    std::memcpy(first.name.data(), encoded.data(), encoded.size());
    second.name = first.name;
    first.rotation[3] = second.rotation[3] = 1;
    second.frame = 30;
    second.position[1] = 5;
    motion.bones = {first, second};
    const auto motionPath = std::filesystem::temp_directory_path() / "mds_parent_bone.vmd";
    std::FILE* file = std::fopen(motionPath.string().c_str(), "wb");
    CHECK(file != nullptr);
    CHECK(format::WriteVmd(file, motion));
    std::fclose(file);

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.modelMotionPath = motionPath;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene)
        return Fail(__LINE__, "scene load");
    GraphicsSceneDesc plainDescription = description;
    auto plainScene = GraphicsScene::Load(plainDescription, reason);
    std::filesystem::remove(motionPath);
    if (!plainScene)
        return Fail(__LINE__, "plain scene load");
    GraphicsCamera camera;
    camera.position = {0, 10, -30};
    camera.parentModel = 0;
    camera.parentBone = 0;
    CHECK(scene->SetCamera(camera, reason));
    GraphicsCamera current;
    CHECK(scene->CurrentCamera(current));
    CHECK(current.parentModel == 0 && current.parentBone == 0);

    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_camera_parent skipped: %s\n", reason.c_str());
        return 77;
    }
    GraphicsCamera plainCamera = camera;
    plainCamera.parentModel = -1;
    plainCamera.parentBone = -1;
    CHECK(plainScene->SetCamera(plainCamera, reason));

    CHECK(scene->Seek(0, reason));
    SceneFrame firstFrame;
    CHECK(scene->Build(firstFrame, reason));
    RenderTargetReadback a;
    CHECK(Render(*host, firstFrame, a, reason));
    CHECK(scene->Seek(30, reason));
    SceneFrame secondFrame;
    CHECK(scene->Build(secondFrame, reason));
    RenderTargetReadback b;
    CHECK(Render(*host, secondFrame, b, reason));
    CHECK(a.bytes.size() == b.bytes.size());
    CHECK(a.bytes != b.bytes);

    CHECK(plainScene->Seek(0, reason));
    SceneFrame plainFirst;
    CHECK(plainScene->Build(plainFirst, reason));
    RenderTargetReadback plainA;
    CHECK(Render(*host, plainFirst, plainA, reason));
    CHECK(plainScene->Seek(30, reason));
    SceneFrame plainSecond;
    CHECK(plainScene->Build(plainSecond, reason));
    RenderTargetReadback plainB;
    CHECK(Render(*host, plainSecond, plainB, reason));
    CHECK(a.bytes.size() == plainA.bytes.size());
    CHECK(a.bytes != plainA.bytes);
    CHECK(b.bytes != plainB.bytes);
    std::printf("graphics_api_camera_parent passed (parent vs plain differ, bytes=%zu)\n",
                a.bytes.size());
    return 0;
}
