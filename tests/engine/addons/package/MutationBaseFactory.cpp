#include "engine/addons/package/MutationBaseFactory.h"

#include <format>
#include <string>
#include <string_view>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

constexpr std::string_view kManifestName = "addon.json";
constexpr std::string_view kSmallestManifest =
    R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"a","auto-aim":true}]})";
constexpr std::string_view kManifestOfEveryKind =
    R"({"format":1,"id":"every-kind","version":[1,20,65535],"api":1,"draft":1,)"
    R"("title":"Every \"Kind\" \\","author":"A","summary":"S","license":"CC0-1.0",)"
    R"("game":{"min":[1,1,0]},"expansions":["dc","n64"],"uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"},)"
    R"({"kind":"room-preset","name":"rules","difficulty":"hard","camera":"solo",)"
    R"("friendly-fire":"stun","auto-melee":false,"auto-aim":true}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"crate","kind":"object","ref":"base:objects#CRATE","lender":"base:G1"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":-3,"max":4,"default":-2},)"
    R"({"name":"calm","scope":"player","type":"boolean","default":true},)"
    R"({"name":"pace","scope":"room","type":"choice","choices":["slow","fast"],)"
    R"("default":"fast"}]})";
constexpr std::string_view kManifestOfTwoDefinitions =
    R"({"format":1,"id":"two-walks","version":[1,0,0],"api":1,"draft":1,"title":"Two Walks",)"
    R"("uses":[],"provides":[{"kind":"stage-list","name":"dawn","list":"shared/dawn.json"},)"
    R"({"kind":"stage-list","name":"dusk","list":"shared/dusk.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"supper","kind":"item","ref":"base:items#FOOD"}]})";
constexpr std::string_view kDawn =
    R"({"format":1,"levels":{"base:G1":[{"id":"early","after":12.5,"every":30,"limit":4,)"
    R"("players":{"min":2,"max":4},"what":"walker","tier":2,"count":3,"point":[10,0,-4.5],)"
    R"("yaw":90},{"id":"meal","what":"supper","point":[0,1.25,7]}]}})";
constexpr std::string_view kDusk =
    R"({"format":1,"levels":{"base:H2":[{"id":"later","after":80.5,"every":45,"limit":9,)"
    R"("players":{"min":1,"max":3},"what":"walker","tier":3,"count":5,"point":[-9,2,60.5],)"
    R"("yaw":15},{"id":"cake","what":"supper","point":[3,0.75,1]}]}})";
constexpr std::string_view kManifestOfLongDefinitions =
    R"({{"format":1,"id":"long-walks","version":[1,0,0],"api":1,"draft":1,"title":"Long Walks",)"
    R"("summary":"{}","uses":[],"provides":[)"
    R"({{"kind":"stage-list","name":"one","list":"shared/one.json"}},)"
    R"({{"kind":"stage-list","name":"three","list":"shared/three.json"}},)"
    R"({{"kind":"stage-list","name":"two","list":"shared/two.json"}}],)"
    R"("palette":[{{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}}]}})";
constexpr usize kSummaryThatCanGrowAndShrink = 80;
constexpr usize kStagesOfALongDefinition = 41;
constexpr usize kWalkersOfALongStage = 12;

std::string longDefinition() {
    std::string text = R"({"format":1,"levels":{)";
    for (usize stage = 0; stage < kStagesOfALongDefinition; ++stage) {
        text += std::format(R"({}"base:L{}":[)", stage == 0 ? "" : ",", 100 + stage);
        for (usize walker = 0; walker < kWalkersOfALongStage; ++walker) {
            text += std::format(R"({}{{"id":"walker-{}-of-this-very-long-way",)"
                                R"("what":"walker","point":[-40960.0625,0.5,20480.125]}})",
                                walker == 0 ? "" : ",", 100 + walker);
        }
        text += "]";
    }
    return text + "}}";
}

} // namespace

HostilePackage MutationBaseFactory::smallest() {
    return HostilePackageBuilder().part(kManifestName, kSmallestManifest).build();
}

HostilePackage MutationBaseFactory::everyKind() {
    return HostilePackageBuilder()
        .part(kManifestName, kManifestOfEveryKind)
        .part("shared/stages.json", kWalkDefinition)
        .build();
}

HostilePackage MutationBaseFactory::twoDefinitions() {
    return HostilePackageBuilder()
        .part(kManifestName, kManifestOfTwoDefinitions)
        .part("shared/dawn.json", kDawn)
        .part("shared/dusk.json", kDusk)
        .build();
}

HostilePackage MutationBaseFactory::longDefinitions() {
    const std::string definition = longDefinition();
    return HostilePackageBuilder()
        .part(kManifestName, std::format(kManifestOfLongDefinitions,
                                         std::string(kSummaryThatCanGrowAndShrink, 's')))
        .part("shared/one.json", definition)
        .part("shared/three.json", definition)
        .part("shared/two.json", definition)
        .build();
}

} // namespace gdl::test
