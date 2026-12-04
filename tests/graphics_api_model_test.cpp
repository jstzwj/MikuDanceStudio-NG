#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_model: line %d: %s\n", line, what);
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

std::filesystem::path ModelPath() {
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        return configured;
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / "Public/mmd_resource/sour-miku/miku/miku.pmx";
    return {};
}

} // namespace

int main() {
    const auto path = ModelPath();
    if (path.empty() || !std::filesystem::exists(path)) {
        std::printf("graphics_api_model skipped: model not found\n");
        return 77;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file)
        return Fail(__LINE__, "open model");
    format::ModelDocument document;
    if (!format::ReadModelDocument(Read, &file, document))
        return Fail(__LINE__, "parse model");

    runtime::SceneRuntime scene;
    std::string reason;
    if (!scene.LoadModel(document, reason)) {
        std::printf("scene load: %s\n", reason.c_str());
        return Fail(__LINE__, "load model");
    }

    render::SceneRenderSources sources;
    sources.models.emplace(0, path);
    const char* assetDirectory = std::getenv("MDS_TEST_ASSETS");
    if (!assetDirectory || !std::filesystem::exists(assetDirectory)) {
        std::printf("graphics_api_model skipped: asset directory not found\n");
        return 77;
    }
    rhi::FileAssetSource assets(assetDirectory);
    render::SceneFrameProducer producer;
    if (!producer.Load(scene, sources, assets, reason)) {
        std::printf("producer load: %s\n", reason.c_str());
        return Fail(__LINE__, "producer load");
    }

    render::SceneRenderSettings settings;
    settings.width = 128;
    settings.height = 128;
    rhi::RenderFrame frame;
    if (!producer.Build(scene, settings, frame, reason)) {
        std::printf("producer build: %s\n", reason.c_str());
        return Fail(__LINE__, "producer build");
    }
    const auto validation = rhi::ValidateRenderFrame(frame);
    if (!validation) {
        std::printf("frame validation: %s\n", validation.reason.c_str());
        return Fail(__LINE__, "validate frame");
    }

    rhi::BackendOptions options;
    options.backend = rhi::Backend::Vulkan;
    auto native = rhi::CreateOffscreenBackendDevice(128, 128, options);
    if (!native) {
        std::printf("graphics_api_model skipped: %s\n", native.reason.c_str());
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    rhi::PreparedModelFrame prepared;
    const auto preparedResult =
        renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen);
    if (!preparedResult) {
        std::printf("prepare: %s\n", preparedResult.reason.c_str());
        return Fail(__LINE__, "prepare");
    }
    rhi::CompletionToken token;
    const auto submitted = renderer.Submit(prepared, token);
    if (!submitted) {
        std::printf("submit: %s\n", submitted.reason.c_str());
        return Fail(__LINE__, "submit");
    }
    CHECK(native.device->WaitCompletion(token, 10000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback readback;
    CHECK(renderer.ReadTarget(1, frame.finalColor, readback));
    CHECK(readback.description.width == 128 && readback.description.height == 128);
    bool nonEmpty = false;
    for (std::size_t i = 3; i < readback.bytes.size(); i += 4)
        nonEmpty |= readback.bytes[i] != 0;
    CHECK(nonEmpty);
    std::printf("graphics_api_model passed (frame passes=%zu draws=%zu)\n", frame.passes.size(),
                validation.draws);
    return 0;
}
