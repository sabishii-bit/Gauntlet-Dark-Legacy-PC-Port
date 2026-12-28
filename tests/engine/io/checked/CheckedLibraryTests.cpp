#include <chrono>
#include <filesystem>
#include <string>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

#include "TestSupport.h"

#ifndef GDL_HARDENING_PROBE
#define GDL_HARDENING_PROBE ""
#endif

namespace {

using namespace gdl;

constexpr std::chrono::milliseconds kProbeWait{10'000};

struct ProbeMarks {
    bool ended = false;
    bool reachedRead = false;
    bool passedRead = false;
};

ProbeMarks marksOfRead(const std::string& kind, const std::string& index) {
    const std::filesystem::path folder = test::scratchDirectory("checked-library");
    auto probe =
        process::startDetached({.executable = paths::fromUtf8(GDL_HARDENING_PROBE).make_preferred(),
                                .arguments = {kind, index, "before", "after"},
                                .workingDirectory = folder});
    REQUIRE(probe.has_value());
    const bool ended = probe.value().endedWithin(kProbeWait);
    return {.ended = ended,
            .reachedRead = std::filesystem::exists(folder / "before"),
            .passedRead = std::filesystem::exists(folder / "after")};
}

} // namespace

TEST_CASE("the checked library stops a read one past the end", "[io][checked]") {
    const std::string kind = GENERATE("span", "vector", "array");
    CAPTURE(kind);
    const ProbeMarks marks = marksOfRead(kind, "4");
    CHECK(marks.ended);
    CHECK(marks.reachedRead);
    CHECK_FALSE(marks.passedRead);
}

TEST_CASE("the checked library lets a read of the last element through", "[io][checked]") {
    const ProbeMarks marks = marksOfRead("none", "3");
    CHECK(marks.ended);
    CHECK(marks.reachedRead);
    CHECK(marks.passedRead);
}
