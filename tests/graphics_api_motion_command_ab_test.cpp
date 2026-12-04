#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/model_reader.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_motion_command_ab: line %d: %s\n", line, what);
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

bool RenderOld(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
               std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    const char* configuredModel = std::getenv("MDS_TEST_MODEL");
    const char* configuredCamera = std::getenv("MDS_TEST_CAMERA");
    const auto modelPath = configuredModel && std::filesystem::exists(configuredModel)
                               ? std::filesystem::path(configuredModel)
                               : std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME")
                                                                           : "") /
                                     "Public/mmd_resource/sour-miku/miku/miku.pmx";
    if (!assets || !std::filesystem::exists(assets) || !std::filesystem::exists(modelPath)) {
        std::printf("graphics_api_motion_command_ab skipped: inputs not found\n");
        return 77;
    }

    std::ifstream modelFile(modelPath, std::ios::binary);
    format::ModelDocument document;
    if (!modelFile || !format::ReadModelDocument(Read, &modelFile, document) ||
        document.pmx.bones.empty())
        return Fail(__LINE__, "read model bones");

    // Prefer a real dance VMD when the caller provides one. Otherwise build a
    // deterministic center-bone rotation so the test still runs everywhere.
    const char* configuredMotion = std::getenv("MDS_TEST_MOTION");
    const bool useConfiguredMotion =
        configuredMotion && std::filesystem::is_regular_file(configuredMotion);
    std::filesystem::path motionPath;
    bool temporaryMotion = false;
    std::vector<std::uint32_t> probeFrames{0, 10, 20, 30};
    if (useConfiguredMotion) {
        motionPath = configuredMotion;
        std::FILE* input = std::fopen(motionPath.string().c_str(), "rb");
        CHECK(input != nullptr);
        format::VmdDocument realMotion;
        const bool read = format::ReadVmd(input, realMotion);
        CHECK(std::fclose(input) == 0);
        CHECK(read);
        std::uint32_t maxFrame = 0;
        for (const auto& key : realMotion.bones)
            maxFrame = std::max(maxFrame, key.frame);
        for (const auto& key : realMotion.morphs)
            maxFrame = std::max(maxFrame, key.frame);
        for (const auto& key : realMotion.cameras)
            maxFrame = std::max(maxFrame, key.frame);
        CHECK(maxFrame >= 30);
        probeFrames = {0, maxFrame / 3, (maxFrame * 2) / 3, maxFrame};
        std::printf("graphics_api_motion_command_ab motion=%s bones=%zu frames=%u\n",
                    motionPath.filename().string().c_str(), realMotion.bones.size(), maxFrame);
    } else {
        format::VmdDocument motion;
        motion.hasCameraSection = false;
        motion.modelName.fill('\0');
        std::string selectedEncoded;
        for (const auto& bone : document.pmx.bones) {
            if (bone.names[0].empty())
                continue;
            std::string utf8, encoded;
            if (!text::DecodeUtf16Le(bone.names[0].data(), bone.names[0].size(), utf8) ||
                !text::EncodeCp932(utf8, encoded) || encoded.empty() || encoded.size() >= 15)
                continue;
            if (selectedEncoded.empty())
                selectedEncoded = encoded;
            if (utf8.find("センター") != std::string::npos ||
                utf8.find("center") != std::string::npos) {
                selectedEncoded = encoded;
                break;
            }
        }
        CHECK(!selectedEncoded.empty());
        format::VmdBoneKey first;
        format::VmdBoneKey second;
        std::memcpy(first.name.data(), selectedEncoded.data(), selectedEncoded.size());
        second.name = first.name;
        first.frame = 0;
        second.frame = 30;
        first.rotation[3] = 1;
        // 10 degrees around Y: visible weighted deformation without large framing drift.
        const float rotation[4] = {0, 0.087156f, 0, 0.996195f};
        std::copy_n(rotation, 4, second.rotation);
        motion.bones.push_back(first);
        motion.bones.push_back(second);
        CHECK(!motion.bones.empty());

        motionPath = std::filesystem::temp_directory_path() /
                     ("mds_motion_command_ab_" +
                      std::to_string(static_cast<unsigned long>(std::rand())) + ".vmd");
        std::FILE* vmd = std::fopen(motionPath.string().c_str(), "wb");
        CHECK(vmd != nullptr);
        const bool wrote = format::WriteVmd(vmd, motion);
        CHECK(std::fclose(vmd) == 0);
        CHECK(wrote);
        temporaryMotion = true;
    }

    unsigned size = 96;
    if (const char* configuredSize = std::getenv("MDS_AB_SIZE")) {
        const int parsed = std::atoi(configuredSize);
        if (parsed >= 64 && parsed <= 1024)
            size = static_cast<unsigned>(parsed);
    }
    GraphicsSceneDesc description;
    description.modelPath = modelPath;
    description.assetsDirectory = assets;
    description.modelMotionPath = motionPath;
    if (configuredCamera && std::filesystem::exists(configuredCamera))
        description.cameraMotionPath = configuredCamera;
    description.width = size;
    description.height = size;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene)
        return Fail(__LINE__, reason.c_str());

    auto host = GraphicsHost::CreateOffscreen(size, size, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_motion_command_ab skipped: %s\n", reason.c_str());
        return 77;
    }

    // Isolate the model VMD: no camera VMD, so any readback change must come
    // from the CPU bone animation being uploaded to the GPU.
    GraphicsSceneDesc modelOnlyDescription = description;
    modelOnlyDescription.cameraMotionPath.clear();
    auto modelOnly = GraphicsScene::Load(modelOnlyDescription, reason);
    if (!modelOnly)
        return Fail(__LINE__, reason.c_str());
    // Optional fixed camera for visual evidence. The A/B scene above still
    // uses the supplied VMD camera, if any.
    if (const char* fixed = std::getenv("MDS_AB_FIXED_CAMERA"); fixed && std::string(fixed) == "1") {
        GraphicsCamera camera;
        camera.position = {0, 10, 0};
        camera.distance = -45;
        camera.fov = 45;
        CHECK(modelOnly->SetCamera(camera, reason));
    }
    const char* outputDirectory = std::getenv("MDS_AB_OUTPUT_DIR");
    if (outputDirectory)
        std::filesystem::create_directories(outputDirectory);
    std::vector<std::uint8_t> modelOnlyFirst;
    std::vector<std::uint8_t> modelOnlyLast;
    for (const auto frame : probeFrames) {
        CHECK(modelOnly->Seek(frame, reason));
        SceneFrame modelOnlyFrame;
        CHECK(modelOnly->Build(modelOnlyFrame, reason));
        RenderTargetReadback modelOnlyReadback;
        CHECK(RenderOld(*host, modelOnlyFrame, modelOnlyReadback, reason));
        if (frame == probeFrames.front())
            modelOnlyFirst = modelOnlyReadback.bytes;
        else
            modelOnlyLast = modelOnlyReadback.bytes;
        if (outputDirectory)
            WritePpm(std::filesystem::path(outputDirectory) /
                         ("model-frame" + std::to_string(frame) + ".ppm"),
                     modelOnlyReadback.width, modelOnlyReadback.height,
                     modelOnlyReadback.bytes);
    }
    CHECK(!modelOnlyFirst.empty());
    CHECK(modelOnlyFirst != modelOnlyLast);

    std::vector<std::uint8_t> previousOld;
    bool motionChangedGpuData = false;
    for (const auto frame : probeFrames) {
        CHECK(scene->Seek(frame, reason));
        SceneFrame oldFrame;
        CHECK(scene->Build(oldFrame, reason));
        RenderTargetReadback oldReadback;
        CHECK(RenderOld(*host, oldFrame, oldReadback, reason));

        CommandBuffer commands;
        RenderTextureHandle target;
        CHECK(scene->BuildCommandBuffer(commands, target, reason));
        GraphicsFence fence;
        CHECK(host->SubmitCommandBuffer(commands, &fence, reason));
        CHECK(fence.Wait(10000));
        RenderTargetReadback newReadback;
        CHECK(host->ReadTarget(target, newReadback, reason));

        CHECK(oldReadback.bytes == newReadback.bytes);
        CHECK(!oldReadback.bytes.empty());
        if (outputDirectory) {
            const std::filesystem::path directory = outputDirectory;
            WritePpm(directory / ("motion-frame" + std::to_string(frame) + "-a.ppm"),
                     oldReadback.width, oldReadback.height, oldReadback.bytes);
            WritePpm(directory / ("motion-frame" + std::to_string(frame) + "-b.ppm"),
                     newReadback.width, newReadback.height, newReadback.bytes);
        }
        if (!previousOld.empty() && previousOld != oldReadback.bytes)
            motionChangedGpuData = true;
        previousOld = oldReadback.bytes;
    }
    CHECK(motionChangedGpuData);
    if (temporaryMotion)
        std::filesystem::remove(motionPath);
    std::printf("graphics_api_motion_command_ab passed (frames=%zu, bytes=%zu)\n",
                probeFrames.size(), previousOld.size());
    return 0;
}
