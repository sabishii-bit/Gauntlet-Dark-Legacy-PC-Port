#include <array>
#include <limits>
#include <optional>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::HostilePackageBuilder;

namespace {

using Refusal = std::optional<PackageRefusal>;

constexpr u64 kNoLimit = std::numeric_limits<u64>::max();

struct FileLengths {
    u64 fileBytes = 0;
    u64 mostFileBytes = kNoLimit;
};

std::vector<u8> headerWith(u16 partCount, u32 indexBytes) {
    return HostilePackageBuilder()
        .claimPartCount(partCount)
        .claimIndexBytes(indexBytes)
        .build()
        .bytes;
}

Refusal refusalOf(std::span<const u8> window, const FileLengths& lengths) {
    PackageHeader header;
    return PackageHeaderBuilder(lengths.fileBytes, lengths.mostFileBytes)
        .build(CheckedBytesProxy(window), header);
}

Refusal truncated(s64 size, s64 needed) {
    return PackageRefusal{
        .code = AddonCode::ContainerTruncated,
        .stage = IntakeStage::S1,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = size},
                   RefusalValue{.form = RefusalValueForm::Integer, .integer = needed}}};
}

Refusal tooLarge(s64 size, s64 limit) {
    return PackageRefusal{
        .code = AddonCode::FileTooLarge,
        .stage = IntakeStage::S1,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = size},
                   RefusalValue{.form = RefusalValueForm::Integer, .integer = limit}}};
}

Refusal atField(AddonCode code, u64 place, s64 found) {
    return PackageRefusal{
        .code = code,
        .stage = IntakeStage::S1,
        .place = place,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = found}}};
}

Refusal otherFormat(s64 found) {
    Refusal refusal = atField(AddonCode::ContainerFormat, 8, found);
    refusal->values.at(1) = RefusalValue{.form = RefusalValueForm::Integer, .integer = 1};
    return refusal;
}

const Refusal kNoPackage =
    PackageRefusal{.code = AddonCode::ContainerMagic, .stage = IntakeStage::S1, .place = 0};

} // namespace

TEST_CASE("a header gives the number of parts and the length of the index", "[addons][package]") {
    constexpr std::array kHeaders{
        PackageHeader{.partCount = 1, .indexBytes = 15},
        PackageHeader{.partCount = 2, .indexBytes = 300},
        PackageHeader{.partCount = 256, .indexBytes = 17'610},
    };
    for (const PackageHeader& expected : kHeaders) {
        CAPTURE(expected.partCount, expected.indexBytes);
        const std::vector<u8> bytes = headerWith(expected.partCount, expected.indexBytes);
        PackageHeader header;
        const u64 fileBytes = u64{16} + expected.indexBytes;
        CHECK_FALSE(PackageHeaderBuilder(fileBytes, fileBytes)
                        .build(CheckedBytesProxy(bytes), header)
                        .has_value());
        CHECK(header == expected);
    }
}

TEST_CASE("a change of any byte of the magic makes a file no package", "[addons][package]") {
    for (usize place = 0; place < 8; ++place) {
        CAPTURE(place);
        std::vector<u8> bytes = headerWith(1, 15);
        bytes.at(place) ^= 0x20;
        CHECK(refusalOf(bytes, {.fileBytes = 31}) == kNoPackage);
    }
}

TEST_CASE("a package of any other format number is refused as that", "[addons][package]") {
    for (const u16 format : {u16{0}, u16{2}, u16{256}, u16{257}, u16{65'535}}) {
        CAPTURE(format);
        const std::vector<u8> bytes = HostilePackageBuilder().format(format).build().bytes;
        CHECK(refusalOf(bytes, {.fileBytes = 31}) == otherFormat(format));
    }
}

TEST_CASE("a file is refused one byte above the limit of the caller", "[addons][package]") {
    const std::vector<u8> bytes = headerWith(1, 15);
    constexpr u64 kMost = PackageLimits::kMostImportedBytes;
    CHECK(refusalOf(bytes, {.fileBytes = kMost, .mostFileBytes = kMost}) == std::nullopt);
    CHECK(refusalOf(bytes, {.fileBytes = kMost + 1, .mostFileBytes = kMost}) ==
          tooLarge(268'435'457, 268'435'456));
    CHECK(refusalOf(bytes, {.fileBytes = kNoLimit, .mostFileBytes = kNoLimit - 1}) ==
          tooLarge(std::numeric_limits<s64>::max(), std::numeric_limits<s64>::max()));
}

TEST_CASE("a file is refused below the length of a header and one record", "[addons][package]") {
    const std::vector<u8> bytes = headerWith(1, 15);
    CHECK(refusalOf(bytes, {.fileBytes = 31}) == std::nullopt);
    CHECK(refusalOf(bytes, {.fileBytes = 30}) == truncated(30, 31));
    CHECK(refusalOf(std::span(bytes).first(10), {.fileBytes = 10}) == truncated(10, 31));
}

TEST_CASE("a part count is refused at 0 and above 256", "[addons][package]") {
    for (const u16 count : {u16{0}, u16{257}, u16{512}, u16{65'535}}) {
        CAPTURE(count);
        CHECK(refusalOf(headerWith(count, 15), {.fileBytes = 1'000}) ==
              atField(AddonCode::ContainerCount, 10, count));
    }
}

TEST_CASE("an index is refused below 15 and above 17,610 bytes", "[addons][package]") {
    for (const u32 size : {0U, 14U, 17'611U, 65'551U, 4'294'967'295U}) {
        CAPTURE(size);
        CHECK(refusalOf(headerWith(1, size), {.fileBytes = 100'000}) ==
              atField(AddonCode::ContainerIndexSize, 12, size));
    }
}

TEST_CASE("an index that reaches past the end of the file is refused", "[addons][package]") {
    CHECK(refusalOf(headerWith(1, 16), {.fileBytes = 31}) == truncated(31, 32));
    CHECK(refusalOf(headerWith(1, 16), {.fileBytes = 32}) == std::nullopt);
    CHECK(refusalOf(headerWith(1, 17'610), {.fileBytes = 17'625}) == truncated(17'625, 17'626));
    CHECK(refusalOf(headerWith(1, 17'610), {.fileBytes = 0x1'0000'0000}) == std::nullopt);
}

TEST_CASE("the first fault of a header wins, the format before every length", "[addons][package]") {
    constexpr std::array<u8, 8> kOtherMagic{'G', 'D', 'L', 'P', 'A', 'C', 'K', 1};
    HostilePackageBuilder broken;
    broken.format(2).claimPartCount(0).claimIndexBytes(14);
    const std::vector<u8> laterFormat = broken.build().bytes;
    const std::vector<u8> noPackage = broken.magic(kOtherMagic).build().bytes;
    CHECK(refusalOf(noPackage, {.fileBytes = 30, .mostFileBytes = 20}) == kNoPackage);
    CHECK(refusalOf(laterFormat, {.fileBytes = 30, .mostFileBytes = 20}) == otherFormat(2));
    CHECK(refusalOf(headerWith(0, 14), {.fileBytes = 30, .mostFileBytes = 20}) == tooLarge(30, 20));
    CHECK(refusalOf(headerWith(0, 14), {.fileBytes = 30}) == truncated(30, 31));
    CHECK(refusalOf(headerWith(0, 14), {.fileBytes = 31}) ==
          atField(AddonCode::ContainerCount, 10, 0));
    CHECK(refusalOf(headerWith(1, 17'611), {.fileBytes = 31}) ==
          atField(AddonCode::ContainerIndexSize, 12, 17'611));
}

TEST_CASE("a refused header leaves the caller's header as it was and asks for no memory",
          "[addons][package]") {
    constexpr PackageHeader kBefore{.partCount = 3, .indexBytes = 99};
    const std::vector<u8> bytes = headerWith(1, 16);
    const CheckedBytesProxy window(bytes);
    const PackageHeaderBuilder builder(31, kNoLimit);
    PackageHeader header = kBefore;

    test::AllocationLedgerObserver plainLedger;
    const PackageRefusal plain;
    const test::AllocationAccount plainAccount = plainLedger.finish();
    test::AllocationLedgerObserver ledger;
    const bool refused = builder.build(window, header).has_value();
    const test::AllocationAccount account = ledger.finish();

    CHECK(plain.code == AddonCode::End);
    CHECK(refused);
    CHECK(header == kBefore);
    CHECK(account.totalRequested <= 4 * plainAccount.totalRequested);
}

TEST_CASE("a window that is too short for the header is a fault of the caller",
          "[addons][package]") {
    const std::vector<u8> bytes = headerWith(1, 15);
    CHECK_THROWS_AS(refusalOf(std::span(bytes).first(9), {.fileBytes = 31}), CheckedAccessError);
    CHECK_THROWS_AS(refusalOf(std::span(bytes).first(15), {.fileBytes = 31}), CheckedAccessError);
}
