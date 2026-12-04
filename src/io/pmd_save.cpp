// PMD 1.0 writer: x86 0x490230, x64 0x7FF7CB4D59B0.
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

namespace mikudancestudio {
namespace {
using TextureField = std::array<char, 20>;

bool RelativeMaterialName(std::wstring_view path, std::wstring_view directory, std::wstring& name) {
    if (path.empty())
        return true;
    if (!directory.empty()) {
        if (path.size() <= directory.size() ||
            CompareStringOrdinal(path.data(), int(directory.size()), directory.data(),
                                 int(directory.size()), TRUE) != CSTR_EQUAL)
            return false;
        path.remove_prefix(directory.size());
        if (directory.back() != L'\\' && directory.back() != L'/') {
            if (path.front() != L'\\' && path.front() != L'/')
                return false;
            path.remove_prefix(1);
        }
    }
    if (path.empty() || std::filesystem::path(path).has_root_path())
        return false;
    name.append(path);
    return true;
}

bool EncodeTextureField(const mdl::ModelMaterialRecord& material, std::wstring_view directory,
                        TextureField& field) {
    std::wstring name;
    if (!RelativeMaterialName(material.texturePath, directory, name))
        return false;
    if (material.spherePath[0]) {
        name += L'*';
        if (!RelativeMaterialName(material.spherePath, directory, name))
            return false;
    }
    field.fill(0);
    if (name.empty())
        return true;
    BOOL substituted = FALSE;
    const int bytes = WideCharToMultiByte(932, WC_NO_BEST_FIT_CHARS, name.data(), int(name.size()),
                                          nullptr, 0, nullptr, &substituted);
    if (substituted || bytes <= 0 || std::size_t(bytes) > field.size())
        return false;
    return WideCharToMultiByte(932, WC_NO_BEST_FIT_CHARS, name.data(), int(name.size()),
                               field.data(), bytes, nullptr, &substituted) == bytes &&
           !substituted;
}
} // namespace

// ===========================================================================
// 0x490230 (x64 sub_7FF7CB4D59B0) - "save enhanced model" writer.
// The original is a model method taking the destination path and renderer.
// Serialises the whole model as a PMD file (field order mirrors the reader
// in src/model/pmd_load.cpp):
//   header ("Pmd", 1.0f, name[20], comment[256]) - vertex count + 38-byte
//   records (edge flag normalised to 0/1) - index count + u16 indices -
//   material count + 70-byte records (texture+sphere names combined with
//   '*' after stripping the model-directory prefix, converted to SJIS) -
//   bone count + 39-byte records - IK count + chains - morph count +
//   entries (indices of morph 0 written verbatim, later morphs remapped
//   through morph 0's table) - facial display list - bone group names -
//   rigid-body display list - English section (flag always 1; morph names
//   skip morph 0, group names start at 2/3 like the reader) - the ten
//   100-byte toon file names - rigid bodies (83 bytes) - joints (124
//   bytes, limits in the reader's shuffled order).  On success the saved
//   path becomes model->path.
// Quirk kept verbatim: before writing vertices, every morph-0 entry
// OVERWRITES (not adds to) the raw vertex position with its offset.
// ===========================================================================
int SavePmdFile(mdl::ModelRecord& model, const wchar_t* path, D3DRenderer*) {
    if (!path || !*path || std::wcslen(path) >= std::size(model.path))
        return EINVAL;
    std::vector<TextureField> textureFields(model.materialCount);
    for (std::uint32_t i = 0; i < model.materialCount; ++i)
        if (!EncodeTextureField(model.materials[i], model.modelDirectory, textureFields[i]))
            return EINVAL;

    // Stage the native morph-zero overwrite for both the stream and the live model.
    std::vector<const float*> basePositions;
    if (model.morphs && model.morph0Count) {
        basePositions.resize(model.vertexCount);
        for (std::uint32_t i = 0; i < model.morph0Count; ++i) {
            const auto& entry = model.morph0Table[i];
            if (entry.vertexIndex >= model.vertexCount)
                return EINVAL;
            basePositions[entry.vertexIndex] = entry.offset;
        }
    }
    auto directory = std::filesystem::path(path).parent_path();
    if (directory.empty())
        directory = L".";
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(directory.c_str(), L"pmd", 0, temporary))
        return EIO;
    int fh = -1;
    const int error = _wsopen_s(&fh, temporary, _O_BINARY | _O_WRONLY, _SH_DENYRW, _S_IWRITE);
    if (error) {
        DeleteFileW(temporary);
        return error;
    }
    bool ok = true;
    const auto write = [&](const void* data, unsigned bytes) {
        if (ok)
            ok = _write(fh, data, bytes) == int(bytes);
    };

    // ---- header ----------------------------------------------------------
    write("Pmd", 3);
    const float version = 1.0f;
    write(&version, 4);
    write(model.name, 0x14);
    write(model.comment, 0x100);

    // ---- vertices --------------------------------------------------------
    write(&model.vertexCount, 4);
    for (std::uint32_t i = 0; i < model.vertexCount; ++i) {
        const mdl::PmdVertex& v = model.rawVertices[i];
        write(!basePositions.empty() && basePositions[i] ? basePositions[i] : v.position, 12);
        write(v.normal, 12);
        write(v.uv, 8);
        write(&v.bone[0], 2);
        write(&v.bone[1], 2);
        write(&v.weightPercent, 1);
        const std::uint8_t edge = v.edgeDisabled != 0 ? 1 : 0;
        write(&edge, 1);
    }

    // ---- indices ---------------------------------------------------------
    write(&model.indexCount, 4);
    // Both loaders normalize CPU indices to 32 bits. The PMD stream keeps
    // only the low word (x64 0x7FF7CB4D5D34, x86 0x490523).
    for (std::uint32_t i = 0; i < model.indexCount; ++i) {
        const std::uint16_t index = static_cast<std::uint16_t>(model.indices[i]);
        write(&index, 2);
    }

    // ---- materials -------------------------------------------------------
    write(&model.materialCount, 4);
    mdl::ModelMaterialRecord* const materials = model.materials;
    for (std::uint32_t i = 0; i < model.materialCount; ++i) {
        const mdl::ModelMaterialRecord& mat = materials[i];
        write(mat.diffuse, 16);
        write(&mat.specularPower, 4);
        write(mat.specular, 12);
        write(mat.ambient, 12);
        write(&mat.toonReference, 1);
        const std::uint8_t sphereFlag = mat.doubleSided != 0 ? 1 : 0;
        write(&sphereFlag, 1);
        write(&mat.faceVertexCount, 4);
        write(textureFields[i].data(), unsigned(textureFields[i].size()));
    }

    // ---- bones -----------------------------------------------------------
    write(&model.boneCount, 2);
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const mdl::BoneRecord& bone = model.boneTable[i];
        write(bone.name, 0x14);
        const std::uint16_t parent = static_cast<std::uint16_t>(bone.parent);
        write(&parent, 2);
        const std::uint16_t tail = static_cast<std::uint16_t>(bone.tailBone);
        write(&tail, 2);
        write(&bone.type, 1);
        const std::uint16_t tailIdx = static_cast<std::uint16_t>(bone.tailIdx);
        write(&tailIdx, 2);
        write(bone.position, 12);
    }

    // ---- IK chains -------------------------------------------------------
    write(&model.ikChainCount, 2);
    for (std::uint32_t i = 0; i < model.ikChainCount; ++i) {
        const mdl::IkChain& ik = model.ikChains[i];
        const std::uint16_t bone = static_cast<std::uint16_t>(ik.boneIndex);
        write(&bone, 2);
        const std::uint16_t target = static_cast<std::uint16_t>(ik.targetBone);
        write(&target, 2);
        write(&ik.linkCount, 1);
        write(&ik.iterations, 2);
        write(&ik.maxAngle, 4);
        for (int k = 0; k < ik.linkCount; ++k)
            write(&ik.links[k], 2);
    }

    // ---- morphs ----------------------------------------------------------
    write(&model.morphCount, 2);
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        const mdl::MorphRecord& morph = model.morphs[i];
        write(morph.name, 0x14);
        write(&morph.offsetCount, 4);
        write(&morph.panel, 1);
        const mdl::PmdVertexMorphEntry* const base = model.morphs[0].vertexEntries;
        const std::int32_t baseCount = model.morphs[0].offsetCount;
        for (std::int32_t k = 0; k < morph.offsetCount; ++k) {
            const mdl::PmdVertexMorphEntry& e = morph.vertexEntries[k];
            if (i == 0) {
                write(&e.vertexIndex, 4); // morph 0: raw index
            } else if (baseCount != 0) {
                // later morphs: remap through morph 0's table; an unfound
                // index skips the dword but still writes its offsets
                std::int32_t j = 0;
                while (j < baseCount && base[j].vertexIndex != e.vertexIndex)
                    ++j;
                if (j < baseCount)
                    write(&j, 4);
            }
            write(e.offset, 12);
        }
    }

    // ---- facial display list ---------------------------------------------
    write(&model.facialFrameCount, 1);
    for (int k = 0; k < model.facialFrameCount; ++k)
        write(&model.displayFrames[k].targetIndex, 2);

    // ---- bone group names --------------------------------------------------
    // reader adds 2 (+1 with the facial group) back to this byte
    const bool hasFacial = model.facialFrameCount != 0;
    const std::uint8_t groupByte =
        static_cast<std::uint8_t>(model.groupCount - (hasFacial ? 3 : 2));
    write(&groupByte, 1);
    mdl::DisplayGroup* const groups = model.displayGroups;
    for (int m = hasFacial ? 3 : 2; m < model.groupCount; ++m)
        write(groups[m].name, 0x32);

    // ---- rigid-body display list -------------------------------------------
    write(&model.displayBoneCount, 4);
    mdl::FrameGroup* const displayBones = model.displayBones;
    for (std::uint32_t k = 0; k < model.displayBoneCount; ++k) {
        const mdl::FrameGroup& rb = displayBones[k];
        write(&rb.targetIndex, 2);
        // reader adds 1 (+1 with the facial group) back
        const std::uint8_t groupIdx =
            static_cast<std::uint8_t>(rb.groupIndex - (hasFacial ? 2 : 1));
        write(&groupIdx, 1);
    }

    // ---- English section ---------------------------------------------------
    const std::uint8_t hasEnglish = 1;
    write(&hasEnglish, 1);
    write(model.nameEn, 0x14);
    write(model.commentEn, 0x100);
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        write(model.boneTable[i].nameEn, 0x14);
    for (std::uint32_t i = 1; i < model.morphCount; ++i) // skips morph 0
        write(model.morphs[i].nameEn, 0x14);
    for (int m = hasFacial ? 3 : 2; m < model.groupCount; ++m)
        write(groups[m].nameEn, 0x32);

    // ---- toon file names ----------------------------------------------------
    for (int i = 0; i < 10; ++i)
        write(model.pmdToonFileNames[i], 0x64);

    // ---- rigid bodies --------------------------------------------------------
    write(&model.rigidCount, 4);
    for (std::uint32_t i = 0; i < model.rigidCount; ++i) {
        const mdl::RigidRecord& rigid = model.rigidTable[i];
        write(rigid.name, 0x14);
        const std::uint16_t bone = static_cast<std::uint16_t>(rigid.boneIndex);
        write(&bone, 2);
        write(&rigid.group, 1);
        write(&rigid.noCollapse, 2);
        write(&rigid.shape, 1);
        write(rigid.size, 12);
        write(rigid.position, 12);
        write(rigid.rotation, 12);
        write(&rigid.mass, 4);
        write(&rigid.linearDamping, 4);
        write(&rigid.angularDamping, 4);
        write(&rigid.restitution, 4);
        write(&rigid.friction, 4);
        write(&rigid.mode, 1);
    }

    // ---- joints ---------------------------------------------------------------
    write(&model.jointCount, 4);
    for (std::uint32_t i = 0; i < model.jointCount; ++i) {
        const mdl::JointRecord& joint = model.jointTable[i];
        write(joint.name, 0x14);
        write(&joint.rigidA, 4);
        write(&joint.rigidB, 4);
        write(joint.position, 12);
        write(joint.rotation, 12);
        write(&joint.limits[3], 12);
        write(&joint.limits[0], 12);
        write(&joint.limits[9], 12);
        write(&joint.limits[6], 12);
        write(joint.springs, 24);
    }

    if (_close(fh) != 0 || !ok || !MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temporary);
        return EIO;
    }
    for (std::size_t i = 0; i < basePositions.size(); ++i)
        if (basePositions[i])
            std::memcpy(model.rawVertices[i].position, basePositions[i],
                        sizeof(model.rawVertices[i].position));
    return wcscpy_s(model.path, std::size(model.path), path);
}

} // namespace mikudancestudio
