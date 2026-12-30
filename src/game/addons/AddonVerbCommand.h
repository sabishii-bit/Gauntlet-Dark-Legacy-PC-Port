#pragma once

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

struct RunnableAddon;

struct AcceptedAddon {
    std::string package;
    std::string addon;
    std::string title;
    std::string version;
    std::optional<std::string> author = std::nullopt;
    std::optional<std::string> summary = std::nullopt;
    std::optional<std::string> license = std::nullopt;
    AddonWord packageClass = AddonWord::Local;
    std::vector<std::string> kinds;
    AddonWord saveEffect = AddonWord::None;
    bool scripts = false;
    u32 api = 0;
    u32 draft = 0;
    u32 parts = 0;
    u64 bytes = 0;
    u32 intakeRevision = 0;
    std::optional<u32> packRevision = std::nullopt;
    std::shared_ptr<const RunnableAddon> runnable = nullptr;
};

struct StoreChange {
    PackageId package;
    bool changed = false;
    std::optional<PackageId> disabled = std::nullopt;
};

struct StoreExport {
    PackageId package;
    u64 bytes = 0;
};

struct ListedAddon {
    PackageId package;
    std::string addon;
    std::string title;
    std::string version;
};

struct StoreListing {
    std::vector<ListedAddon> entries;
};

using StoreOutcome = std::variant<StoreChange, StoreExport, StoreListing>;
using AddonVerbOutcome = std::variant<AcceptedAddon, StoreOutcome>;

class AddonVerbCommand {
public:
    virtual ~AddonVerbCommand() = default;

    virtual std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& /*request*/) const {
        return std::nullopt;
    }
    virtual std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& request,
                                                    const EscapedText& judgedPath,
                                                    FindingListBuilder& findings) = 0;
};

} // namespace gdl::game
