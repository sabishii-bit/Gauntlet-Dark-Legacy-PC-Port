#include "game/level/LFDecoder.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "engine/platform/Paths.h"

namespace gdl::game {
namespace fs = std::filesystem;
namespace {

// Duplicate sources above the entire target range so file actions never overwrite
// another source. Missing optional inputs stay zero in argv and consume no fd.
struct Inputs {
    Inputs() = default;
    Inputs(const Inputs&) = delete;
    Inputs& operator=(const Inputs&) = delete;

    posix_spawn_file_actions_t actions{};
    bool initialized = posix_spawn_file_actions_init(&actions) == 0;
    std::vector<int> sources;

    ~Inputs() {
        for (const int fd : sources) {
            close(fd);
        }
        if (initialized) {
            posix_spawn_file_actions_destroy(&actions);
        }
    }

    int add(const fs::path& path) {
        constexpr int kFlags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
        const int fd = std::invoke(::open, path.c_str(), kFlags);
        if (fd < 0) {
            return -1;
        }
        struct stat st{};
        const int copy = fstat(fd, &st) == 0 && S_ISREG(st.st_mode)
                             ? std::invoke(::fcntl, fd, F_DUPFD_CLOEXEC, 256)
                             : -1;
        close(fd);
        if (copy < 0) {
            return -1;
        }
        const auto dest = static_cast<int>(sources.size()) + 3;
        sources.push_back(copy);
        return posix_spawn_file_actions_adddup2(&actions, copy, dest) == 0 ? dest : -1;
    }
};

u64 ticks(timeval t) {
    return static_cast<u64>(t.tv_sec) * 10'000'000 + static_cast<u64>(t.tv_usec) * 10;
}
}

LFDecoder::~LFDecoder() = default;

bool LFDecoder::prepare(const fs::path& /*scratch*/) {
    m_executable = paths::executableDirectory() / "lfdecode";
    struct stat st{};
    return lstat(m_executable.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
           (st.st_mode & (S_ISUID | S_ISGID | S_IWOTH)) == 0 && access(m_executable.c_str(), X_OK) == 0;
}

std::string LFDecoder::run(unsigned role, u32 index, std::span<const fs::path> files,
                           unsigned& result) {
    Inputs inputs;
    if (!inputs.initialized || files.size() > 253) {
        return "Decoder descriptor setup unavailable";
    }
    inputs.sources.reserve(files.size());
    std::vector<std::string> args{"lfdecode", std::to_string(role), std::to_string(index)};
    args.reserve(files.size() + 3);
    for (const auto& file : files) {
        const int fd = file.empty() ? 0 : inputs.add(file);
        if (fd < 0) {
            return "Cannot open a read-only decoder input";
        }
        args.push_back(std::to_string(fd));
    }
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    std::array<char*, 1> env{};
    pid_t pid{};
    if (posix_spawn(&pid, m_executable.c_str(), &inputs.actions, nullptr, argv.data(), env.data()) != 0) {
        return "Restore the executable campaign decoder beside the game";
    }
    int status = 0;
    rusage usage{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (;;) {
        const auto waited = wait4(pid, &status, WNOHANG, &usage);
        if (waited == pid) {
            break;
        }
        if (waited < 0 && errno != EINTR) {
            return "Decoder status unavailable";
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return "Decoder timed out";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const u64 cpu = ticks(usage.ru_utime) + ticks(usage.ru_stime);
    if (cpu > 30ULL * 10'000'000 || cpu > m_remainingCpu) {
        return "Decoder CPU budget exhausted";
    }
    m_remainingCpu -= cpu;
    if (WIFEXITED(status) == 0) {
        return "Campaign decoder stopped by a signal or resource limit";
    }
    result = static_cast<unsigned>(WEXITSTATUS(status));
    return result == 2 ? "Linux decoder isolation unavailable" : "";
}

}
