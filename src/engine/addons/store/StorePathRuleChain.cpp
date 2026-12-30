#include "engine/addons/store/StorePathRuleChain.h"

#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

static_assert(StoreLimits::kLongestExportTarget + kPartSuffix.size() == StoreLimits::kLongestPath);

std::filesystem::path wholePath(const std::filesystem::path& path) {
    std::error_code failure;
    const std::filesystem::path whole = std::filesystem::absolute(path, failure);
    return failure ? path : whole;
}

std::filesystem::path withoutEmptyEnding(std::filesystem::path path) {
    while ((!path.has_filename() || path.filename() == ".") && path.has_relative_path()) {
        path = path.parent_path();
    }
    return path;
}

usize utf16Units(const std::filesystem::path& path) {
    return path.u16string().size();
}

std::optional<AddonCode> faultUnless(bool fits) {
    return fits ? std::nullopt : std::optional(AddonCode::StorePathTooLong);
}

} // namespace

std::filesystem::path StorePathRuleChain::wholeRoot(const std::filesystem::path& root) {
    std::filesystem::path written = root;
    std::filesystem::path whole = withoutEmptyEnding(wholePath(written));
    while (whole != written) {
        written = std::move(whole);
        whole = withoutEmptyEnding(wholePath(written));
    }
    return whole;
}

std::optional<AddonCode> StorePathRuleChain::rootFault(const std::filesystem::path& root,
                                                       PathMeasure measure) {
    if (measure == PathMeasure::FileName) {
        return std::nullopt;
    }
    return faultUnless(utf16Units(wholeRoot(root)) <= StoreLimits::kLongestRoot);
}

std::optional<AddonCode> StorePathRuleChain::exportTargetFault(const std::filesystem::path& target,
                                                               PathMeasure measure) {
    if (measure == PathMeasure::FileName) {
        return faultUnless(target.filename().u8string().size() + kPartSuffix.size() <=
                           StoreLimits::kLongestFileNameBytes);
    }
    std::filesystem::path part = target;
    part += kPartSuffix;
    return faultUnless(utf16Units(wholePath(part)) <= StoreLimits::kLongestPath);
}

} // namespace gdl
