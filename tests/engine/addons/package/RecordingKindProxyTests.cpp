#include <optional>
#include <stdexcept>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RecordingKindProxy.h"

using namespace gdl;
using test::RecordingKindProxy;

namespace {

class RefusingChecks final : public NoKindChecks {
public:
    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& /*manifest*/,
                                             const PackagePartTable& /*parts*/) const override {
        return KindEntryFault{.reason = AddonWord::Range, .field = entry.kind};
    }

    std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                               const PackageManifest& /*manifest*/) const override {
        return PackageRefusal{.code = AddonCode::DefinitionPalette, .place = entry.kind};
    }
};

} // namespace

TEST_CASE("the recording proxy keeps each entry and gives the answer of its subject",
          "[addons][package]") {
    RefusingChecks subject;
    const RecordingKindProxy checks(subject);
    ProvidedEntry first;
    first.kind = 3;
    ProvidedEntry second;
    second.kind = 5;

    CHECK(checks.entries().empty());
    CHECK(checks.checkEntry(first, {}, {}) ==
          KindEntryFault{.reason = AddonWord::Range, .field = 3});
    CHECK(checks.checkEntry(second, {}, {}) ==
          KindEntryFault{.reason = AddonWord::Range, .field = 5});
    REQUIRE(checks.entries().size() == 2);
    CHECK(checks.entries()[0] == first);
    CHECK(checks.entries()[1] == second);
}

TEST_CASE("the recording proxy keeps each definition and each check of a package",
          "[addons][package]") {
    RefusingChecks subject;
    RecordingKindProxy checks(subject);
    const PackageKind kind{.name = "walk", .saveEffect = SaveEffect::Play};
    CHECK(checks.openDefinition(DefinitionSite{.kind = kind, .part = 4}, {}).saveEffect() ==
          SaveEffect::Play);
    REQUIRE(checks.definitions().size() == 1);
    CHECK(checks.definitions()[0].part == 4);

    ProvidedEntry entry;
    entry.kind = 5;
    CHECK(checks.checkPackage(entry, {}) ==
          PackageRefusal{.code = AddonCode::DefinitionPalette, .place = 5});
    REQUIRE(checks.packageChecks().size() == 1);
    CHECK(checks.packageChecks()[0] == entry);
    CHECK(checks.entries().empty());
}

TEST_CASE("the recording proxy tells its subject that a package begins after its own action",
          "[addons][package]") {
    RefusingChecks refusing;
    RecordingKindProxy inner(refusing);
    KindCheckStrategy& subject = inner;
    RecordingKindProxy checks(subject);
    std::vector<int> calls;
    checks.beforeEachPackage([&calls] { calls.push_back(1); });
    inner.beforeEachPackage([&calls] { calls.push_back(2); });
    checks.beginPackage();
    CHECK(calls == std::vector{1, 2});
}

TEST_CASE("the recording proxy lets a scripted fault out in place of an answer",
          "[addons][package]") {
    RefusingChecks subject;
    RecordingKindProxy checks(subject);
    checks.beforeEachEntry([] { throw std::runtime_error("scripted"); });
    CHECK_THROWS_AS(checks.checkEntry({}, {}, {}), std::runtime_error);
    CHECK(checks.entries().size() == 1);

    const PackageKind kind{.name = "walk"};
    checks.beforeEachDefinition([] { throw std::runtime_error("scripted"); });
    CHECK_THROWS_AS(checks.openDefinition(DefinitionSite{.kind = kind}, {}), std::runtime_error);
    checks.beforeEachPackage([] { throw std::runtime_error("scripted"); });
    CHECK_THROWS_AS(checks.beginPackage(), std::runtime_error);
    checks.beforeEachPackageCheck([] { throw std::runtime_error("scripted"); });
    CHECK_THROWS_AS(checks.checkPackage({}, {}), std::runtime_error);
}
