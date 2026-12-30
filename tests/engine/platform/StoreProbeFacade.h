#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <vector>

#include <spawn.h>
#include <unistd.h>
#endif

#include "engine/core/Error.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

namespace gdl::test {

inline constexpr std::string_view kProbeHolds = "held";
inline constexpr std::string_view kProbeIsRefused = "busy";
inline constexpr std::string_view kProbeCannotTell = "refused";
inline constexpr std::string_view kProbeLetGo = "released";
inline constexpr std::string_view kProbeWasLent = "lent";

inline constexpr std::string_view kProbeReleaseWord = "release";
inline constexpr std::string_view kProbeDieWord = "die";
inline constexpr std::string_view kProbeLendWord = "lend";

inline constexpr std::string_view kLentHandleFile = "lent-handle";

inline constexpr std::chrono::seconds kProbeLifeLimit{120};
inline constexpr std::chrono::seconds kProbeWaitLimit{60};
inline constexpr std::chrono::milliseconds kProbePoll{10};

inline std::filesystem::path lentTwinOf(const std::filesystem::path& file) {
    return file.parent_path() / ("lent-" + paths::utf8(file.filename()));
}

template <class Condition>
bool isMetWithin(std::chrono::milliseconds limit, const Condition& condition) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(kProbePoll);
    }
    return true;
}

inline bool placeWhole(const std::filesystem::path& file, std::string_view text) {
    return isMetWithin(kProbeWaitLimit, [&] {
        try {
            replaceTextFile(file, text);
            return true;
        } catch (const FileError&) {
            return false;
        }
    });
}

inline std::optional<std::string> textWithin(std::chrono::milliseconds limit,
                                             const std::filesystem::path& file) {
    std::optional<std::string> text;
    isMetWithin(limit, [&] {
        try {
            text = readTextFile(file);
        } catch (const FileError&) {
            text.reset();
        }
        return text.has_value();
    });
    return text;
}

inline bool startInheriting(const process::DetachedProgram& program) {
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
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return true;
#else
    std::vector<std::string> words{program.executable.native()};
    words.insert(words.end(), program.arguments.begin(), program.arguments.end());
    std::vector<char*> given;
    given.reserve(words.size() + 1);
    for (std::string& word : words) {
        given.push_back(word.data());
    }
    given.push_back(nullptr);
    pid_t child = 0;
    return posix_spawn(&child, program.executable.c_str(), nullptr, nullptr, given.data(),
                       environ) == 0;
#endif
}

class StoreProbeFacade {
public:
    explicit StoreProbeFacade(const std::filesystem::path& lockFile,
                              std::chrono::seconds lifeLimit = kProbeLifeLimit);
    ~StoreProbeFacade();
    GDL_NON_COPYABLE_NON_MOVABLE(StoreProbeFacade);

    bool holds() const;

    void release();
    void die();
    void awaitEnd();

    void lend();
    bool lentHandleIsOpen() const;
    std::filesystem::path lentHandleFile() const;
    void releaseLent();

private:
    std::string answer() const;
    void endLeftOvers();

    std::filesystem::path m_folder;
    std::filesystem::path m_answerFile;
    std::filesystem::path m_wordFile;
    process::DetachedProcess m_process;
    std::string m_firstAnswer;
    bool m_ended = false;
    bool m_lent = false;
};

} // namespace gdl::test
