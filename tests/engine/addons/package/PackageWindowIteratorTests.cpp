#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::PlainIdentity;
using test::PlainIdentityBuilder;
using test::ScriptedSourceProxy;

namespace {

using Bytes = std::vector<u8>;
using Refusal = std::optional<PackageRefusal>;

constexpr usize kChunk = 65'536;
constexpr u64 kNoLimit = std::numeric_limits<u64>::max();
constexpr s32 kReadError = 5;

Bytes bytesOfUnlikeChunks(usize count) {
    Bytes bytes;
    bytes.reserve(count);
    for (usize place = 0; place < count; ++place) {
        bytes.push_back(static_cast<u8>(place + (place / kChunk)));
    }
    return bytes;
}

std::span<const u8> startOf(const Bytes& bytes, usize count) {
    return std::span(bytes).first(count);
}

PackageId idOf(std::span<const u8> bytes) {
    return PackageId{.bytes = PlainIdentityBuilder(bytes).build().id};
}

PackageId otherThan(PackageId id) {
    id.bytes.back() ^= 1U;
    return id;
}

Refusal unreadable(s32 systemError) {
    return PackageRefusal{
        .code = AddonCode::FileUnreadable,
        .stage = IntakeStage::S0,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = systemError}}};
}

Refusal changed(u64 expected, u64 found) {
    return PackageRefusal{
        .code = AddonCode::FileChanged,
        .stage = IntakeStage::S0,
        .values = {RefusalValue::ofInteger(expected), RefusalValue::ofInteger(found)}};
}

Refusal otherIdentity(const PackageId& expected, const PackageId& found) {
    return PackageRefusal{
        .code = AddonCode::FileIdentity,
        .stage = IntakeStage::S7,
        .values = {RefusalValue{.form = RefusalValueForm::Text, .text = packageIdText(expected)},
                   RefusalValue{.form = RefusalValueForm::Text, .text = packageIdText(found)}}};
}

PackageRefusal faultOfTheContent(AddonCode code = AddonCode::ContainerCount) {
    return PackageRefusal{.code = code, .stage = IntakeStage::S1, .place = 10};
}

struct Conclusion {
    Refusal refusal;
    PackageIdentity identity;
};

Conclusion concludeAfterFirst(ScriptedSourceProxy& source, const Refusal& found,
                              const std::optional<PackageId>& expectedId,
                              u64 mostFileBytes = kNoLimit) {
    PackageWindowIterator windows(source, mostFileBytes, expectedId);
    CHECK_FALSE(windows.toFirst().has_value());
    Conclusion conclusion;
    conclusion.refusal = std::move(windows).conclude(found, conclusion.identity);
    return conclusion;
}

Refusal refusalOfWholeRead(ScriptedSourceProxy& source) {
    PackageWindowIterator windows(source, kNoLimit, std::nullopt);
    if (Refusal refusal = windows.toFirst()) {
        CHECK(windows.window().empty());
        return refusal;
    }
    PackageIdentity identity;
    return std::move(windows).conclude(std::nullopt, identity);
}

} // namespace

TEST_CASE("a package is handed out once, front to back, in windows of one chunk",
          "[addons][package]") {
    for (const usize size : {usize{10}, kChunk - 1, kChunk, kChunk + 1, (2 * kChunk) + 7}) {
        CAPTURE(size);
        const Bytes bytes = bytesOfUnlikeChunks(size);
        ScriptedSourceProxy source(bytes);
        PackageWindowIterator windows(source, kNoLimit, std::nullopt);
        CHECK(windows.fileBytes() == size);
        CHECK(windows.window().empty());

        Bytes given;
        for (Refusal refusal = windows.toFirst();; refusal = windows.toNext()) {
            REQUIRE_FALSE(refusal.has_value());
            CHECK(windows.windowPlace() == given.size());
            const CheckedBytesProxy window = windows.window();
            CHECK(window.size() == std::min(kChunk, size - given.size()));
            window.appendTo(given, 0, window.size());
            if (!windows.hasNext()) {
                break;
            }
        }
        CHECK(given == bytes);
        CHECK(source.lengthsAsked() == 1);
        CHECK(source.readsAsked() == (size + kChunk - 1) / kChunk);
    }
}

TEST_CASE("every byte is hashed wherever the reader stopped looking", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks((2 * kChunk) + 7);
    const PlainIdentity plain = PlainIdentityBuilder(bytes).build();
    Bytes plainTable;
    for (const std::array<u8, 32>& hash : plain.chunkHashes) {
        plainTable.insert(plainTable.end(), hash.begin(), hash.end());
    }
    for (const usize looked : {usize{1}, usize{2}, usize{3}}) {
        CAPTURE(looked);
        PackageMemoryAdapter source(bytes);
        PackageWindowIterator windows(source, kNoLimit, PackageId{.bytes = plain.id});
        CHECK_FALSE(windows.toFirst().has_value());
        for (usize window = 1; window < looked; ++window) {
            CHECK_FALSE(windows.toNext().has_value());
        }
        PackageIdentity identity;
        const Refusal concluded = std::move(windows).conclude(std::nullopt, identity);
        CHECK_FALSE(concluded.has_value());
        CHECK(identity.id.bytes == plain.id);
        CHECK(identity.chunkTable.hashes == plainTable);
    }
}

TEST_CASE("no window follows the last one", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(kChunk);
    PackageMemoryAdapter source(bytes);
    PackageWindowIterator windows(source, kNoLimit, std::nullopt);
    CHECK_FALSE(windows.toFirst().has_value());
    CHECK_THROWS_AS(windows.toNext(), CheckedAccessError);
}

TEST_CASE("a source without a length is unreadable and is not read", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(100);
    ScriptedSourceProxy source(bytes);
    source.refuseLength(2);
    PackageWindowIterator windows(source, kNoLimit, idOf(bytes));
    const Refusal refusal = windows.toFirst();
    CHECK(refusal == unreadable(2));

    PackageIdentity identity;
    const Refusal concluded = std::move(windows).conclude(refusal, identity);
    CHECK(concluded == unreadable(2));
    CHECK(source.readsAsked() == 0);
}

TEST_CASE("a read that fails at any window is unreadable with the system's number",
          "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(kChunk + 1);
    for (const usize failing : {usize{1}, usize{2}, usize{3}}) {
        CAPTURE(failing);
        ScriptedSourceProxy source(bytes);
        source.refuseRead(failing, kReadError);
        CHECK(refusalOfWholeRead(source) == unreadable(kReadError));
        CHECK(source.readsAsked() == failing);
    }
}

TEST_CASE("a file of fewer than ten bytes is too short to be judged", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(10);
    for (const usize size : {usize{0}, usize{1}, usize{9}}) {
        CAPTURE(size);
        ScriptedSourceProxy source(startOf(bytes, size));
        CHECK(
            refusalOfWholeRead(source) ==
            PackageRefusal{.code = AddonCode::ContainerTruncated,
                           .stage = IntakeStage::S0,
                           .values = {RefusalValue::ofInteger(size), RefusalValue::ofInteger(10)}});
        CHECK(source.readsAsked() == 0);
    }
    ScriptedSourceProxy source(bytes);
    CHECK_FALSE(refusalOfWholeRead(source).has_value());
}

TEST_CASE("a file that does not have the length it gave is a changed file", "[addons][package]") {
    struct Lengths {
        usize given = 0;
        usize real = 0;
        usize found = 0;
    };
    constexpr std::array kLengths{
        Lengths{.given = 609, .real = 509, .found = 509},
        Lengths{.given = 609, .real = 0, .found = 0},
        Lengths{.given = 609, .real = 610, .found = 610},
        Lengths{.given = kChunk, .real = kChunk - 1, .found = kChunk - 1},
        Lengths{.given = kChunk, .real = kChunk + 7, .found = kChunk + 7},
        Lengths{.given = kChunk + 1, .real = kChunk, .found = kChunk},
        Lengths{.given = 3 * kChunk, .real = (2 * kChunk) - 5, .found = (2 * kChunk) - 5},
        Lengths{.given = 2 * kChunk, .real = 5 * kChunk, .found = 3 * kChunk}};
    const Bytes bytes = bytesOfUnlikeChunks(5 * kChunk);
    for (const Lengths& lengths : kLengths) {
        CAPTURE(lengths.given, lengths.real);
        ScriptedSourceProxy source(startOf(bytes, lengths.real));
        source.claimFileBytes(lengths.given);
        CHECK(refusalOfWholeRead(source) == changed(lengths.given, lengths.found));
    }
}

TEST_CASE("a source that claims more bytes than the window holds is a changed file",
          "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(2 * kChunk);
    ScriptedSourceProxy source(bytes);
    source.claimReadBytes(1, kChunk + 1);
    CHECK(refusalOfWholeRead(source) == changed(2 * kChunk, kChunk + 1));
}

TEST_CASE("a window that failed is not handed out", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(2 * kChunk);
    ScriptedSourceProxy source(bytes);
    source.refuseRead(2, kReadError);
    PackageWindowIterator windows(source, kNoLimit, std::nullopt);
    CHECK_FALSE(windows.toFirst().has_value());
    CHECK(windows.window().size() == kChunk);
    CHECK(windows.toNext() == unreadable(kReadError));
    CHECK(windows.window().empty());
}

TEST_CASE("a refusal ends the read when no id is expected", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    ScriptedSourceProxy source(bytes);
    const Conclusion conclusion = concludeAfterFirst(source, faultOfTheContent(), std::nullopt);
    CHECK(conclusion.refusal == faultOfTheContent());
    CHECK(conclusion.identity.chunkTable.hashes.empty());
    CHECK(source.readsAsked() == 1);
}

TEST_CASE("a refusal stands when the file is the expected one", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    ScriptedSourceProxy source(bytes);
    const Conclusion conclusion = concludeAfterFirst(source, faultOfTheContent(), idOf(bytes));
    CHECK(conclusion.refusal == faultOfTheContent());
    CHECK(conclusion.identity.chunkTable.hashes.empty());
    CHECK(source.readsAsked() == 4);
}

TEST_CASE("a refusal is dropped when the file is not the expected one", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    const PackageId found = idOf(bytes);
    ScriptedSourceProxy source(bytes);
    CHECK(concludeAfterFirst(source, faultOfTheContent(), otherThan(found)).refusal ==
          otherIdentity(otherThan(found), found));
}

TEST_CASE("a file that is too short is compared with the expected id as well",
          "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(9);
    for (const usize size : {usize{0}, usize{9}}) {
        CAPTURE(size);
        const std::span<const u8> file = startOf(bytes, size);
        const PackageId own = idOf(file);
        const auto concludedWith = [&](const PackageId& expected) {
            PackageMemoryAdapter source(file);
            PackageWindowIterator windows(source, kNoLimit, expected);
            Refusal refusal = windows.toFirst();
            PackageIdentity identity;
            return std::move(windows).conclude(std::move(refusal), identity);
        };
        const Refusal shortFile = concludedWith(own);
        REQUIRE(shortFile.has_value());
        CHECK(shortFile->code == AddonCode::ContainerTruncated);
        CHECK(concludedWith(otherThan(own)) == otherIdentity(otherThan(own), own));
    }
}

TEST_CASE("all 32 bytes of the expected id are compared", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(100);
    const PackageId found = idOf(bytes);
    for (usize place = 0; place < found.bytes.size(); ++place) {
        CAPTURE(place);
        PackageId expected = found;
        expected.bytes.at(place) ^= 0x10U;
        ScriptedSourceProxy source(bytes);
        const Conclusion conclusion = concludeAfterFirst(source, std::nullopt, expected);
        CHECK(conclusion.refusal == otherIdentity(expected, found));
        CHECK(conclusion.identity.chunkTable.hashes.empty());
    }
}

TEST_CASE("a source that fails after another refusal gives the result", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    for (const usize failing : {usize{2}, usize{4}}) {
        CAPTURE(failing);
        ScriptedSourceProxy source(bytes);
        source.refuseRead(failing, kReadError);
        CHECK(concludeAfterFirst(source, faultOfTheContent(), idOf(bytes)).refusal ==
              unreadable(kReadError));
        CHECK(source.readsAsked() == failing);
    }
    ScriptedSourceProxy shrunk(startOf(bytes, 2 * kChunk));
    shrunk.claimFileBytes(3 * kChunk);
    CHECK(concludeAfterFirst(shrunk, faultOfTheContent(), idOf(bytes)).refusal ==
          changed(3 * kChunk, 2 * kChunk));
}

TEST_CASE("a source that failed is not read again, even with an expected id", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    for (const Refusal& refusal : {unreadable(kReadError), changed(3 * kChunk, 7)}) {
        ScriptedSourceProxy source(bytes);
        CHECK(concludeAfterFirst(source, refusal, otherThan(idOf(bytes))).refusal == refusal);
        CHECK(source.readsAsked() == 1);
    }
}

TEST_CASE("a file above the limit is never read to its end", "[addons][package]") {
    using enum AddonCode;
    const Bytes bytes = bytesOfUnlikeChunks(3 * kChunk);
    const PackageId other = otherThan(idOf(bytes));
    for (const AddonCode code : {FileTooLarge, ContainerMagic, ContainerFormat}) {
        ScriptedSourceProxy source(bytes);
        const PackageRefusal found = faultOfTheContent(code);
        CHECK(concludeAfterFirst(source, found, other, bytes.size() - 1).refusal == found);
        CHECK(source.readsAsked() == 1);
    }
    ScriptedSourceProxy source(bytes);
    CHECK(concludeAfterFirst(source, faultOfTheContent(ContainerMagic), other, bytes.size())
              .refusal == otherIdentity(other, idOf(bytes)));
}

TEST_CASE("a length that is only claimed asks for one window of memory", "[addons][package]") {
    const Bytes bytes = bytesOfUnlikeChunks(31);
    for (const u64 claimed : {u64{268'435'456}, kNoLimit}) {
        CAPTURE(claimed);
        ScriptedSourceProxy source(bytes);
        source.claimFileBytes(claimed);

        test::AllocationLedgerObserver ledger;
        PackageWindowIterator windows(source, kNoLimit, std::nullopt);
        const Refusal refusal = windows.toFirst();
        const test::AllocationAccount account = ledger.finish();

        CHECK(refusal == changed(claimed, 31));
        CHECK(account.totalRequested < 2 * kChunk);
    }
}
