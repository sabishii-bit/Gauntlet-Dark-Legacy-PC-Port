#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/core/Types.h"

using namespace gdl;

TEST_CASE("two ids are equal only if all 32 bytes are", "[addons][package]") {
    PackageId id;
    id.bytes.fill(0xa5);
    PackageId other = id;
    CHECK(other == id);
    CHECK(id.bytes.size() == 32);
    for (u8& byte : other.bytes) {
        byte ^= 1U;
        CHECK_FALSE(other == id);
        byte ^= 1U;
    }
    CHECK(other == id);
}

TEST_CASE("two chunk tables are equal only if every hash is", "[addons][package]") {
    const PackageChunkTable table{.hashes = std::vector<u8>(64, 0xa5)};
    PackageChunkTable other = table;
    CHECK(other == table);
    other.hashes.back() ^= 1U;
    CHECK_FALSE(other == table);
    CHECK_FALSE(PackageChunkTable{.hashes = std::vector<u8>(32, 0xa5)} == table);
}
