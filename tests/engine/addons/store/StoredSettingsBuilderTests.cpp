#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredSettingsBuilder.h"
#include "engine/core/Types.h"

#include "LogCapture.h"

using namespace gdl;

namespace {

constexpr std::string_view kThreeOfEachType =
    R"({"name":"dark","scope":"player","type":"boolean","default":true},)"
    R"({"name":"loud","scope":"room","type":"boolean","default":false},)"
    R"({"name":"calm","scope":"room","type":"boolean","default":true},)"
    R"({"name":"crowd","scope":"room","type":"integer","min":-3,"max":4,"default":2},)"
    R"({"name":"tilt","scope":"room","type":"integer","min":0,"max":90,"default":45},)"
    R"({"name":"depth","scope":"player","type":"integer","min":-9,"max":-1,"default":-5},)"
    R"({"name":"pace","scope":"room","type":"choice","choices":["slow","even","fast"],)"
    R"("default":"even"},)"
    R"({"name":"sky","scope":"player","type":"choice","choices":["dawn","dusk"],"default":"dusk"},)"
    R"({"name":"tune","scope":"player","type":"choice","choices":["harp","drum"],)"
    R"("default":"harp"})";
constexpr std::string_view kSlowCrowd =
    R"({"name":"crowd","scope":"room","type":"integer","min":0,"max":3,"default":1})";
constexpr std::string_view kWideCrowd =
    R"({"name":"crowd","scope":"room","type":"integer","min":0,"max":30,"default":1})";

PackageManifest manifestWith(std::string_view settings) {
    const std::string declared =
        settings.empty() ? "" : R"(,"settings":[)" + std::string(settings) + "]";
    const test::ManifestReading reading = test::BuiltManifestFacade::read(
        R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
        R"("uses":[],"provides":[{"kind":"stage-list","name":"walkers","list":)"
        R"("shared/stages.json"}])" +
        declared + "}");
    REQUIRE_FALSE(reading.refusal.has_value());
    return reading.manifest;
}

struct BuiltSettings {
    std::vector<s32> values;
    std::vector<std::string> warnings;
};

BuiltSettings built(const PackageManifest& manifest, const std::vector<StoredSetting>& stored) {
    BuiltSettings result;
    result.warnings = test::warningsWhile(
        [&] { result.values = StoredSettingsBuilder::build(manifest, stored); });
    return result;
}

} // namespace

TEST_CASE("each setting without a stored value has the default of its manifest",
          "[addons][store]") {
    const BuiltSettings result = built(manifestWith(kThreeOfEachType), {});
    CHECK(result.values == std::vector<s32>{1, 0, 1, 2, 45, -5, 1, 1, 0});
    CHECK(result.warnings.empty());
}

TEST_CASE("an add-on without settings has no values", "[addons][store]") {
    const BuiltSettings result = built(manifestWith(""), {});
    CHECK(result.values.empty());
    CHECK(result.warnings.empty());
}

TEST_CASE("the values the player chose stand in the order of the manifest", "[addons][store]") {
    const BuiltSettings result = built(manifestWith(kThreeOfEachType), {
                                                                           {"tune", "drum"},
                                                                           {"pace", "fast"},
                                                                           {"sky", "dawn"},
                                                                           {"depth", -9},
                                                                           {"crowd", 4},
                                                                           {"tilt", 0},
                                                                           {"calm", false},
                                                                           {"loud", true},
                                                                           {"dark", false},
                                                                       });
    CHECK(result.values == std::vector<s32>{0, 1, 0, 4, 0, -9, 2, 0, 1});
    CHECK(result.warnings.empty());
}

TEST_CASE("a value that no longer fits gives the default and one warning with its reason",
          "[addons][store]") {
    struct Misfit {
        StoredSetting stored;
        std::string_view reason;
    };
    const std::array misfits{
        Misfit{{"dark", 0}, "type"},          Misfit{{"loud", "true"}, "type"},
        Misfit{{"crowd", -4}, "bounds"},      Misfit{{"crowd", 5}, "bounds"},
        Misfit{{"tilt", "45"}, "type"},       Misfit{{"depth", true}, "type"},
        Misfit{{"pace", "faster"}, "choice"}, Misfit{{"sky", 0}, "type"},
        Misfit{{"tune", false}, "type"},
    };
    const PackageManifest manifest = manifestWith(kThreeOfEachType);
    for (const Misfit& misfit : misfits) {
        CAPTURE(misfit.stored.name, misfit.reason);
        const BuiltSettings result = built(manifest, {misfit.stored});
        CHECK(result.values == std::vector<s32>{1, 0, 1, 2, 45, -5, 1, 1, 0});
        REQUIRE(result.warnings.size() == 1);
        CHECK(result.warnings.front() == "The stored value of the setting " + misfit.stored.name +
                                             " of the add-on evening-walk does not fit (" +
                                             std::string(misfit.reason) +
                                             "), so its default is used.");
    }
}

TEST_CASE("a stored name that the manifest does not declare is told once and changes nothing",
          "[addons][store]") {
    const BuiltSettings result =
        built(manifestWith(kThreeOfEachType), {{"gone", 7}, {"crowd", 3}, {"crow", 1}});
    CHECK(result.values == std::vector<s32>{1, 0, 1, 3, 45, -5, 1, 1, 0});
    CHECK(result.warnings ==
          std::vector<std::string>{
              "The add-on evening-walk has no setting gone, so its stored value is not used.",
              "The add-on evening-walk has no setting crow, so its stored value is not used."});
}

TEST_CASE("a value that one version does not take is still there for a version that does",
          "[addons][store]") {
    const std::vector<StoredSetting> stored{{"crowd", 20}};
    CHECK(built(manifestWith(kSlowCrowd), stored).values == std::vector<s32>{1});
    CHECK(built(manifestWith(kWideCrowd), stored).values == std::vector<s32>{20});
}

TEST_CASE("the most settings of a manifest take their values from the fullest entry",
          "[addons][store]") {
    std::string declared;
    std::vector<StoredSetting> stored;
    std::vector<s32> expected;
    for (usize number = 0; number < StoreLimits::kMostEntrySettings; ++number) {
        const std::string name = "n" + std::to_string(number);
        const auto value = static_cast<s32>(number);
        stored.push_back({name, value});
        if (number < PackageLimits::kMostSettings) {
            declared += declared.empty() ? "" : ",";
            declared += R"({"name":")" + name +
                        R"(","scope":"player","type":"integer","min":0,"max":99,"default":50})";
            expected.push_back(value);
        }
    }
    std::ranges::reverse(stored);
    const BuiltSettings result = built(manifestWith(declared), stored);
    CHECK(result.values == expected);
    CHECK(result.warnings.size() == StoreLimits::kMostEntrySettings - PackageLimits::kMostSettings);
}
