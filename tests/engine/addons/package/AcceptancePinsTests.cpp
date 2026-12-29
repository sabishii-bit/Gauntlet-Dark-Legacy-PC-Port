#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AcceptancePins.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/LevelTableDigestVisitor.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::AcceptancePins;
using test::CorpusVector;
using test::LevelTableDigestVisitor;
using test::RefusalCorpusFactory;
using test::RefusalVectorVisitor;

namespace {

struct AcceptanceTables {
    std::span<const NamedLimit> limits = kNamedLimits;
    std::span<const std::string_view> reservedIds = kReservedAddonIds;
    std::span<const std::string_view> reservedKeys =
        ManifestKeyFlyweight::manifestRecord().reservedKeys;
    std::span<const AddonCodeRow> codes = AddonCodeFlyweight::rows();
};

std::string textOf(const AcceptanceTables& tables) {
    std::string text;
    for (const NamedLimit& limit : tables.limits) {
        text += std::format("limit {}={}\n", limit.name, limit.value);
    }
    for (const std::string_view id : tables.reservedIds) {
        text += std::format("reserved-id {}\n", id);
    }
    for (const std::string_view key : tables.reservedKeys) {
        text += std::format("reserved-key {}\n", key);
    }
    for (const AddonCodeRow& row : tables.codes) {
        if (const std::optional<usize> slot = RefusalVectorVisitor::reasonSlotOf(row)) {
            for (const AddonWord word : row.values()[*slot].words) {
                text +=
                    std::format("reason {} {}\n", row.spelling, AddonCodeFlyweight::spelling(word));
            }
        }
    }
    return text;
}

} // namespace

TEST_CASE("the newest vector of the corpus and the pins are of the build's intake revision",
          "[addons][package][corpus]") {
    const std::vector<CorpusVector> corpus = RefusalCorpusFactory::create();
    REQUIRE_FALSE(corpus.empty());
    CHECK(std::ranges::max(corpus, {}, &CorpusVector::revision).revision ==
          PackageLimits::kIntakeRevision);
    CHECK(AcceptancePins::kIntakeRevision == PackageLimits::kIntakeRevision);
}

TEST_CASE("the limits, the reserved words and the reasons are those of the pinned revision",
          "[addons][package][corpus]") {
    const std::string text = textOf({});
    CAPTURE(text);
    CHECK(LevelTableDigestVisitor::digestOf(text) == AcceptancePins::kTablesDigest);
}

TEST_CASE("the text of the pinned tables names each limit, reserved word and reason on its line",
          "[addons][package]") {
    constexpr std::array kLimits{NamedLimit{"most-parts", 256}, NamedLimit{"hash-bytes", 32}};
    constexpr std::array<std::string_view, 1> kIds{"game"};
    constexpr std::array<std::string_view, 2> kKeys{"requires", "class"};
    const std::vector<AddonCodeRow> codes{AddonCodeFlyweight::row(AddonCode::IndexFirst),
                                          AddonCodeFlyweight::row(AddonCode::PackText)};
    CHECK(textOf({.limits = kLimits, .reservedIds = kIds, .reservedKeys = kKeys, .codes = codes}) ==
          "limit most-parts=256\n"
          "limit hash-bytes=32\n"
          "reserved-id game\n"
          "reserved-key requires\n"
          "reserved-key class\n"
          "reason pack.text mark\n"
          "reason pack.text cr\n");
}
