#include <array>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::ScriptedSourceProxy;

TEST_CASE("a source without a script gives its bytes and counts what it is asked",
          "[addons][package]") {
    const std::array<u8, 5> bytes{1, 2, 3, 4, 5};
    ScriptedSourceProxy source(bytes);
    std::array<u8, 3> window{};

    CHECK(source.fileBytes() == SourceByteCount{.bytes = 5});
    CHECK(source.read(window) == SourceByteCount{.bytes = 3});
    CHECK(window == std::array<u8, 3>{1, 2, 3});
    CHECK(source.read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == std::array<u8, 3>{4, 5, 3});
    CHECK(source.read(window) == SourceByteCount{.bytes = 0});
    CHECK(source.lengthsAsked() == 1);
    CHECK(source.readsAsked() == 3);
}

TEST_CASE("a source follows its script and goes on afterwards", "[addons][package]") {
    const std::array<u8, 4> bytes{1, 2, 3, 4};
    std::array<u8, 1> window{};

    CHECK(ScriptedSourceProxy(bytes).claimFileBytes(9).fileBytes() == SourceByteCount{.bytes = 9});
    CHECK(ScriptedSourceProxy(bytes).refuseLength(13).fileBytes() ==
          SourceByteCount{.systemError = 13});

    ScriptedSourceProxy source(bytes);
    source.refuseRead(2, 5).claimReadBytes(3, 70);
    CHECK(source.read(window) == SourceByteCount{.bytes = 1});
    CHECK(source.read(window) == SourceByteCount{.systemError = 5});
    CHECK(source.read(window) == SourceByteCount{.bytes = 70});
    CHECK(source.read(window) == SourceByteCount{.bytes = 1});
    CHECK(window.front() == 4);
}
