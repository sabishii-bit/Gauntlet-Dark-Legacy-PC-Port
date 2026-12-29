#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"

using namespace gdl;

TEST_CASE("a kind without checks of its own has no fault in any entry", "[addons][package]") {
    const NoKindChecks checks;
    const KindCheckStrategy& strategy = checks;
    const ProvidedEntry entry{
        .kind = 63, .name = {}, .values = {EntryValue{.given = true, .number = 1, .text = {}}}};
    CHECK(strategy.checkEntry(ProvidedEntry{}, PackageManifest{}, PackagePartTable{}) ==
          std::nullopt);
    CHECK(strategy.checkEntry(entry, PackageManifest{}, PackagePartTable{}) == std::nullopt);
}

TEST_CASE("the checks of a kind can be held and ended through their interface",
          "[addons][package]") {
    CHECK(std::is_abstract_v<KindCheckStrategy>);
    CHECK(std::has_virtual_destructor_v<KindCheckStrategy>);
}
