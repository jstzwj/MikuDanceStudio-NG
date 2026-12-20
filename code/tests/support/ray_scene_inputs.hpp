#pragma once
#include <array>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ray_scene {
constexpr unsigned width = 320, height = 240, shadowSize = 128;
constexpr char carrier[] = "ray.x";
constexpr char sky[] = "Skybox/Sky Hemisphere/Sky with box.pmx";
constexpr char lamp[] = "Lighting/PointLight.pmx";
constexpr float lightPosition[] = {0, 15, -8};

struct View {
    const char* name;
    float pitch, yaw, distance;
    unsigned fov;
    std::array<float, 3> lightDirection;
};
// Keep the sun, framing angle and projection fixed while crossing PSSM boundaries.
// Revisit the first camera position on the same device to expose stale state.
inline constexpr std::array<int, 22> sweepDistances{135, 141, 143, 145, 147, 149, 151, 154,
                                                    220, 345, 348, 350, 352, 354, 356, 358,
                                                    360, 362, 364, 366, 370, 135};
inline std::string SweepFrame(unsigned index) {
    return "frame-" + std::to_string(index) + "-d" + std::to_string(sweepDistances.at(index));
}
inline View CaptureView() {
    const char* name = std::getenv("MDS_RAY_VIEW");
    if (!name || std::string_view(name) == "front")
        return {"front", 0, 0, -45, 45, {-.5f, -1, .5f}};
    if (std::string_view(name) == "orbit")
        return {"orbit", .18f, .55f, -73, 24, {.65f, -.85f, -.35f}};
    for (const auto distance : sweepDistances)
        if (std::string_view(name) == "far-sweep" || name == "far-" + std::to_string(distance))
            return {name, .18f, .55f, -float(distance), 12, {.65f, -.85f, -.35f}};
    throw std::runtime_error("MDS_RAY_VIEW must be front, orbit, far-sweep or far-<sweep distance>");
}
}
