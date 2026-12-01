#pragma once
#include <array>
#include <cstdlib>
#include <stdexcept>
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
inline View CaptureView() {
    const char* name = std::getenv("MDS_RAY_VIEW");
    if (!name || std::string_view(name) == "front")
        return {"front", 0, 0, -45, 45, {-.5f, -1, .5f}};
    if (std::string_view(name) == "orbit")
        return {"orbit", .18f, .55f, -73, 24, {.65f, -.85f, -.35f}};
    throw std::runtime_error("MDS_RAY_VIEW must be front or orbit");
}
}
