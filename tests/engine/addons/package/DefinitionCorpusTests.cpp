#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::RefusalDetail;
using test::RefusalVector;

constexpr std::string_view kPartName = "shared/stages.json";
constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";

struct Change {
    std::string_view sound;
    std::string_view hostile;
};

std::string walkWith(const Change& change) {
    std::string definition(test::kWalkDefinition);
    definition.replace(definition.find(change.sound), change.sound.size(), change.hostile);
    return definition;
}

RefusalVector vectorOf(std::string_view name, const Change& change, AddonCode code,
                       const RefusalDetail& detail) {
    return RefusalVector{.name = "definition/" + std::string(name),
                         .build =
                             [definition = walkWith(change)] {
                                 return test::HostilePackageBuilder()
                                     .part("addon.json", kEveningWalk)
                                     .part(kPartName, definition)
                                     .build()
                                     .bytes;
                             },
                         .code = code,
                         .detail = detail};
}

std::vector<RefusalVector> definitionVectors() {
    using enum AddonCode;
    const auto number = [](u64 value) { return RefusalValue::ofInteger(value); };
    return {
        vectorOf("source-layout", {R"("format":1)", R"( "format": 1)"}, JsonWhitespace,
                 {.place = 1, .values = {}}),
        vectorOf("format-missing", {R"("format":1,)", ""}, DefinitionFormat,
                 {.place = 1, .values = {RefusalValue{}, number(1)}}),
        vectorOf("format-other", {R"("format":1)", R"("format":2)"}, DefinitionFormat,
                 {.place = 10, .values = {number(2), number(1)}}),
        vectorOf("unknown-palette-name", {R"("walker")", R"("walkers")"}, DefinitionPalette,
                 {.place = 66, .values = {RefusalValue::ofText("walkers")}}),
    };
}

std::vector<std::string> none() {
    return {};
}

} // namespace

TEST_CASE("each hostile definition is refused with its code at every depth that reads it",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return BuiltManifestFacade::answerTo(bytes, vector);
        });
    std::vector<RefusalVector> vectors = definitionVectors();
    CHECK(vectors.size() == 4);
    for (RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        for (const IntakeDepth depth : {IntakeDepth::Definitions, IntakeDepth::Full}) {
            vector.depth = depth;
            CHECK(visitor.visit(vector) == none());
            const std::optional<PackageRefusal> refusal =
                BuiltManifestFacade::answerTo(vector.build(), vector);
            REQUIRE(refusal.has_value());
            CHECK(refusal->part == kPartName);
            CHECK(
                refusal->stage ==
                (vector.code == AddonCode::DefinitionPalette ? IntakeStage::S6 : IntakeStage::S5));
        }
        vector.depth = IntakeDepth::Manifest;
        CHECK(BuiltManifestFacade::answerTo(vector.build(), vector) == std::nullopt);
    }
}

TEST_CASE("the definition that the hostile ones are made from is accepted",
          "[addons][package][corpus]") {
    const RefusalVector sound = vectorOf("sound", {"walker", "walker"}, AddonCode::End, {});
    CHECK(BuiltManifestFacade::answerTo(sound.build(), sound) == std::nullopt);
}
