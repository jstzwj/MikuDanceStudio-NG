#include "mikudancestudio/scene_effects.hpp"
#include <iostream>
using namespace mikudancestudio;
using namespace mikudancestudio::rhi;
int main() {
    struct Case {
        Backend backend;
        TextureFormat expected;
        const char* name;
    };
    const Case cases[] = {
        {Backend::Vulkan, TextureFormat::DepthStencil, "Vulkan"},
        {Backend::Metal, TextureFormat::DepthStencil, "Metal"},
        {Backend::D3D11, TextureFormat::Depth24Stencil8, "D3D11"},
        {Backend::D3D12, TextureFormat::Depth24Stencil8, "D3D12"},
        {Backend::D3D9, TextureFormat::Depth24Stencil8, "D3D9"},
        {Backend::Null, TextureFormat::Depth24Stencil8, "Null"},
    };
    for (const auto& item : cases) {
        const auto actual = render::FxDepthFormat(item.backend);
        if (actual != item.expected) {
            std::cerr << item.name << ": expected " << int(item.expected) << ", got "
                      << int(actual) << '\n';
            return 1;
        }
        if (!IsDepthStencil(actual)) {
            std::cerr << item.name << ": FX depth target is not a depth/stencil format\n";
            return 1;
        }
    }
    std::cout << "Vulkan/Metal negotiate attachment depth; D3D keeps exact D24S8\n";
    return 0;
}
