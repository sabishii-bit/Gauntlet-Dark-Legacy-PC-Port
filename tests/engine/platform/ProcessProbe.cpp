// The program the process tests start apart from themselves. It writes a report of what it was
// given and what it inherited, then ends at once or after a while:
//
//     processprobe <report> <now|linger|start> <marker file> <marker handle> [argument...]
//
// The report holds a `key value` line each: `pid`, `cwd`, an `arg` for every argument after the
// program's own name, in order, and `inherited`: whether the marker handle or descriptor, which
// the test opened on the marker file and could have passed on, is open here on that file. On
// Windows it adds `console` (whether a console window shows), elsewhere `descriptors` (those open
// past the standard three, or none) and `session` (the id of the session the probe is in). Asked
// to `start`, it first starts the program its further arguments name, with the rest of them, as
// a detached start, and adds `started` and that program's id, or `refused` and why. The report is
// written beside its name and renamed into place, so a report found is whole; then the probe
// ends, lingering first when asked to.

#include <charconv>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <algorithm>
#include <bit>

// clang-format off
// shellapi.h takes its types from windows.h, so the order stands.
#include <windows.h> // IWYU pragma: keep

#include <shellapi.h>
// clang-format on
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "engine/core/Types.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

namespace {

using namespace gdl;

/** How long a probe asked to linger stays before it ends. */
constexpr std::chrono::milliseconds kProbeLinger{2'000};
/** The arguments the probe needs before the ones it only reports. */
constexpr usize kOwnArguments = 4;
/** What the probe ends with when it is not given its own arguments. */
constexpr int kUsageExit = 2;
/** What the probe ends with when it could not write its report. */
constexpr int kFailedExit = 1;
constexpr std::string_view kLinger = "linger";
constexpr std::string_view kStart = "start";

/** `text` as a whole decimal number, or nothing. */
std::optional<u64> numberIn(std::string_view text) {
    u64 number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return number;
}

/** `all` without its first entry, the program's own name, when it has one. */
template <class T> std::span<T> afterName(std::span<T> all) {
    return all.empty() ? all : all.subspan(1);
}

/** The arguments after the program's own name, as UTF-8. */
std::vector<std::string> arguments([[maybe_unused]] std::span<char*> given) {
    std::vector<std::string> words;
#ifdef _WIN32
    // The narrow ones are in the system's code page; the wide ones carry every character.
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        return words;
    }
    for (const wchar_t* word : afterName(std::span(wide, static_cast<usize>(std::max(count, 0))))) {
        words.push_back(paths::utf8(std::filesystem::path(word)));
    }
    LocalFree(std::bit_cast<HLOCAL>(wide)); // the same handle, without a pointer conversion
#else
    for (const char* word : afterName(given)) {
        words.emplace_back(word);
    }
#endif
    return words;
}

#ifdef _WIN32

/** Whether the handle numbered `handle` is open here on the same file as `marker`. */
bool holdsMarker(const std::filesystem::path& marker, std::string_view handle) {
    const std::optional<u64> number = numberIn(handle);
    if (!number.has_value()) {
        return false;
    }
    const HANDLE own = CreateFileW(marker.c_str(), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (own == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION expected{};
    BY_HANDLE_FILE_INFORMATION found{};
    const bool known = GetFileInformationByHandle(own, &expected) != FALSE;
    CloseHandle(own);
    // A handle's value always fits in 32 bits, so that other processes can be told it.
    const HANDLE given = ULongToHandle(static_cast<unsigned long>(*number));
    return known && GetFileInformationByHandle(given, &found) != FALSE &&
           found.dwVolumeSerialNumber == expected.dwVolumeSerialNumber &&
           found.nFileIndexHigh == expected.nFileIndexHigh &&
           found.nFileIndexLow == expected.nFileIndexLow;
}

/** The lines only Windows reports. */
std::string systemLines() {
    return std::string("console ") + (GetConsoleWindow() == nullptr ? "none" : "window") + "\n";
}

/** This process's id. */
u64 ownId() {
    return GetCurrentProcessId();
}

#else

/** Whether the descriptor numbered `descriptor` is open here on the same file as `marker`. */
bool holdsMarker(const std::filesystem::path& marker, std::string_view descriptor) {
    const std::optional<u64> number = numberIn(descriptor);
    struct stat expected {};
    struct stat found {};
    return number.has_value() && stat(marker.c_str(), &expected) == 0 &&
           fstat(static_cast<int>(*number), &found) == 0 && found.st_dev == expected.st_dev &&
           found.st_ino == expected.st_ino;
}

/** The descriptors open here past the standard three, or `none`. */
std::string openDescriptors() {
    constexpr u64 kLastStandard = 2;
    DIR* folder = opendir("/proc/self/fd");
    if (folder == nullptr) {
        return "unknown";
    }
    const auto own = static_cast<u64>(dirfd(folder));
    std::string listed;
    while (const dirent* entry = readdir(folder)) {
        const std::string_view name = entry->d_name;
        const std::optional<u64> number = numberIn(name);
        if (number.has_value() && *number > kLastStandard && *number != own) {
            listed += (listed.empty() ? "" : " ") + std::string(name);
        }
    }
    closedir(folder);
    return listed.empty() ? "none" : listed;
}

/** The lines only Linux reports, read before the probe opens anything. */
std::string systemLines() {
    return "descriptors " + openDescriptors() + "\nsession " + std::to_string(getsid(0)) + "\n";
}

/** This process's id. */
u64 ownId() {
    return static_cast<u64>(getpid());
}

#endif

/** Starts the program `given` names, with the rest of it as its arguments, as a detached start,
 * and gives the report's line of what came of it. */
std::string startedLine(std::span<const std::string> given) {
    if (given.empty()) {
        return "refused nothing was named to start\n";
    }
    const auto started = process::startDetached(
        {.executable = paths::fromUtf8(given.front()),
         .arguments = std::vector<std::string>(given.begin() + 1, given.end()),
         .workingDirectory = {}});
    if (!started.has_value()) {
        return "refused " + started.error() + "\n";
    }
    return "started " + std::to_string(started.value().id()) + "\n";
}

/** Writes the report and gives how the probe ends. */
int run(const std::vector<std::string>& words) {
    if (words.size() < kOwnArguments) {
        return kUsageExit;
    }
    std::string report = systemLines();
    report += "pid " + std::to_string(ownId()) + "\n";
    report += "cwd " + paths::utf8(std::filesystem::current_path()) + "\n";
    for (const std::string& word : words) {
        report += "arg " + word + "\n";
    }
    const bool inherited = holdsMarker(paths::fromUtf8(words[2]), words[3]);
    report += std::string("inherited ") + (inherited ? "yes" : "no") + "\n";
    if (words[1] == kStart) {
        report += startedLine(std::span(words).subspan(kOwnArguments));
    }

    const std::filesystem::path path = paths::fromUtf8(words[0]);
    std::filesystem::path pending = path;
    pending += ".part";
    {
        std::ofstream out(pending, std::ios::binary);
        out << report;
        if (!out.flush()) {
            return kFailedExit;
        }
    }
    std::filesystem::rename(pending, path);

    if (words[1] == kLinger) {
        std::this_thread::sleep_for(kProbeLinger);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(arguments(std::span(argv, static_cast<usize>(argc))));
    } catch (const std::exception&) {
        return kFailedExit;
    }
}
