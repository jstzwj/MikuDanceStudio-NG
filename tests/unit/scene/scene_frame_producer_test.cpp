#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include <fstream>
#include <cstdio>
#include <stdexcept>
using namespace mikudancestudio;
std::string reason;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            throw std::runtime_error(std::string(#x) + ": " + reason);                             \
    } while (0)
int Read(void* p, void* out, std::size_t n) {
    auto& file = *static_cast<std::ifstream*>(p);
    file.read(static_cast<char*>(out), n);
    return int(file.gcount());
}
std::map<std::uint64_t, std::uint64_t> Keys(const rhi::RenderFrame& frame) {
    std::map<std::uint64_t, std::uint64_t> result;
    for (const auto& r : frame.resources)
        result.emplace(r.key.id, r.key.version);
    return result;
}
int main(int argc, char** argv) try {
    CHECK(argc == 3);
    const auto root = std::filesystem::path(argv[1]);
    format::ModelDocument document;
    std::ifstream file(root / "triangle.pmx", std::ios::binary);
    CHECK(format::ReadModelDocument(Read, &file, document));
    runtime::SceneRuntime scene;
    CHECK(scene.LoadModel(document, reason));
    render::SceneRenderSources sources;
    sources.models.emplace(0, root / "triangle.pmx");
    rhi::FileAssetSource assets(argv[2]);
    render::SceneFrameProducer producer;
    CHECK(producer.Load(scene, sources, assets, reason));
    render::SceneRenderSettings settings;
    settings.width = 63;
    settings.height = 47;
    settings.shadow.mode = 1;
    settings.shadow.mapSize = 32;
    {
        render::SceneRenderList list;
        CHECK(producer.ExtractScene(scene, settings, list, reason, false));
        CHECK(!list.draws.empty());
        list.draws.resize(1);
        auto& draw = list.draws.front();
        draw.sceneObject = 257;
        auto& m = draw.material;
        m.diffuse[3] = .5f;
        m.specular = {};
        rt::RtScene reference;
        const auto convert = [&] {
            return render::BuildReferenceScene(list, {}, reference, reason);
        };
        CHECK(convert());
        CHECK(reference.materials.at(0).transmission == 0 && reference.materials[0].opacity == .5f);
        m.specular[1] = .04f;
        m.objectOpacity = .5f;
        CHECK(convert());
        CHECK(reference.materials[0].transmission == 0 && reference.materials[0].opacity == .5f);
        m.diffuse[3] = .25f;
        CHECK(convert());
        CHECK(reference.materials[0].transmission == 1 && reference.materials[0].ior > 1.f &&
              reference.materials[0].extinction[0] == 0 && reference.materials[0].opacity == .5f);
        m.additive = true;
        CHECK(convert());
        CHECK(reference.materials[0].transmission == 0 && reference.materials[0].opacity == .25f);
    }
    rhi::RenderFrame first, second;
    const auto updates = scene.Counters().frames;
    CHECK(producer.Build(scene, settings, first, reason) &&
          producer.Build(scene, settings, second, reason));
    CHECK(scene.Counters().frames == updates && Keys(first) == Keys(second));
    CHECK(rhi::ValidateRenderFrame(first));
    settings.display.wireframe = true;
    CHECK(producer.Build(scene, settings, second, reason) && rhi::ValidateRenderFrame(second));
    bool modelEdges = false;
    for (const auto& pass : second.passes)
        for (const auto& draw : pass.draws) {
            CHECK(draw.pipeline.shadow.mode != rhi::BuiltinShadowMode::Outline);
            if (draw.pipeline.shadow.mode == rhi::BuiltinShadowMode::Depth ||
                draw.pipeline.vertexLayout == rhi::VertexLayout::PositionColor ||
                draw.pipeline.postProcess.mode != rhi::PostProcessMode::None)
                CHECK(!draw.pipeline.raster.wireframe);
            modelEdges |= draw.pipeline.raster.wireframe;
        }
    CHECK(modelEdges && scene.Counters().frames == updates);
    const auto solidKeys = Keys(first);
    // Omitted outlines no longer publish their unused geometry. All resources
    // still referenced by the wireframe retain their original identity/version.
    for (const auto& [id, version] : Keys(second))
        CHECK(solidKeys.count(id) && solidKeys.at(id) == version);
    settings.display.wireframe = false;
    const auto compareFresh = [&] {
        render::SceneFrameProducer fresh;
        rhi::RenderFrame reference;
        CHECK(fresh.Load(scene, sources, assets, reason));
        CHECK(producer.Build(scene, settings, second, reason));
        CHECK(fresh.Build(scene, settings, reference, reason));
        CHECK(second.resources.size() == reference.resources.size());
        for (std::size_t i = 0; i < second.resources.size(); ++i) {
            const auto& a = second.resources[i];
            const auto& b = reference.resources[i];
            CHECK(a.kind == b.kind && a.vertexLayout == b.vertexLayout && a.bytes == b.bytes);
        }
    };
    // A new viewport/outline mode must update camera-dependent geometry even
    // when the CPU pose did not publish. Compare with an uncached producer.
    settings.width = 127;
    settings.height = 91;
    compareFresh();
    settings.shadow.mode = 2;
    compareFresh();
    settings.shadow.mode = 0;
    compareFresh();
    settings.width = 63;
    settings.height = 47;
    settings.shadow.mode = 1;
    settings.width = 0;
    second.finalColor = 123;
    CHECK(!producer.Build(scene, settings, second, reason) && second.finalColor == 123 &&
          scene.Counters().frames == updates);
    settings.width = 63;
    format::VmdDocument motion;
    format::VmdBoneKey key;
    key.name[0] = 'B';
    key.frame = 10;
    key.position[0] = 4;
    key.rotation[3] = 1;
    motion.bones.push_back(key);
    std::shared_ptr<const runtime::MotionClip> clip;
    CHECK(runtime::MotionClip::Create(scene.Resource(0), motion, clip, reason));
    CHECK(scene.BindMotion(0, clip, reason) && scene.Seek(10, reason) &&
          producer.Build(scene, settings, second, reason));
    const auto oldKeys = Keys(first), newKeys = Keys(second);
    CHECK(oldKeys.size() == newKeys.size());
    bool changed = false;
    for (const auto& [id, version] : oldKeys) {
        CHECK(newKeys.count(id) && newKeys.at(id) >= version);
        changed = changed || newKeys.at(id) > version;
    }
    CHECK(changed);
    CHECK(rhi::ValidateRenderFrame(second));
    compareFresh();
    // A resource replacement cannot silently reuse a prior scene's geometry.
    CHECK(scene.LoadModel(document, reason));
    second.finalColor = 123;
    CHECK(!producer.Build(scene, settings, second, reason) && second.finalColor == 123 &&
          reason == "model_resource_changed_reload_required");
    auto invalid = sources;
    invalid.models.clear();
    CHECK(!producer.Load(scene, invalid, assets, reason));
    CHECK(producer.Load(scene, sources, assets, reason) &&
          producer.Build(scene, settings, second, reason));
    for (const auto& [id, version] : Keys(second))
        if (id != UINT64_MAX)
            CHECK(!oldKeys.count(id));
    CHECK(rhi::ValidateRenderFrame(second));
    // Reload the PMX against the generated 3x3 map. Check the published
    // material resource, including the D3DX top-left sample and terminal mip.
    sources.models.at(0) = root / "npot/triangle.pmx";
    CHECK(producer.Load(scene, sources, assets, reason) &&
          producer.Build(scene, settings, second, reason));
    bool foundNpot = false;
    for (const auto& resource : second.resources) {
        const auto& levels = resource.texture.levels;
        if (levels.size() != 3 || levels[0].width != 4 || levels[0].height != 4)
            continue;
        CHECK(!resource.texture.generateMips && levels[1].width == 2 && levels[1].height == 2 &&
              levels[2].width == 1 && levels[2].height == 1);
        const auto& top = levels[0].pixels;
        CHECK(top[0] == 48 && top[1] == 48 && top[2] == 21 && top[3] == 255);
        CHECK(levels[2].pixels == std::vector<std::uint8_t>({127, 127, 113, 255}));
        foundNpot = true;
    }
    CHECK(foundNpot && rhi::ValidateRenderFrame(second));
    CHECK(scene.UnloadModel(0, reason) && producer.Build(scene, settings, second, reason));
    CHECK(rhi::ValidateRenderFrame(second));
    std::puts(
        "P2 snapshot -> shared RHI: stable versions, deformation, atomic failure, replacement and unload passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
