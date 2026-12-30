#include <limits>
#include <string>
#include <string_view>
#include <variant>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/SettingValueRuleChain.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Verdict = std::variant<s32, AddonWord>;

constexpr s32 kLowest = std::numeric_limits<s32>::min();
constexpr s32 kHighest = std::numeric_limits<s32>::max();
constexpr std::string_view kManifest =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
    R"("uses":[],"provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("settings":[{"name":"dark","scope":"player","type":"boolean","default":true},)"
    R"({"name":"crowd","scope":"room","type":"integer","min":-3,"max":4,"default":2},)"
    R"({"name":"tilt","scope":"room","type":"integer","min":-2147483648,"max":2147483647,)"
    R"("default":0},)"
    R"({"name":"pace","scope":"room","type":"choice","choices":["slow","true","fast"],)"
    R"("default":"slow"}]})";

const PackageManifest& manifest() {
    static const test::ManifestReading kReading = test::BuiltManifestFacade::read(kManifest);
    REQUIRE_FALSE(kReading.refusal.has_value());
    REQUIRE(kReading.manifest.settingCount == 4);
    return kReading.manifest;
}

const PackageSetting& dark() {
    return manifest().settings.at(0);
}

const PackageSetting& crowd() {
    return manifest().settings.at(1);
}

const PackageSetting& tilt() {
    return manifest().settings.at(2);
}

const PackageSetting& pace() {
    return manifest().settings.at(3);
}

Verdict verdictOf(const SettingNumber& number) {
    return number ? Verdict(number.value()) : Verdict(number.error());
}

Verdict wordOf(const PackageSetting& setting, std::string_view word) {
    return verdictOf(SettingValueRuleChain::numberOfWord(manifest(), setting, word));
}

Verdict storedIn(const PackageSetting& setting, const StoredSettingValue& stored) {
    return verdictOf(SettingValueRuleChain::numberOfStored(manifest(), setting, stored));
}

} // namespace

TEST_CASE("a switch takes the words true and false and no other", "[addons][settings]") {
    CHECK(wordOf(dark(), "true") == Verdict(1));
    CHECK(wordOf(dark(), "false") == Verdict(0));
    for (const std::string_view word : {"", "1", "0", "True", "FALSE", "yes", "true ", "tru"}) {
        CAPTURE(word);
        CHECK(wordOf(dark(), word) == Verdict(AddonWord::Type));
    }
}

TEST_CASE("a number is taken at both ends of its bounds and refused past them",
          "[addons][settings]") {
    CHECK(wordOf(crowd(), "-3") == Verdict(-3));
    CHECK(wordOf(crowd(), "0") == Verdict(0));
    CHECK(wordOf(crowd(), "4") == Verdict(4));
    CHECK(wordOf(crowd(), "-4") == Verdict(AddonWord::Bounds));
    CHECK(wordOf(crowd(), "5") == Verdict(AddonWord::Bounds));

    CHECK(wordOf(tilt(), "-2147483648") == Verdict(kLowest));
    CHECK(wordOf(tilt(), "2147483647") == Verdict(kHighest));
    CHECK(wordOf(tilt(), "-2147483649") == Verdict(AddonWord::Bounds));
    CHECK(wordOf(tilt(), "2147483648") == Verdict(AddonWord::Bounds));
    CHECK(wordOf(tilt(), std::string(400, '9')) == Verdict(AddonWord::Bounds));
}

TEST_CASE("a word that spells no whole number is of the wrong type", "[addons][settings]") {
    for (const std::string_view word :
         {"", "-", "-0", "-03", "03", "+3", "3 ", " 3", "3.0", "3e0", "0x3", "--3", "three"}) {
        CAPTURE(word);
        CHECK(wordOf(crowd(), word) == Verdict(AddonWord::Type));
    }
}

TEST_CASE("a choice is taken by its name and gives its place among the choices",
          "[addons][settings]") {
    CHECK(wordOf(pace(), "slow") == Verdict(0));
    CHECK(wordOf(pace(), "true") == Verdict(1));
    CHECK(wordOf(pace(), "fast") == Verdict(2));
    for (const std::string_view word : {"", "0", "Slow", "fas", "faster", "even"}) {
        CAPTURE(word);
        CHECK(wordOf(pace(), word) == Verdict(AddonWord::Choice));
    }
}

TEST_CASE("a stored value of its setting's type gives the number of the setting",
          "[addons][settings]") {
    CHECK(storedIn(dark(), true) == Verdict(1));
    CHECK(storedIn(dark(), false) == Verdict(0));
    CHECK(storedIn(crowd(), -3) == Verdict(-3));
    CHECK(storedIn(crowd(), 4) == Verdict(4));
    CHECK(storedIn(tilt(), kLowest) == Verdict(kLowest));
    CHECK(storedIn(tilt(), kHighest) == Verdict(kHighest));
    CHECK(storedIn(pace(), "slow") == Verdict(0));
    CHECK(storedIn(pace(), "true") == Verdict(1));
    CHECK(storedIn(pace(), "fast") == Verdict(2));
}

TEST_CASE("a stored value that its setting no longer allows is refused with the reason",
          "[addons][settings]") {
    CHECK(storedIn(crowd(), -4) == Verdict(AddonWord::Bounds));
    CHECK(storedIn(crowd(), 5) == Verdict(AddonWord::Bounds));
    CHECK(storedIn(crowd(), kLowest) == Verdict(AddonWord::Bounds));
    CHECK(storedIn(crowd(), kHighest) == Verdict(AddonWord::Bounds));
    CHECK(storedIn(pace(), "even") == Verdict(AddonWord::Choice));
    CHECK(storedIn(pace(), "") == Verdict(AddonWord::Choice));
}

TEST_CASE("a stored value of another type is refused and never read as the setting's own",
          "[addons][settings]") {
    CHECK(storedIn(dark(), 1) == Verdict(AddonWord::Type));
    CHECK(storedIn(dark(), "true") == Verdict(AddonWord::Type));
    CHECK(storedIn(crowd(), true) == Verdict(AddonWord::Type));
    CHECK(storedIn(crowd(), "3") == Verdict(AddonWord::Type));
    CHECK(storedIn(pace(), true) == Verdict(AddonWord::Type));
    CHECK(storedIn(pace(), 0) == Verdict(AddonWord::Type));
}
