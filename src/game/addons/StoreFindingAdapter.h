#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/PackageExportCommand.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"

namespace gdl::game {

class StoreFindingAdapter {
public:
    explicit StoreFindingAdapter(const VersionNumbers& game) noexcept : m_game(game) {}

    std::vector<Finding> ofOpening(const StoreOpening& opening) const;
    std::optional<Finding> ofCondition(const StoreView& view) const;
    Finding ofExport(const PackageExportRefusal& refusal, const EscapedText& target) const;

    static Finding ofRoot(const StoreRootRefusal& refusal);
    static Finding ofPublish(const PublishRefusal& refusal, const StoreIndexMemento& index);
    static Finding ofWord(std::string_view word, const EntryWordRefusal& refusal);
    static Finding ofSource(const PackageRefusal& refusal, const EscapedText& source);
    static Finding ofStoredPackage(const PackageRefusal& refusal);
    static Finding ofConflict(const EnableConflict& conflict);

private:
    VersionNumbers m_game;
};

} // namespace gdl::game
