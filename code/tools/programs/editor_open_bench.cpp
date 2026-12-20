// Scene-open benchmark: times the editor's PMM load path (PMM read, model and
// accessory import, texture/asset wiring) without creating a window or a GPU
// device.  Used to track the watercolor example's accessory import cost.
//
// Usage: mds_open_bench [--repeat N] <scene.pmm>
#include "mikudancestudio/editor_session.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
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
int Run(const std::vector<std::string>& args) {
    unsigned repeat = 1;
    std::vector<std::filesystem::path> scenes;
    for (std::size_t n = 0; n < args.size(); ++n) {
        if (args[n] == "--repeat") {
            if (++n == args.size())
                return 2;
            repeat = unsigned(std::stoul(args[n]));
            continue;
        }
        scenes.emplace_back(std::filesystem::u8path(args[n]));
    }
    if (scenes.empty() || !repeat) {
        std::fprintf(stderr, "usage: mds_open_bench [--repeat N] <scene.pmm>\n");
        return 2;
    }
    double total = 0, hot = 0;
    for (const auto& scene : scenes) {
        for (unsigned i = 0; i < repeat; ++i) {
            mikudancestudio::editor::EditorSession session;
            std::string reason;
            const auto start = Clock::now();
            if (!session.Open(scene, reason)) {
                std::fprintf(stderr, "open failed: %s (%s)\n", scene.u8string().c_str(),
                             reason.c_str());
                return 1;
            }
            const double ms = Ms(start);
            total += ms;
            if (i)
                hot += ms;
            std::printf("{\"scene\":\"%s\",\"run\":%u,\"openMs\":%.1f,\"accessories\":%zu,"
                        "\"models\":%zu}\n",
                        JsonPath(scene).c_str(), i, ms, session.Assets().accessories.size(),
                        session.Assets().models.size());
            std::fflush(stdout);
        }
    }
    std::printf("{\"total\":true,\"openMs\":%.1f,\"warmOpenMs\":%.1f}\n", total,
                repeat > 1 ? hot / double(repeat - 1) : total);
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
