#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Log.h"

#include "LogCapture.h"

namespace {

using namespace gdl;

TEST_CASE("every log level formats and writes without throwing", "[core][log]") {
    REQUIRE_NOTHROW(log::trace("trace {}", 1));
    REQUIRE_NOTHROW(log::info("info {} {}", "two", 2.5));
    REQUIRE_NOTHROW(log::warn("warn {:>4}", "x"));
    REQUIRE_NOTHROW(log::error("error {}", true));
    REQUIRE_NOTHROW(log::write(log::Level::Info, ""));
}

TEST_CASE("log levels are ordered by severity", "[core][log]") {
    STATIC_REQUIRE(log::Level::Trace < log::Level::Info);
    STATIC_REQUIRE(log::Level::Info < log::Level::Warn);
    STATIC_REQUIRE(log::Level::Warn < log::Level::Error);
}

TEST_CASE("the log splits its levels between the two streams until told otherwise", "[core][log]") {
    const std::string errors = test::errorTextWhile([] {
        log::trace("a split trace");
        log::info("a split piece of information");
        log::warn("a split warning");
        log::error("a split error");
    });
    CHECK_FALSE(errors.contains("a split trace"));
    CHECK_FALSE(errors.contains("a split piece of information"));
    CHECK(errors.contains("a split warning"));
    CHECK(errors.contains("a split error"));
}

TEST_CASE("the log sends every level to the error stream when told to", "[core][log]") {
    const std::string errors = test::errorTextWhile([] {
        log::setRoute(log::Route::ErrorStream);
        log::trace("a routed trace");
        log::info("a routed piece of information");
        log::warn("a routed warning");
        log::error("a routed error");
        log::setRoute(log::Route::Split);
        log::info("information after the route is set back");
        log::warn("a warning after the route is set back");
    });
    CHECK(errors.contains("a routed trace"));
    CHECK(errors.contains("a routed piece of information"));
    CHECK(errors.contains("a routed warning"));
    CHECK(errors.contains("a routed error"));
    CHECK_FALSE(errors.contains("information after the route is set back"));
    CHECK(errors.contains("a warning after the route is set back"));
}

} // namespace
