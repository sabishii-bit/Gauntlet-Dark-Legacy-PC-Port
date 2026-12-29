#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RecordingBuilder.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using test::RecordingBuilder;
using test::ToldRefusalAdapter;
using Lines = std::vector<std::string>;

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";
constexpr std::string_view kTable = R"({"format":1,"rows":[{"id":"a","amount":3},{"id":"b"}]})";
constexpr std::string_view kTableName = "shared/table.json";
#if defined(_WIN32) && defined(_DEBUG)
constexpr bool kLibraryAllocatesWhereItMayNotThrow = true;
#else
constexpr bool kLibraryAllocatesWhereItMayNotThrow = false;
#endif

std::string with(std::string_view sound, std::string_view hostile,
                 std::string_view text = kEveningWalk) {
    std::string changed(text);
    REQUIRE(changed.find(sound) != std::string::npos);
    return changed.replace(changed.find(sound), sound.size(), hostile);
}

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

Lines toldWithPlaces(std::span<const PackageRefusal> refusals) {
    Lines lines;
    for (const PackageRefusal& refusal : refusals) {
        const SourcePosition position = refusal.source.value_or(SourcePosition{});
        lines.push_back(refusal.part + ":" + std::to_string(position.line) + ":" +
                        std::to_string(position.column) + " " + ToldRefusalAdapter::told(refusal));
    }
    return lines;
}

struct ManifestRead {
    SourceVerdict verdict;
    SourceManifest manifest;
    RefusalObserver observer = RefusalObserver::keepingAll();
};

ManifestRead readManifest(std::string_view text, KindCheckStrategy& checks = test::kNoKindChecks,
                          RefusalObserver observer = RefusalObserver::keepingAll()) {
    const std::vector<u8> bytes = bytesOf(text);
    const PackageKindCatalog kinds = test::BuiltManifestFacade::walkKinds();
    const ManifestRuleSet rules{.levels = ManifestKeyFlyweight::levels(),
                                .modules = ManifestKeyFlyweight::modules(),
                                .expansions = test::kExpansionWords,
                                .game = test::kGameUnderTest,
                                .kinds = kinds,
                                .checks = checks};
    ManifestRead read;
    read.observer = std::move(observer);
    read.verdict = SourceTextFacade::readManifest(bytes, rules, read.observer, read.manifest);
    return read;
}

struct DefinitionRead {
    SourceVerdict verdict;
    RefusalObserver observer = RefusalObserver::keepingAll();
};

DefinitionRead readTable(DefinitionBuilder& builder, std::string_view text, u16 level = 1) {
    const std::vector<u8> bytes = bytesOf(text);
    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    const PackageKind& kind = kinds.kind(0);
    DefinitionRead read;
    read.verdict = SourceTextFacade::readDefinition(bytes,
                                                    DefinitionRuleSet{.kind = kind,
                                                                      .fields = kind.fields,
                                                                      .partField = 0,
                                                                      .level = level,
                                                                      .sources = {},
                                                                      .partName = kTableName},
                                                    builder, read.observer);
    return read;
}

PackageRefusal failure(AddonCode code, IntakeStage stage) {
    return PackageRefusal{
        .code = code,
        .stage = stage,
        .values = {RefusalValue::ofWord(stage == IntakeStage::S3 ? AddonWord::S3 : AddonWord::S5)}};
}

enum class Mishap : u8 { Access, Range, Memory, Other, Number };

[[noreturn]] void suffer(Mishap mishap) {
    switch (mishap) {
    case Mishap::Access: throw CheckedAccessError(AccessFault::Range);
    case Mishap::Range: throw std::out_of_range("range");
    case Mishap::Memory: throw std::bad_alloc();
    case Mishap::Other: throw std::runtime_error("other");
    case Mishap::Number: break;
    }
    throw 7;
}

constexpr std::array kMishaps{std::pair{Mishap::Access, AddonCode::IntakeBounds},
                              std::pair{Mishap::Range, AddonCode::IntakeBounds},
                              std::pair{Mishap::Memory, AddonCode::IntakeMemory},
                              std::pair{Mishap::Other, AddonCode::IntakeInternal},
                              std::pair{Mishap::Number, AddonCode::IntakeInternal}};

class ThrowingChecks final : public NoKindChecks {
public:
    explicit ThrowingChecks(Mishap mishap) noexcept : m_mishap(mishap) {}

    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& /*entry*/,
                                             const PackageManifest& /*manifest*/,
                                             const PackagePartTable& /*parts*/) const override {
        suffer(m_mishap);
    }

private:
    Mishap m_mishap;
};

class ThrowingBuilder final : public DefinitionBuilder {
public:
    explicit ThrowingBuilder(Mishap mishap) noexcept : m_mishap(mishap) {}

    std::optional<DefinitionFault> open(DefinitionForm /*form*/,
                                        const DefinitionMember& /*member*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> openLevel(const DefinitionLevel& /*level*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeNumber(const DefinitionMember& /*member*/,
                                              s64 /*number*/) override {
        suffer(m_mishap);
    }
    std::optional<DefinitionFault> takePosition(const DefinitionMember& /*member*/,
                                                const DefinitionPosition& /*position*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeWord(const DefinitionMember& /*member*/,
                                            usize /*word*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeName(const DefinitionMember& /*member*/,
                                            std::string_view /*name*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> close(DefinitionForm /*form*/,
                                         const DefinitionMember& /*member*/) override {
        return std::nullopt;
    }
    SaveEffect saveEffect() const override { return SaveEffect::None; }

private:
    Mishap m_mishap;
};

} // namespace

TEST_CASE("a sound manifest of an author gives its manifest and the places of its parts",
          "[addons][package]") {
    const ManifestRead read = readManifest("\r\n" + with(R"("provides")", "\n \"provides\""));
    CHECK(read.verdict.sound);
    CHECK(read.verdict.complete);
    CHECK(read.verdict.failure == std::nullopt);
    CHECK(read.observer.refusals().empty());
    const PackageManifest& manifest = read.manifest.manifest;
    CHECK(manifest.bytes.characters(manifest.id) == "evening-walk");
    REQUIRE(read.manifest.parts.size() == 2);
    CHECK(read.manifest.parts.at(1).name == "shared/stages.json");
    CHECK(read.manifest.parts.at(1).position.line == 3);
    CHECK(read.manifest.parts.at(1).position.column == 59);
}

TEST_CASE("each mistake of a file is told with its part, its stage, its line and its column",
          "[addons][package]") {
    const std::string text = with(R"("evening-walk")", R"("Evening")",
                                  with("A few walkers after two minutes.", std::string(161, 'a')));
    const ManifestRead read = readManifest(text);
    CHECK_FALSE(read.verdict.sound);
    CHECK(read.verdict.complete);
    CHECK(read.verdict.failure == std::nullopt);
    CHECK(toldWithPlaces(read.observer.refusals()) ==
          Lines{"addon.json:1:18 manifest.id@17 alphabet",
                "addon.json:1:122 manifest.text@121 'summary' length"});
    CHECK(std::ranges::all_of(read.observer.refusals(), [](const PackageRefusal& refusal) {
        return refusal.stage == IntakeStage::S3;
    }));
}

TEST_CASE("a file with a misspelt kind has that one mistake and no other", "[addons][package]") {
    const ManifestRead read = readManifest(with("stage-list", "stage-lits"));
    CHECK(toldWithPlaces(read.observer.refusals()) ==
          Lines{"addon.json:1:212 kind.unknown@211 'stage-lits' 'stage-list'"});
    CHECK(read.manifest.alsoNamed == Lines{"shared/stages.json"});
}

TEST_CASE("an observer that stops at the first is given what a package would be refused for",
          "[addons][package]") {
    const std::string text =
        with(R"({"format":1,"id":"evening-walk")", R"({"title":"","id":"Evening","format":1)",
             with(R"("title":"Evening Walk",)", ""));
    const ManifestRead read =
        readManifest(text, test::kNoKindChecks, RefusalObserver::stoppingAtTheFirst());
    CHECK(toldWithPlaces(read.observer.refusals()) ==
          Lines{"addon.json:1:18 manifest.id@17 alphabet"});
    CHECK_FALSE(read.verdict.sound);
}

TEST_CASE("a mark or a lone carriage return ends the reading before the text is parsed",
          "[addons][package]") {
    const std::string mark = "\xEF\xBB\xBF";
    const auto toldOf = [](const std::string& text) {
        const ManifestRead read = readManifest(text);
        CHECK_FALSE(read.verdict.sound);
        CHECK_FALSE(read.verdict.complete);
        CHECK(read.verdict.failure == std::nullopt);
        return toldWithPlaces(read.observer.refusals());
    };
    const std::string shut = with(R"("api":1)", R"("api":01)");
    CHECK(toldOf(mark + shut) == Lines{"addon.json:1:1 pack.text@0 'addon.json' 0 mark"});
    CHECK(toldOf("{\n" + mark + shut) == Lines{"addon.json:2:1 pack.text@2 'addon.json' 2 mark"});
    CHECK(toldOf("{\r" + shut) == Lines{"addon.json:1:2 pack.text@1 'addon.json' 1 cr"});
    CHECK(toldOf(shut + "\r") == Lines{"addon.json:1:" + std::to_string(shut.size() + 1) +
                                       " pack.text@" + std::to_string(shut.size()) +
                                       " 'addon.json' " + std::to_string(shut.size()) + " cr"});
    CHECK(toldOf("{\r\r\n" + mark) == Lines{"addon.json:1:2 pack.text@1 'addon.json' 1 cr"});
    CHECK(toldOf("{\xEF\xBB}").front().contains(" json.byte@1 "));
}

TEST_CASE("a definition of an author is read into its builder", "[addons][package]") {
    RecordingBuilder builder;
    const DefinitionRead read =
        readTable(builder, "{ \"rows\": [\r\n{\"id\":\"a\"} ],\"format\":1}\n");
    CHECK(read.verdict.sound);
    CHECK(read.verdict.complete);
    CHECK(read.observer.refusals().empty());
    CHECK(builder.calls.size() == 7);

    RecordingBuilder other;
    const DefinitionRead refused =
        readTable(other, with(R"("amount":3},)", "\"amount\":101},\r\n", kTable));
    CHECK(toldWithPlaces(refused.observer.refusals()) ==
          Lines{"shared/table.json:1:40 definition.field@39 39 'amount' range"});
    CHECK(refused.observer.refusals().front().stage == IntakeStage::S5);
    CHECK(toldWithPlaces(readTable(other, "{\r}").observer.refusals()) ==
          Lines{"shared/table.json:1:2 pack.text@1 'shared/table.json' 1 cr"});
}

TEST_CASE("no exception of a check or a builder leaves the facade", "[addons][package]") {
    for (const auto& [mishap, code] : kMishaps) {
        ThrowingChecks checks(mishap);
        const ManifestRead manifest = readManifest(kEveningWalk, checks);
        CHECK_FALSE(manifest.verdict.sound);
        CHECK_FALSE(manifest.verdict.complete);
        CHECK(manifest.verdict.failure == failure(code, IntakeStage::S3));
        ThrowingBuilder builder(mishap);
        const DefinitionRead definition = readTable(builder, kTable);
        CHECK_FALSE(definition.verdict.sound);
        CHECK(definition.verdict.failure == failure(code, IntakeStage::S5));
        CHECK(definition.observer.refusals().empty());
    }
}

TEST_CASE("a text above its limit and a level without a row are refused accesses",
          "[addons][package]") {
    const auto padded = [](std::string_view text, usize bytes) {
        return std::string(text) + std::string(bytes - text.size(), ' ');
    };
    const usize mostManifest = PackageLimits::kMostManifestSourceBytes;
    CHECK(readManifest(padded(kEveningWalk, mostManifest)).verdict.sound);
    CHECK(readManifest(padded(kEveningWalk, mostManifest + 1)).verdict.failure ==
          failure(AddonCode::IntakeBounds, IntakeStage::S3));
    CHECK(readManifest(padded("\r", mostManifest + 1)).verdict.failure ==
          failure(AddonCode::IntakeBounds, IntakeStage::S3));
    RecordingBuilder builder;
    const usize mostDefinition = PackageLimits::kMostDefinitionSourceBytes;
    CHECK(readTable(builder, padded(kTable, mostDefinition)).verdict.sound);
    CHECK(readTable(builder, padded(kTable, mostDefinition + 1)).verdict.failure ==
          failure(AddonCode::IntakeBounds, IntakeStage::S5));
    CHECK(readTable(builder, kTable, 9).verdict.failure ==
          failure(AddonCode::IntakeBounds, IntakeStage::S5));
}

TEST_CASE("a save effect above that of the kind is a fault of the program", "[addons][package]") {
    RecordingBuilder builder;
    builder.effect = SaveEffect::Play;
    CHECK(readTable(builder, kTable).verdict.sound);
    builder.effect = SaveEffect::More;
    const DefinitionRead read = readTable(builder, kTable);
    CHECK_FALSE(read.verdict.sound);
    CHECK(read.verdict.failure == failure(AddonCode::IntakeInternal, IntakeStage::S5));
}

TEST_CASE("memory that is missing at any request is told as such, with the size that a bounded "
          "buffer asked for",
          "[addons][package]") {
    if (kLibraryAllocatesWhereItMayNotThrow) {
        SKIP("the library of this build allocates in constructors that may not throw");
    }
    const std::string text = with("walkers", "Walkers");
    const std::vector<u8> bytes = bytesOf(text);
    const std::vector<u8> definition = bytesOf(with(R"("id":"b")", R"("id":"B")", kTable));
    const PackageKindCatalog kinds = test::BuiltManifestFacade::walkKinds();
    const PackageKindCatalog specimens = test::SpecimenCatalogFactory::catalog();
    const PackageKind& kind = specimens.kind(0);
    const ManifestRuleSet rules{.levels = ManifestKeyFlyweight::levels(),
                                .modules = ManifestKeyFlyweight::modules(),
                                .expansions = test::kExpansionWords,
                                .game = test::kGameUnderTest,
                                .kinds = kinds,
                                .checks = test::kNoKindChecks};
    const DefinitionRuleSet table{.kind = kind,
                                  .fields = kind.fields,
                                  .partField = 0,
                                  .level = 1,
                                  .sources = {},
                                  .partName = kTableName};
    const auto everyRequestFails = [](IntakeStage stage, const auto& read) {
        test::AllocationLedgerObserver counting;
        const SourceVerdict whole = read();
        const usize requests = counting.finish().requests;
        CHECK(whole.failure == std::nullopt);
        CHECK(requests > 10);
        std::vector<RefusalValue> sizes;
        for (usize refused = 1; refused <= requests; ++refused) {
            test::AllocationLedgerObserver ledger(refused);
            const SourceVerdict verdict = read();
            const test::AllocationAccount account = ledger.finish();
            CAPTURE(refused);
            CHECK(account.stillLive == 0);
            PackageRefusal told = verdict.failure.value_or(PackageRefusal{});
            const RefusalValue size = std::exchange(told.values.at(1), RefusalValue{});
            CHECK(told == failure(AddonCode::IntakeMemory, stage));
            if (size != RefusalValue{}) {
                sizes.push_back(size);
            }
        }
        return sizes;
    };
    const std::vector<RefusalValue> manifestSizes = everyRequestFails(IntakeStage::S3, [&] {
        RefusalObserver observer = RefusalObserver::keepingAll();
        SourceManifest manifest;
        return SourceTextFacade::readManifest(bytes, rules, observer, manifest);
    });
    CHECK(manifestSizes == std::vector{RefusalValue::ofInteger(bytes.size())});
    const std::vector<RefusalValue> definitionSizes = everyRequestFails(IntakeStage::S5, [&] {
        RefusalObserver observer = RefusalObserver::keepingAll();
        RecordingBuilder builder;
        return SourceTextFacade::readDefinition(definition, table, builder, observer);
    });
    CHECK(definitionSizes.empty());
}

TEST_CASE("the position of a place is asked for without reading the text", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf("{\n\n  not a manifest");
    CHECK(SourceTextFacade::positionOf(bytes, 5) == SourcePosition{.line = 3, .column = 3});
    CHECK(SourceTextFacade::positionOf(bytes, bytes.size()).has_value());
    CHECK(SourceTextFacade::positionOf(bytes, bytes.size() + 1) == std::nullopt);
    CHECK(SourceTextFacade::positionOf(bytes, std::numeric_limits<u64>::max()) == std::nullopt);
}
