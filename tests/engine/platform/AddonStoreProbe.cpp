#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <csignal>

#include <fcntl.h>
#include <sys/file.h>
#endif

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"
#include "engine/platform/StoreProbeFacade.h"

namespace {

using namespace gdl;

constexpr int kFailedExit = 1;
constexpr int kUsageExit = 2;
constexpr int kLimitExit = 3;
constexpr usize kWordCount = 5;

struct ProbeOrder {
    std::filesystem::path program;
    std::filesystem::path lockFile;
    std::filesystem::path answerFile;
    std::filesystem::path wordFile;
    std::chrono::seconds lifeLimit{};
};

std::optional<ProbeOrder> orderIn(std::span<char*> given) {
    const std::vector<std::string_view> words(given.begin(), given.end());
    if (words.size() != kWordCount) {
        return std::nullopt;
    }
    s64 seconds = 0;
    const std::string_view limit = words.back();
    const auto [end, error] = std::from_chars(limit.data(), limit.data() + limit.size(), seconds);
    if (error != std::errc{} || end != limit.data() + limit.size()) {
        return std::nullopt;
    }
    return ProbeOrder{.program = paths::fromUtf8(words[0]),
                      .lockFile = paths::fromUtf8(words[1]),
                      .answerFile = paths::fromUtf8(words[2]),
                      .wordFile = paths::fromUtf8(words[3]),
                      .lifeLimit = std::chrono::seconds(seconds)};
}

std::string_view answerFor(FileLockOutcome outcome) {
    switch (outcome) {
    case FileLockOutcome::Taken: return test::kProbeHolds;
    case FileLockOutcome::Held: return test::kProbeIsRefused;
    default: return test::kProbeCannotTell;
    }
}

[[noreturn]] void endWithoutCleanUp() {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), kFailedExit);
#else
    std::raise(SIGKILL);
#endif
    std::abort();
}

bool openToBeInherited(const std::filesystem::path& file) {
#ifdef _WIN32
    SECURITY_ATTRIBUTES inherited{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                  .lpSecurityDescriptor = nullptr,
                                  .bInheritHandle = TRUE};
    return CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, &inherited, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr) != INVALID_HANDLE_VALUE;
#else
    return flock(::open(file.c_str(), O_RDWR), LOCK_EX | LOCK_NB) == 0;
#endif
}

int lend(const ProbeOrder& order) {
    const std::filesystem::path handleFile = order.answerFile.parent_path() / test::kLentHandleFile;
    const std::filesystem::path childAnswer = test::lentTwinOf(order.answerFile);
    writeTextFile(handleFile, "");
    const process::DetachedProgram child{
        .executable = order.program,
        .arguments = {"", paths::utf8(childAnswer), paths::utf8(test::lentTwinOf(order.wordFile)),
                      std::to_string(order.lifeLimit.count())},
        .workingDirectory = {}};
    if (!openToBeInherited(handleFile) || !test::startInheriting(child) ||
        !test::isMetWithin(order.lifeLimit, [&] { return std::filesystem::exists(childAnswer); })) {
        return kFailedExit;
    }
    endWithoutCleanUp();
}

int obey(const ProbeOrder& order, std::optional<HeldFileLock> lock) {
    const std::optional<std::string> word = test::textWithin(order.lifeLimit, order.wordFile);
    if (!word.has_value()) {
        return kLimitExit;
    }
    if (word == test::kProbeDieWord) {
        endWithoutCleanUp();
    }
    if (word == test::kProbeLendWord) {
        return lend(order);
    }
    if (word != test::kProbeReleaseWord) {
        return kUsageExit;
    }
    lock.reset();
    return test::placeWhole(order.answerFile, test::kProbeLetGo) ? 0 : kFailedExit;
}

int run(const ProbeOrder& order) {
    if (order.lockFile.empty()) {
        return test::placeWhole(order.answerFile, test::kProbeWasLent) ? obey(order, std::nullopt)
                                                                       : kFailedExit;
    }
    FileLockAttempt attempt = FileLockAdapter::tryLock(order.lockFile);
    return test::placeWhole(order.answerFile, answerFor(attempt.outcome))
               ? obey(order, std::move(attempt.lock))
               : kFailedExit;
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::optional<ProbeOrder> order = orderIn(std::span(argv, static_cast<usize>(argc)));
        return order.has_value() ? run(*order) : kUsageExit;
    } catch (const std::exception&) {
        return kFailedExit;
    }
}
