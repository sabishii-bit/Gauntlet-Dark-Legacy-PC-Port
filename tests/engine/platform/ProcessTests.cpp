#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

#include "TestSupport.h"

#ifndef GDL_PROCESS_PROBE
#define GDL_PROCESS_PROBE ""
#endif

namespace {

using namespace gdl;

/** How long a test waits for the probe's report, and for a probe that ends at once to end. */
constexpr std::chrono::milliseconds kProbeWait{10'000};
/** How long a probe asked to linger stays, as ProcessProbe.cpp has it. */
constexpr std::chrono::milliseconds kProbeLinger{2'000};
/** A wait well inside a lingering probe's stay. */
constexpr std::chrono::milliseconds kShortWait{250};
/** How often a test looks for the probe's report. */
constexpr std::chrono::milliseconds kReportPoll{25};
/** What a report gives for a line it does not have, which no probe writes as a value. */
constexpr std::string_view kNoLine = "<no such line>";

/** The probe, where the build that made these tests put it. */
std::filesystem::path probe() {
    std::filesystem::path path = paths::fromUtf8(GDL_PROCESS_PROBE);
    return path.make_preferred();
}

/** A file this process holds open through a handle (Windows) or descriptor (Linux) that its
 * programs could inherit, so that a probe can tell whether it was passed on. */
class InheritableMarker {
public:
    explicit InheritableMarker(std::filesystem::path file) : m_path(std::move(file)) {
        writeTextFile(m_path, "marker");
#ifdef _WIN32
        SECURITY_ATTRIBUTES inherited{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                      .lpSecurityDescriptor = nullptr,
                                      .bInheritHandle = TRUE};
        m_handle = CreateFileW(m_path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherited,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        m_descriptor = ::open(m_path.c_str(), O_RDONLY); // no O_CLOEXEC: every child may have it
#endif
    }
    ~InheritableMarker() {
#ifdef _WIN32
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
        }
#else
        if (m_descriptor >= 0) {
            ::close(m_descriptor);
        }
#endif
    }
    GDL_NON_COPYABLE_NON_MOVABLE(InheritableMarker);

    const std::filesystem::path& path() const { return m_path; }
    /** Whether the file is held open. */
    bool held() const {
#ifdef _WIN32
        return m_handle != INVALID_HANDLE_VALUE;
#else
        return m_descriptor >= 0;
#endif
    }
    /** The handle's or descriptor's number, as a probe is told it. */
    std::string number() const {
#ifdef _WIN32
        return std::to_string(HandleToULong(m_handle));
#else
        return std::to_string(m_descriptor);
#endif
    }

private:
    std::filesystem::path m_path;
#ifdef _WIN32
    HANDLE m_handle = INVALID_HANDLE_VALUE;
#else
    int m_descriptor = -1;
#endif
};

/** The probe reporting into `folder` and ending as `mode` says (`now` or `linger`), told of
 * `marker`; it starts in `folder` too. */
process::DetachedProgram probeProgram(const std::filesystem::path& folder, std::string_view mode,
                                      const InheritableMarker& marker) {
    return {.executable = probe(),
            .arguments = {paths::utf8(folder / "report.txt"), std::string(mode),
                          paths::utf8(marker.path()), marker.number()},
            .workingDirectory = folder};
}

/** What a probe reported of itself. */
struct ProbeReport {
    std::string pid;
    std::filesystem::path workingDirectory;
    std::vector<std::string> arguments; ///< every argument after its own name, in order
    std::vector<std::pair<std::string, std::string>> facts; ///< every other line, as key and value

    /** The value of the line `key` names, or kNoLine. */
    std::string fact(std::string_view key) const {
        for (const auto& [name, value] : facts) {
            if (name == key) {
                return value;
            }
        }
        return std::string(kNoLine);
    }
};

/** The report of the probe that reports into `folder`, waited for up to kProbeWait. */
ProbeReport reportIn(const std::filesystem::path& folder) {
    const auto path = folder / "report.txt";
    const auto deadline = std::chrono::steady_clock::now() + kProbeWait;
    while (!std::filesystem::exists(path) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(kReportPoll);
    }
    INFO("the probe's report was looked for at " << paths::utf8(path));
    REQUIRE(std::filesystem::is_regular_file(path));
    ProbeReport report;
    const std::string text = readTextFile(path);
    std::string_view rest = text;
    while (!rest.empty()) {
        const usize end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        const usize space = line.find(' ');
        const std::string key(line.substr(0, space));
        const std::string value(space == std::string_view::npos ? std::string_view{}
                                                                : line.substr(space + 1));
        if (key == "arg") {
            report.arguments.push_back(value);
        } else if (key == "pid") {
            report.pid = value;
        } else if (key == "cwd") {
            report.workingDirectory = paths::fromUtf8(value);
        } else {
            report.facts.emplace_back(key, value);
        }
    }
    return report;
}

/** `program`, which the test needs started. */
process::DetachedProcess started(const process::DetachedProgram& program) {
    auto result = process::startDetached(program);
    if (!result.has_value()) {
        FAIL(result.error());
    }
    return std::move(result.value());
}

/** Starts `program` with the system's own call, letting it inherit what this process lets its
 * programs inherit, and waits for it to end: what the probe reports then shows it can see a
 * handle or descriptor passed on. The probe's arguments here hold no quote and end in no
 * backslash, so each is simply quoted. */
bool runInheriting(const process::DetachedProgram& program) {
#ifdef _WIN32
    std::wstring line = L"\"" + program.executable.native() + L"\"";
    for (const std::string& argument : program.arguments) {
        line += L" \"" + paths::fromUtf8(argument).native() + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (CreateProcessW(program.executable.c_str(), line.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child) == FALSE) {
        return false;
    }
    WaitForSingleObject(child.hProcess, static_cast<DWORD>(kProbeWait.count()));
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return true;
#else
    std::vector<std::string> words{program.executable.native()};
    words.insert(words.end(), program.arguments.begin(), program.arguments.end());
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);
    pid_t child = 0;
    if (posix_spawn(&child, program.executable.c_str(), nullptr, nullptr, argv.data(), environ) !=
        0) {
        return false;
    }
    int status = 0;
    waitpid(child, &status, 0);
    return true;
#endif
}

TEST_CASE("a detached program is given every argument whole", "[platform][process]") {
    const auto folder = test::scratchDirectory("process-arguments");
    const InheritableMarker marker(folder / "marker.txt");
    auto program = probeProgram(folder, "now", marker);
    const std::vector<std::string> given{
        "plain",
        "two words",
        "",
        "say \"hi\"",
        "tab\there",
        "ends\\",
        "ends\\\\",
        R"(\"quoted\")",
        R"(a\\"b)",
        "s\xC3\xA4v\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC", // "sävé 日本"
        "\xF0\x9F\x99\x82",                            // beyond the 16-bit plane
    };
    program.arguments.insert(program.arguments.end(), given.begin(), given.end());
    process::DetachedProcess child = started(program);

    const ProbeReport report = reportIn(folder);
    CHECK(report.arguments == program.arguments);
    CHECK(report.pid == std::to_string(child.id()));
    CHECK(child.endedWithin(kProbeWait));
}

TEST_CASE("a detached program starts in the folder it is given", "[platform][process]") {
    const auto folder = test::scratchDirectory("process-folder");
    const auto working = folder / paths::fromUtf8("w\xC3\xB6rk \xE7\x9B\xAE\xE5\xBD\x95");
    std::filesystem::create_directory(working);
    const InheritableMarker marker(folder / "marker.txt");
    auto program = probeProgram(folder, "now", marker);
    program.workingDirectory = working;
    process::DetachedProcess child = started(program);

    const ProbeReport report = reportIn(folder);
    INFO("the probe started in " << paths::utf8(report.workingDirectory));
    CHECK(std::filesystem::equivalent(report.workingDirectory, working));
    CHECK(child.endedWithin(kProbeWait));
}

TEST_CASE("a detached program inherits nothing past the standard streams", "[platform][process]") {
    const auto folder = test::scratchDirectory("process-inherits");
    const InheritableMarker marker(folder / "marker.txt");
    REQUIRE(marker.held());
    process::DetachedProcess child = started(probeProgram(folder, "now", marker));

    const ProbeReport report = reportIn(folder);
    CHECK(report.fact("inherited") == "no");
#ifndef _WIN32
    CHECK(report.fact("descriptors") == "none");
#endif
    CHECK(child.endedWithin(kProbeWait));
}

TEST_CASE("the probe sees a handle or descriptor its starter passes on", "[platform][process]") {
    const auto folder = test::scratchDirectory("process-passed-on");
    const InheritableMarker marker(folder / "marker.txt");
    REQUIRE(marker.held());
    REQUIRE(runInheriting(probeProgram(folder, "now", marker)));

    const ProbeReport report = reportIn(folder);
    CHECK(report.fact("inherited") == "yes");
#ifndef _WIN32
    CHECK(report.fact("descriptors") != "none");
#endif
}

TEST_CASE("a detached program has no console window and leads a session of its own",
          "[platform][process]") {
    const auto folder = test::scratchDirectory("process-console");
    const InheritableMarker marker(folder / "marker.txt");
    process::DetachedProcess child = started(probeProgram(folder, "now", marker));

    const ProbeReport report = reportIn(folder);
#ifdef _WIN32
    CHECK(report.fact("console") == "none");
#else
    CHECK(report.fact("session") == report.pid);
#endif
    CHECK(child.endedWithin(kProbeWait));
}

TEST_CASE("endedWithin tells a program's end and waits no longer than it is asked",
          "[platform][process]") {
    const auto quickFolder = test::scratchDirectory("process-ends-now");
    const InheritableMarker quickMarker(quickFolder / "marker.txt");
    process::DetachedProcess quick = started(probeProgram(quickFolder, "now", quickMarker));
    CHECK(quick.endedWithin(kProbeWait));
    CHECK(quick.endedWithin(std::chrono::milliseconds{0}));

    const auto lingerFolder = test::scratchDirectory("process-lingers");
    const InheritableMarker lingerMarker(lingerFolder / "marker.txt");
    process::DetachedProcess lingering =
        started(probeProgram(lingerFolder, "linger", lingerMarker));
    reportIn(lingerFolder); // it is staying for kProbeLinger now
    const auto asked = std::chrono::steady_clock::now();
    CHECK_FALSE(lingering.endedWithin(kShortWait));
    CHECK(std::chrono::steady_clock::now() - asked < kProbeLinger);

    const u32 lingeringId = lingering.id();
    quick = std::move(lingering);
    CHECK(quick.id() == lingeringId);
    CHECK(quick.endedWithin(kProbeWait));
}

TEST_CASE("a program that cannot be started is refused with words that name it",
          "[platform][process]") {
    const auto folder = test::scratchDirectory("process-refused");
    const auto missing = folder / "nothing-here" / "processprobe.exe";
    const auto absent = process::startDetached(
        {.executable = missing, .arguments = {"now"}, .workingDirectory = folder});
    REQUIRE_FALSE(absent.has_value());
    INFO(absent.error());
    CHECK(absent.error().find(paths::utf8(missing)) != std::string::npos);
    CHECK(absent.error().size() > paths::utf8(missing).size());

    const auto nowhere = process::startDetached(
        {.executable = probe(), .arguments = {}, .workingDirectory = folder / "nothing-here"});
    REQUIRE_FALSE(nowhere.has_value());
    CHECK(nowhere.error().find(paths::utf8(probe())) != std::string::npos);

    const auto relative = process::startDetached({.executable = probe().filename(),
                                                  .arguments = {},
                                                  .workingDirectory = probe().parent_path()});
    REQUIRE_FALSE(relative.has_value());
    CHECK(relative.error().find("absolute") != std::string::npos);
}

TEST_CASE("currentId is this process's id", "[platform][process]") {
    CHECK(static_cast<s64>(process::currentId()) == test::processId());
}

} // namespace
