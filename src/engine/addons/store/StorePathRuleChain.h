#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

namespace gdl {

enum class PathMeasure : u8 { WholePath, FileName };

#ifdef _WIN32
inline constexpr PathMeasure kSystemPathMeasure = PathMeasure::WholePath;
#else
inline constexpr PathMeasure kSystemPathMeasure = PathMeasure::FileName;
#endif

class StorePathRuleChain {
public:
    static std::filesystem::path wholeRoot(const std::filesystem::path& root);
    static std::optional<AddonCode> rootFault(const std::filesystem::path& root,
                                              PathMeasure measure = kSystemPathMeasure);
    static std::optional<AddonCode> exportTargetFault(const std::filesystem::path& target,
                                                      PathMeasure measure = kSystemPathMeasure);
};

} // namespace gdl
