#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

Finding findingAt(AddonCode code, u64 column) {
    return Finding{.path = "walk/addon.json", .place = {.line = 1, .column = column}, .code = code};
}

FindingListBuilder listOf(const std::vector<AddonCode>& codes) {
    FindingListBuilder builder("walk");
    for (const AddonCode code : codes) {
        builder.add(findingAt(code, 1));
    }
    return builder;
}

FindingListBuilder listOf(AddonCode code, usize count) {
    return listOf(std::vector<AddonCode>(count, code));
}

constexpr std::array kFailures{
    std::pair{AddonCode::FileUnreadable, AddonWord::Io},
    std::pair{AddonCode::FileChanged, AddonWord::Io},
    std::pair{AddonCode::PackOutput, AddonWord::Io},
    std::pair{AddonCode::IntakeMemory, AddonWord::Memory},
    std::pair{AddonCode::IntakeBounds, AddonWord::Bounds},
    std::pair{AddonCode::IntakeInternal, AddonWord::Internal},
};

std::optional<AddonWord> expectedReason(AddonCode code) {
    for (const auto& [failure, reason] : kFailures) {
        if (failure == code) {
            return reason;
        }
    }
    return std::nullopt;
}

} // namespace

TEST_CASE("a list without findings accepts", "[addons][findings]") {
    const FindingListBuilder builder("walk");
    CHECK(builder.build().empty());
    CHECK(builder.errors() == 0);
    CHECK_FALSE(builder.firstError().has_value());
    CHECK_FALSE(builder.failureReason().has_value());
    CHECK(builder.verdict() == FindingVerdict::Accepted);
}

TEST_CASE("findings are listed in the order they came", "[addons][findings]") {
    FindingListBuilder builder("walk");
    builder.add(findingAt(AddonCode::PackLeftOut, 3));
    builder.add(findingAt(AddonCode::ManifestId, 2));
    builder.add(findingAt(AddonCode::ManifestText, 1));
    CHECK(builder.build() == std::vector{findingAt(AddonCode::PackLeftOut, 3),
                                         findingAt(AddonCode::ManifestId, 2),
                                         findingAt(AddonCode::ManifestText, 1)});
    CHECK(builder.errors() == 2);
    CHECK(builder.firstError() == AddonCode::ManifestId);
}

TEST_CASE("one hundred findings are listed whole and one more ends the list with a mark",
          "[addons][findings]") {
    const auto whole = listOf(AddonCode::DefinitionPalette, 100).build();
    CHECK(whole.size() == 100);
    CHECK(whole.back() == findingAt(AddonCode::DefinitionPalette, 1));

    const auto truncated = listOf(AddonCode::DefinitionPalette, 101);
    const auto findings = truncated.build();
    REQUIRE(findings.size() == 101);
    CHECK(findings.at(99) == findingAt(AddonCode::DefinitionPalette, 1));
    CHECK(findings.back() == Finding{.path = "walk", .code = AddonCode::CheckTruncated});
    CHECK(truncated.build() == findings);
}

TEST_CASE("the errors that are not listed are counted and judged too", "[addons][findings]") {
    CHECK(listOf(AddonCode::DefinitionPalette, 130).errors() == 130);
    CHECK(listOf(AddonCode::DefinitionPalette, 130).build().size() == 101);

    FindingListBuilder builder = listOf(AddonCode::PackLeftOut, 100);
    CHECK(builder.verdict() == FindingVerdict::Accepted);
    builder.add(findingAt(AddonCode::ManifestId, 1));
    CHECK(builder.build().back().code == AddonCode::CheckTruncated);
    CHECK(builder.errors() == 1);
    CHECK(builder.firstError() == AddonCode::ManifestId);
    CHECK(builder.verdict() == FindingVerdict::Refused);
    builder.add(findingAt(AddonCode::IntakeMemory, 1));
    CHECK(builder.verdict() == FindingVerdict::Failed);
}

TEST_CASE("only an error refuses, and a fault of the machine or the program fails instead",
          "[addons][findings]") {
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        const FindingListBuilder builder = listOf({row.code});
        const bool isError = row.severity == AddonCodeSeverity::Error;
        const auto reason = expectedReason(row.code);
        const auto judged = isError ? FindingVerdict::Refused : FindingVerdict::Accepted;
        CHECK(builder.errors() == (isError ? 1 : 0));
        CHECK(builder.firstError() == (isError ? std::optional(row.code) : std::nullopt));
        CHECK(builder.failureReason() == reason);
        CHECK(builder.verdict() == (reason ? FindingVerdict::Failed : judged));
    }
}

TEST_CASE("a verdict beside a failure stays a failure, and the first failure gives the reason",
          "[addons][findings]") {
    const auto builder =
        listOf({AddonCode::ManifestId, AddonCode::IntakeMemory, AddonCode::FileUnreadable});
    CHECK(builder.verdict() == FindingVerdict::Failed);
    CHECK(builder.failureReason() == AddonWord::Memory);
    CHECK(builder.firstError() == AddonCode::ManifestId);
    CHECK(builder.errors() == 3);
    CHECK(listOf({AddonCode::FileUnreadable, AddonCode::ManifestId}).verdict() ==
          FindingVerdict::Failed);
}
