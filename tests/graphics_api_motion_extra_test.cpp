#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cmath>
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
    std::printf("graphics_api_motion_extra: line %d: %s\n", line, what);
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

bool Differs(const std::filesystem::path& model, const std::filesystem::path& assets,
             const format::VmdDocument& motion, std::string& reason) {
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host)
        return false;
    const auto temp = std::filesystem::temp_directory_path() /
                      ("mds_motion_extra_" + std::to_string(std::rand()) + ".vmd");
    std::FILE* file = std::fopen(temp.string().c_str(), "wb");
    if (!file)
        return false;
    const bool wrote = format::WriteVmd(file, motion);
    std::fclose(file);
    if (!wrote) {
        std::filesystem::remove(temp);
        return false;
    }
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.modelMotionPath = temp;
    description.width = 128;
    description.height = 128;
    auto scene = GraphicsScene::Load(description, reason);
    std::filesystem::remove(temp);
    if (!scene)
        return false;
    SceneFrame first;
    SceneFrame second;
    RenderTargetReadback a, b;
    if (!scene->Seek(0, reason) || !scene->Build(first, reason) ||
        !Render(*host, first, a, reason)) {
        std::printf("motion extra frame0: %s\n", reason.c_str());
        return false;
    }
    if (!scene->Seek(30, reason) || !scene->Build(second, reason) ||
        !Render(*host, second, b, reason)) {
        std::printf("motion extra frame30: %s\n", reason.c_str());
        return false;
    }
    return a.bytes.size() == b.bytes.size() && a.bytes != b.bytes;
}

bool BoneName(const format::ModelDocument& model, std::string& name) {
    if (model.pmx.bones.empty())
        return false;
    std::string utf8;
    return text::DecodeUtf16Le(model.pmx.bones[0].names[0].data(),
                              model.pmx.bones[0].names[0].size(), utf8) &&
           text::EncodeCp932(utf8, name) && !name.empty() && name.size() < 15;
}

bool MorphName(const format::ModelDocument& model, std::string& name) {
    if (model.pmx.morphs.empty())
        return false;
    std::string utf8;
    return text::DecodeUtf16Le(model.pmx.morphs[0].names[0].data(),
                              model.pmx.morphs[0].names[0].size(), utf8) &&
           text::EncodeCp932(utf8, name) && !name.empty() && name.size() < 15;
}

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto modelPath = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        modelPath = configured;
    if (modelPath.empty() || !std::filesystem::exists(modelPath) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_motion_extra skipped: model/assets not found\n");
        return 77;
    }
    std::ifstream modelFile(modelPath, std::ios::binary);
    if (!modelFile)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &modelFile, document))
        return Fail(__LINE__, "parse model");

    std::string reason;

    format::VmdDocument rotation;
    rotation.hasCameraSection = false;
    const float angle = 3.14159265358979323846f / 2;
    for (const auto& modelBone : document.pmx.bones) {
        std::string utf8, encoded;
        if (modelBone.names[0].empty() ||
            !text::DecodeUtf16Le(modelBone.names[0].data(), modelBone.names[0].size(), utf8) ||
            !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
            continue;
        format::VmdBoneKey first;
        format::VmdBoneKey second;
        std::memcpy(first.name.data(), encoded.data(), encoded.size());
        second.name = first.name;
        first.rotation[3] = second.rotation[3] = 1;
        second.frame = 30;
        second.rotation[1] = std::sin(angle / 2);
        second.rotation[3] = std::cos(angle / 2);
        rotation.bones.push_back(first);
        rotation.bones.push_back(second);
    }
    CHECK(!rotation.bones.empty());
    CHECK(Differs(modelPath, assets, rotation, reason));

    format::VmdDocument expression;
    expression.hasCameraSection = false;
    for (const auto& modelBone : document.pmx.bones) {
        std::string utf8, encoded;
        if (modelBone.names[0].empty() ||
            !text::DecodeUtf16Le(modelBone.names[0].data(), modelBone.names[0].size(), utf8) ||
            !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
            continue;
        format::VmdBoneKey first;
        format::VmdBoneKey second;
        std::memcpy(first.name.data(), encoded.data(), encoded.size());
        second.name = first.name;
        first.rotation[3] = second.rotation[3] = 1;
        second.frame = 30;
        expression.bones.push_back(first);
        expression.bones.push_back(second);
        break;
    }
    for (const auto& modelMorph : document.pmx.morphs) {
        std::string utf8, encoded;
        if (modelMorph.names[0].empty() ||
            !text::DecodeUtf16Le(modelMorph.names[0].data(), modelMorph.names[0].size(), utf8) ||
            !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
            continue;
        format::VmdMorphKey first;
        format::VmdMorphKey second;
        std::memcpy(first.name.data(), encoded.data(), encoded.size());
        second.name = first.name;
        second.frame = 30;
        second.value = 1;
        expression.morphs.push_back(first);
        expression.morphs.push_back(second);
    }
    CHECK(!expression.morphs.empty());
    CHECK(Differs(modelPath, assets, expression, reason));

    std::printf("graphics_api_motion_extra passed (bones=%zu morphs=%zu)\n",
                rotation.bones.size() / 2, expression.morphs.size() / 2);
    return 0;
}
