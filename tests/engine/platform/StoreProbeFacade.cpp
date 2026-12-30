#include "engine/platform/StoreProbeFacade.h"

#include <exception>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"

#include "TestSupport.h"

#ifndef GDL_STORE_PROBE
#define GDL_STORE_PROBE ""
#endif

namespace gdl::test {

namespace {

std::filesystem::path freshFolder() {
    usize number = 0;
    std::filesystem::path folder;
    do {
        folder = scratchRoot() / ("store-probe-" + std::to_string(number));
        ++number;
    } while (!std::filesystem::create_directory(folder));
    return folder;
}

process::DetachedProcess started(const process::DetachedProgram& program) {
    auto result = process::startDetached(program);
    if (!result.has_value()) {
        FAIL(result.error());
    }
    return std::move(result.value());
}

process::DetachedProgram probeProgram(const std::filesystem::path& lockFile,
                                      const std::filesystem::path& answerFile,
                                      const std::filesystem::path& wordFile,
                                      std::chrono::seconds lifeLimit) {
    std::filesystem::path executable = paths::fromUtf8(GDL_STORE_PROBE);
    return {.executable = executable.make_preferred(),
            .arguments = {paths::utf8(lockFile), paths::utf8(answerFile), paths::utf8(wordFile),
                          std::to_string(lifeLimit.count())},
            .workingDirectory = {}};
}

void say(const std::filesystem::path& file, std::string_view word) {
    INFO("the word '" << word << "' for the probe");
    REQUIRE(placeWhole(file, word));
}

} // namespace

StoreProbeFacade::StoreProbeFacade(const std::filesystem::path& lockFile,
                                   std::chrono::seconds lifeLimit)
    : m_folder(freshFolder()), m_answerFile(m_folder / "answer"), m_wordFile(m_folder / "word"),
      m_process(started(probeProgram(lockFile, m_answerFile, m_wordFile, lifeLimit))) {
    isMetWithin(kProbeWaitLimit,
                [&] { return std::filesystem::exists(m_answerFile) || m_process.endedWithin({}); });
    INFO("the wait for the probe's first answer");
    REQUIRE(std::filesystem::exists(m_answerFile));
    m_firstAnswer = answer();
    REQUIRE(m_firstAnswer != kProbeCannotTell);
}

StoreProbeFacade::~StoreProbeFacade() {
    try {
        endLeftOvers();
    } catch (const std::exception& error) {
        FAIL_CHECK("a probe could not be ended: " << error.what());
    }
}

bool StoreProbeFacade::holds() const {
    return m_firstAnswer == kProbeHolds;
}

void StoreProbeFacade::release() {
    say(m_wordFile, kProbeReleaseWord);
    awaitEnd();
    REQUIRE(answer() == kProbeLetGo);
}

void StoreProbeFacade::die() {
    say(m_wordFile, kProbeDieWord);
    awaitEnd();
    REQUIRE(answer() == m_firstAnswer);
}

void StoreProbeFacade::awaitEnd() {
    INFO("the wait for the probe's end");
    m_ended = m_process.endedWithin(kProbeWaitLimit);
    REQUIRE(m_ended);
}

void StoreProbeFacade::lend() {
    say(m_wordFile, kProbeLendWord);
    awaitEnd();
    INFO("the answer of the child that the probe started");
    REQUIRE(std::filesystem::exists(lentTwinOf(m_answerFile)));
    m_lent = true;
}

bool StoreProbeFacade::lentHandleIsOpen() const {
    return FileLockAdapter::tryLock(lentHandleFile()).outcome == FileLockOutcome::Held;
}

std::filesystem::path StoreProbeFacade::lentHandleFile() const {
    return m_folder / kLentHandleFile;
}

void StoreProbeFacade::releaseLent() {
    say(lentTwinOf(m_wordFile), kProbeReleaseWord);
    INFO("the wait for the end of the probe's child");
    m_lent = !isMetWithin(kProbeWaitLimit, [&] { return !lentHandleIsOpen(); });
    REQUIRE_FALSE(m_lent);
}

std::string StoreProbeFacade::answer() const {
    return textWithin(kProbeWaitLimit, m_answerFile).value_or(std::string());
}

void StoreProbeFacade::endLeftOvers() {
    if (!m_ended) {
        placeWhole(m_wordFile, kProbeReleaseWord);
        CHECK(m_process.endedWithin(kProbeWaitLimit));
    }
    if (m_lent) {
        placeWhole(lentTwinOf(m_wordFile), kProbeReleaseWord);
        CHECK(isMetWithin(kProbeWaitLimit, [&] { return !lentHandleIsOpen(); }));
    }
}

} // namespace gdl::test
