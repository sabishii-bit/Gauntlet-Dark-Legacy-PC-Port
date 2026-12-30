#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

EscapedText escaped(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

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
    CHECK(FindingPlaceAdapter::inPackage(escaped("later.gwad"), refusal) ==
          Finding{.path = escaped("later.gwad"),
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
    CHECK(FindingPlaceAdapter::inPackage(escaped("walk.gwad"), refusal) ==
          Finding{.path = escaped("walk.gwad"),
                  .part = "addon.json",
                  .place = {.line = 1, .column = 59},
                  .code = AddonCode::JsonByte,
                  .values = {integer(44)}});
    refusal.part = "shared/stages.json";
    refusal.place = 0;
    const Finding first = FindingPlaceAdapter::inPackage(escaped("walk.gwad"), refusal);
    CHECK(first.part == "shared/stages.json");
    CHECK(first.place == FindingPlace{.line = 1, .column = 1});
}

TEST_CASE("a place in a part that is not JSON counts from 0 on line 0", "[addons][findings]") {
    const PackageRefusal refusal{
        .code = AddonCode::ManifestPartSize, .part = "shared/json.qoi", .place = 12};
    CHECK(FindingPlaceAdapter::inPackage(escaped("walk.gwad"), refusal).place ==
          FindingPlace{.line = 0, .column = 12});
}

TEST_CASE("a refusal without a place speaks of the whole package or the whole part",
          "[addons][findings]") {
    const PackageRefusal package{.code = AddonCode::ContainerMagic, .stage = IntakeStage::S1};
    CHECK(FindingPlaceAdapter::inPackage(escaped("walk.gwad"), package) ==
          Finding{.path = escaped("walk.gwad"), .code = AddonCode::ContainerMagic});

    const PackageRefusal part{.code = AddonCode::ManifestPartUnnamed,
                              .stage = IntakeStage::S3,
                              .part = "shared/unused.json",
                              .values = {text("shared/unused.json")}};
    CHECK(FindingPlaceAdapter::inPackage(escaped("walk.gwad"), part) ==
          Finding{.path = escaped("walk.gwad"),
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
    CHECK(FindingPlaceAdapter::inPackage(escaped("walk.gwad"), withoutNearest) ==
          Finding{.path = escaped("walk.gwad"),
                  .part = "addon.json",
                  .code = AddonCode::ManifestUnknownKey,
                  .values = {text("walk"), word(AddonWord::Manifest)}});

    const PackageRefusal withoutFound{.code = AddonCode::ApiDraft,
                                      .part = "addon.json",
                                      .values = {integer(1), RefusalValue{}, integer(3)}};
    CHECK(FindingPlaceAdapter::inFolder(escaped("walk"), withoutFound, {}) ==
          Finding{.path = escaped("walk/addon.json"),
                  .code = AddonCode::ApiDraft,
                  .values = {integer(1), RefusalValue{}, integer(3)}});

    const PackageRefusal withFour{
        .code = AddonCode::KindField,
        .values = {text("room-preset"), text("rules"), text("friendly"), word(AddonWord::Word)}};
    CHECK(FindingPlaceAdapter::inFolder(escaped("walk"), withFour, {}) ==
          Finding{.path = escaped("walk"),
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
    CHECK(FindingPlaceAdapter::inFolder(escaped("my walks/walk"), refusal,
                                        {.line = 5, .column = 13}) ==
          Finding{.path = escaped("my walks/walk/addon.json"),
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
    CHECK(FindingPlaceAdapter::inSource(escaped("walk"), refusal) ==
          Finding{.path = escaped("walk/addon.json"),
                  .place = {.line = 5, .column = 13},
                  .code = AddonCode::ManifestVersion});
    refusal.source = std::nullopt;
    CHECK(FindingPlaceAdapter::inSource(escaped("walk"), refusal) ==
          Finding{.path = escaped("walk/addon.json"), .code = AddonCode::ManifestVersion});
}

TEST_CASE("a fault in no file of a folder speaks of the folder as it was given",
          "[addons][findings]") {
    const PackageRefusal refusal{.code = AddonCode::IntakeInternal,
                                 .stage = IntakeStage::S3,
                                 .values = {word(AddonWord::S3)}};
    CHECK(FindingPlaceAdapter::inFolder(escaped("walk/"), refusal, {}) ==
          Finding{.path = escaped("walk/"),
                  .code = AddonCode::IntakeInternal,
                  .values = {word(AddonWord::S3)}});
}

TEST_CASE("a file of a folder is told with its name escaped", "[addons][findings]") {
    const PackageRefusal refusal{.code = AddonCode::IntakeInternal, .part = "my\nwalk.json"};
    CHECK(FindingPlaceAdapter::inFolder(escaped("my walks"), refusal, {}).path.text() ==
          "my%20walks/my%0Awalk.json");
}
