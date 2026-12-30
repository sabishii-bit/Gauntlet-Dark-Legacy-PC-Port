#include "game/addons/OutputPlaceRuleChain.h"

#include <filesystem>
#include <optional>
#include <system_error>

#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/io/IniFile.h"
#include "engine/platform/FolderAncestryVisitor.h"
#include "engine/platform/Paths.h"

namespace gdl::game {

namespace {

bool isNamedAlike(const std::filesystem::path& left, const std::filesystem::path& right) {
    return equalsIgnoringAsciiCase(paths::utf8(left.filename()), paths::utf8(right.filename()));
}

bool isPlaceOf(std::filesystem::path store, std::filesystem::path step) {
    std::error_code unknown;
    while (store.has_relative_path() && !std::filesystem::exists(store, unknown)) {
        if (!isNamedAlike(store, step)) {
            return false;
        }
        store = store.parent_path();
        step = step.parent_path();
    }
    return std::filesystem::equivalent(store, step, unknown);
}

bool isNamedInside(const std::filesystem::path& store, const std::filesystem::path& place) {
    for (std::filesystem::path step = place; step.has_relative_path(); step = step.parent_path()) {
        if (isPlaceOf(store, step)) {
            return true;
        }
    }
    return false;
}

bool isFoundInside(const std::filesystem::path& store, const std::filesystem::path& place) {
    const FolderAncestryVisitor folder(store);
    return folder.visit(place) != FolderAncestry::Outside ||
           folder.visit(place.parent_path()) != FolderAncestry::Outside;
}

} // namespace

OutputPlaceRuleChain::OutputPlaceRuleChain(const std::filesystem::path& installation) {
    if (!installation.empty()) {
        m_installedStore = installation / kStoreRootName;
    }
}

bool OutputPlaceRuleChain::refuses(const std::filesystem::path& output) const {
    return m_installedStore && isInStore(*m_installedStore, output);
}

bool OutputPlaceRuleChain::isInStore(const std::filesystem::path& store,
                                     const std::filesystem::path& output) {
    std::error_code unknown;
    const std::filesystem::path root = StorePathRuleChain::wholeRoot(store);
    const std::filesystem::path place = std::filesystem::absolute(output, unknown);
    switch (std::filesystem::status(root, unknown).type()) {
    case std::filesystem::file_type::directory: return isFoundInside(root, place);
    case std::filesystem::file_type::none:
    case std::filesystem::file_type::unknown: return true;
    default: return isNamedInside(root, place);
    }
}

} // namespace gdl::game
