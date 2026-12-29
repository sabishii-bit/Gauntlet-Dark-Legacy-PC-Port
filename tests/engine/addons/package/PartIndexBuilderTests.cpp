#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::HostilePackage;
using test::HostilePackageBuilder;

namespace {

using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kStages = "shared/stages.json";
constexpr u32 kGreatestSize = 0xFFFF'FFFF;

struct IndexReading {
    Refusal refusal;
    PackagePartTable table;
};

IndexReading readIndex(std::span<const u8> bytes, u64 fileBytes) {
    const CheckedBytesProxy window(bytes.first(std::min(bytes.size(), PackageLimits::kChunkBytes)));
    PackageHeader header;
    IndexReading reading;
    reading.refusal =
        PackageHeaderBuilder(fileBytes, PackageLimits::kMostImportedBytes).build(window, header);
    if (!reading.refusal.has_value()) {
        reading.refusal = PartIndexBuilder(fileBytes, header).build(window, reading.table);
    }
    return reading;
}

IndexReading readIndex(const HostilePackageBuilder& builder) {
    const std::vector<u8> bytes = builder.build().bytes;
    return readIndex(bytes, bytes.size());
}

Refusal refusalOf(const HostilePackageBuilder& builder) {
    return readIndex(builder).refusal;
}

HostilePackageBuilder manifest() {
    HostilePackageBuilder builder;
    builder.part("addon.json", "{}");
    return builder;
}

HostilePackageBuilder withPart(std::string_view name) {
    HostilePackageBuilder builder = manifest();
    builder.part(name, "[]");
    return builder;
}

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

RefusalValue text(std::string_view value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::string(value)};
}

Refusal refusedAt(AddonCode code, std::optional<u64> place, const RefusalValue& first = {},
                  const RefusalValue& second = {}, const RefusalValue& third = {}) {
    return PackageRefusal{
        .code = code, .stage = IntakeStage::S2, .place = place, .values = {first, second, third}};
}

std::string numberedName(usize number, usize length) {
    std::string name = "shared/" + std::to_string(1'000 + number);
    name.append(length - name.size() - 2, 'a');
    return name + ".b";
}

HostilePackageBuilder largestIndex() {
    HostilePackageBuilder builder = manifest();
    for (usize number = 1; number < PackageLimits::kMostParts; ++number) {
        builder.part(numberedName(number, PackageLimits::kLongestPartName), "[]");
    }
    return builder;
}

} // namespace

TEST_CASE("an index gives every part with its name, its folder, its place and its size",
          "[addons][package]") {
    HostilePackageBuilder builder = manifest();
    builder.part("local/look.json", "123").part(kStages, "12345");
    const HostilePackage package = builder.build();
    const IndexReading reading = readIndex(builder);
    REQUIRE_FALSE(reading.refusal.has_value());
    REQUIRE(reading.table.parts.size() == 3);
    CHECK(reading.table.parts.at(0) == PackagePart{.name = "addon.json", .place = 74, .bytes = 2});
    CHECK(reading.table.parts.at(1) ==
          PackagePart{
              .name = "local/look.json", .place = 76, .bytes = 3, .folder = PartFolder::Local});
    CHECK(reading.table.parts.at(2) ==
          PackagePart{
              .name = std::string(kStages), .place = 79, .bytes = 5, .folder = PartFolder::Shared});
    CHECK(package.records.at(2).bodyOffset == 79);
}

TEST_CASE("the largest index has 256 parts, names of 64 bytes and 17,610 bytes",
          "[addons][package]") {
    const HostilePackage package = largestIndex().build();
    REQUIRE(package.slackOffset == 16 + 17'610);
    const IndexReading reading = readIndex(package.bytes, package.bytes.size());
    CHECK(reading.refusal == std::nullopt);
    REQUIRE(reading.table.parts.size() == 256);
    CHECK(reading.table.parts.at(255) == PackagePart{.name = numberedName(255, 64),
                                                     .place = package.records.at(255).bodyOffset,
                                                     .bytes = 2,
                                                     .folder = PartFolder::Shared});
}

TEST_CASE("each fault of a record is told with its place and its values", "[addons][package]") {
    using enum AddonCode;
    const std::string overlong(65, 'a');
    CHECK(refusalOf(withPart("")) == refusedAt(IndexNameLength, 31, integer(1), integer(0)));
    CHECK(refusalOf(withPart(overlong)) == refusedAt(IndexNameLength, 31, integer(1), integer(65)));
    CHECK(refusalOf(withPart(kStages).claimPartCount(3)) ==
          refusedAt(IndexOverrun, 54, integer(2)));
    CHECK(refusalOf(withPart(kStages).claimIndexBytes(37)) ==
          refusedAt(IndexOverrun, 31, integer(1)));
    CHECK(refusalOf(HostilePackageBuilder().part(kStages, "[]").part("addon.json", "{}")) ==
          refusedAt(IndexFirst, 16));
    CHECK(refusalOf(withPart(kStages).part("shared/more.json", "[]")) ==
          refusedAt(IndexOrder, 54, integer(2)));
    CHECK(refusalOf(withPart(kStages).part(kStages, "[]")) ==
          refusedAt(IndexDuplicate, 54, integer(2), text(kStages)));
    CHECK(refusalOf(manifest().part(kStages, "")) ==
          refusedAt(IndexEmptyPart, 31, integer(1), text(kStages)));
    CHECK(refusalOf(HostilePackageBuilder().part("addon.json", "").part(kStages, "[]")) ==
          refusedAt(IndexEmptyPart, 16, integer(0), text("addon.json")));
}

TEST_CASE("each fault of a name is told with its place and its values", "[addons][package]") {
    using enum AddonCode;
    CHECK(refusalOf(withPart("shared/Stages.json")) ==
          refusedAt(NameAlphabet, 39, integer(1), integer(7), integer(83)));
    CHECK(refusalOf(withPart("shared/\xFF.json")) ==
          refusedAt(NameAlphabet, 39, integer(1), integer(7), integer(255)));
    CHECK(refusalOf(withPart("shared/../stages.json")) ==
          refusedAt(NameSegment, 39, integer(1), integer(7)));
    CHECK(refusalOf(withPart("extra/stages.json")) == refusedAt(NameRoot, 32, integer(1)));
    CHECK(refusalOf(withPart("shared/stages")) == refusedAt(NameSuffix, 32, integer(1)));
    CHECK(refusalOf(HostilePackageBuilder().part("addon_JSON", "{}").part(kStages, "[]")) ==
          refusedAt(NameAlphabet, 23, integer(0), integer(6), integer(74)));
}

TEST_CASE("bytes that remain in the index after its last record are refused", "[addons][package]") {
    const std::vector<u8> slack(4);
    CHECK(refusalOf(withPart(kStages).slackAfterRecords(slack)) ==
          refusedAt(AddonCode::IndexSlack, 54, integer(4)));
    CHECK(refusalOf(withPart(kStages).claimPartCount(1)) ==
          refusedAt(AddonCode::IndexSlack, 31, integer(23)));
}

TEST_CASE("a manifest is refused one byte above 32,768", "[addons][package]") {
    CHECK(refusalOf(HostilePackageBuilder().part("addon.json", std::string(32'768, ' '))) ==
          std::nullopt);
    CHECK(refusalOf(HostilePackageBuilder().part("addon.json", std::string(32'769, ' '))) ==
          Refusal(PackageRefusal{.code = AddonCode::ManifestTooLarge,
                                 .stage = IntakeStage::S2,
                                 .part = "addon.json",
                                 .values = {integer(32'769)}}));
}

TEST_CASE("the sizes of the index and the length of the file agree to the byte",
          "[addons][package]") {
    const HostilePackage package = withPart(kStages).build();
    const std::vector<u8>& bytes = package.bytes;
    REQUIRE(bytes.size() == 58);
    CHECK(readIndex(bytes, 58).refusal == std::nullopt);
    CHECK(readIndex(bytes, 57).refusal ==
          refusedAt(AddonCode::ContainerTruncated, std::nullopt, integer(57), integer(58)));
    CHECK(readIndex(bytes, 59).refusal == refusedAt(AddonCode::ContainerTrailing, 58, integer(1)));
    CHECK(readIndex(bytes, 268'435'456).refusal ==
          refusedAt(AddonCode::ContainerTrailing, 58, integer(268'435'398)));
}

TEST_CASE("the sizes are summed in 64 bits", "[addons][package]") {
    HostilePackageBuilder wrapping = manifest();
    wrapping.part("local/a.json", "").claimSize(1, 0x8000'0000);
    wrapping.part("local/b.json", "").claimSize(2, 0x8000'0000);
    const s64 length = static_cast<s64>(wrapping.build().bytes.size());
    CHECK(refusalOf(wrapping) == refusedAt(AddonCode::ContainerTruncated, std::nullopt,
                                           integer(length), integer(length + 0x1'0000'0000)));

    HostilePackageBuilder greatest = largestIndex();
    for (usize record = 1; record < PackageLimits::kMostParts; ++record) {
        greatest.claimSize(record, kGreatestSize);
    }
    CHECK(refusalOf(greatest) == refusedAt(AddonCode::ContainerTruncated, std::nullopt,
                                           integer(18'138),
                                           integer(17'628 + s64{255} * kGreatestSize)));
}

TEST_CASE("the first fault wins from record to record and inside one record", "[addons][package]") {
    using enum AddonCode;
    const std::vector<u8> slack(4);
    CHECK(refusalOf(manifest().part("local/a.json", "").part("Local", "x"))->code ==
          IndexEmptyPart);
    CHECK(refusalOf(withPart("A").claimNameLength(1, 0))->code == IndexNameLength);
    CHECK(refusalOf(withPart("A").claimNameLength(1, 65))->code == IndexNameLength);
    CHECK(refusalOf(withPart("SHARED").claimNameLength(1, 64))->code == IndexOverrun);
    CHECK(refusalOf(withPart(kStages).part("shared/A.json", ""))->code == NameAlphabet);
    CHECK(refusalOf(withPart(kStages).part("shared/more.json", ""))->code == IndexOrder);
    CHECK(refusalOf(withPart(kStages).part(kStages, ""))->code == IndexDuplicate);
    CHECK(refusalOf(manifest().part(kStages, "").slackAfterRecords(slack))->code == IndexEmptyPart);
    CHECK(refusalOf(manifest().claimSize(0, 32'769).slackAfterRecords(slack))->code == IndexSlack);
    CHECK(refusalOf(manifest().claimSize(0, 32'769))->code == ManifestTooLarge);
}

TEST_CASE("names ascend byte by byte and a name stands before a longer one that begins with it",
          "[addons][package]") {
    constexpr std::array<std::string_view, 8> kAscending{"local/a-b.c", "local/a.b",  "local/a.bc",
                                                         "local/a/b.c", "local/a0.c", "local/a_.c",
                                                         "local/aa.c",  "shared/a.b"};
    HostilePackageBuilder ascending = manifest();
    for (const std::string_view name : kAscending) {
        ascending.part(name, "[]");
    }
    CHECK(refusalOf(ascending) == std::nullopt);
    for (usize later = 1; later < kAscending.size(); ++later) {
        for (usize earlier = 0; earlier < later; ++earlier) {
            CAPTURE(kAscending.at(earlier), kAscending.at(later));
            const Refusal refusal =
                refusalOf(withPart(kAscending.at(later)).part(kAscending.at(earlier), "[]"));
            REQUIRE(refusal.has_value());
            CHECK(refusal->code == AddonCode::IndexOrder);
        }
    }
}

TEST_CASE("a package that is cut anywhere after its format number is refused as cut",
          "[addons][package]") {
    const HostilePackageBuilder whole = HostilePackageBuilder::stableExample();
    const std::vector<u8> bytes = whole.build().bytes;
    CHECK(readIndex(bytes, bytes.size()).refusal == std::nullopt);
    for (usize cut = 10; cut < bytes.size(); ++cut) {
        CAPTURE(cut);
        const Refusal refusal = readIndex(std::span(bytes).first(cut), cut).refusal;
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::ContainerTruncated);
        CHECK(refusal->values.at(0) == integer(static_cast<s64>(cut)));
    }
}

TEST_CASE("an index that claims many parts asks for no memory for them", "[addons][package]") {
    const HostilePackage package = withPart(kStages).claimPartCount(256).build();
    const CheckedBytesProxy window(package.bytes);
    const PartIndexBuilder builder(package.bytes.size(),
                                   PackageHeader{.partCount = 256, .indexBytes = 38});
    PackagePartTable table;
    test::AllocationLedgerObserver ledger;
    const bool refused = builder.build(window, table).has_value();
    const test::AllocationAccount account = ledger.finish();
    CHECK(refused);
    CHECK(account.largestRequest < 1'024);
    CHECK(account.stillLive == 0);
}

TEST_CASE("a refused index leaves the caller's table as it was", "[addons][package]") {
    const HostilePackage package = withPart(kStages).build();
    const PackagePartTable before{.parts = {{.name = "shared/old.json"}}};
    PackagePartTable table = before;
    const PackageHeader header{.partCount = 2, .indexBytes = 38};
    const CheckedBytesProxy window(package.bytes);
    CHECK(PartIndexBuilder(57, header).build(window, table).has_value());
    CHECK(table == before);
    CHECK_FALSE(PartIndexBuilder(58, header).build(window, table).has_value());
    CHECK(table.parts.size() == 2);
}

TEST_CASE("a header that no header reader gives is a fault of the caller", "[addons][package]") {
    const HostilePackage package = withPart(kStages).build();
    const CheckedBytesProxy window(package.bytes);
    PackagePartTable table;
    CHECK_THROWS_AS(PartIndexBuilder(58, {.partCount = 2, .indexBytes = 43}).build(window, table),
                    CheckedAccessError);
    CHECK_THROWS_AS(PartIndexBuilder(58, {.partCount = 0, .indexBytes = 0}).build(window, table),
                    std::out_of_range);
}
