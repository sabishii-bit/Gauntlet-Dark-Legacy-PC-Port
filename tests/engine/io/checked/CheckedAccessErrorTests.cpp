#include <exception>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;

TEST_CASE("an access fault keeps its kind", "[io][checked]") {
    STATIC_REQUIRE(std::is_convertible_v<const CheckedAccessError&, const std::exception&>);
    STATIC_REQUIRE(std::is_nothrow_constructible_v<CheckedAccessError, AccessFault>);
    STATIC_REQUIRE_FALSE(std::is_convertible_v<AccessFault, CheckedAccessError>);
    const AccessFault fault =
        GENERATE(AccessFault::Range, AccessFault::StackFull, AccessFault::StackEmpty);
    CAPTURE(static_cast<int>(fault));
    CHECK(CheckedAccessError(fault).fault() == fault);
}
