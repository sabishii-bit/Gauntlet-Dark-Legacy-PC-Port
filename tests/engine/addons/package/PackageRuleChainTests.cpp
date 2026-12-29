#include <optional>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageRuleChain.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

class RefusingChecks final : public NoKindChecks {
public:
    explicit RefusingChecks(std::vector<u8> refused) : m_refused(std::move(refused)) {}

    std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                               const PackageManifest& manifest) const override {
        asked.push_back(entry.kind);
        for (const u8 kind : m_refused) {
            if (kind == entry.kind) {
                return PackageRefusal{.code = AddonCode::DefinitionCount,
                                      .part = "shared/a.json",
                                      .values = {RefusalValue::ofInteger(kind),
                                                 RefusalValue::ofInteger(manifest.api)}};
            }
        }
        return std::nullopt;
    }

    mutable std::vector<u8> asked;

private:
    std::vector<u8> m_refused;
};

PackageManifest manifestOfThree() {
    PackageManifest manifest;
    manifest.api = 6;
    manifest.provided[0].kind = 9;
    manifest.provided[1].kind = 4;
    manifest.provided[2].kind = 7;
    manifest.provided[3].kind = 1;
    manifest.providedCount = 3;
    return manifest;
}

PackageRefusal refusalOfKind(u8 kind) {
    return PackageRefusal{.code = AddonCode::DefinitionCount,
                          .stage = IntakeStage::S6,
                          .part = "shared/a.json",
                          .values = {RefusalValue::ofInteger(kind), RefusalValue::ofInteger(6)}};
}

} // namespace

TEST_CASE("the kinds judge a package entry by entry in the order of the manifest",
          "[addons][package]") {
    const RefusalObserver noUnknownName = RefusalObserver::stoppingAtTheFirst();
    const RefusingChecks content({1});
    CHECK(PackageRuleChain(content).judge(manifestOfThree(), noUnknownName) == std::nullopt);
    CHECK(content.asked == std::vector<u8>{9, 4, 7});

    const RefusingChecks strict({7, 4});
    CHECK(PackageRuleChain(strict).judge(manifestOfThree(), noUnknownName) == refusalOfKind(4));
    CHECK(strict.asked == std::vector<u8>{9, 4});
}

TEST_CASE("an unknown palette name comes before every check of a kind", "[addons][package]") {
    RefusalObserver unknownNames = RefusalObserver::keepingAll();
    const PackageRefusal first{.code = AddonCode::DefinitionPalette,
                               .stage = IntakeStage::S6,
                               .part = "shared/a.json",
                               .place = 5,
                               .values = {RefusalValue::ofText("ghost")}};
    PackageRefusal second = first;
    second.place = 9;
    unknownNames.observe(first);
    unknownNames.observe(second);
    const RefusingChecks strict({9});
    CHECK(PackageRuleChain(strict).judge(manifestOfThree(), unknownNames) == first);
    CHECK(strict.asked.empty());
}
