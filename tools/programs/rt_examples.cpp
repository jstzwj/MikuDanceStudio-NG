// Builds the ray-tracing PMM example scenes from a small text manifest.
//
// Manifest format (one directive per line, `#` starts a comment):
//   camera eye=x,y,z target=x,y,z distance=-D fov=30
//   accessory file=room.x pos=x,y,z rot=x,y,z scale=1 opacity=1 additive=0
//
// Accessories are imported in manifest order, so the resulting PMM stores them
// in slots 0..N-1 (sceneObject = 257 + slot for the path tracer).
//
// Usage: mds_rt_examples <scene.rtscene> <out.pmm>
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/pmm_format.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace mikudancestudio;

namespace {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    std::array<float, 3> Array() const { return {x, y, z}; }
};

bool ParseVec3(const std::string& text, Vec3& out) {
    std::array<float, 3> v{};
    char extra = 0;
    if (std::sscanf(text.c_str(), "%f,%f,%f%c", &v[0], &v[1], &v[2], &extra) != 3)
        return false;
    out = {v[0], v[1], v[2]};
    return true;
}

struct AccessoryInstance {
    std::string file;
    Vec3 position, rotation;
    float scale = 1.0f;
    float opacity = 1.0f;
    bool additive = false;
    bool shadow = false;
};

struct Manifest {
    Vec3 cameraEye{0, 10, -45}, cameraTarget{0, 10, 0};
    float cameraDistance = -45.0f;
    int cameraFov = 30;
    std::vector<AccessoryInstance> accessories;
};

bool LoadManifest(const std::filesystem::path& path, Manifest& manifest, std::string& reason) {
    std::ifstream stream(path);
    if (!stream) {
        reason = "manifest_open_failed";
        return false;
    }
    std::string line;
    int lineNumber = 0;
    while (std::getline(stream, line)) {
        ++lineNumber;
        const auto comment = line.find('#');
        if (comment != std::string::npos)
            line.resize(comment);
        std::istringstream tokens(line);
        std::string directive;
        if (!(tokens >> directive))
            continue;
        std::vector<std::string> fields;
        std::string field;
        while (tokens >> field)
            fields.push_back(field);
        if (directive == "camera") {
            for (const auto& item : fields) {
                const auto eq = item.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string key = item.substr(0, eq);
                const std::string value = item.substr(eq + 1);
                if (key == "eye")
                    ParseVec3(value, manifest.cameraEye);
                else if (key == "target")
                    ParseVec3(value, manifest.cameraTarget);
                else if (key == "distance")
                    manifest.cameraDistance = float(std::atof(value.c_str()));
                else if (key == "fov")
                    manifest.cameraFov = std::atoi(value.c_str());
            }
        } else if (directive == "accessory") {
            AccessoryInstance instance;
            for (const auto& item : fields) {
                const auto eq = item.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string key = item.substr(0, eq);
                const std::string value = item.substr(eq + 1);
                if (key == "file")
                    instance.file = value;
                else if (key == "pos")
                    ParseVec3(value, instance.position);
                else if (key == "rot")
                    ParseVec3(value, instance.rotation);
                else if (key == "scale")
                    instance.scale = float(std::atof(value.c_str()));
                else if (key == "opacity")
                    instance.opacity = float(std::atof(value.c_str()));
                else if (key == "additive")
                    instance.additive = value != "0";
                else if (key == "shadow")
                    instance.shadow = value != "0";
            }
            if (instance.file.empty()) {
                reason = "accessory file missing on line " + std::to_string(lineNumber);
                return false;
            }
            manifest.accessories.push_back(instance);
        }
    }
    return true;
}

bool WriteFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes,
               std::string& reason) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        reason = "write_open_failed";
        return false;
    }
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        reason = "write_failed";
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: mds_rt_examples <scene.rtscene> <out.pmm>\n");
        return 2;
    }
    const std::filesystem::path manifestPath = std::filesystem::u8path(argv[1]);
    const std::filesystem::path outputPath = std::filesystem::u8path(argv[2]);
    const std::filesystem::path directory = manifestPath.parent_path();

    Manifest manifest;
    std::string reason;
    if (!LoadManifest(manifestPath, manifest, reason)) {
        std::fprintf(stderr, "manifest: %s\n", reason.c_str());
        return 1;
    }

    editor::EditorSession session;
    if (!session.New(reason)) {
        std::fprintf(stderr, "New failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::size_t slot = 0; slot < manifest.accessories.size(); ++slot) {
        const auto& instance = manifest.accessories[slot];
        const auto path = (directory / std::filesystem::u8path(instance.file)).lexically_normal();
        if (!session.ImportAccessory(path, reason)) {
            std::fprintf(stderr, "ImportAccessory(%s) failed: %s\n", path.string().c_str(),
                         reason.c_str());
            return 1;
        }
        format::PmmAccessoryState state;
        state.visible = 1;
        state.shadowEnabled = instance.shadow ? 1 : 0;
        state.additiveBlend = instance.additive ? 1 : 0;
        state.opacity = instance.opacity;
        state.scale = instance.scale;
        state.parentModel = -1;
        state.parentBone = 0;
        state.position = instance.position.Array();
        state.rotation = instance.rotation.Array();
        if (!session.SetAccessory(std::uint8_t(slot), state, reason)) {
            std::fprintf(stderr, "SetAccessory(%zu) failed: %s\n", slot, reason.c_str());
            return 1;
        }
    }

    if (!session.Edit(
            "rt example camera",
            [&](auto& document, std::string&) {
                auto& key = document.cameraKeys.dense.front();
                key.eye = manifest.cameraEye.Array();
                key.target = manifest.cameraTarget.Array();
                key.distance = manifest.cameraDistance;
                key.fov = manifest.cameraFov;
                key.parentModel = -1;
                key.parentBone = -1;
                return true;
            },
            reason)) {
        std::fprintf(stderr, "camera edit failed: %s\n", reason.c_str());
        return 1;
    }

    std::filesystem::create_directories(outputPath.parent_path());
    if (!session.Save(outputPath, WriteFile, reason)) {
        std::fprintf(stderr, "Save failed: %s\n", reason.c_str());
        return 1;
    }
    std::printf("wrote %s (%zu accessories)\n", outputPath.string().c_str(),
                manifest.accessories.size());
    return 0;
}
