#pragma once
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/types.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "mikudancestudio/rhi_model_replay.hpp"
#include <unordered_map>
#include <vector>

namespace mikudancestudio::graphics::detail {

rhi::TextureFormat MapTextureFormat(GraphicsFormat format);
std::uint32_t MapTextureAccess(std::uint32_t access);
rhi::RenderTextureDesc MapRenderTextureDesc(const RenderTextureDesc& description);
rhi::ShaderProgramDesc MapShaderProgramDesc(const ProgramDesc& description);

struct RenderTextureRecord {
    RenderTextureDesc publicDescription;
    rhi::RenderTextureDesc description;
    bool initialized = false;
};

struct MeshRecord {
    VertexLayout layout = VertexLayout::PositionColor;
    IndexFormat indexFormat = IndexFormat::UInt16;
    // Published once, shared by graph segments and submitted frames.
    rhi::SnapshotBytes vertices;
    rhi::SnapshotBytes indices;
    // Optional zero-copy external replay geometry (used when bridging live
    // scene frames through RenderGraph without duplicating skinned vertices).
    bool externalReplay = false;
    rhi::ModelReplayDraw externalDraw;
    std::shared_ptr<const rhi::ModelReplayResource> externalVertices;
    std::shared_ptr<const rhi::ModelReplayResource> externalIndices;
};

struct TextureRecord {
    TextureDesc description;
    std::vector<rhi::SnapshotBytes> levels;
    bool srgb = false;
    // Optional zero-copy external replay texture resource.
    bool externalReplay = false;
    std::shared_ptr<const rhi::ModelReplayResource> externalTexture;
};

struct MaterialRecord {
    MaterialDesc description;
};

struct ProgramRecord {
    rhi::ModelReplayDraw draw;
    std::shared_ptr<const std::vector<rhi::ModelReplayResource>> resources;
};

// Public generic shader program. Unlike ProgramRecord this is an immutable
// program description, not a prepared draw.
struct ShaderProgramRecord {
    ProgramDesc publicDescription;
    rhi::ShaderProgramDesc nativeDescription;
    std::shared_ptr<const rhi::ShaderProgram> program;
};

class ResourceRegistry {
public:
    bool AddRenderTexture(RenderTextureHandle handle, const RenderTextureDesc& description,
                          std::string& reason, bool initialized = false);
    const RenderTextureRecord* FindRenderTexture(RenderTextureHandle handle) const;
    void MarkRenderTextureInitialized(RenderTextureHandle handle);
    bool RemoveRenderTexture(RenderTextureHandle handle);

    bool AddMesh(MeshHandle handle, const MeshDesc& description, std::string& reason);
    bool AddExternalMesh(MeshHandle handle, const rhi::ModelReplayDraw& draw,
                         std::shared_ptr<const rhi::ModelReplayResource> vertices,
                         std::shared_ptr<const rhi::ModelReplayResource> indices,
                         std::string& reason);
    const MeshRecord* FindMesh(MeshHandle handle) const;
    bool RemoveMesh(MeshHandle handle);

    bool AddTexture(TextureHandle handle, const TextureDesc& description, ByteView pixels,
                    std::string& reason);
    bool AddExternalTexture(TextureHandle handle,
                            std::shared_ptr<const rhi::ModelReplayResource> texture,
                            std::string& reason);
    const TextureRecord* FindTexture(TextureHandle handle) const;
    bool RemoveTexture(TextureHandle handle);

    bool AddMaterial(MaterialHandle handle, const MaterialDesc& description, std::string& reason);
    const MaterialRecord* FindMaterial(MaterialHandle handle) const;
    bool RemoveMaterial(MaterialHandle handle);

    bool AddProgram(std::uint32_t id, rhi::ModelReplayDraw draw,
                    std::shared_ptr<const std::vector<rhi::ModelReplayResource>> resources);
    const ProgramRecord* FindProgram(std::uint32_t id) const;

    // Copy immutable upload records (meshes, textures, materials) without
    // render targets or compiled programs. Used when a graph frame is lowered
    // through CompileSceneCommands: targets and programs are rebuilt from the
    // frame itself, while uploads come from the owning GraphicsContext.
    void CopyAssetsFrom(const ResourceRegistry& other);
    // Copy immutable assets plus render targets/programs (used when a public
    // SceneFrame is replayed inside a RenderGraph).
    void CopyAllFrom(const ResourceRegistry& other);

    bool AddShaderProgram(ProgramHandle handle, const ProgramDesc& description,
                          std::shared_ptr<const rhi::ShaderProgram> program, std::string& reason);
    const ShaderProgramRecord* FindShaderProgram(ProgramHandle handle) const;
    bool RemoveShaderProgram(ProgramHandle handle);

private:
    std::unordered_map<std::uint64_t, RenderTextureRecord> renderTextures_;
    std::unordered_map<std::uint64_t, MeshRecord> meshes_;
    std::unordered_map<std::uint64_t, TextureRecord> textures_;
    std::unordered_map<std::uint64_t, MaterialRecord> materials_;
    std::unordered_map<std::uint32_t, ProgramRecord> programs_;
    std::unordered_map<std::uint64_t, ShaderProgramRecord> shaderPrograms_;
};

} // namespace mikudancestudio::graphics::detail
