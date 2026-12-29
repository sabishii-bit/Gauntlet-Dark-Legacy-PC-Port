#include <catch2/catch_test_macros.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

RefusalValue word(AddonWord value) {
    return RefusalValue{.form = RefusalValueForm::Word, .word = value};
}

RefusalValue text(const char* value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = value};
}

} // namespace

TEST_CASE("a place in a package's own bytes counts from 0 on line 0", "[addons][findings]") {
    const PackageRefusal refusal{.code = AddonCode::ContainerFormat,
                                 .stage = IntakeStage::S1,
                                 .place = 8,
                                 .values = {integer(2), integer(1)}};
    CHECK(FindingPlaceAdapter::inPackage("later.gwad", refusal) ==
          Finding{.path = "later.gwad",
                  .place = {.line = 0, .column = 8},
                  .code = AddonCode::ContainerFormat,
                  .values = {integer(2), integer(1)}});
}

TEST_CASE("a place in a package's JSON is on line 1 and counts from 1", "[addons][findings]") {
    PackageRefusal refusal{.code = AddonCode::JsonByte,
                           .stage = IntakeStage::S3,
                           .part = "addon.json",
                           .place = 58,
                           .values = {integer(44)}};
    CHECK(FindingPlaceAdapter::inPackage("walk.gwad", refusal) ==
          Finding{.path = "walk.gwad",
                  .part = "addon.json",
                  .place = {.line = 1, .column = 59},
                  .code = AddonCode::JsonByte,
                  .values = {integer(44)}});
    refusal.part = "shared/stages.json";
    refusal.place = 0;
    const Finding first = FindingPlaceAdapter::inPackage("walk.gwad", refusal);
    CHECK(first.part == "shared/stages.json");
    CHECK(first.place == FindingPlace{.line = 1, .column = 1});
}

TEST_CASE("a place in a part that is not JSON counts from 0 on line 0", "[addons][findings]") {
    const PackageRefusal refusal{
        .code = AddonCode::ManifestPartSize, .part = "shared/json.qoi", .place = 12};
    CHECK(FindingPlaceAdapter::inPackage("walk.gwad", refusal).place ==
          FindingPlace{.line = 0, .column = 12});
}

TEST_CASE("a refusal without a place speaks of the whole package or the whole part",
          "[addons][findings]") {
    const PackageRefusal package{.code = AddonCode::ContainerMagic, .stage = IntakeStage::S1};
    CHECK(FindingPlaceAdapter::inPackage("walk.gwad", package) ==
          Finding{.path = "walk.gwad", .code = AddonCode::ContainerMagic});

    const PackageRefusal part{.code = AddonCode::ManifestPartUnnamed,
                              .stage = IntakeStage::S3,
                              .part = "shared/unused.json",
                              .values = {text("shared/unused.json")}};
    CHECK(FindingPlaceAdapter::inPackage("walk.gwad", part) ==
          Finding{.path = "walk.gwad",
                  .part = "shared/unused.json",
                  .place = {.line = 0, .column = 0},
                  .code = AddonCode::ManifestPartUnnamed,
                  .values = {text("shared/unused.json")}});
}

TEST_CASE("a finding keeps each value in its slot, and an absent one stays absent",
          "[addons][findings]") {
    const PackageRefusal withoutNearest{
        .code = AddonCode::ManifestUnknownKey,
        .part = "addon.json",
        .values = {text("walk"), word(AddonWord::Manifest), RefusalValue{}}};
    CHECK(FindingPlaceAdapter::inPackage("walk.gwad", withoutNearest) ==
          Finding{.path = "walk.gwad",
                  .part = "addon.json",
                  .code = AddonCode::ManifestUnknownKey,
                  .values = {text("walk"), word(AddonWord::Manifest)}});

    const PackageRefusal withoutFound{.code = AddonCode::ApiDraft,
                                      .part = "addon.json",
                                      .values = {integer(1), RefusalValue{}, integer(3)}};
    CHECK(FindingPlaceAdapter::inFolder("walk", withoutFound, {}) ==
          Finding{.path = "walk/addon.json",
                  .code = AddonCode::ApiDraft,
                  .values = {integer(1), RefusalValue{}, integer(3)}});

    const PackageRefusal withFour{
        .code = AddonCode::KindField,
        .values = {text("room-preset"), text("rules"), text("friendly"), word(AddonWord::Word)}};
    CHECK(FindingPlaceAdapter::inFolder("walk", withFour, {}) ==
          Finding{.path = "walk",
                  .code = AddonCode::KindField,
                  .values = {text("room-preset"), text("rules"), text("friendly"),
                             word(AddonWord::Word)}});
}

TEST_CASE("a fault in a folder's file names the file and keeps its line and column",
          "[addons][findings]") {
    const PackageRefusal refusal{.code = AddonCode::ManifestVersion,
                                 .stage = IntakeStage::S3,
                                 .part = "addon.json",
                                 .place = 77,
                                 .values = {text("version")}};
    CHECK(FindingPlaceAdapter::inFolder("my%20walks/walk", refusal, {.line = 5, .column = 13}) ==
          Finding{.path = "my%20walks/walk/addon.json",
                  .place = {.line = 5, .column = 13},
                  .code = AddonCode::ManifestVersion,
                  .values = {text("version")}});
}

TEST_CASE("a fault that knows its place in the author's text is told there", "[addons][findings]") {
    PackageRefusal refusal{.code = AddonCode::ManifestVersion,
                           .part = "addon.json",
                           .place = 77,
                           .source = SourcePosition{.line = 5, .column = 13, .rank = {3}}};
    CHECK(FindingPlaceAdapter::placeInSource(refusal.source) ==
          FindingPlace{.line = 5, .column = 13});
    CHECK(FindingPlaceAdapter::inSource("walk", refusal) ==
          Finding{.path = "walk/addon.json",
                  .place = {.line = 5, .column = 13},
                  .code = AddonCode::ManifestVersion});
    refusal.source = std::nullopt;
    CHECK(FindingPlaceAdapter::inSource("walk", refusal) ==
          Finding{.path = "walk/addon.json", .code = AddonCode::ManifestVersion});
}

TEST_CASE("a fault in no file of a folder speaks of the folder as it was given",
          "[addons][findings]") {
    const PackageRefusal refusal{.code = AddonCode::IntakeInternal,
                                 .stage = IntakeStage::S3,
                                 .values = {word(AddonWord::S3)}};
    CHECK(FindingPlaceAdapter::inFolder("walk/", refusal, {}) ==
          Finding{
              .path = "walk/", .code = AddonCode::IntakeInternal, .values = {word(AddonWord::S3)}});
}

TEST_CASE("a file of a folder is joined with one slash whatever the folder ends with",
          "[addons][findings]") {
    CHECK(FindingPlaceAdapter::fileInFolder("walk", "README.md") == "walk/README.md");
    CHECK(FindingPlaceAdapter::fileInFolder("walk/", "shared/stages.json") ==
          "walk/shared/stages.json");
    CHECK(FindingPlaceAdapter::fileInFolder("C:\\work\\walk\\", "addon.json") ==
          "C:\\work\\walk/addon.json");
    CHECK(FindingPlaceAdapter::fileInFolder("walk//", "addon.json") == "walk/addon.json");
    CHECK(FindingPlaceAdapter::fileInFolder("/", "addon.json") == "/addon.json");
}
