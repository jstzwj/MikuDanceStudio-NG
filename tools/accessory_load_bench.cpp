// Load benchmark for portable .x accessories (the editor's import path).
//
// The watercolor example ships its studio as seven MSZIP text .x chunks; the
// import cost dominates opening that scene.  This tool times the phases of
// AccessoryResource::Parse (file read, MSZIP inflate, tokenise/import) and
// prints a hash of the imported mesh so optimisation work can prove that the
// result is byte-for-byte unchanged.
//
// Usage: mds_accessory_bench [--repeat N] <file.x | directory>...
//
// One JSON object per file on stdout, then a "total" object.  Directories are
// expanded to their *.x files in name order.
#include "mikudancestudio/accessory_resource.hpp"
// Private header: the benchmark reports inflate cost separately from parsing.
#include "x_decompress.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using mikudancestudio::runtime::AccessoryResource;

double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void Mix(std::uint64_t& hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
}

template <class T> void MixValue(std::uint64_t& hash, const T& value) {
    Mix(hash, &value, sizeof value);
}

std::uint64_t MeshHash(const AccessoryResource& mesh) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const auto& vertex : mesh.Vertices()) {
        MixValue(hash, vertex.position);
        MixValue(hash, vertex.normal);
        MixValue(hash, vertex.uv);
    }
    for (auto index : mesh.Indices())
        MixValue(hash, index);
    for (const auto& subset : mesh.Subsets()) {
        MixValue(hash, subset.material);
        MixValue(hash, subset.firstIndex);
        MixValue(hash, subset.indexCount);
    }
    for (const auto& material : mesh.Materials()) {
        MixValue(hash, material.diffuse);
        MixValue(hash, material.ambient);
        MixValue(hash, material.specular);
        MixValue(hash, material.emissive);
        MixValue(hash, material.shininess);
        Mix(hash, material.texture.data(), material.texture.size());
        Mix(hash, material.originalTextureBytes.data(), material.originalTextureBytes.size());
    }
    return hash;
}

std::string JsonPath(const std::filesystem::path& path) {
    std::string escaped;
    for (char c : path.u8string()) {
        if (c == '\\' || c == '"')
            escaped += '\\';
        escaped += c;
    }
    return escaped;
}
bool ReadFile(const std::filesystem::path& path, std::vector<char>& bytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file ? file.tellg() : std::streampos(-1);
    if (size < 0)
        return false;
    bytes.assign(std::size_t(size), 0);
    file.seekg(0);
    return bool(file.read(bytes.data(), std::streamsize(bytes.size())));
}

struct Totals {
    double readMs = 0, inflateMs = 0, parseMs = 0;
    std::size_t files = 0, bytes = 0, vertices = 0, indices = 0;
};

bool Benchmark(const std::filesystem::path& path, unsigned repeat, Totals& totals) {
    std::vector<char> bytes;
    auto start = Clock::now();
    if (!ReadFile(path, bytes)) {
        std::fprintf(stderr, "read failed: %s\n", path.u8string().c_str());
        return false;
    }
    const double readMs = Ms(start);
    const bool compressed = bytes.size() >= 20 && (std::memcmp(bytes.data() + 8, "tzip", 4) == 0 ||
                                                   std::memcmp(bytes.data() + 8, "bzip", 4) == 0);
    double inflateMs = 0;
    if (compressed) {
        std::vector<unsigned char> decoded;
        std::string reason;
        start = Clock::now();
        const bool ok = mikudancestudio::runtime::DecompressX(
            reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), decoded, reason);
        inflateMs = Ms(start);
        if (!ok) {
            std::fprintf(stderr, "inflate failed: %s (%s)\n", path.u8string().c_str(),
                         reason.c_str());
            return false;
        }
    }
    double parseMs = 0, parseOnlyMs = 0;
    std::shared_ptr<const AccessoryResource> mesh;
    std::string reason;
    for (unsigned i = 0; i < repeat; ++i) {
        mesh.reset();
        start = Clock::now();
        const bool ok = AccessoryResource::Parse(bytes.data(), bytes.size(), mesh, reason);
        const double ms = Ms(start);
        if (!ok) {
            std::fprintf(stderr, "parse failed: %s (%s)\n", path.u8string().c_str(),
                         reason.c_str());
            return false;
        }
        parseMs += ms;
        parseOnlyMs += ms - inflateMs;
    }
    parseMs /= repeat;
    parseOnlyMs /= repeat;
    const auto hash = MeshHash(*mesh);
    std::printf("{\"file\":\"%s\",\"bytes\":%zu,\"compressed\":%s,\"readMs\":%.1f,"
                "\"inflateMs\":%.1f,\"parseMs\":%.1f,\"parseOnlyMs\":%.1f,"
                "\"vertices\":%zu,\"indices\":%zu,\"subsets\":%zu,\"materials\":%zu,"
                "\"hash\":\"%016llx\"}\n",
                JsonPath(path).c_str(), bytes.size(), compressed ? "true" : "false", readMs,
                inflateMs, parseMs, parseOnlyMs, mesh->Vertices().size(), mesh->Indices().size(),
                mesh->Subsets().size(), mesh->Materials().size(),
                static_cast<unsigned long long>(hash));
    std::fflush(stdout);
    totals.files += 1;
    totals.bytes += bytes.size();
    totals.readMs += readMs;
    totals.inflateMs += inflateMs;
    totals.parseMs += parseMs;
    totals.vertices += mesh->Vertices().size();
    totals.indices += mesh->Indices().size();
    return true;
}

int Run(const std::vector<std::string>& args) {
    unsigned repeat = 1;
    std::vector<std::filesystem::path> inputs;
    for (std::size_t n = 0; n < args.size(); ++n) {
        const std::string& arg = args[n];
        if (arg == "--repeat") {
            if (++n == args.size())
                return 2;
            repeat = unsigned(std::stoul(args[n]));
            if (!repeat)
                return 2;
            continue;
        }
        inputs.emplace_back(std::filesystem::u8path(arg));
    }
    if (inputs.empty()) {
        std::fprintf(stderr, "usage: mds_accessory_bench [--repeat N] <file.x | directory>...\n");
        return 2;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& input : inputs) {
        std::error_code error;
        if (std::filesystem::is_directory(input, error)) {
            for (const auto& entry : std::filesystem::directory_iterator(input, error)) {
                auto extension = entry.path().extension().u8string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                if (entry.is_regular_file() && extension == ".x")
                    files.push_back(entry.path());
            }
        } else {
            files.push_back(input);
        }
    }
    std::sort(files.begin(), files.end());
    Totals totals;
    for (const auto& file : files)
        if (!Benchmark(file, repeat, totals))
            return 1;
    std::printf("{\"total\":true,\"files\":%zu,\"bytes\":%zu,\"readMs\":%.1f,"
                "\"inflateMs\":%.1f,\"parseMs\":%.1f,\"parseOnlyMs\":%.1f,"
                "\"vertices\":%zu,\"indices\":%zu}\n",
                totals.files, totals.bytes, totals.readMs, totals.inflateMs, totals.parseMs,
                totals.parseMs - totals.inflateMs, totals.vertices, totals.indices);
    return 0;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int n = 1; n < argc; ++n)
        args.push_back(std::filesystem::path(argv[n]).u8string());
    try {
        return Run(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "runtime-error:%s\n", e.what());
        return 1;
    }
}
#else
int main(int argc, char** argv) {
    try {
        return Run(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "runtime-error:%s\n", e.what());
        return 1;
    }
}
#endif
