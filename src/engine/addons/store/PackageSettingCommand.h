#pragma once

#include <string_view>
#include <variant>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"

namespace gdl {

struct PackageSettingRequest {
    std::string_view package;
    std::string_view name;
    std::string_view value;
};

struct AdjustedPackage {
    PackageId id;
    bool changed = false;

    bool operator==(const AdjustedPackage&) const = default;
};

using PackageSettingRefusal = std::variant<EntryWordRefusal, PackageRefusal, PublishRefusal>;

class PackageSettingCommand {
public:
    explicit PackageSettingCommand(OpenStore& store) noexcept : m_store(store) {}

    Expected<AdjustedPackage, PackageSettingRefusal>
    execute(const PackageSettingRequest& request) const;

private:
    Expected<StoredSetting, PackageRefusal> judge(const StoreEntry& entry,
                                                  const PackageSettingRequest& request) const;

    OpenStore& m_store;
};

} // namespace gdl
