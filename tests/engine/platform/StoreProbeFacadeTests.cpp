#include <chrono>
#include <filesystem>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/StoreProbeFacade.h"

namespace {

using namespace gdl;

FileLockOutcome tried(const std::filesystem::path& file) {
    return FileLockAdapter::tryLock(file).outcome;
}

TEST_CASE("a probe that is let go of ends and gives its lock back", "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-let-go");
    const auto file = scratch.path() / "lock";
    {
        const test::StoreProbeFacade probe(file);
        REQUIRE(probe.holds());
        CHECK(tried(file) == FileLockOutcome::Held);
    }
    CHECK(tried(file) == FileLockOutcome::Taken);
}

TEST_CASE("only one of two probes holds the lock, and each obeys its own word",
          "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-two");
    const auto file = scratch.path() / "lock";
    test::StoreProbeFacade first(file);
    test::StoreProbeFacade second(file);
    CHECK(first.holds());
    CHECK_FALSE(second.holds());
    second.release();
    CHECK(tried(file) == FileLockOutcome::Held);
    first.release();
    CHECK(tried(file) == FileLockOutcome::Taken);
}

TEST_CASE("a probe that nobody speaks to ends by itself", "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-forgotten");
    const auto file = scratch.path() / "lock";
    test::StoreProbeFacade probe(file, std::chrono::seconds{1});
    CHECK(probe.holds());
    probe.awaitEnd();
    CHECK(tried(file) == FileLockOutcome::Taken);
}

TEST_CASE("a child of the probe has what its starter lets it inherit, until it ends",
          "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-lends");
    test::StoreProbeFacade probe(scratch.path() / "lock");
    probe.lend();
    CHECK(probe.lentHandleIsOpen());
    probe.releaseLent();
    CHECK_FALSE(probe.lentHandleIsOpen());
}

TEST_CASE("a probe that is let go of ends the child that it started", "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-leaves-no-child");
    std::filesystem::path handleFile;
    {
        test::StoreProbeFacade probe(scratch.path() / "lock");
        probe.lend();
        handleFile = probe.lentHandleFile();
        REQUIRE(tried(handleFile) == FileLockOutcome::Held);
    }
    CHECK(tried(handleFile) == FileLockOutcome::Taken);
}

TEST_CASE("the files of a probe stand apart from the folder that it locks",
          "[platform][store-probe]") {
    const test::HostileFolderBuilder scratch("probe-apart");
    const auto file = scratch.path() / "lock";
    test::StoreProbeFacade probe(file);
    probe.release();
    CHECK(std::filesystem::remove(file));
    CHECK(std::filesystem::is_empty(scratch.path()));
}

} // namespace
