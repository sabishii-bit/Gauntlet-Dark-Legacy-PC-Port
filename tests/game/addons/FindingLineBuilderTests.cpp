#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/FindingLineBuilder.h"

using namespace gdl;
using namespace gdl::game;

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

TEST_CASE("a finding is one line with its path, its place, its severity and its code",
          "[addons][findings]") {
    CHECK(FindingLineBuilder::build(
              Finding{.path = escaped("picture.gwad"), .code = AddonCode::ContainerMagic}) ==
          "picture.gwad:0:0 error container.magic\n");
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("appended.gwad"),
                                            .place = {.line = 0, .column = 609},
                                            .code = AddonCode::ContainerTrailing,
                                            .values = {integer(10)}}) ==
          "appended.gwad:0:609 error container.trailing extra=10\n");
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("C:\\work\\my walk/README.md"),
                                            .code = AddonCode::PackLeftOut,
                                            .values = {text("README.md")}}) ==
          "C:\\work\\my%20walk/README.md:0:0 note pack.left-out path=README.md\n");
}

TEST_CASE("a part of a package stands behind the package's path", "[addons][findings]") {
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("walk.gwad"),
                                            .part = "addon.json",
                                            .place = {.line = 1, .column = 44},
                                            .code = AddonCode::JsonNumber,
                                            .values = {word(AddonWord::LeadingZero)}}) ==
          "walk.gwad!addon.json:1:44 error json.number reason=leading-zero\n");
}

TEST_CASE("a finding that belongs to no file is printed with a dash", "[addons][findings]") {
    CHECK(FindingLineBuilder::build(
              Finding{.code = AddonCode::CheckUsage, .values = {text("--addon-list")}}) ==
          "-:0:0 note check.usage argument=--addon-list\n");
}

TEST_CASE("the values of a finding stand in the order of its code's row", "[addons][findings]") {
    CHECK(FindingLineBuilder::build(
              Finding{.path = escaped("walk.gwad"),
                      .part = "addon.json",
                      .place = {.line = 1, .column = 242},
                      .code = AddonCode::ManifestUnknownKey,
                      .values = {text("lst"), word(AddonWord::Provides), text("list")}}) ==
          "walk.gwad!addon.json:1:242 error manifest.unknown-key key=lst in=provides "
          "nearest=list\n");
    CHECK(FindingLineBuilder::build(
              Finding{.path = escaped("walk.gwad"),
                      .code = AddonCode::CheckAccepted,
                      .values = {text("a107"), word(AddonWord::Shared), text("stage-list"),
                                 word(AddonWord::Play), integer(1), integer(1), integer(2),
                                 integer(609), integer(1), integer(7)}}) ==
          "walk.gwad:0:0 note check.accepted id=a107 class=shared kinds=stage-list save=play "
          "api=1 draft=1 parts=2 size=609 intake=1 pack=7\n");
}

TEST_CASE("a value that a finding does not have is left out with its name", "[addons][findings]") {
    CHECK(FindingLineBuilder::build(Finding{.code = AddonCode::CheckUsage}) ==
          "-:0:0 note check.usage\n");
    CHECK(FindingLineBuilder::build(Finding{.code = AddonCode::ApiDraft,
                                            .values = {integer(1), RefusalValue{}, integer(1)}}) ==
          "-:0:0 error api.draft declared=1 needs=1\n");
    CHECK(FindingLineBuilder::build(
              Finding{.code = AddonCode::ManifestUnknownKey,
                      .values = {text("zzz"), word(AddonWord::Manifest), RefusalValue{}}}) ==
          "-:0:0 error manifest.unknown-key key=zzz in=manifest\n");
}

TEST_CASE("a number is printed whole", "[addons][findings]") {
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("walk.gwad"),
                                            .place = {.line = 0, .column = 18446744073709551615U},
                                            .code = AddonCode::ManifestFormat,
                                            .values = {integer(-9223372036854775807)}}) ==
          "walk.gwad:0:18446744073709551615 error manifest.format found=-9223372036854775807\n");
}

TEST_CASE("a finding that weighs less than its code is printed with its own severity",
          "[addons][findings]") {
    CHECK(FindingLineBuilder::build(Finding{.code = AddonCode::StoreDamaged}) ==
          "-:0:0 error store.damaged\n");
    CHECK(FindingLineBuilder::build(
              Finding{.code = AddonCode::StoreDamaged, .lowered = LoweredSeverity::Warning}) ==
          "-:0:0 warning store.damaged\n");
}

TEST_CASE("what a running stage list meets is a warning or a note that names what its author wrote",
          "[addons][findings]") {
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("evening-walk"),
                                            .code = AddonCode::OpenName,
                                            .values = {text("walker")}}) ==
          "evening-walk:0:0 warning open.name name=walker\n");
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("evening-walk"),
                                            .code = AddonCode::OpenLoad,
                                            .values = {text("walker")}}) ==
          "evening-walk:0:0 warning open.load name=walker\n");
    CHECK(FindingLineBuilder::build(Finding{.path = escaped("evening-walk"),
                                            .code = AddonCode::RefusedTravel,
                                            .values = {text("dusk"), text("base:G1")}}) ==
          "evening-walk:0:0 note refused.travel entry=dusk level=base:G1\n");
}

TEST_CASE("a set that asks for too much is told as an error, and lowered in play as a warning",
          "[addons][findings]") {
    Finding sum{.code = AddonCode::DefinitionSum,
                .values = {text("base:G1"), integer(257), integer(256)}};
    CHECK(FindingLineBuilder::build(sum) ==
          "-:0:0 error definition.sum level=base:G1 found=257 limit=256\n");
    sum.lowered = LoweredSeverity::Warning;
    CHECK(FindingLineBuilder::build(sum) ==
          "-:0:0 warning definition.sum level=base:G1 found=257 limit=256\n");
}

TEST_CASE("the code and the values of a finding can be had without its path, place and severity",
          "[addons][findings]") {
    CHECK(FindingLineBuilder::codeAndValues(
              Finding{.path = escaped("walk"),
                      .place = {.line = 3, .column = 4},
                      .code = AddonCode::DefinitionSum,
                      .values = {text("base:G1"), integer(300), integer(256)}}) ==
          "definition.sum level=base:G1 found=300 limit=256");
    CHECK(FindingLineBuilder::codeAndValues(Finding{
              .path = escaped("walk"), .code = AddonCode::CheckTruncated}) == "check.truncated");
}
