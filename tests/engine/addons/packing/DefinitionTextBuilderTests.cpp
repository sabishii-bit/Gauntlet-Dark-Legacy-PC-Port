#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/RecordingBuilder.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/DefinitionTextBuilder.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"

using namespace gdl;
using test::RecordingBuilder;

namespace {

constexpr std::string_view kGreatDefinition =
    R"({"format":1,"levels":{"base:G1":[{"id":"first","after":0.5,"every":30,"limit":4,)"
    R"("players":{"min":2,"max":4},"what":"walker","tier":3,"count":3,)"
    R"("point":[10,-0.0001,-4.5],"yaw":359.9999},{"id":"second","what":"crate",)"
    R"("point":[0,0,0]}],"base:G2":[{"id":"first","what":"walker","point":[1,2,3]}]}})";
constexpr std::string_view kSameDefinitionAsWritten =
    "{\r\n"
    "  \"levels\": {\r\n"
    "    \"base:G2\": [ { \"point\": [1.0, 2.00, 3], \"what\": \"walker\", \"id\": \"first\" } "
    "],\r\n"
    "    \"base:G1\": [\r\n"
    "      { \"yaw\": 359.9999, \"point\": [10.0, -0.0001, -4.50], \"count\": 3, \"tier\": 3,\r\n"
    "        \"what\": \"walker\", \"players\": { \"max\": 4, \"min\": 2 }, \"limit\": 4,\r\n"
    "        \"every\": 30.0, \"after\": 0.5000, \"id\": \"first\" },\r\n"
    "      { \"what\": \"crate\", \"id\": \"second\", \"point\": [0, 0, 0] }\r\n"
    "    ]\r\n"
    "  },\r\n"
    "  \"format\": 1\r\n"
    "}\r\n";

constexpr std::array<std::string_view, 2> kShades{"light", "dark"};
constexpr KindField kLit{.key = "lit", .form = KindFieldForm::Boolean};
constexpr KindField kShade{.key = "shade", .form = KindFieldForm::Word, .words = kShades};
constexpr KindField kWeight{.key = "weight", .form = KindFieldForm::Decimal};
constexpr KindField kLevels{.key = "levels", .form = KindFieldForm::LevelMap};
constexpr KindField kOfALevel{.key = "", .form = KindFieldForm::Integer};

DefinitionMember memberOf(const KindField& field) {
    return DefinitionMember{.index = 0, .place = 0, .field = field};
}

std::string canonicalTextOf(const PackageKind& kind, u16 level, u16 format, std::string_view text) {
    const std::vector<u8> bytes(text.begin(), text.end());
    RecordingBuilder typed;
    DefinitionTextBuilder builder(typed, format);
    RefusalObserver observer = RefusalObserver::keepingAll();
    const SourceVerdict verdict =
        SourceTextFacade::readDefinition(bytes,
                                         DefinitionRuleSet{.kind = kind,
                                                           .fields = kind.fields,
                                                           .partField = 0,
                                                           .level = level,
                                                           .sources = {},
                                                           .partName = "shared/a.json"},
                                         builder, observer);
    CHECK(verdict.sound);
    CHECK_FALSE(typed.calls.empty());
    return builder.text();
}

void tellEverything(DefinitionBuilder& builder) {
    builder.open(DefinitionForm::Document, memberOf(kLevels));
    builder.open(DefinitionForm::LevelMap, memberOf(kLevels));
    builder.openLevel({.source = "base", .name = "G1"});
    builder.takeNumber(memberOf(kOfALevel), 7);
    builder.close(DefinitionForm::LevelMap, memberOf(kLevels));
    builder.takePosition(memberOf(kWeight), {1, 2, 3});
    builder.takeWord(memberOf(kShade), 1);
    builder.takeName(memberOf(kShade), "walker");
    builder.close(DefinitionForm::Document, memberOf(kLevels));
}

} // namespace

TEST_CASE("a definition is written as its canonical text, whatever its layout",
          "[addons][packing]") {
    const PackageKindCatalog kinds = game::AddonKindCatalogFactory::create();
    const PackageKind& stageList = kinds.kind(kinds.indexOfName("stage-list").value());
    CHECK(canonicalTextOf(stageList, 1, 1, kGreatDefinition) == kGreatDefinition);
    CHECK(canonicalTextOf(stageList, 1, 1, kSameDefinitionAsWritten) == kGreatDefinition);
}

TEST_CASE("the format of a definition is the one that its level has", "[addons][packing]") {
    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    const PackageKind& table = kinds.kind(kinds.indexOfName("specimen-table").value());
    const PackageKind& look = kinds.kind(kinds.indexOfName("specimen-look").value());
    constexpr std::string_view kRows =
        R"({"format":2,"rows":[{"id":"one","amount":7},{"id":"b"}]})";
    CHECK(canonicalTextOf(table, 2, 2, kRows) == kRows);
    CHECK(canonicalTextOf(look, 1, 1, R"({ "shade": "dark", "format": 1 })") ==
          R"({"format":1,"shade":"dark"})");
    CHECK(canonicalTextOf(look, 1, 1, R"({ "format": 1 })") == R"({"format":1})");
}

TEST_CASE("a value of a level stands under the level and not under a key of its own",
          "[addons][packing]") {
    RecordingBuilder typed;
    DefinitionTextBuilder builder(typed, 3);
    builder.open(DefinitionForm::Document, memberOf(kLevels));
    builder.takeNumber(memberOf(kLit), 1);
    builder.open(DefinitionForm::LevelMap, memberOf(kLevels));
    builder.openLevel({.source = "base", .name = "G1"});
    builder.takeNumber(memberOf(kOfALevel), 7);
    builder.openLevel({.source = "n64", .name = "G2"});
    builder.open(DefinitionForm::Record, memberOf(kOfALevel));
    builder.takeNumber(memberOf(kLit), 0);
    builder.close(DefinitionForm::Record, memberOf(kOfALevel));
    builder.close(DefinitionForm::LevelMap, memberOf(kLevels));
    builder.takeNumber(memberOf(kWeight), -12'500);
    builder.close(DefinitionForm::Document, memberOf(kLevels));
    CHECK(
        builder.text() ==
        R"({"format":3,"lit":true,"levels":{"base:G1":7,"n64:G2":{"lit":false}},"weight":-1.25})");
}

TEST_CASE("the writer hands every call on and gives back the answer of the kind's own builder",
          "[addons][packing]") {
    RecordingBuilder alone;
    tellEverything(alone);
    RecordingBuilder behindTheWriter;
    behindTheWriter.effect = SaveEffect::Play;
    DefinitionTextBuilder builder(behindTheWriter, 1);
    tellEverything(builder);
    CHECK(behindTheWriter.calls == alone.calls);
    CHECK(builder.saveEffect() == SaveEffect::Play);

    const DefinitionFault fault{.reason = AddonWord::DeathTier, .field = 6};
    RecordingBuilder refusing("", fault);
    DefinitionTextBuilder writer(refusing, 1);
    const DefinitionMember member = memberOf(kShade);
    CHECK(writer.open(DefinitionForm::Document, member) == fault);
    CHECK(writer.openLevel({.source = "base", .name = "G1"}) == fault);
    CHECK(writer.takeNumber(member, 1) == fault);
    CHECK(writer.takePosition(member, {1, 2, 3}) == fault);
    CHECK(writer.takeWord(member, 0) == fault);
    CHECK(writer.takeName(member, "walker") == fault);
    CHECK(writer.close(DefinitionForm::Document, member) == fault);
}
