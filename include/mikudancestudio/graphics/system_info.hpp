#pragma once
#include "types.hpp"
#include <array>
#include <string>

namespace mikudancestudio::graphics {

struct SystemInfoSnapshot {
    std::uint64_t epoch = 0;
    GraphicsDeviceType deviceType = GraphicsDeviceType::Unknown;
    std::string deviceName, adapterName, apiVersion;
    DeviceLimits limits;
    GraphicsFeatures features;
    std::uint32_t maxDrawsPerFrame = 0;

    bool usesReversedZBuffer = false;
    bool usesLoadStoreActions = true;
    bool graphicsUvStartsAtTop = true;

    // Indexed by GraphicsFormat; filled by the context capability probe. The
    // size is derived from the last enumerator so a new format cannot silently
    // fall outside the probe.
    std::array<FormatSupport, static_cast<std::size_t>(GraphicsFormat::R16Float) + 1> formats{};

    FormatSupport QueryFormat(GraphicsFormat format, FormatUsage usage) const;
    std::uint32_t QueryMsaaSamples(GraphicsFormat format) const;
    bool SupportsMsaa(GraphicsFormat format, std::uint32_t samples) const;
};

// Capability snapshot for the current Graphics context. Values are conservative:
// unsupported/unknown capabilities report false/0/known=false, never a guess.
class SystemInfo {
public:
    static const SystemInfoSnapshot& Current();
    static bool Refresh(std::string& reason);
};

} // namespace mikudancestudio::graphics
