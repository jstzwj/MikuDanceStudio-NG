#include "resource_registry.hpp"
#include "mikudancestudio/rhi_model_pipeline.hpp"
#include <algorithm>
#include <cmath>

namespace mikudancestudio::graphics::detail {

rhi::TextureFormat MapTextureFormat(GraphicsFormat format) {
    switch (format) {
    case GraphicsFormat::Rgba8Unorm:
    case GraphicsFormat::Rgba8Srgb:
        return rhi::TextureFormat::Rgba8;
    case GraphicsFormat::R8Unorm:
        return rhi::TextureFormat::R8Unorm;
    case GraphicsFormat::Rg8Unorm:
        return rhi::TextureFormat::Rg8Unorm;
    case GraphicsFormat::R16Float:
        return rhi::TextureFormat::R16Float;
    case GraphicsFormat::R32Float:
        return rhi::TextureFormat::R32Float;
    case GraphicsFormat::Rgba16Float:
        return rhi::TextureFormat::Rgba16Float;
    case GraphicsFormat::Depth24Stencil8:
        return rhi::TextureFormat::Depth24Stencil8;
    case GraphicsFormat::Depth32FloatStencil8:
        return rhi::TextureFormat::DepthStencil;
    }
    return rhi::TextureFormat::Rgba8;
}

std::uint32_t MapTextureAccess(std::uint32_t access) {
    constexpr std::uint32_t known = std::uint32_t(TextureAccess::ColorAttachment) |
                                    std::uint32_t(TextureAccess::DepthStencilAttachment) |
                                    std::uint32_t(TextureAccess::Sampled) |
                                    std::uint32_t(TextureAccess::CopySource);
    if (access & ~known)
        return 0;
    std::uint32_t result = 0;
    if (access & std::uint32_t(TextureAccess::ColorAttachment))
        result |= std::uint32_t(rhi::TextureAccess::ColorAttachment);
    if (access & std::uint32_t(TextureAccess::DepthStencilAttachment))
        result |= std::uint32_t(rhi::TextureAccess::DepthStencilAttachment);
    if (access & std::uint32_t(TextureAccess::Sampled))
        result |= std::uint32_t(rhi::TextureAccess::Sampled);
    if (access & std::uint32_t(TextureAccess::CopySource))
        result |= std::uint32_t(rhi::TextureAccess::CopySource);
    return result;
}

rhi::RenderTextureDesc MapRenderTextureDesc(const RenderTextureDesc& description) {
    rhi::RenderTextureDesc mapped;
    mapped.width = description.width;
    mapped.height = description.height;
    mapped.format = MapTextureFormat(description.format);
    mapped.access = MapTextureAccess(description.access);
    mapped.mips = description.mips;
    mapped.layers = description.layers;
    mapped.samples = description.samples;
    return mapped;
}

bool ResourceRegistry::AddRenderTexture(RenderTextureHandle handle,
                                        const RenderTextureDesc& description, std::string& reason,
                                        bool initialized) {
    if (handle.value == 0) {
        reason = "invalid_render_texture_handle";
        return false;
    }
    if (!description.width || !description.height || !description.access) {
        reason = "invalid_render_texture_description";
        return false;
    }
    if (renderTextures_.count(handle.value)) {
        reason = "duplicate_render_texture_handle";
        return false;
    }
    const auto mapped = MapRenderTextureDesc(description);
    if (!rhi::ValidRenderTextureDesc(mapped)) {
        reason = "unsupported_render_texture_description";
        return false;
    }
    renderTextures_.emplace(handle.value, RenderTextureRecord{description, mapped, initialized});
    return true;
}

void ResourceRegistry::MarkRenderTextureInitialized(RenderTextureHandle handle) {
    const auto found = renderTextures_.find(handle.value);
    if (found != renderTextures_.end())
        found->second.initialized = true;
}

const RenderTextureRecord* ResourceRegistry::FindRenderTexture(RenderTextureHandle handle) const {
    const auto found = renderTextures_.find(handle.value);
    return found == renderTextures_.end() ? nullptr : &found->second;
}

bool ResourceRegistry::RemoveRenderTexture(RenderTextureHandle handle) {
    return renderTextures_.erase(handle.value) != 0;
}

bool ResourceRegistry::AddMesh(MeshHandle handle, const MeshDesc& description,
                               std::string& reason) {
    if (handle.value == 0 || !description.vertices.data || !description.vertices.size) {
        reason = "invalid_mesh_description";
        return false;
    }
    rhi::VertexLayout layout = rhi::VertexLayout::PositionColor;
    switch (description.layout) {
    case VertexLayout::PositionColor:
        layout = rhi::VertexLayout::PositionColor;
        break;
    case VertexLayout::PositionNormalUv:
        layout = rhi::VertexLayout::PositionNormalUv;
        break;
    case VertexLayout::PositionNormalUv1:
        layout = rhi::VertexLayout::PositionNormalUv1;
        break;
    case VertexLayout::PositionNormalUv2:
        layout = rhi::VertexLayout::PositionNormalUv2;
        break;
    case VertexLayout::PositionNormalUv3:
        layout = rhi::VertexLayout::PositionNormalUv3;
        break;
    case VertexLayout::PositionNormalUv4:
        layout = rhi::VertexLayout::PositionNormalUv4;
        break;
    }
    const auto stride = rhi::ModelVertexStride(layout);
    if (!stride || description.vertices.size % stride != 0) {
        reason = "invalid_mesh_vertex_bytes";
        return false;
    }
    const auto indexBytes = description.indexFormat == IndexFormat::UInt16 ? 2u : 4u;
    if (description.indices.size &&
        (!description.indices.data || description.indices.size % indexBytes)) {
        reason = "invalid_mesh_index_bytes";
        return false;
    }
    if (meshes_.count(handle.value)) {
        reason = "duplicate_mesh_handle";
        return false;
    }
    MeshRecord record;
    record.layout = description.layout;
    record.indexFormat = description.indexFormat;
    const auto* vertexBytes = static_cast<const std::uint8_t*>(description.vertices.data);
    record.vertices.assign(vertexBytes, vertexBytes + description.vertices.size);
    if (description.indices.size) {
        const auto* indexBytesPtr = static_cast<const std::uint8_t*>(description.indices.data);
        record.indices.assign(indexBytesPtr, indexBytesPtr + description.indices.size);
    }
    meshes_.emplace(handle.value, std::move(record));
    reason.clear();
    return true;
}

const MeshRecord* ResourceRegistry::FindMesh(MeshHandle handle) const {
    const auto found = meshes_.find(handle.value);
    return found == meshes_.end() ? nullptr : &found->second;
}

bool ResourceRegistry::AddExternalMesh(MeshHandle handle, const rhi::ModelReplayDraw& draw,
                                       std::shared_ptr<const rhi::ModelReplayResource> vertices,
                                       std::shared_ptr<const rhi::ModelReplayResource> indices,
                                       std::string& reason) {
    if (handle.value == 0 || !vertices) {
        reason = "invalid_external_mesh";
        return false;
    }
    if (draw.indexed && !indices) {
        reason = "missing_external_mesh_indices";
        return false;
    }
    if (meshes_.count(handle.value)) {
        reason = "duplicate_mesh_handle";
        return false;
    }
    MeshRecord record;
    record.externalReplay = true;
    record.externalDraw = draw;
    record.externalVertices = std::move(vertices);
    record.externalIndices = std::move(indices);
    meshes_.emplace(handle.value, std::move(record));
    reason.clear();
    return true;
}

bool ResourceRegistry::RemoveMesh(MeshHandle handle) {
    return meshes_.erase(handle.value) != 0;
}

bool ResourceRegistry::AddTexture(TextureHandle handle, const TextureDesc& description,
                                  ByteView pixels, std::string& reason) {
    const auto mapped = MapTextureFormat(description.format);
    const auto pixelBytes = rhi::TexturePixelBytes(mapped);
    const bool rgba8 = description.format == GraphicsFormat::Rgba8Unorm ||
                       description.format == GraphicsFormat::Rgba8Srgb;
    if (handle.value == 0 || !description.width || !description.height || !pixelBytes ||
        rhi::IsDepthStencil(mapped) ||
        (!rgba8 && description.mips != TextureMipPolicy::SingleLevel) || !pixels.data ||
        !pixels.size) {
        reason = "invalid_texture_description";
        return false;
    }
    const std::size_t expected = std::size_t(description.width) * description.height * pixelBytes;
    if (pixels.size != expected) {
        reason = "invalid_texture_bytes";
        return false;
    }
    if (textures_.count(handle.value)) {
        reason = "duplicate_texture_handle";
        return false;
    }
    TextureRecord record;
    record.description = description;
    record.srgb = description.format == GraphicsFormat::Rgba8Srgb;
    const auto* bytes = static_cast<const std::uint8_t*>(pixels.data);
    record.pixels.assign(bytes, bytes + pixels.size);
    record.levels.push_back(record.pixels);
    const auto decode = [](std::uint8_t value) {
        const double c = value / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const auto encode = [](double value) {
        const double c =
            value <= 0.0031308 ? 12.92 * value : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
        return static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0));
    };
    if (description.mips == TextureMipPolicy::GenerateLinear) {
        std::uint32_t width = description.width, height = description.height;
        while (width > 1 || height > 1) {
            const std::uint32_t nextWidth = std::max(1u, width / 2);
            const std::uint32_t nextHeight = std::max(1u, height / 2);
            std::vector<std::uint8_t> level(std::size_t(nextWidth) * nextHeight * 4);
            for (std::uint32_t y = 0; y < nextHeight; ++y) {
                for (std::uint32_t x = 0; x < nextWidth; ++x) {
                    unsigned sum[4]{};
                    unsigned count = 0;
                    for (std::uint32_t sy = 0; sy < 2 && y * 2 + sy < height; ++sy) {
                        for (std::uint32_t sx = 0; sx < 2 && x * 2 + sx < width; ++sx) {
                            const auto* source =
                                record.levels.back().data() +
                                (std::size_t(y * 2 + sy) * width + (x * 2 + sx)) * 4;
                            for (int c = 0; c < 4; ++c) {
                                if (record.srgb && c < 3)
                                    sum[c] += static_cast<unsigned>(decode(source[c]) * 255.0);
                                else
                                    sum[c] += source[c];
                            }
                            ++count;
                        }
                    }
                    auto* target = level.data() + (std::size_t(y) * nextWidth + x) * 4;
                    for (int c = 0; c < 4; ++c) {
                        if (record.srgb && c < 3)
                            target[c] = encode((sum[c] / double(count)) / 255.0);
                        else
                            target[c] = static_cast<std::uint8_t>(sum[c] / count);
                    }
                }
            }
            record.levels.push_back(std::move(level));
            width = nextWidth;
            height = nextHeight;
        }
    }
    textures_.emplace(handle.value, std::move(record));
    reason.clear();
    return true;
}

const TextureRecord* ResourceRegistry::FindTexture(TextureHandle handle) const {
    const auto found = textures_.find(handle.value);
    return found == textures_.end() ? nullptr : &found->second;
}

bool ResourceRegistry::AddExternalTexture(TextureHandle handle,
                                          std::shared_ptr<const rhi::ModelReplayResource> texture,
                                          std::string& reason) {
    if (handle.value == 0 || !texture || texture->kind != rhi::ReplayResourceKind::Texture) {
        reason = "invalid_external_texture";
        return false;
    }
    if (textures_.count(handle.value)) {
        reason = "duplicate_texture_handle";
        return false;
    }
    TextureRecord record;
    record.externalReplay = true;
    record.srgb = texture->texture.srgb;
    if (!texture->texture.levels.empty()) {
        record.description.width = texture->texture.levels[0].width;
        record.description.height = texture->texture.levels[0].height;
        record.description.format =
            texture->texture.srgb ? GraphicsFormat::Rgba8Srgb : GraphicsFormat::Rgba8Unorm;
    }
    record.externalTexture = std::move(texture);
    textures_.emplace(handle.value, std::move(record));
    reason.clear();
    return true;
}

bool ResourceRegistry::RemoveTexture(TextureHandle handle) {
    return textures_.erase(handle.value) != 0;
}

bool ResourceRegistry::AddMaterial(MaterialHandle handle, const MaterialDesc& description,
                                   std::string& reason) {
    if (handle.value == 0) {
        reason = "invalid_material_description";
        return false;
    }
    if (description.kind == MaterialKind::Program && description.program == 0 &&
        !description.programHandle) {
        reason = "invalid_material_program";
        return false;
    }
    if (materials_.count(handle.value)) {
        reason = "duplicate_material_handle";
        return false;
    }
    materials_.emplace(handle.value, MaterialRecord{description});
    reason.clear();
    return true;
}

const MaterialRecord* ResourceRegistry::FindMaterial(MaterialHandle handle) const {
    const auto found = materials_.find(handle.value);
    return found == materials_.end() ? nullptr : &found->second;
}

bool ResourceRegistry::RemoveMaterial(MaterialHandle handle) {
    return materials_.erase(handle.value) != 0;
}

bool ResourceRegistry::AddProgram(
    std::uint32_t id, rhi::ModelReplayDraw draw,
    std::shared_ptr<const std::vector<rhi::ModelReplayResource>> resources) {
    if (id == 0 || programs_.count(id))
        return false;
    programs_.emplace(id, ProgramRecord{std::move(draw), std::move(resources)});
    return true;
}

const ProgramRecord* ResourceRegistry::FindProgram(std::uint32_t id) const {
    const auto found = programs_.find(id);
    return found == programs_.end() ? nullptr : &found->second;
}

void ResourceRegistry::CopyAssetsFrom(const ResourceRegistry& other) {
    meshes_ = other.meshes_;
    textures_ = other.textures_;
    materials_ = other.materials_;
    shaderPrograms_ = other.shaderPrograms_;
}

void ResourceRegistry::CopyAllFrom(const ResourceRegistry& other) {
    renderTextures_ = other.renderTextures_;
    meshes_ = other.meshes_;
    textures_ = other.textures_;
    materials_ = other.materials_;
    programs_ = other.programs_;
    shaderPrograms_ = other.shaderPrograms_;
}

} // namespace mikudancestudio::graphics::detail

namespace mikudancestudio::graphics::detail {
namespace {

rhi::ShaderStage MapStage(ShaderStage stage) {
    return stage == ShaderStage::Vertex ? rhi::ShaderStage::Vertex : rhi::ShaderStage::Pixel;
}

rhi::ShaderBindingKind MapBindingKind(ShaderBindingKind kind) {
    switch (kind) {
    case ShaderBindingKind::Constants:
        return rhi::ShaderBindingKind::Constants;
    case ShaderBindingKind::Texture:
        return rhi::ShaderBindingKind::Texture;
    case ShaderBindingKind::Sampler:
        return rhi::ShaderBindingKind::Sampler;
    }
    return rhi::ShaderBindingKind::Constants;
}

rhi::ShaderValueType MapValueType(ShaderValueType type) {
    switch (type) {
    case ShaderValueType::Float:
        return rhi::ShaderValueType::Float;
    case ShaderValueType::Float2:
        return rhi::ShaderValueType::Float2;
    case ShaderValueType::Float3:
        return rhi::ShaderValueType::Float3;
    case ShaderValueType::Float4:
        return rhi::ShaderValueType::Float4;
    case ShaderValueType::Int:
        return rhi::ShaderValueType::Int;
    case ShaderValueType::UInt:
        return rhi::ShaderValueType::UInt;
    case ShaderValueType::Matrix4x4:
        return rhi::ShaderValueType::Matrix4x4;
    }
    return rhi::ShaderValueType::Float4;
}

rhi::ShaderVertexFormat MapVertexFormat(ShaderVertexFormat format) {
    switch (format) {
    case ShaderVertexFormat::Float2:
        return rhi::ShaderVertexFormat::Float2;
    case ShaderVertexFormat::Float3:
        return rhi::ShaderVertexFormat::Float3;
    case ShaderVertexFormat::Float4:
        return rhi::ShaderVertexFormat::Float4;
    case ShaderVertexFormat::Rgba8:
        return rhi::ShaderVertexFormat::Rgba8;
    }
    return rhi::ShaderVertexFormat::Float3;
}

rhi::ShaderModule MapShaderModule(const ShaderModule& module) {
    rhi::ShaderModule out;
    out.stage = MapStage(module.stage);
    out.entry = module.entry;
    out.hlsl = module.hlsl;
    if (!module.spirv.empty())
        out.spirv = rhi::SnapshotBytes::CopySealed(module.spirv.data(), module.spirv.size());
    return out;
}

rhi::ShaderProgramDesc MapProgramDescImpl(const ProgramDesc& description) {
    rhi::ShaderProgramDesc out;
    out.name = description.name;
    out.vertex = MapShaderModule(description.vertex);
    out.pixel = MapShaderModule(description.pixel);
    out.colorOutputs = description.colorOutputs;
    for (const auto& binding : description.bindings) {
        rhi::ShaderBinding mapped;
        mapped.kind = MapBindingKind(binding.kind);
        mapped.slot = binding.slot;
        mapped.stages = binding.stages;
        mapped.bytes = binding.bytes;
        mapped.srgb = binding.srgb;
        for (const auto& member : binding.members) {
            rhi::ShaderConstantMember m;
            m.name = member.name;
            m.type = MapValueType(member.type);
            m.offset = member.offset;
            m.count = member.count;
            mapped.members.push_back(std::move(m));
        }
        out.bindings.push_back(std::move(mapped));
    }
    for (const auto& input : description.inputs) {
        rhi::ShaderVertexInput mapped;
        mapped.semantic = input.semantic;
        mapped.semanticIndex = input.semanticIndex;
        mapped.location = input.location;
        mapped.offset = input.offset;
        mapped.format = MapVertexFormat(input.format);
        out.inputs.push_back(std::move(mapped));
    }
    return out;
}

} // namespace

rhi::ShaderProgramDesc MapShaderProgramDesc(const ProgramDesc& description) {
    return MapProgramDescImpl(description);
}

bool ResourceRegistry::AddShaderProgram(ProgramHandle handle, const ProgramDesc& description,
                                        std::shared_ptr<const rhi::ShaderProgram> program,
                                        std::string& reason) {
    if (!handle || !program) {
        reason = "invalid_shader_program";
        return false;
    }
    if (shaderPrograms_.count(handle.value)) {
        reason = "duplicate_shader_program_handle";
        return false;
    }
    ShaderProgramRecord record;
    record.publicDescription = description;
    record.nativeDescription = MapShaderProgramDesc(description);
    record.program = std::move(program);
    shaderPrograms_.emplace(handle.value, std::move(record));
    reason.clear();
    return true;
}

const ShaderProgramRecord* ResourceRegistry::FindShaderProgram(ProgramHandle handle) const {
    const auto found = shaderPrograms_.find(handle.value);
    return found == shaderPrograms_.end() ? nullptr : &found->second;
}

bool ResourceRegistry::RemoveShaderProgram(ProgramHandle handle) {
    return shaderPrograms_.erase(handle.value) != 0;
}

} // namespace mikudancestudio::graphics::detail
