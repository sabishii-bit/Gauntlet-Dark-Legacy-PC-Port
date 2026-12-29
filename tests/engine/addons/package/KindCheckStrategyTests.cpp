#include <optional>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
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
    CHECK(strategy.checkPackage(entry, PackageManifest{}) == std::nullopt);
}

TEST_CASE("a kind without checks of its own takes any definition and leaves the effect of its row",
          "[addons][package]") {
    NoKindChecks checks;
    const KindField field{.key = "what"};
    const DefinitionMember member{.index = 1, .place = 2, .field = field};
    for (const SaveEffect effect : {SaveEffect::Play, SaveEffect::None, SaveEffect::More}) {
        const PackageKind kind{.name = "walk", .saveEffect = effect};
        checks.beginPackage();
        DefinitionBuilder& builder =
            checks.openDefinition(DefinitionSite{.kind = kind, .part = 1}, PackageManifest{});
        CHECK(builder.open(DefinitionForm::Document, member) == std::nullopt);
        CHECK(builder.openLevel({.source = "base", .name = "G1"}) == std::nullopt);
        CHECK(builder.takeNumber(member, 7) == std::nullopt);
        CHECK(builder.takePosition(member, {1, 2, 3}) == std::nullopt);
        CHECK(builder.takeWord(member, 1) == std::nullopt);
        CHECK(builder.takeName(member, "walker") == std::nullopt);
        CHECK(builder.close(DefinitionForm::Document, member) == std::nullopt);
        CHECK(builder.saveEffect() == effect);
    }
}

TEST_CASE("the checks of a kind can be held and ended through their interface",
          "[addons][package]") {
    CHECK(std::is_abstract_v<KindCheckStrategy>);
    CHECK(std::has_virtual_destructor_v<KindCheckStrategy>);
}
