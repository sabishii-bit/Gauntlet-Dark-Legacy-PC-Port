#include <algorithm>
#include <filesystem>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/ArrivalCapacityRuleChain.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::RecordingFileSystemProxy;
using test::StoreCallKind;

namespace {

constexpr u64 kMargin = 67'108'864;
constexpr u64 kPackageBytes = 1'482'240;
constexpr SystemRefusal kRefusal{.number = 5};

PackageId idOf(usize number) {
    PackageId id;
    id.bytes.front() = static_cast<u8>(number);
    id.bytes.back() = static_cast<u8>(number / 256);
    return id;
}

StoreIndexMemento listOf(usize entries, usize tombstones = 0) {
    StoreIndexMemento index;
    for (usize number = 0; number < entries; ++number) {
        index.entries.emplace_back(idOf(number), StoredAddonId::fromText("lantern").value());
        index.entries.back().removing = number < tombstones;
    }
    return index;
}

PackageRefusal full(u64 found, u64 removing) {
    return {.code = AddonCode::StoreFull,
            .values = {RefusalValue::ofInteger(found), RefusalValue::ofInteger(256),
                       RefusalValue::ofInteger(removing)}};
}

class CapacityOfADisk {
public:
    CapacityOfADisk()
        : m_scratch("arrival-capacity"), m_disk(m_platform, m_scratch.path() / "store") {}

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }

    std::optional<PackageRefusal> faultOf(u64 fileBytes) {
        return ArrivalCapacityRuleChain::spaceFault(m_disk, m_scratch.path() / "store", fileBytes);
    }

    std::filesystem::path askedFolder() const {
        const auto asked =
            std::ranges::find(m_disk.calls(), StoreCallKind::AskFreeBytes, &test::StoreCall::kind);
        REQUIRE(asked != m_disk.calls().end());
        return asked->name;
    }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
};

} // namespace

TEST_CASE("the 257th entry is refused, and the 256th is not", "[addons][store]") {
    CHECK(ArrivalCapacityRuleChain::entryFault(listOf(0), idOf(1'000)) == std::nullopt);
    CHECK(ArrivalCapacityRuleChain::entryFault(listOf(255), idOf(1'000)) == std::nullopt);
    CHECK(ArrivalCapacityRuleChain::entryFault(listOf(256), idOf(1'000)) == full(256, 0));
}

TEST_CASE("add-ons that are being removed count, and the refusal tells how many they are",
          "[addons][store]") {
    CHECK(ArrivalCapacityRuleChain::entryFault(listOf(256, 3), idOf(1'000)) == full(256, 3));
    CHECK(ArrivalCapacityRuleChain::entryFault(listOf(255, 3), idOf(1'000)) == std::nullopt);
}

TEST_CASE("a package that the full list names already needs no further place", "[addons][store]") {
    const StoreIndexMemento index = listOf(256, 1);
    CHECK(ArrivalCapacityRuleChain::entryFault(index, idOf(0)) == std::nullopt);
    CHECK(ArrivalCapacityRuleChain::entryFault(index, idOf(255)) == std::nullopt);
}

TEST_CASE("a package needs its own length and 64 MiB of free space", "[addons][store]") {
    CapacityOfADisk store;
    store.scratch().folder("store");
    store.disk().answerFreeBytes(kPackageBytes + kMargin);
    CHECK(store.faultOf(kPackageBytes) == std::nullopt);
    CHECK(store.askedFolder() == ".");

    store.disk().answerFreeBytes(kPackageBytes + kMargin - 1);
    CHECK(store.faultOf(kPackageBytes) ==
          PackageRefusal{.code = AddonCode::StoreNoSpace,
                         .values = {RefusalValue::ofInteger(kPackageBytes + kMargin),
                                    RefusalValue::ofInteger(kPackageBytes + kMargin - 1)}});
}

TEST_CASE("before the first add-on the folder around the store is asked for its space",
          "[addons][store]") {
    CapacityOfADisk store;
    store.disk().answerFreeBytes(1);
    CHECK(store.faultOf(kPackageBytes).has_value());
    CHECK(store.askedFolder() == store.scratch().path());
    CHECK_FALSE(std::filesystem::exists(store.scratch().path() / "store"));
}

TEST_CASE("a question about free space that gets no answer holds nothing back", "[addons][store]") {
    CapacityOfADisk store;
    store.disk().answerFreeBytes(0).refuse({.kind = StoreCallKind::AskFreeBytes}, kRefusal);
    CHECK(store.faultOf(kPackageBytes) == std::nullopt);

    PlatformStoreFileSystemAdapter disk;
    CHECK(ArrivalCapacityRuleChain::spaceFault(disk, store.scratch().path() / "not" / "there",
                                               kPackageBytes) == std::nullopt);
}
