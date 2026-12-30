#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "LogCapture.h"

using namespace gdl;

namespace {

using Entries = std::vector<StoreEntry>;
using Mounts = std::vector<PlannedMount>;
using Problems = std::vector<EntryProblem>;
using Warnings = std::vector<std::string>;

StoredAddonId addonId(std::string_view text) {
    return StoredAddonId::fromText(text).value();
}

StoreEntry entryOf(std::string_view addon, u8 firstOfId, bool enabled = true) {
    PackageId id;
    id.bytes.front() = firstOfId;
    StoreEntry entry(id, addonId(addon));
    entry.enabled = enabled;
    entry.state = StoredState::Installed;
    return entry;
}

StoreEntry shared(StoreEntry entry, u64 fileBytes) {
    entry.labels.packageClass = PackageClass::Shared;
    entry.fileBytes = fileBytes;
    return entry;
}

struct LoggedPlan {
    MountPlan plan;
    Warnings warnings;
};

LoggedPlan planned(const Entries& entries, const Problems& found = {},
                   const std::optional<StoredAddonId>& playedFromAFolder = std::nullopt) {
    LoggedPlan result;
    result.warnings = test::warningsWhile(
        [&] { result.plan = MountPlanBuilder::build(entries, found, playedFromAFolder); });
    return result;
}

std::string leftOut(std::string_view addon, const StoreEntry& entry) {
    return "More than one version of the add-on " + std::string(addon) +
           " is switched on, so the package " + packageIdText(entry.id) + " is not used.";
}

} // namespace

TEST_CASE("the entries that are switched on are planned in the order of the list",
          "[addons][store]") {
    const LoggedPlan result = planned(
        {entryOf("walk", 9), entryOf("moon", 5, false), entryOf("sand", 7), entryOf("arch", 1)});
    CHECK(result.plan.mounts == Mounts{{.place = 0}, {.place = 2}, {.place = 3}});
    CHECK(result.plan.passedOver == std::nullopt);
    CHECK(result.warnings.empty());
}

TEST_CASE("an empty list and one with nothing switched on plan nothing", "[addons][store]") {
    CHECK(planned({}).plan.mounts.empty());
    CHECK(planned({entryOf("walk", 1, false)}).plan.mounts.empty());
}

TEST_CASE("installed and received add-ons of both classes are planned", "[addons][store]") {
    Entries entries{entryOf("walk", 1), entryOf("moon", 2), shared(entryOf("sand", 3), 1),
                    shared(entryOf("arch", 4), 1)};
    entries.at(1).state = StoredState::Received;
    entries.at(3).state = StoredState::Received;
    CHECK(planned(entries).plan.mounts ==
          Mounts{{.place = 0}, {.place = 1}, {.place = 2}, {.place = 3}});
}

TEST_CASE("an entry that is being removed is not planned and stands in no other's way",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1), entryOf("walk", 2)};
    entries.front().removing = true;
    const LoggedPlan result = planned(entries);
    CHECK(result.plan.mounts == Mounts{{.place = 1}});
    CHECK(result.warnings.empty());
}

TEST_CASE("of several versions that are switched on only the first is planned, with a warning",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1, false), entryOf("walk", 2), entryOf("moon", 3),
                          entryOf("walk", 4), entryOf("walk", 5)};
    const LoggedPlan result = planned(entries);
    CHECK(result.plan.mounts == Mounts{{.place = 1}, {.place = 2}});
    CHECK(result.warnings ==
          Warnings{leftOut("walk", entries.at(3)), leftOut("walk", entries.at(4))});
}

TEST_CASE("the stored version of an add-on that is played from a folder is passed over",
          "[addons][store]") {
    const Entries entries{entryOf("moon", 1), entryOf("walk", 2, false), entryOf("walk", 3),
                          entryOf("sand", 4)};
    const LoggedPlan result = planned(entries, {}, addonId("walk"));
    CHECK(result.plan.mounts == Mounts{{.place = 0}, {.place = 3}});
    CHECK(result.plan.passedOver == 2);
    CHECK(result.warnings.empty());
}

TEST_CASE("nothing is passed over when no version of the played add-on is switched on",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1, false), entryOf("walk", 2), entryOf("walks", 3)};
    entries.at(1).removing = true;
    const LoggedPlan result = planned(entries, {}, addonId("walk"));
    CHECK(result.plan.mounts == Mounts{{.place = 2}});
    CHECK(result.plan.passedOver == std::nullopt);
}

TEST_CASE("a second version of the played add-on does not come back in its place",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("walk", 2)};
    const LoggedPlan result = planned(entries, {}, addonId("walk"));
    CHECK(result.plan.mounts.empty());
    CHECK(result.plan.passedOver == 0);
    CHECK(result.warnings == Warnings{leftOut("walk", entries.at(1))});
}

TEST_CASE("an entry with a problem that this open found is planned with its code",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("moon", 2), entryOf("sand", 3, false),
                          entryOf("arch", 4)};
    const Problems found{{.id = entries.at(3).id, .code = AddonCode::PackageNotLocal},
                         {.id = entries.at(2).id, .code = AddonCode::PackageCorrupt},
                         {.id = entries.at(0).id, .code = AddonCode::PackageMissing}};
    CHECK(planned(entries, found).plan.mounts ==
          Mounts{{.place = 0, .problem = AddonCode::PackageMissing},
                 {.place = 1},
                 {.place = 3, .problem = AddonCode::PackageNotLocal}});
}

TEST_CASE("a problem and an outcome of an earlier run keep no entry out of the plan",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1)};
    entries.front().problem = "package.corrupt";
    entries.front().lastRun = "package.corrupt";
    CHECK(planned(entries).plan.mounts == Mounts{{.place = 0}});
}

TEST_CASE("a full list with every add-on switched on is planned whole", "[addons][store]") {
    Entries entries;
    Mounts all;
    for (usize place = 0; place < StoreLimits::kMostEntries; ++place) {
        entries.push_back(entryOf("walk" + std::to_string(place), static_cast<u8>(place)));
        all.push_back({.place = place});
    }
    CHECK(planned(entries).plan.mounts == all);
}

TEST_CASE("the host set is the shared add-ons of the plan, in its order and with their bytes",
          "[addons][store]") {
    Entries entries{shared(entryOf("walk", 1), 100), entryOf("moon", 2),
                    shared(entryOf("sand", 3, false), 1'000), shared(entryOf("arch", 4), 7),
                    shared(entryOf("dune", 5), 20)};
    entries.at(1).fileBytes = 5'000;
    entries.at(3).state = StoredState::Received;
    const Problems found{{.id = entries.at(3).id, .code = AddonCode::PackageMissing}};
    const auto hostSetOf = [&](const std::optional<StoredAddonId>& playedFromAFolder) {
        return MountPlanBuilder::hostSet(planned(entries, found, playedFromAFolder).plan, entries);
    };

    const HostSet whole = hostSetOf(std::nullopt);
    CHECK(whole.mounts ==
          Mounts{{.place = 0}, {.place = 3, .problem = AddonCode::PackageMissing}, {.place = 4}});
    CHECK(whole.fileBytes == 127);

    CHECK(hostSetOf(addonId("walk")).fileBytes == 27);

    std::swap(entries.front(), entries.back());
    CHECK(hostSetOf(std::nullopt).mounts ==
          Mounts{{.place = 0}, {.place = 3, .problem = AddonCode::PackageMissing}, {.place = 4}});
}

TEST_CASE("a plan without a shared add-on has an empty host set", "[addons][store]") {
    const Entries entries{entryOf("walk", 1)};
    const HostSet set = MountPlanBuilder::hostSet(planned(entries).plan, entries);
    CHECK(set.mounts.empty());
    CHECK(set.fileBytes == 0);
}

TEST_CASE("the host set can be larger than four gigabytes", "[addons][store]") {
    Entries entries;
    for (u8 place = 0; place < 20; ++place) {
        entries.push_back(
            shared(entryOf("walk" + std::to_string(place), place), StoreLimits::kMostPackageBytes));
    }
    CHECK(MountPlanBuilder::hostSet(planned(entries).plan, entries).fileBytes == 5'368'709'120);
}
