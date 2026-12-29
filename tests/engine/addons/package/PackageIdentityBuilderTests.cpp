#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/Sha256.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::AllocationAccount;
using test::AllocationLedgerObserver;
using test::HostilePackageBuilder;
using test::PlainIdentity;
using test::PlainIdentityBuilder;

namespace {

constexpr usize kChunk = 65'536;
constexpr u64 kGreatestPackage = 268'435'456;
constexpr usize kGreatestTable = 131'072;
constexpr usize kBookkeepingOfTheLibrary = 64;
constexpr std::string_view kEmptyFileId =
    "efa818e9c6c2b92a5b33f5740cb4e091b6d4b0e32ae17d51cce7f5bdfa76662d";
constexpr std::string_view kLanternRoomManifest =
    R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Lantern Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true}]})";

struct KnownPattern {
    usize bytes = 0;
    std::string_view id;
};

constexpr std::array kKnownPatterns{
    KnownPattern{.bytes = 65'535,
                 .id = "a096080eb23fd6c419013ba0c10c06a743e6ac913ef0ff5b64c18146fc03be01"},
    KnownPattern{.bytes = 65'536,
                 .id = "a8b8913ff613fe62ab575c54c1b4b388d7bb224c404141b07222afd45f457d10"},
    KnownPattern{.bytes = 65'537,
                 .id = "335bbbdd28ce72d2ec3b531408f478adcf82943b4873b5d686fad0b58bed4971"},
    KnownPattern{.bytes = 131'071,
                 .id = "1ec4514b13c72f4c1b03557d2338e3d9424688e73c48c9b3cd205bcd338f0fc9"},
    KnownPattern{.bytes = 131'072,
                 .id = "9198a408e3a214babc10c55d94c111e6039a5c7d1d667267234dbee44f232e1c"},
    KnownPattern{.bytes = 131'073,
                 .id = "561a8514886a044c681d5321ba2c0782e317cac14b864f7894695c11d4669d98"},
    KnownPattern{.bytes = 150'000,
                 .id = "29f251b917f4f0f4e2480457ff58eb0629be589a44e1390d7b5a1e41ffc84689"}};

std::vector<u8> pattern(usize count) {
    std::vector<u8> bytes;
    bytes.reserve(count);
    for (usize place = 0; place < count; ++place) {
        bytes.push_back(static_cast<u8>((7 * place) + (place >> 8U)));
    }
    return bytes;
}

std::vector<u8> bytesOfUnlikeChunks(usize count) {
    std::vector<u8> bytes;
    bytes.reserve(count);
    for (usize place = 0; place < count; ++place) {
        bytes.push_back(static_cast<u8>(place + (place / kChunk)));
    }
    return bytes;
}

void takeEveryWindow(PackageIdentityBuilder& builder, std::span<const u8> package) {
    while (!package.empty()) {
        const usize count = std::min(kChunk, package.size());
        builder.takeWindow(CheckedBytesProxy(package.first(count)));
        package = package.subspan(count);
    }
}

PackageIdentity identityOf(std::span<const u8> package) {
    PackageIdentityBuilder builder(package.size());
    takeEveryWindow(builder, package);
    return std::move(builder).build();
}

std::string idTextOf(std::span<const u8> package) {
    return packageIdText(identityOf(package).id);
}

std::vector<u8> tableOf(const PlainIdentity& identity) {
    std::vector<u8> table;
    for (const std::array<u8, 32>& hash : identity.chunkHashes) {
        table.insert(table.end(), hash.begin(), hash.end());
    }
    return table;
}

template <typename Request> std::optional<AccessFault> faultOf(const Request& request) {
    try {
        request();
    } catch (const CheckedAccessError& error) {
        return error.fault();
    }
    return std::nullopt;
}

std::optional<AccessFault> faultOfWindow(PackageIdentityBuilder& builder,
                                         std::span<const u8> window) {
    return faultOf([&] { builder.takeWindow(CheckedBytesProxy(window)); });
}

AllocationAccount memoryFor(PackageIdentityBuilder& builder, std::span<const u8> window) {
    AllocationLedgerObserver ledger;
    builder.takeWindow(CheckedBytesProxy(window));
    return ledger.finish();
}

std::array<u8, 32> portableHash(std::span<const u8> bytes) {
    Sha256 hash(Sha256::Backend::Portable);
    hash.update(bytes);
    return hash.finish();
}

f64 mebibytesASecond(Sha256::Backend backend) {
    constexpr usize kMebibyte = 1'048'576;
    constexpr usize kMebibytes = 2;
    const std::vector<u8> bytes = bytesOfUnlikeChunks(kMebibytes * kMebibyte);
    const auto begin = std::chrono::steady_clock::now();
    for (std::span<const u8> rest(bytes); !rest.empty(); rest = rest.subspan(kChunk)) {
        Sha256 hash(backend);
        hash.update(rest.first(kChunk));
        static_cast<void>(hash.finish());
    }
    const std::chrono::duration<f64> seconds = std::chrono::steady_clock::now() - begin;
    return static_cast<f64>(kMebibytes) / seconds.count();
}

} // namespace

TEST_CASE("the pass gives the known id of each example package", "[addons][package]") {
    const std::vector<u8> stable = HostilePackageBuilder::stableExample().build().bytes;
    CHECK(idTextOf(stable) == "86917591a797a0ae9cf71fe581ea698d6522e5aea7482152d6a81afec7552535");

    const std::vector<u8> draft = HostilePackageBuilder::draftExample().build().bytes;
    CHECK(idTextOf(draft) == "df55a1bd6a57a8c35a77029909fb78121afedf3a001386c1c9942d5d2c934a36");

    const std::vector<u8> lanternRoom =
        HostilePackageBuilder().part("addon.json", kLanternRoomManifest).build().bytes;
    REQUIRE(lanternRoom.size() == 199);
    CHECK(idTextOf(lanternRoom) ==
          "8276b6fb3ffed2658ee5f919564c9727531058c83cdee494ff5ae734a15c260d");
}

TEST_CASE("the pass gives the known id around one and two chunks", "[addons][package]") {
    for (const KnownPattern& known : kKnownPatterns) {
        CAPTURE(known.bytes);
        CHECK(idTextOf(pattern(known.bytes)) == known.id);
    }
}

TEST_CASE("the pass equals the plain formula", "[addons][package]") {
    for (const usize count : {usize{1}, kChunk - 1, kChunk, kChunk + 1, (2 * kChunk) - 1,
                              2 * kChunk, (2 * kChunk) + 1, (5 * kChunk) + 3}) {
        CAPTURE(count);
        const std::vector<u8> bytes = bytesOfUnlikeChunks(count);
        const PackageIdentity identity = identityOf(bytes);
        const PlainIdentity plain = PlainIdentityBuilder(bytes).build();
        CHECK(identity.id.bytes == plain.id);
        CHECK(identity.chunkTable.hashes == tableOf(plain));
        CHECK(identity.chunkTable.hashes.size() == 32 * plain.chunkHashes.size());
    }
}

TEST_CASE("the portable hash gives the same identity", "[addons][package]") {
    constexpr std::string_view kTag = "gdl-addon-v1";
    const std::vector<u8> bytes = bytesOfUnlikeChunks(kChunk + 0x0102);
    const std::span<const u8> package(bytes);
    std::vector<u8> table;
    for (const std::span<const u8> chunk : {package.first(kChunk), package.subspan(kChunk)}) {
        const std::array<u8, 32> hash = portableHash(chunk);
        table.insert(table.end(), hash.begin(), hash.end());
    }
    std::vector<u8> preimage(kTag.begin(), kTag.end());
    preimage.insert(preimage.end(), {0x02, 0x01, 0x01, 0, 0, 0, 0, 0});
    preimage.insert(preimage.end(), table.begin(), table.end());

    const PackageIdentity identity = identityOf(bytes);
    CHECK(identity.chunkTable.hashes == table);
    CHECK(identity.id.bytes == portableHash(preimage));
}

TEST_CASE("a file without a byte has an id and no chunk", "[addons][package]") {
    const PackageIdentity identity = identityOf({});
    CHECK(packageIdText(identity.id) == kEmptyFileId);
    CHECK(identity.chunkTable.hashes.empty());
}

TEST_CASE("a window that is not the next whole chunk is refused", "[addons][package]") {
    const std::vector<u8> bytes = bytesOfUnlikeChunks((2 * kChunk) + 1);
    const std::span<const u8> package(bytes);

    SECTION("before the last chunk") {
        PackageIdentityBuilder builder(kChunk + 3);
        CHECK(faultOfWindow(builder, package.first(kChunk - 1)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(kChunk + 1)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(kChunk + 3)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(3)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, {}) == AccessFault::Range);
    }
    SECTION("as the last chunk") {
        PackageIdentityBuilder builder(kChunk + 3);
        builder.takeWindow(CheckedBytesProxy(package.first(kChunk)));
        CHECK(faultOfWindow(builder, package.first(2)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(4)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(kChunk)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, {}) == AccessFault::Range);
    }
    SECTION("after the last chunk") {
        PackageIdentityBuilder builder(kChunk);
        builder.takeWindow(CheckedBytesProxy(package.first(kChunk)));
        CHECK(faultOfWindow(builder, package.first(1)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, package.first(kChunk)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, {}) == AccessFault::Range);
    }
    SECTION("for a file without a byte") {
        PackageIdentityBuilder builder(0);
        CHECK(faultOfWindow(builder, package.first(1)) == AccessFault::Range);
        CHECK(faultOfWindow(builder, {}) == AccessFault::Range);
    }
}

TEST_CASE("a refused window leaves the pass as it was", "[addons][package]") {
    const std::vector<u8> bytes = bytesOfUnlikeChunks(kChunk + 3);
    const std::span<const u8> package(bytes);
    PackageIdentityBuilder builder(package.size());
    CHECK(faultOfWindow(builder, package.first(3)) == AccessFault::Range);
    builder.takeWindow(CheckedBytesProxy(package.first(kChunk)));
    CHECK(faultOfWindow(builder, package.first(kChunk)) == AccessFault::Range);
    builder.takeWindow(CheckedBytesProxy(package.subspan(kChunk)));
    CHECK(faultOfWindow(builder, package.first(3)) == AccessFault::Range);

    const PackageIdentity identity = std::move(builder).build();
    const PackageIdentity undisturbed = identityOf(bytes);
    CHECK(identity.id == undisturbed.id);
    CHECK(identity.chunkTable == undisturbed.chunkTable);
}

TEST_CASE("an id is given only once every byte was hashed", "[addons][package]") {
    const std::vector<u8> bytes = bytesOfUnlikeChunks(kChunk);
    const auto buildAfter = [&](u64 packageBytes, usize windows) {
        PackageIdentityBuilder builder(packageBytes);
        for (usize window = 0; window < windows; ++window) {
            builder.takeWindow(CheckedBytesProxy(bytes));
        }
        return faultOf([&] { static_cast<void>(std::move(builder).build()); });
    };
    CHECK(buildAfter(1, 0) == AccessFault::Range);
    CHECK(buildAfter(kChunk + 1, 1) == AccessFault::Range);
    CHECK(buildAfter(3 * kChunk, 2) == AccessFault::Range);
    CHECK(buildAfter(2 * kChunk, 2) == std::nullopt);
}

TEST_CASE("a claimed length asks for no memory before the second window", "[addons][package]") {
    const std::vector<u8> chunk = bytesOfUnlikeChunks(kChunk);
    PackageIdentityBuilder builder(kGreatestPackage);
    CHECK(memoryFor(builder, chunk).totalRequested <= 32 + kBookkeepingOfTheLibrary);

    const AllocationAccount second = memoryFor(builder, chunk);
    CHECK(second.largestRequest >= kGreatestTable);
    CHECK(second.largestRequest <= kGreatestTable + kBookkeepingOfTheLibrary);

    CHECK(memoryFor(builder, chunk).requests == 0);
}

TEST_CASE("a length beyond the greatest package has no table", "[addons][package]") {
    const std::vector<u8> chunk = bytesOfUnlikeChunks(kChunk);
    for (const u64 packageBytes : {kGreatestPackage + 1, std::numeric_limits<u64>::max()}) {
        CAPTURE(packageBytes);
        PackageIdentityBuilder builder(packageBytes);
        builder.takeWindow(CheckedBytesProxy(chunk));
        CHECK(faultOfWindow(builder, chunk) == AccessFault::Range);
    }
}

TEST_CASE("an id is written as 64 digits in lower case", "[addons][package]") {
    PackageId id;
    id.bytes.front() = 0x0a;
    id.bytes.back() = 0xf9;
    CHECK(packageIdText(id) == "0a" + std::string(60, '0') + "f9");
}

TEST_CASE("the speed of both hash paths is printed", "[addons][package]") {
    WARN("SHA-256 in chunks of 65,536 bytes, portable path: "
         << mebibytesASecond(Sha256::Backend::Portable) << " MiB a second");
    if (Sha256::hardwareAccelerationAvailable()) {
        WARN("SHA-256 in chunks of 65,536 bytes, accelerated path: "
             << mebibytesASecond(Sha256::Backend::Automatic) << " MiB a second");
    } else {
        WARN("SHA-256: this processor has no accelerated path");
    }
}
