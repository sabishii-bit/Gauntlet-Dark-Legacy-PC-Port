#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

EscapedText escaped(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

Finding findingAt(AddonCode code, u64 column) {
    return Finding{
        .path = escaped("walk/addon.json"), .place = {.line = 1, .column = column}, .code = code};
}

Finding warningAt(AddonCode code, u64 column) {
    Finding finding = findingAt(code, column);
    finding.lowered = LoweredSeverity::Warning;
    return finding;
}

std::vector<Finding> placedFindings(AddonCode code, u64 count) {
    std::vector<Finding> findings;
    for (u64 column = 1; column <= count; ++column) {
        findings.push_back(findingAt(code, column));
    }
    return findings;
}

FindingListBuilder listWith(const std::vector<Finding>& findings) {
    FindingListBuilder builder(escaped("walk"));
    for (const Finding& finding : findings) {
        builder.add(finding);
    }
    return builder;
}

std::vector<Finding> truncated(std::vector<Finding> listed) {
    listed.push_back(Finding{.path = escaped("walk"), .code = AddonCode::CheckTruncated});
    return listed;
}

FindingListBuilder listOf(const std::vector<AddonCode>& codes) {
    FindingListBuilder builder(escaped("walk"));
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
    std::pair{AddonCode::FileIdentity, AddonWord::Io},
    std::pair{AddonCode::PackOutput, AddonWord::Io},
    std::pair{AddonCode::IntakeMemory, AddonWord::Memory},
    std::pair{AddonCode::IntakeBounds, AddonWord::Bounds},
    std::pair{AddonCode::IntakeInternal, AddonWord::Internal},
    std::pair{AddonCode::PackageNotLocal, AddonWord::Store},
    std::pair{AddonCode::PackageUnreadable, AddonWord::Store},
    std::pair{AddonCode::PackageChanged, AddonWord::Store},
    std::pair{AddonCode::StoreBusy, AddonWord::Store},
    std::pair{AddonCode::StoreUnwritable, AddonWord::Store},
    std::pair{AddonCode::StoreNoSpace, AddonWord::Store},
    std::pair{AddonCode::StoreNoLock, AddonWord::Store},
    std::pair{AddonCode::StoreLockMoved, AddonWord::Store},
    std::pair{AddonCode::StoreLink, AddonWord::Store},
    std::pair{AddonCode::StoreNewer, AddonWord::Store},
    std::pair{AddonCode::StoreIndexUnreadable, AddonWord::Store},
    std::pair{AddonCode::StoreIndexNotLocal, AddonWord::Store},
    std::pair{AddonCode::StoreDamaged, AddonWord::Store},
    std::pair{AddonCode::StoreIncomplete, AddonWord::Store},
    std::pair{AddonCode::StoreUnpublishable, AddonWord::Store},
    std::pair{AddonCode::StorePathTooLong, AddonWord::Store},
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
    const FindingListBuilder builder(escaped("walk"));
    CHECK(builder.build().empty());
    CHECK(builder.errors() == 0);
    CHECK_FALSE(builder.firstError().has_value());
    CHECK_FALSE(builder.failureReason().has_value());
    CHECK(builder.verdict() == FindingVerdict::Accepted);
}

TEST_CASE("findings are listed in the order they came", "[addons][findings]") {
    FindingListBuilder builder(escaped("walk"));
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
    CHECK(findings.back() == Finding{.path = escaped("walk"), .code = AddonCode::CheckTruncated});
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

TEST_CASE("an error that comes to a full list takes a place from the last listed note",
          "[addons][findings]") {
    std::vector<Finding> expected = placedFindings(AddonCode::PackLeftOut, 100);
    FindingListBuilder builder = listWith(expected);

    const Finding output = findingAt(AddonCode::PackOutput, 101);
    builder.add(output);
    expected.pop_back();
    expected.push_back(output);
    CHECK(builder.build() == truncated(expected));

    const Finding setting = findingAt(AddonCode::SettingUndeclared, 102);
    builder.add(setting);
    expected.erase(expected.begin() + 98);
    expected.push_back(setting);
    CHECK(builder.build() == truncated(expected));

    builder.add(findingAt(AddonCode::PackLeftOut, 103));
    CHECK(builder.build() == truncated(expected));
    CHECK(builder.errors() == 2);
    CHECK(builder.firstError() == AddonCode::PackOutput);
}

TEST_CASE("the errors before and behind a displaced note keep their order", "[addons][findings]") {
    std::vector<Finding> expected = placedFindings(AddonCode::DefinitionPalette, 100);
    expected.at(0).code = AddonCode::PackLeftOut;
    expected.at(2).code = AddonCode::PackLeftOut;
    FindingListBuilder builder = listWith(expected);

    for (const auto& [column, place] : {std::pair<u64, s64>{101, 2}, {102, 0}}) {
        CAPTURE(column);
        const Finding late = findingAt(AddonCode::SettingValue, column);
        builder.add(late);
        expected.erase(expected.begin() + place);
        expected.push_back(late);
        CHECK(builder.build() == truncated(expected));
    }

    builder.add(findingAt(AddonCode::SettingValue, 103));
    CHECK(builder.build() == truncated(expected));
}

TEST_CASE("a list full of errors keeps the first hundred", "[addons][findings]") {
    const std::vector<Finding> errors = placedFindings(AddonCode::DefinitionPalette, 100);
    FindingListBuilder builder = listWith(errors);
    builder.add(findingAt(AddonCode::ManifestId, 101));
    CHECK(builder.build() == truncated(errors));
    CHECK(builder.errors() == 101);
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

TEST_CASE("an error that is lowered to a warning is listed and neither refuses nor fails",
          "[addons][findings]") {
    for (const AddonCode code : {AddonCode::StoreDamaged, AddonCode::PackageCorrupt}) {
        CAPTURE(AddonCodeFlyweight::row(code).spelling);
        const FindingListBuilder builder = listWith({warningAt(code, 1)});
        CHECK(builder.build() == std::vector{warningAt(code, 1)});
        CHECK(builder.errors() == 0);
        CHECK_FALSE(builder.firstError().has_value());
        CHECK_FALSE(builder.failureReason().has_value());
        CHECK(builder.verdict() == FindingVerdict::Accepted);
    }
}

TEST_CASE("beside a warning only the errors are counted and give the verdict",
          "[addons][findings]") {
    const FindingListBuilder builder = listWith(
        {warningAt(AddonCode::StoreDamaged, 1), findingAt(AddonCode::StoreUnknownPackage, 2)});
    CHECK(builder.errors() == 1);
    CHECK(builder.firstError() == AddonCode::StoreUnknownPackage);
    CHECK_FALSE(builder.failureReason().has_value());
    CHECK(builder.verdict() == FindingVerdict::Refused);
}

TEST_CASE("a warning keeps its place in a full list and takes none from another finding",
          "[addons][findings]") {
    std::vector<Finding> expected = placedFindings(AddonCode::PackLeftOut, 100);
    expected.back() = warningAt(AddonCode::StoreDamaged, 100);
    FindingListBuilder builder = listWith(expected);

    builder.add(warningAt(AddonCode::StoreNewer, 101));
    CHECK(builder.build() == truncated(expected));

    const Finding late = findingAt(AddonCode::ManifestId, 102);
    builder.add(late);
    expected.erase(expected.begin() + 98);
    expected.push_back(late);
    CHECK(builder.build() == truncated(expected));
}
