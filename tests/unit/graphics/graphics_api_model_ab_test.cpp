#include "mikudancestudio/graphics_host.hpp"
#include "scene_frame_internal.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

using namespace mikudancestudio;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_model_ab: line %d: %s\n", line, what);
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

void WritePpm(const std::filesystem::path& path, unsigned width, unsigned height,
              const std::vector<std::uint8_t>& rgba) {
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return;
    out << "P6\n" << width << ' ' << height << "\n255\n";
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        out.put(static_cast<char>(rgba[i]));
        out.put(static_cast<char>(rgba[i + 1]));
        out.put(static_cast<char>(rgba[i + 2]));
    }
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
        std::printf("graphics_api_model_ab skipped: model not found\n");
        return 77;
    }
    const char* assetDirectory = std::getenv("MDS_TEST_ASSETS");
    if (!assetDirectory || !std::filesystem::exists(assetDirectory)) {
        std::printf("graphics_api_model_ab skipped: asset directory not found\n");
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
    if (!rhi::ValidateRenderFrame(frame))
        return Fail(__LINE__, "validate frame");

    rhi::AttachmentReadback nativeReadback;
    {
        rhi::BackendOptions options;
        options.backend = rhi::Backend::Vulkan;
        auto native = rhi::CreateOffscreenBackendDevice(128, 128, options);
        if (!native) {
            std::printf("graphics_api_model_ab skipped: %s\n", native.reason.c_str());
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
        CHECK(submitted);
        CHECK(native.device->WaitCompletion(token, 10000));
        CHECK(renderer.Collect());
        CHECK(renderer.ReadTarget(1, frame.finalColor, nativeReadback));
    }

    auto host = graphics::GraphicsHost::CreateOffscreen(128, 128,
                                                        graphics::GraphicsDeviceType::Vulkan,
                                                        reason);
    if (!host) {
        std::printf("graphics_api_model_ab skipped: %s\n", reason.c_str());
        return 77;
    }

    auto sceneFrame = graphics::detail::SceneFrameAccess::Make(frame);
    graphics::GraphicsFence fence;
    CHECK(host->SubmitFrame(sceneFrame, &fence, reason));
    CHECK(fence.Wait(10000));
    graphics::RenderTargetReadback publicReadback;
    CHECK(host->ReadTarget(graphics::RenderTextureHandle{frame.finalColor}, publicReadback,
                           reason));
    CHECK(publicReadback.width == nativeReadback.description.width);
    CHECK(publicReadback.height == nativeReadback.description.height);
    CHECK(publicReadback.bytes == nativeReadback.bytes);
    if (const char* output = std::getenv("MDS_AB_OUTPUT_DIR")) {
        const std::filesystem::path directory = output;
        std::filesystem::create_directories(directory);
        const auto stem = path.stem().string();
        WritePpm(directory / (stem + "-a-native.ppm"), nativeReadback.description.width,
                 nativeReadback.description.height, nativeReadback.bytes);
        WritePpm(directory / (stem + "-b-commandbuffer.ppm"), publicReadback.width,
                 publicReadback.height, publicReadback.bytes);
    }
    std::printf("graphics_api_model_ab passed (frame passes=%zu, bytes=%zu)\n",
                frame.passes.size(), nativeReadback.bytes.size());
    return 0;
}
