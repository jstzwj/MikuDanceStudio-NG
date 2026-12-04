#pragma once
#include "mikudancestudio/graphics/system_info.hpp"
#include <string>

namespace mikudancestudio::rhi {
class Device;
}

namespace mikudancestudio::graphics::detail {

SystemInfoSnapshot BuildSystemInfoSnapshot(const rhi::Device& device,
                                           const std::string& adapterName = {});
void InstallSystemInfoSnapshot(const SystemInfoSnapshot& snapshot);

} // namespace mikudancestudio::graphics::detail
