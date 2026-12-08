#include "engine/platform/Process.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <string>
#include <system_error>
#include <utility>

#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#ifdef _WIN32
#include <string_view>

#include <windows.h> // IWYU pragma: keep

#include "engine/core/Log.h"
#else
#include <cerrno>
#include <filesystem>
#include <thread>
#include <vector>

#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "engine/core/SpecialMembers.h"
#endif

namespace gdl::process {

namespace {

/** What a refused start says: the program, and the system's words for why. */
std::string refusal(const DetachedProgram& program, int code) {
    return std::format("could not start {}: {} ({})", paths::utf8(program.executable),
                       std::system_category().message(code), code);
}

/** What a start named by a relative path is refused with: where it would lead differs between
 * the systems, one reading it from this process's folder and the other from the program's. */
std::string notAbsolute(const DetachedProgram& program) {
    return std::format("could not start {}: the program is not named by an absolute path",
                       paths::utf8(program.executable));
}

/** The longest wait handed to the system: one short of the value Windows reads as no limit. */
constexpr s64 kLongestWait = 0xFFFF'FFFE;

#ifdef _WIN32

/** In a process group of its own and without a console window. */
constexpr DWORD kDetachedFlags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
/** Out of the job this process runs in, so that the job's end does not end the program. */
constexpr DWORD kBreakawayFlag = CREATE_BREAKAWAY_FROM_JOB;
/** What a start is refused with when this process's job forbids its programs to break away
 * from it: the start is then tried again inside the job. */
constexpr DWORD kRetryWithoutBreakaway = ERROR_ACCESS_DENIED;
static_assert(kLongestWait == INFINITE - 1);
/** What makes CommandLineToArgvW split or unquote an argument written bare. */
constexpr std::wstring_view kNeedsQuotes = L" \t\n\v\"";
/** The name ending of the one kind of file a start runs: a program. */
constexpr std::wstring_view kProgramExtension = L".exe";

/** Whether `executable` names a program, by its extension as Windows compares names. */
bool namesProgram(const std::filesystem::path& executable) {
    const std::wstring extension = executable.extension().native();
    return CompareStringOrdinal(extension.c_str(), static_cast<int>(extension.size()),
                                kProgramExtension.data(),
                                static_cast<int>(kProgramExtension.size()), TRUE) == CSTR_EQUAL;
}

/** What a start of a file that is no program is refused with. */
std::string notAProgram(const DetachedProgram& program) {
    return std::format("could not start {}: only a program, an .exe file, is started",
                       paths::utf8(program.executable));
}

/** Appends `argument` to `line` as CommandLineToArgvW reads one back whole: bare when nothing in
 * it would split or unquote it, else in quotes, with each quote escaped and the backslashes
 * before a quote or the closing quote doubled. */
void appendArgument(std::wstring& line, std::wstring_view argument) {
    if (!argument.empty() && argument.find_first_of(kNeedsQuotes) == std::wstring_view::npos) {
        line += argument;
        return;
    }
    line += L'"';
    usize backslashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            line.append((backslashes * 2) + 1, L'\\');
        } else {
            line.append(backslashes, L'\\');
        }
        backslashes = 0;
        line += c;
    }
    line.append(backslashes * 2, L'\\');
    line += L'"';
}

/** The command line `program` starts with, its own name first; throws std::system_error when an
 * argument is not UTF-8. The name is a path, which holds no quote, so it is quoted as it is. */
std::wstring commandLine(const DetachedProgram& program) {
    std::wstring line = L"\"" + program.executable.native() + L"\"";
    for (const std::string& argument : program.arguments) {
        line += L' ';
        appendArgument(line, paths::fromUtf8(argument).native());
    }
    return line;
}

#else

/** How often a wait asks whether the program has ended. */
constexpr std::chrono::milliseconds kEndPollInterval{25};
/** The first descriptor past the three standard streams, from which a start closes them all. */
constexpr int kFirstUnsharedDescriptor = 3;

/** Whether the child `id` has ended, reaping it when it has. A child the system no longer knows
 * has ended too: it was reaped elsewhere. */
bool reapedNow(u32 id) {
    int status = 0;
    const pid_t answered = waitpid(static_cast<pid_t>(id), &status, WNOHANG);
    return answered == static_cast<pid_t>(id) || (answered < 0 && errno != EINTR);
}

/** posix_spawn's file actions and attributes for a detached start, released as they go. */
class SpawnSettings {
public:
    SpawnSettings()
        : m_actionsMade(posix_spawn_file_actions_init(&m_actions) == 0),
          m_attributesMade(posix_spawnattr_init(&m_attributes) == 0) {}
    ~SpawnSettings() {
        if (m_actionsMade) {
            posix_spawn_file_actions_destroy(&m_actions);
        }
        if (m_attributesMade) {
            posix_spawnattr_destroy(&m_attributes);
        }
    }
    GDL_NON_COPYABLE_NON_MOVABLE(SpawnSettings);

    /** Asks for a session of the program's own, every descriptor past the standard three closed,
     * and `directory` as its working folder (empty: this process's); gives the first error. */
    int detach(const std::filesystem::path& directory) {
        if (!m_actionsMade || !m_attributesMade) {
            return ENOMEM;
        }
        int error = posix_spawnattr_setflags(&m_attributes, static_cast<s16>(POSIX_SPAWN_SETSID));
        if (error == 0) {
            error = posix_spawn_file_actions_addclosefrom_np(&m_actions, kFirstUnsharedDescriptor);
        }
        if (error == 0 && !directory.empty()) {
            error = posix_spawn_file_actions_addchdir_np(&m_actions, directory.c_str());
        }
        return error;
    }

    const posix_spawn_file_actions_t* actions() const { return &m_actions; }
    const posix_spawnattr_t* attributes() const { return &m_attributes; }

private:
    posix_spawn_file_actions_t m_actions{};
    posix_spawnattr_t m_attributes{};
    bool m_actionsMade = false;
    bool m_attributesMade = false;
};

#endif

} // namespace

DetachedProcess::DetachedProcess(DetachedProcess&& other) noexcept
    : m_id(std::exchange(other.m_id, 0)), m_handle(std::exchange(other.m_handle, nullptr)),
      m_ended(std::exchange(other.m_ended, true)) {}

DetachedProcess& DetachedProcess::operator=(DetachedProcess&& other) noexcept {
    if (this != &other) {
        release();
        m_id = std::exchange(other.m_id, 0);
        m_handle = std::exchange(other.m_handle, nullptr);
        m_ended = std::exchange(other.m_ended, true);
    }
    return *this;
}

DetachedProcess::~DetachedProcess() {
    release();
}

#ifdef _WIN32

void DetachedProcess::release() noexcept {
    if (m_handle != nullptr) {
        CloseHandle(m_handle);
        m_handle = nullptr;
    }
}

bool DetachedProcess::endedWithin(std::chrono::milliseconds wait) {
    if (!m_ended) {
        const auto limit = static_cast<DWORD>(std::clamp<s64>(wait.count(), 0, kLongestWait));
        m_ended = WaitForSingleObject(m_handle, limit) == WAIT_OBJECT_0;
    }
    return m_ended;
}

bool DetachedProcess::allowForeground() {
    if (m_handle == nullptr) {
        return false;
    }
    if (AllowSetForegroundWindow(m_id) != FALSE) {
        return true;
    }
    const auto refused = static_cast<int>(GetLastError());
    log::info("process {} may not take the foreground: {}", m_id,
              std::system_category().message(refused));
    return false;
}

Expected<DetachedProcess, std::string> startDetached(const DetachedProgram& program) {
    if (!program.executable.is_absolute()) {
        return Unexpected(notAbsolute(program));
    }
    if (!namesProgram(program.executable)) {
        return Unexpected(notAProgram(program));
    }
    std::wstring line;
    try {
        line = commandLine(program);
    } catch (const std::system_error& error) {
        return Unexpected(std::format("could not start {}: an argument is not UTF-8 ({})",
                                      paths::utf8(program.executable), error.what()));
    }
    const wchar_t* directory =
        program.workingDirectory.empty() ? nullptr : program.workingDirectory.c_str();
    PROCESS_INFORMATION started{};
    const auto create = [&](DWORD flags) -> DWORD {
        // The system may write into the command line, so each try is given a fresh copy.
        std::wstring writable = line;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (CreateProcessW(program.executable.c_str(), writable.data(), nullptr, nullptr, FALSE,
                           flags, nullptr, directory, &startup, &started) != FALSE) {
            return ERROR_SUCCESS;
        }
        return GetLastError();
    };
    DWORD error = create(kDetachedFlags | kBreakawayFlag);
    if (error == kRetryWithoutBreakaway) {
        error = create(kDetachedFlags);
    }
    if (error != ERROR_SUCCESS) {
        return Unexpected(refusal(program, static_cast<int>(error)));
    }
    CloseHandle(started.hThread);
    return DetachedProcess(started.dwProcessId, started.hProcess);
}

u32 currentId() {
    return GetCurrentProcessId();
}

#else

void DetachedProcess::release() noexcept {
    if (!m_ended) {
        m_ended = reapedNow(m_id);
    }
}

bool DetachedProcess::endedWithin(std::chrono::milliseconds wait) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds{std::clamp<s64>(wait.count(), 0, kLongestWait)};
    while (!m_ended) {
        m_ended = reapedNow(m_id);
        const auto now = std::chrono::steady_clock::now();
        if (m_ended || now >= deadline) {
            break;
        }
        std::this_thread::sleep_for(
            std::min<std::chrono::steady_clock::duration>(kEndPollInterval, deadline - now));
    }
    return m_ended;
}

bool DetachedProcess::allowForeground() {
    // A program here has no foreground right for another to be handed, and holds no handle.
    return m_handle != nullptr;
}

Expected<DetachedProcess, std::string> startDetached(const DetachedProgram& program) {
    if (!program.executable.is_absolute()) {
        return Unexpected(notAbsolute(program));
    }
    SpawnSettings settings;
    if (const int error = settings.detach(program.workingDirectory); error != 0) {
        return Unexpected(refusal(program, error));
    }
    std::vector<std::string> words{program.executable.native()};
    words.insert(words.end(), program.arguments.begin(), program.arguments.end());
    std::vector<char*> argv;
    argv.reserve(words.size() + 1);
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);
    pid_t id = 0;
    const int error = posix_spawn(&id, program.executable.c_str(), settings.actions(),
                                  settings.attributes(), argv.data(), environ);
    if (error != 0) {
        return Unexpected(refusal(program, error));
    }
    return DetachedProcess(static_cast<u32>(id), nullptr);
}

u32 currentId() {
    return static_cast<u32>(getpid());
}

#endif

} // namespace gdl::process
