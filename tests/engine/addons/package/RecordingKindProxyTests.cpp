#include <optional>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/RecordingKindProxy.h"

using namespace gdl;
using test::RecordingKindProxy;

namespace {

class RefusingChecks final : public KindCheckStrategy {
public:
    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& /*manifest*/,
                                             const PackagePartTable& /*parts*/) const override {
        return KindEntryFault{.reason = AddonWord::Range, .field = entry.kind};
    }
};

} // namespace

TEST_CASE("the recording proxy keeps each entry and gives the answer of its subject",
          "[addons][package]") {
    const RefusingChecks subject;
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

TEST_CASE("the recording proxy lets a scripted fault out in place of an answer",
          "[addons][package]") {
    const RefusingChecks subject;
    RecordingKindProxy checks(subject);
    checks.beforeEachEntry([] { throw std::runtime_error("scripted"); });
    CHECK_THROWS_AS(checks.checkEntry({}, {}, {}), std::runtime_error);
    CHECK(checks.entries().size() == 1);
}
