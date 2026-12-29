#include <algorithm>
#include <array>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/Sha256.h"
#include "engine/io/checked/Sha256Adapter.h"

using namespace gdl;

namespace {

constexpr usize kManyBytes = 70'000;
constexpr usize kPieceGrowth = 37;

std::vector<u8> manyBytes() {
    std::vector<u8> bytes;
    for (usize place = 0; place < kManyBytes; ++place) {
        bytes.push_back(static_cast<u8>(place % 251));
    }
    return bytes;
}

std::array<u8, 32> engineDigest(std::span<const u8> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

} // namespace

TEST_CASE("the adapter gives the engine's digest", "[io][checked]") {
    Sha256Adapter digest;

    SECTION("of nothing") {
        CHECK(digest.finish() == engineDigest({}));
    }

    SECTION("of a short text") {
        constexpr std::array<u8, 3> kText{'a', 'b', 'c'};
        constexpr std::array<u8, 32> kPublished{0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
                                                0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                                                0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
                                                0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
        digest.update(kText);
        CHECK(digest.finish() == engineDigest(kText));
        CHECK(digest.finish() == kPublished);
    }

    SECTION("of many bytes in uneven pieces") {
        const std::vector<u8> bytes = manyBytes();
        std::span<const u8> rest(bytes);
        for (usize piece = 1; !rest.empty(); piece += kPieceGrowth) {
            const usize count = std::min(piece, rest.size());
            digest.update(rest.first(count));
            rest = rest.subspan(count);
        }
        CHECK(digest.finish() == engineDigest(bytes));
    }

    CHECK(digest.finish() == digest.finish());
}
