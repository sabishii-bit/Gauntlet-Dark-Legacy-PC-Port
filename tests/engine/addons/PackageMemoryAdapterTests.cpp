#include <array>
#include <span>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"

using namespace gdl;

TEST_CASE("an image in memory is given out in order and then ends", "[addons][package]") {
    const std::array<u8, 5> image{1, 2, 3, 4, 5};
    PackageMemoryAdapter source(image);
    std::array<u8, 2> window{};

    CHECK(source.read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == std::array<u8, 2>{1, 2});
    CHECK(source.fileBytes() == SourceByteCount{.bytes = 5});
    CHECK(source.read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == std::array<u8, 2>{3, 4});
    CHECK(source.read(window) == SourceByteCount{.bytes = 1});
    CHECK(window == std::array<u8, 2>{5, 4});
    CHECK(source.read(window) == SourceByteCount{.bytes = 0});
    CHECK(source.fileBytes() == SourceByteCount{.bytes = 5});
}

TEST_CASE("an empty image has a length and no bytes", "[addons][package]") {
    PackageMemoryAdapter source(std::span<const u8>{});
    std::array<u8, 2> window{7, 7};

    CHECK(source.fileBytes() == SourceByteCount{.bytes = 0});
    CHECK(source.read(window) == SourceByteCount{.bytes = 0});
    CHECK(window == std::array<u8, 2>{7, 7});
}

TEST_CASE("an image that is given up cannot be a source", "[addons][package]") {
    STATIC_CHECK_FALSE(std::is_constructible_v<PackageMemoryAdapter, std::vector<u8>&&>);
    STATIC_CHECK(std::is_constructible_v<PackageMemoryAdapter, const std::vector<u8>&>);
}
