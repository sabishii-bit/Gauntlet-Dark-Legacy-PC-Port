#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

PackageRefusal unknownKind() {
    return {.code = AddonCode::KindUnknown,
            .stage = IntakeStage::S3,
            .part = "addon.json",
            .place = 41,
            .values = {RefusalValue{.form = RefusalValueForm::Text, .text = "stage-lits"},
                       RefusalValue{.form = RefusalValueForm::Text, .text = "stage-list"}}};
}

} // namespace

TEST_CASE("a refusal names no part, no place and no value unless it is told to",
          "[addons][package]") {
    const PackageRefusal refusal{.code = AddonCode::ContainerMagic, .stage = IntakeStage::S1};
    CHECK(refusal.part.empty());
    CHECK(refusal.place == std::nullopt);
    for (const RefusalValue& value : refusal.values) {
        CHECK(value.form == RefusalValueForm::Absent);
    }
    CHECK(std::is_nothrow_move_constructible_v<PackageRefusal>);
}

TEST_CASE("two refusals are equal only when every member is", "[addons][package]") {
    CHECK(unknownKind() == unknownKind());

    const auto differsWith = [](auto change) {
        PackageRefusal other = unknownKind();
        change(other);
        return other != unknownKind();
    };
    CHECK(differsWith([](PackageRefusal& other) { other.code = AddonCode::KindUnavailable; }));
    CHECK(differsWith([](PackageRefusal& other) { other.stage = IntakeStage::S5; }));
    CHECK(differsWith([](PackageRefusal& other) { other.part = "shared/stages.json"; }));
    CHECK(differsWith([](PackageRefusal& other) { other.place = 42; }));
    CHECK(differsWith([](PackageRefusal& other) { other.place = std::nullopt; }));
    CHECK(differsWith([](PackageRefusal& other) { other.values.at(1) = {}; }));
    CHECK(differsWith([](PackageRefusal& other) { other.values.at(0).text = "stage"; }));
    CHECK(differsWith([](PackageRefusal& other) { other.values.at(3).integer = 1; }));
    CHECK(differsWith([](PackageRefusal& other) { other.values.at(3).word = AddonWord::Plus; }));
    CHECK(differsWith(
        [](PackageRefusal& other) { other.values.at(3).form = RefusalValueForm::Integer; }));
}

TEST_CASE("an integer value that its field cannot hold is held at the greatest it can",
          "[addons][package]") {
    constexpr s64 kMost = std::numeric_limits<s64>::max();
    const auto integer = [](s64 value) {
        return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
    };
    CHECK(RefusalValue::ofInteger(0) == integer(0));
    CHECK(RefusalValue::ofInteger(4'294'967'296) == integer(4'294'967'296));
    CHECK(RefusalValue::ofInteger(static_cast<u64>(kMost) - 1) == integer(kMost - 1));
    CHECK(RefusalValue::ofInteger(static_cast<u64>(kMost)) == integer(kMost));
    CHECK(RefusalValue::ofInteger(static_cast<u64>(kMost) + 1) == integer(kMost));
    CHECK(RefusalValue::ofInteger(std::numeric_limits<u64>::max()) == integer(kMost));
}

TEST_CASE("a word and a text each become the value that carries them", "[addons][package]") {
    CHECK(RefusalValue::ofWord(AddonWord::Plus) ==
          RefusalValue{.form = RefusalValueForm::Word, .word = AddonWord::Plus});
    CHECK(RefusalValue::ofText("stage-list") ==
          RefusalValue{.form = RefusalValueForm::Text, .text = "stage-list"});
    CHECK(RefusalValue::ofText("") == RefusalValue{.form = RefusalValueForm::Text, .text = ""});
}

TEST_CASE("a refusal has room for the values of every error and no more", "[addons][package]") {
    usize most = 0;
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        if (row.severity == AddonCodeSeverity::Error) {
            most = std::max(most, row.values().size());
        }
    }
    CHECK(most == kMostRefusalValues);
}

TEST_CASE("a refusal without text asks for no more memory than its empty strings",
          "[addons][package]") {
    test::AllocationLedgerObserver plainLedger;
    const std::array<std::string, kMostRefusalValues + 1> strings;
    const test::AllocationAccount plain = plainLedger.finish();

    test::AllocationLedgerObserver ledger;
    const PackageRefusal refusal{
        .code = AddonCode::IntakeMemory,
        .stage = IntakeStage::S3,
        .values = {RefusalValue{.form = RefusalValueForm::Word, .word = AddonWord::S3},
                   RefusalValue{.form = RefusalValueForm::Integer, .integer = 32768}}};
    const test::AllocationAccount account = ledger.finish();

    CHECK(strings.at(0).empty());
    CHECK(refusal.values.at(0).word == AddonWord::S3);
    CHECK(refusal.values.at(1).integer == 32768);
    CHECK(account.requests == plain.requests);
}
