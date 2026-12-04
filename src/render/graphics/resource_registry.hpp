#pragma once
#include "mikudancestudio/graphics/types.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "mikudancestudio/rhi_model_replay.hpp"
#include <unordered_map>
#include <vector>

namespace mikudancestudio::graphics::detail {

rhi::TextureFormat MapTextureFormat(GraphicsFormat format);
std::uint32_t MapTextureAccess(std::uint32_t access);
rhi::RenderTextureDesc MapRenderTextureDesc(const RenderTextureDesc& description);

struct RenderTextureRecord {
    RenderTextureDesc publicDescription;
    rhi::RenderTextureDesc description;
};

struct MeshRecord {
    VertexLayout layout = VertexLayout::PositionColor;
    IndexFormat indexFormat = IndexFormat::UInt16;
    std::vector<std::uint8_t> vertices;
    std::vector<std::uint8_t> indices;
};

struct TextureRecord {
    TextureDesc description;
    std::vector<std::uint8_t> pixels;
    std::vector<std::vector<std::uint8_t>> levels;
    bool srgb = false;
};

struct MaterialRecord {
    MaterialDesc description;
};

struct ProgramRecord {
    rhi::ModelReplayDraw draw;
    std::shared_ptr<const std::vector<rhi::ModelReplayResource>> resources;
};

class ResourceRegistry {
public:
    bool AddRenderTexture(RenderTextureHandle handle, const RenderTextureDesc& description,
                          std::string& reason);
    const RenderTextureRecord* FindRenderTexture(RenderTextureHandle handle) const;
    bool RemoveRenderTexture(RenderTextureHandle handle);

    bool AddMesh(MeshHandle handle, const MeshDesc& description, std::string& reason);
    const MeshRecord* FindMesh(MeshHandle handle) const;
    bool RemoveMesh(MeshHandle handle);

    bool AddTexture(TextureHandle handle, const TextureDesc& description, ByteView pixels,
                    std::string& reason);
    const TextureRecord* FindTexture(TextureHandle handle) const;
    bool RemoveTexture(TextureHandle handle);

    bool AddMaterial(MaterialHandle handle, const MaterialDesc& description, std::string& reason);
    const MaterialRecord* FindMaterial(MaterialHandle handle) const;
    bool RemoveMaterial(MaterialHandle handle);

    bool AddProgram(std::uint32_t id, rhi::ModelReplayDraw draw,
                    std::shared_ptr<const std::vector<rhi::ModelReplayResource>> resources);
    const ProgramRecord* FindProgram(std::uint32_t id) const;

private:
    std::unordered_map<std::uint64_t, RenderTextureRecord> renderTextures_;
    std::unordered_map<std::uint64_t, MeshRecord> meshes_;
    std::unordered_map<std::uint64_t, TextureRecord> textures_;
    std::unordered_map<std::uint64_t, MaterialRecord> materials_;
    std::unordered_map<std::uint32_t, ProgramRecord> programs_;
};

} // namespace mikudancestudio::graphics::detail
