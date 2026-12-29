#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/Sha256.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/io/checked/Sha256Adapter.h"

using namespace gdl;

namespace {

constexpr usize kLargest = std::numeric_limits<usize>::max();
constexpr std::array<u8, 16> kKnownBytes{0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                                         0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};

struct Accessor {
    std::string_view name;
    usize width;
    u64 (*read)(const CheckedBytesProxy& view, usize offset);
    u64 first;
    u64 last;
};

constexpr std::array kAccessors{
    Accessor{.name = "u8At",
             .width = 1,
             .read = [](const CheckedBytesProxy& view, usize offset) -> u64 {
                 return view.u8At(offset);
             },
             .first = 0x10,
             .last = 0x1F},
    Accessor{.name = "u16LeAt",
             .width = 2,
             .read = [](const CheckedBytesProxy& view, usize offset) -> u64 {
                 return view.u16LeAt(offset);
             },
             .first = 0x1110,
             .last = 0x1F1E},
    Accessor{.name = "u32LeAt",
             .width = 4,
             .read = [](const CheckedBytesProxy& view, usize offset) -> u64 {
                 return view.u32LeAt(offset);
             },
             .first = 0x13121110,
             .last = 0x1F1E1D1C},
    Accessor{.name = "u32BeAt",
             .width = 4,
             .read = [](const CheckedBytesProxy& view, usize offset) -> u64 {
                 return view.u32BeAt(offset);
             },
             .first = 0x10111213,
             .last = 0x1C1D1E1F},
    Accessor{.name = "u64BeAt",
             .width = 8,
             .read = [](const CheckedBytesProxy& view, usize offset) -> u64 {
                 return view.u64BeAt(offset);
             },
             .first = 0x1011121314151617,
             .last = 0x18191A1B1C1D1E1F}};

struct RangeRequest {
    usize offset;
    usize count;
};

constexpr std::array kAllowedRanges{RangeRequest{.offset = 0, .count = 16},
                                    RangeRequest{.offset = 15, .count = 1},
                                    RangeRequest{.offset = 16, .count = 0}};

constexpr std::array kRefusedRanges{RangeRequest{.offset = 0, .count = 17},
                                    RangeRequest{.offset = 1, .count = 16},
                                    RangeRequest{.offset = 17, .count = 0},
                                    RangeRequest{.offset = kLargest, .count = 1},
                                    RangeRequest{.offset = 1, .count = kLargest},
                                    RangeRequest{.offset = 0, .count = kLargest},
                                    RangeRequest{.offset = kLargest, .count = kLargest}};

template <typename Access> std::optional<AccessFault> faultOf(const Access& access) {
    try {
        access();
    } catch (const CheckedAccessError& error) {
        return error.fault();
    }
    return std::nullopt;
}

std::array<u8, 32> engineDigest(std::span<const u8> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

template <typename View>
concept GivesAWayToItsBytes =
    requires(const View& view) { view.data(); } || requires(const View& view) { view.begin(); } ||
    requires(const View& view) { view.end(); } || requires(const View& view) { view[usize{0}]; };

} // namespace

TEST_CASE("every accessor reads its exact value at the first and the last place", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    REQUIRE(view.size() == kKnownBytes.size());
    CHECK_FALSE(view.empty());
    for (const Accessor& accessor : kAccessors) {
        CAPTURE(accessor.name);
        CHECK(accessor.read(view, 0) == accessor.first);
        CHECK(accessor.read(view, view.size() - accessor.width) == accessor.last);
    }
}

TEST_CASE("every accessor refuses one place too far", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    for (const Accessor& accessor : kAccessors) {
        const usize lastPlace = view.size() - accessor.width;
        for (const usize offset : {lastPlace + 1, view.size(), kLargest}) {
            CAPTURE(accessor.name, offset);
            CHECK(faultOf([&] { accessor.read(view, offset); }) == AccessFault::Range);
        }
    }
}

TEST_CASE("a range is refused before it wraps", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    for (const auto& [offset, count] : kAllowedRanges) {
        CAPTURE(offset, count);
        const auto wanted = std::span(kKnownBytes).subspan(offset, count);
        CHECK(view.slice(offset, count).size() == count);
        std::vector<u8> copied;
        view.appendTo(copied, offset, count);
        CHECK(std::ranges::equal(copied, wanted));
        Sha256Adapter digest;
        view.feed(digest, offset, count);
        CHECK(digest.finish() == engineDigest(wanted));
    }
    for (const auto& [offset, count] : kRefusedRanges) {
        CAPTURE(offset, count);
        std::vector<u8> copied;
        Sha256Adapter digest;
        CHECK(faultOf([&] { view.slice(offset, count); }) == AccessFault::Range);
        CHECK(faultOf([&] { view.appendTo(copied, offset, count); }) == AccessFault::Range);
        CHECK(faultOf([&] { view.feed(digest, offset, count); }) == AccessFault::Range);
    }
}

TEST_CASE("a refused copy or hash leaves its target as it was", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    const std::vector<u8> before{0xA0, 0xB0};
    std::vector<u8> target = before;
    CHECK(faultOf([&] { view.appendTo(target, 1, 16); }) == AccessFault::Range);
    CHECK(target == before);
    view.appendTo(target, 14, 2);
    CHECK(target == std::vector<u8>{0xA0, 0xB0, 0x1E, 0x1F});

    Sha256Adapter digest;
    CHECK(faultOf([&] { view.feed(digest, 1, 16); }) == AccessFault::Range);
    CHECK(digest.finish() == Sha256Adapter{}.finish());
}

TEST_CASE("hashing in two pieces equals hashing at once", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    Sha256Adapter digest;
    view.feed(digest, 0, 5);
    view.feed(digest, 5, 11);
    CHECK(digest.finish() == engineDigest(kKnownBytes));
}

TEST_CASE("an empty view gives nothing", "[io][checked]") {
    const CheckedBytesProxy view(std::span<const u8>{});
    CHECK(view.empty());
    for (const Accessor& accessor : kAccessors) {
        CAPTURE(accessor.name);
        CHECK(faultOf([&] { accessor.read(view, 0); }) == AccessFault::Range);
    }
    CHECK(view.slice(0, 0).empty());
    CHECK(faultOf([&] { view.slice(0, 1); }) == AccessFault::Range);
}

TEST_CASE("a prefix is compared whole", "[io][checked]") {
    const CheckedBytesProxy view(kKnownBytes);
    CHECK(view.startsWith("\x10\x11\x12\x13"));
    CHECK_FALSE(view.startsWith("\x20\x11\x12\x13"));
    CHECK_FALSE(view.startsWith("\x10\x11\x12\x23"));
    CHECK(view.startsWith("\x10\x11\x12\x13\x14\x15\x16\x17\x18\x19\x1A\x1B\x1C\x1D\x1E\x1F"));
    CHECK(view.startsWith(""));
    CHECK(faultOf([&] {
              view.startsWith(
                  "\x10\x11\x12\x13\x14\x15\x16\x17\x18\x19\x1A\x1B\x1C\x1D\x1E\x1F\x20");
          }) == AccessFault::Range);

    constexpr std::array<u8, 4> kHighBytes{0x89, 0x50, 0x4E, 0x47};
    CHECK(CheckedBytesProxy(kHighBytes).startsWith("\x89PNG"));
}

TEST_CASE("a slice of a slice stays inside", "[io][checked]") {
    const CheckedBytesProxy outer = CheckedBytesProxy(kKnownBytes).slice(4, 8);
    const CheckedBytesProxy inner = outer.slice(2, 4);
    REQUIRE(inner.size() == 4);
    CHECK(inner.u8At(0) == 0x16);
    CHECK(inner.u8At(3) == 0x19);
    CHECK(faultOf([&] { inner.u8At(4); }) == AccessFault::Range);
    CHECK(faultOf([&] { inner.u32LeAt(1); }) == AccessFault::Range);
    CHECK(faultOf([&] { inner.slice(0, 5); }) == AccessFault::Range);
    CHECK(faultOf([&] { outer.slice(2, 7); }) == AccessFault::Range);
}

TEST_CASE("a view gives away no way to its bytes", "[io][checked]") {
    STATIC_REQUIRE(GivesAWayToItsBytes<std::span<const u8>>);
    STATIC_REQUIRE_FALSE(GivesAWayToItsBytes<CheckedBytesProxy>);
    STATIC_REQUIRE_FALSE(std::is_constructible_v<std::span<const u8>, CheckedBytesProxy>);
    STATIC_REQUIRE_FALSE(std::is_convertible_v<CheckedBytesProxy, std::span<const u8>>);
    STATIC_REQUIRE(std::is_constructible_v<CheckedBytesProxy, const std::vector<u8>&>);
    STATIC_REQUIRE_FALSE(std::is_constructible_v<CheckedBytesProxy, std::vector<u8>>);
}
