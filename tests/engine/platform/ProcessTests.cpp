#include <charconv>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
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
/** How much longer than it is asked a wait may take on a loaded machine. */
constexpr std::chrono::milliseconds kWaitSlack{750};
constexpr std::chrono::milliseconds kClockTick{16};
// A short wait, slack and all, ends well before a lingering probe does.
static_assert(kShortWait + kWaitSlack < kProbeLinger);
/** How often a test looks for the probe's report. */
constexpr std::chrono::milliseconds kReportPoll{25};
/** What a report gives for a line it does not have, which no probe writes as a value. */
constexpr std::string_view kNoLine = "<no such line>";

/** The probe, where the build that made these tests put it. */
std::filesystem::path probe() {
    std::filesystem::path path = paths::fromUtf8(GDL_PROCESS_PROBE);
    return path.make_preferred();
}

/** `file`, once the marker's words are written to it. */
std::filesystem::path writtenMarker(std::filesystem::path file) {
    writeTextFile(file, "marker");
    return file;
}

#ifdef _WIN32
/** A handle on `file` that this process's programs could inherit. */
HANDLE inheritableHandle(const std::filesystem::path& file) {
    SECURITY_ATTRIBUTES inherited{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                  .lpSecurityDescriptor = nullptr,
                                  .bInheritHandle = TRUE};
    return CreateFileW(file.c_str(), GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherited,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}
#endif

/** A file this process holds open through a handle (Windows) or descriptor (Linux) that its
 * programs could inherit, so that a probe can tell whether it was passed on. */
class InheritableMarker {
public:
    explicit InheritableMarker(std::filesystem::path file)
        : m_path(writtenMarker(std::move(file))),
#ifdef _WIN32
          m_handle(inheritableHandle(m_path))
#else
          // No O_CLOEXEC: every child may have it.
          m_descriptor(::open(m_path.c_str(), O_RDONLY))
#endif
    {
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
    HANDLE m_handle;
#else
    int m_descriptor;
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
    argv.reserve(words.size() + 1);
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
        "plain", "two words", "", "say \"hi\"", "tab\there", "ends\\", "ends\\\\", R"(\"quoted\")",
        R"(a\\"b)",
        // Arguments that need quotes, with backslashes before the closing quote and inside.
        R"(two words\)", R"(a b\\)", R"(c:\some dir\x)",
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
    const auto waited = std::chrono::steady_clock::now() - asked;
    CHECK(waited >= kShortWait - kClockTick);
    CHECK(waited < kShortWait + kWaitSlack);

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
#ifdef _WIN32
    // A file that is no program would be run by the command interpreter, which reads arguments by
    // rules of its own: it is never started.
    const auto script = folder / "run.Bat";
    writeTextFile(script, "@exit 0\r\n");
    const auto batch = process::startDetached(
        {.executable = script, .arguments = {"a & b"}, .workingDirectory = folder});
    REQUIRE_FALSE(batch.has_value());
    CHECK(batch.error().find(paths::utf8(script)) != std::string::npos);
    CHECK(batch.error().find("program") != std::string::npos);
#endif
}

TEST_CASE("letting a detached program go never ends it", "[platform][process]") {
    const auto folder = test::scratchDirectory("process-let-go");
    const InheritableMarker marker(folder / "marker.txt");
    u32 id = 0;
#ifdef _WIN32
    HANDLE watched = nullptr;
#endif
    {
        const process::DetachedProcess lingering = started(probeProgram(folder, "linger", marker));
        reportIn(folder); // it is staying for kProbeLinger now
        id = lingering.id();
#ifdef _WIN32
        watched = OpenProcess(SYNCHRONIZE, FALSE, id);
        REQUIRE(watched != nullptr);
#endif
    }
#ifdef _WIN32
    CHECK(WaitForSingleObject(watched, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(watched, static_cast<DWORD>(kProbeWait.count())) == WAIT_OBJECT_0);
    CloseHandle(watched);
#else
    // Still this process's child, which it now reaps itself.
    int status = 0;
    CHECK(waitpid(static_cast<pid_t>(id), &status, WNOHANG) == 0);
    CHECK(waitpid(static_cast<pid_t>(id), &status, 0) == static_cast<pid_t>(id));
#endif
}

#ifdef _WIN32
/** A job object of the test's own, letting its processes break away from it or not; every process
 * still in it ends when it closes, so that none outlives the test. */
class TestJob {
public:
    explicit TestJob(bool breakaway) : m_job(CreateJobObjectW(nullptr, nullptr)) {
        REQUIRE(m_job != nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | (breakaway ? JOB_OBJECT_LIMIT_BREAKAWAY_OK : 0);
        REQUIRE(SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits,
                                        sizeof(limits)) != FALSE);
    }
    ~TestJob() { CloseHandle(m_job); }
    GDL_NON_COPYABLE_NON_MOVABLE(TestJob);

    /** Starts `program` inside the job, with no window, and waits for it to end. The probe's
     * arguments here hold no quote and end in no backslash, so each is simply quoted. */
    void runInside(const process::DetachedProgram& program) const {
        std::wstring line = L"\"" + program.executable.native() + L"\"";
        for (const std::string& argument : program.arguments) {
            line += L" \"" + paths::fromUtf8(argument).native() + L"\"";
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        REQUIRE(CreateProcessW(program.executable.c_str(), line.data(), nullptr, nullptr, FALSE,
                               CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                               &child) != FALSE);
        const bool assigned = AssignProcessToJobObject(m_job, child.hProcess) != FALSE;
        ResumeThread(child.hThread);
        WaitForSingleObject(child.hProcess, static_cast<DWORD>(kProbeWait.count()));
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        REQUIRE(assigned);
    }

    /** Whether the process `id` runs in the job. */
    bool holds(u32 id) const {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        REQUIRE(process != nullptr);
        BOOL inside = FALSE;
        const bool asked = IsProcessInJob(process, m_job, &inside) != FALSE;
        CloseHandle(process);
        REQUIRE(asked);
        return inside != FALSE;
    }

private:
    HANDLE m_job;
};

/** The id `text` gives, or nothing. */
std::optional<u32> idIn(std::string_view text) {
    u32 id = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return id;
}

TEST_CASE("a detached program leaves its starter's job, or starts in one that keeps it",
          "[platform][process]") {
    const auto folder = test::scratchDirectory("process-job");
    const InheritableMarker marker(folder / "marker.txt");
    BOOL ownJob = FALSE;
    REQUIRE(IsProcessInJob(GetCurrentProcess(), nullptr, &ownJob) != FALSE);
    for (const bool breakaway : {false, true}) {
        INFO("the job lets its processes break away: " << breakaway);
        const auto starterFolder = folder / (breakaway ? "starter-free" : "starter-held");
        const auto startedFolder = folder / (breakaway ? "started-free" : "started-held");
        std::filesystem::create_directories(starterFolder);
        std::filesystem::create_directories(startedFolder);
        // The probe starts another, lingering, as the game starts its launcher.
        auto starter = probeProgram(starterFolder, "start", marker);
        const auto lingering = probeProgram(startedFolder, "linger", marker);
        starter.arguments.push_back(paths::utf8(lingering.executable));
        starter.arguments.insert(starter.arguments.end(), lingering.arguments.begin(),
                                 lingering.arguments.end());
        const TestJob job(breakaway);
        job.runInside(starter);
        const ProbeReport report = reportIn(starterFolder);
        INFO("refused: " << report.fact("refused"));
        const std::optional<u32> id = idIn(report.fact("started"));
        REQUIRE(id.has_value());
        reportIn(startedFolder);
        if (!breakaway) {
            // A job that forbids breaking away is tried again inside: the start is never lost.
            CHECK(job.holds(*id));
        } else if (ownJob == FALSE) {
            CHECK_FALSE(job.holds(*id));
        } else {
            WARN("this process runs in a job of its own, which may keep its programs in it");
        }
        const HANDLE watched = OpenProcess(SYNCHRONIZE, FALSE, *id);
        if (watched != nullptr) {
            WaitForSingleObject(watched, static_cast<DWORD>(kProbeWait.count()));
            CloseHandle(watched);
        }
    }
}
#endif

TEST_CASE("currentId is this process's id", "[platform][process]") {
    CHECK(static_cast<s64>(process::currentId()) == test::processId());
}

} // namespace
