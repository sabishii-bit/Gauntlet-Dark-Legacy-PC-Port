#include <algorithm>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"

using namespace gdl;

static_assert(!std::is_constructible_v<LoweredSeverity, AddonCodeSeverity>);
static_assert(!std::is_assignable_v<decltype(Finding::lowered)&, AddonCodeSeverity>);

TEST_CASE("a finding belongs to no file, no part and no place until one is named",
          "[addons][findings]") {
    const Finding finding{.code = AddonCode::CheckUsage};
    CHECK(finding.path.text() == "-");
    CHECK(finding.part.empty());
    CHECK(finding.place == FindingPlace{.line = 0, .column = 0});
    CHECK(std::ranges::count(finding.values, RefusalValue{}) == 10);
}

TEST_CASE("two findings are the same only when every member is", "[addons][findings]") {
    const Finding finding{
        .path = FileNameTextAdapter::fromBytes("walk.gwad"),
        .part = "addon.json",
        .place = {.line = 1, .column = 59},
        .code = AddonCode::JsonByte,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = 44}}};
    Finding other = finding;
    CHECK(other == finding);

    other.path = FileNameTextAdapter::fromBytes("stroll.gwad");
    CHECK(other != finding);
    other = finding;
    other.part = "shared/stages.json";
    CHECK(other != finding);
    other = finding;
    other.place.line = 2;
    CHECK(other != finding);
    other = finding;
    other.place.column = 58;
    CHECK(other != finding);
    other = finding;
    other.code = AddonCode::JsonEscape;
    CHECK(other != finding);
    other = finding;
    other.values.front().integer = 45;
    CHECK(other != finding);
    other = finding;
    other.lowered = LoweredSeverity::Warning;
    CHECK(other != finding);
}

TEST_CASE("a finding weighs as much as its code until it is lowered", "[addons][findings]") {
    Finding damaged{.code = AddonCode::StoreDamaged};
    CHECK(damaged.severity() == AddonCodeSeverity::Error);
    damaged.lowered = LoweredSeverity::Warning;
    CHECK(damaged.severity() == AddonCodeSeverity::Warning);
    damaged.lowered = LoweredSeverity::Note;
    CHECK(damaged.severity() == AddonCodeSeverity::Note);
}

TEST_CASE("no finding weighs more than its code", "[addons][findings]") {
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        const bool isNote = row.severity == AddonCodeSeverity::Note;
        CHECK(Finding{.code = row.code}.severity() == row.severity);
        CHECK(Finding{.code = row.code, .lowered = LoweredSeverity::Warning}.severity() ==
              (isNote ? AddonCodeSeverity::Note : AddonCodeSeverity::Warning));
        CHECK(Finding{.code = row.code, .lowered = LoweredSeverity::Note}.severity() ==
              AddonCodeSeverity::Note);
    }
}
