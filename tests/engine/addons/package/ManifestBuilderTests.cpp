#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
    R"("uses":[],"provides":[)";
constexpr std::string_view kWalkers =
    R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
constexpr std::string_view kLists =
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"calm","scope":"room","type":"boolean","default":true}]})";

std::string providing(std::string_view entries) {
    return std::string(kHead) + std::string(entries) + "]}";
}

class BuiltWalk {
public:
    explicit BuiltWalk(std::string_view text,
                       PackagePartTable parts = test::BuiltManifestFacade::walkParts())
        : m_text(text.begin(), text.end()), m_parts(std::move(parts)) {
        refusal = ManifestBuilder(m_rules, 1, m_parts).build(CheckedBytesProxy(m_text), manifest);
    }

    PackageManifest manifest = marked();
    Refusal refusal;

private:
    static PackageManifest marked() {
        PackageManifest manifest;
        manifest.format = 77;
        return manifest;
    }

    std::vector<u8> m_text;
    PackagePartTable m_parts;
    PackageKindCatalog m_kinds = test::BuiltManifestFacade::walkKinds();
    ManifestRuleSet m_rules{.levels = ManifestKeyFlyweight::levels(),
                            .modules = ManifestKeyFlyweight::modules(),
                            .expansions = test::kExpansionWords,
                            .game = test::kGameUnderTest,
                            .kinds = m_kinds,
                            .checks = test::kNoKindChecks};
};

PackagePartTable partsUpTo(usize count) {
    PackagePartTable parts{.parts = {PackagePart{.name = std::string(kManifestPartName)}}};
    for (usize index = 0; index < count; ++index) {
        parts.parts.push_back(PackagePart{.name = "shared/p" + std::to_string(index) + ".json",
                                          .folder = PartFolder::Shared});
    }
    return parts;
}

std::string entriesUpTo(usize count) {
    std::string entries;
    for (usize index = 0; index < count; ++index) {
        const std::string number = std::to_string(index);
        entries += index == 0 ? "" : ",";
        entries += R"({"kind":"stage-list","name":"w)";
        entries += number;
        entries += R"(","list":"shared/p)";
        entries += number;
        entries += ".json\"}";
    }
    return entries;
}

PackageRefusal countFault(u64 found) {
    return PackageRefusal{.code = AddonCode::ManifestCount,
                          .stage = IntakeStage::S3,
                          .part = "addon.json",
                          .place = kHead.size() - 1,
                          .values = {RefusalValue::ofText("provides"),
                                     RefusalValue::ofInteger(found), RefusalValue::ofInteger(64)}};
}

} // namespace

TEST_CASE("a manifest is built whole, with its own copy of its bytes", "[addons][package]") {
    const std::string text =
        std::string(kHead) + std::string(kWalkers) + "]," + std::string(kLists);
    const BuiltWalk walk(text);
    REQUIRE(walk.refusal == std::nullopt);
    const PackageManifest& manifest = walk.manifest;
    CHECK(manifest.format == 1);
    CHECK(manifest.bytes.characters(manifest.id) == "evening-walk");
    CHECK(manifest.providedCount == 1);
    CHECK(manifest.bytes.characters(manifest.provided.at(0).name) == "walkers");
    CHECK(manifest.paletteCount == 1);
    CHECK(manifest.settingCount == 1);
    CHECK(manifest.keepsItsLimits());
}

TEST_CASE("a refusal of the manifest says its stage and its part and builds nothing",
          "[addons][package]") {
    const std::string text = providing(R"({"kind":"melody"})");
    const BuiltWalk walk(text);
    CHECK(walk.refusal == PackageRefusal{.code = AddonCode::KindUnknown,
                                         .stage = IntakeStage::S3,
                                         .part = "addon.json",
                                         .place = text.find(R"("melody")"),
                                         .values = {RefusalValue::ofText("melody")}});
    CHECK(walk.manifest.format == 77);
    CHECK(walk.manifest.providedCount == 0);
}

TEST_CASE("a part that is not named keeps its own name beside the stage", "[addons][package]") {
    PackagePartTable parts = test::BuiltManifestFacade::walkParts();
    parts.parts.push_back(PackagePart{.name = "shared/unused.json", .folder = PartFolder::Shared});
    const BuiltWalk walk(providing(kWalkers), parts);
    CHECK(walk.refusal == PackageRefusal{.code = AddonCode::ManifestPartUnnamed,
                                         .stage = IntakeStage::S3,
                                         .part = "shared/unused.json",
                                         .values = {RefusalValue::ofText("shared/unused.json")}});
    CHECK(walk.manifest.format == 77);
}

TEST_CASE("an add-on provides one entry at least and 64 at most", "[addons][package]") {
    CHECK(BuiltWalk(providing("")).refusal == countFault(0));
    const BuiltWalk full(providing(entriesUpTo(64)), partsUpTo(64));
    CHECK(full.refusal == std::nullopt);
    CHECK(full.manifest.providedCount == 64);
    CHECK(BuiltWalk(providing(entriesUpTo(65)), partsUpTo(65)).refusal == countFault(65));
    const Refusal noList = BuiltWalk(std::string(kHead.substr(0, kHead.size() - 1)) + "1}").refusal;
    REQUIRE(noList.has_value());
    CHECK(noList->code == AddonCode::JsonType);
}

TEST_CASE("bytes after the manifest are refused before a part that is not named",
          "[addons][package]") {
    const BuiltWalk walk(providing(kWalkers) + "1", partsUpTo(0));
    REQUIRE(walk.refusal.has_value());
    CHECK(walk.refusal->code == AddonCode::ManifestPartMissing);
    PackagePartTable parts = test::BuiltManifestFacade::walkParts();
    parts.parts.push_back(PackagePart{.name = "shared/unused.json", .folder = PartFolder::Shared});
    const BuiltWalk trailing(providing(kWalkers) + "1", parts);
    REQUIRE(trailing.refusal.has_value());
    CHECK(trailing.refusal->code == AddonCode::JsonTrailing);
}

TEST_CASE("a manifest above its largest size is refused before it is read", "[addons][package]") {
    const std::string largest(PackageLimits::kMostManifestBytes, ' ');
    const Refusal read = BuiltWalk(largest).refusal;
    REQUIRE(read.has_value());
    CHECK(read->code != AddonCode::ManifestTooLarge);
    CHECK(BuiltWalk(largest + " ").refusal ==
          PackageRefusal{.code = AddonCode::ManifestTooLarge,
                         .stage = IntakeStage::S3,
                         .part = "addon.json",
                         .values = {RefusalValue::ofInteger(largest.size() + 1)}});
}

TEST_CASE("a manifest builder cannot hold a table of parts that ends before it",
          "[addons][package]") {
    CHECK(std::is_constructible_v<ManifestBuilder, const ManifestRuleSet&, u16,
                                  const PackagePartTable&>);
    CHECK_FALSE(
        std::is_constructible_v<ManifestBuilder, const ManifestRuleSet&, u16, PackagePartTable>);
}
