#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/UseDayObserver.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

constexpr u32 kToday = 20'820;
constexpr u32 kEarlier = 20'800;

PackageId idOf(u8 firstByte) {
    PackageId id;
    id.bytes.front() = firstByte;
    return id;
}

class UsedAddons {
public:
    explicit UsedAddons(const std::optional<PackageId>& played = std::nullopt)
        : m_observer(m_clock, played) {
        m_clock.setDay(kToday);
    }

    AddonRow& add(u8 firstOfId, PackageClass packageClass,
                  AddonRowState state = AddonRowState::Mounted) {
        StoreEntry& entry =
            entries.emplace_back(idOf(firstOfId), StoredAddonId::fromText("walk").value());
        entry.usedDay = kEarlier;
        return list.rows.emplace_back(AddonRow{.id = idOf(firstOfId),
                                               .addon = "walk",
                                               .packageClass = packageClass,
                                               .kinds = {},
                                               .state = state});
    }

    UseOutcome use(PackageClass used) { return m_observer.takeUse(used, list, list, entries); }
    UseOutcome useOf(const MountedAddonList& listAtTheUse) {
        return m_observer.takeUse(PackageClass::Shared, listAtTheUse, list, entries);
    }

    std::vector<u32> days() const {
        std::vector<u32> days;
        days.reserve(entries.size());
        for (const StoreEntry& entry : entries) {
            days.push_back(entry.usedDay);
        }
        return days;
    }

    void setDay(u32 day) { m_clock.setDay(day); }

    std::vector<StoreEntry> entries;
    MountedAddonList list;

private:
    test::StoreClockProxy m_clock;
    UseDayObserver m_observer;
};

} // namespace

TEST_CASE("a use sets the day of every mounted add-on of its class and of no other",
          "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared);
    addons.add(2, PackageClass::Local);
    addons.add(3, PackageClass::Shared, AddonRowState::Pending);
    addons.add(4, PackageClass::Shared, AddonRowState::LeftOut);
    addons.add(5, PackageClass::Shared, AddonRowState::Stopped);
    addons.add(6, PackageClass::Shared);

    CHECK(addons.use(PackageClass::Shared) == UseOutcome::NotedToSave);
    CHECK(addons.days() ==
          std::vector<u32>{kToday, kEarlier, kEarlier, kEarlier, kEarlier, kToday});
}

TEST_CASE("the entry of the package that is played from a folder keeps its day",
          "[addons][store]") {
    UsedAddons addons(idOf(1));
    addons.add(1, PackageClass::Shared);
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::Unchanged);
    CHECK(addons.days() == std::vector<u32>{kEarlier});
}

TEST_CASE("an add-on that stopped after the list was handed out keeps its day", "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared);
    addons.add(2, PackageClass::Shared);
    const MountedAddonList handedOut = addons.list;
    addons.list.rows.front().state = AddonRowState::Stopped;
    CHECK(addons.useOf(handedOut) == UseOutcome::NotedToSave);
    CHECK(addons.days() == std::vector<u32>{kEarlier, kToday});
}

TEST_CASE("an add-on that is mounted after the list was handed out keeps its day",
          "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared, AddonRowState::Pending);
    const MountedAddonList handedOut = addons.list;
    addons.list.rows.front().state = AddonRowState::Mounted;
    CHECK(addons.useOf(handedOut) == UseOutcome::Unchanged);
    CHECK(addons.days() == std::vector<u32>{kEarlier});
}

TEST_CASE("an add-on of which a part did not act is in use while it is mounted",
          "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared).note = "definition.clash";
    addons.entries.front().lastRun = "definition.clash";
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::NotedToSave);
    CHECK(addons.days() == std::vector<u32>{kToday});
}

TEST_CASE("a mounted add-on without an entry has no day", "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared);
    addons.entries.clear();
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::Unchanged);
}

TEST_CASE("a day is saved once, and what is used later on that day waits", "[addons][store]") {
    UsedAddons addons;
    addons.add(1, PackageClass::Shared);
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::NotedToSave);
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::Unchanged);

    addons.add(2, PackageClass::Shared);
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::NotedToWait);
    CHECK(addons.days() == std::vector<u32>{kToday, kToday});

    addons.setDay(kToday + 1);
    CHECK(addons.use(PackageClass::Shared) == UseOutcome::NotedToSave);
    CHECK(addons.days() == std::vector<u32>{kToday + 1, kToday + 1});
}
