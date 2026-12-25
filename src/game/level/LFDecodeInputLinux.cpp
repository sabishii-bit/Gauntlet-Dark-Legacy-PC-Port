#include "game/level/LFDecodeInput.h"

#include <array>
#include <span>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <fcntl.h>
#include <functional>
#include <iterator>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace gdl::game {
namespace {

// Supply every prctl argument at the kernel ABI width, including unused zeroes.
bool setControl(int option, unsigned long value, const sock_fprog* filter = nullptr) {
    return std::invoke(::prctl, option, value, filter, 0UL, 0UL) == 0;
}

bool limit(int resource, rlim_t value) {
    const rlimit bounds{value, value};
    return setrlimit(resource, &bounds) == 0;
}

// No path operations, writes, networking, process creation or executable mappings.
// The ABI check also excludes alternative syscall tables on multi-ABI hosts.
bool restrictCalls() {
#if defined(__x86_64__) || defined(__aarch64__)
#if defined(__x86_64__)
    constexpr auto kArch = AUDIT_ARCH_X86_64;
#else
    constexpr auto kArch = AUDIT_ARCH_AARCH64;
#endif
#define GDL_LF_ALLOW(name) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##name, 0, 1), \
                       BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    auto rules = std::to_array<sock_filter>({
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, kArch, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        GDL_LF_ALLOW(read), GDL_LF_ALLOW(lseek), GDL_LF_ALLOW(close), GDL_LF_ALLOW(brk),
        GDL_LF_ALLOW(munmap), GDL_LF_ALLOW(mremap), GDL_LF_ALLOW(madvise), GDL_LF_ALLOW(futex),
        GDL_LF_ALLOW(clock_gettime), GDL_LF_ALLOW(rt_sigreturn), GDL_LF_ALLOW(exit), GDL_LF_ALLOW(exit_group),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mprotect, 4, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mmap, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[3])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, MAP_ANONYMOUS, 0, 2),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    });
#undef GDL_LF_ALLOW
    const sock_fprog program{static_cast<unsigned short>(rules.size()), rules.data()};
    return setControl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program);
#else
    return false;
#endif
}
}

bool isolateLFDecoder(int argc, char** argv) {
    if (!setControl(PR_SET_PDEATHSIG, SIGKILL) || getppid() == 1 ||
        !setControl(PR_SET_DUMPABLE, 0) || !setControl(PR_SET_NO_NEW_PRIVS, 1) ||
        !limit(RLIMIT_CORE, 0) || !limit(RLIMIT_FSIZE, 0) ||
        !limit(RLIMIT_AS, 1024ULL * 1024 * 1024) || !limit(RLIMIT_CPU, 30)) {
        return false;
    }
    int next = 3;
    const std::span args{argv, static_cast<usize>(argc)};
    for (const auto* arg : args.subspan(3)) {
        if (std::string_view(arg) == "0") {
            continue;
        }
        struct stat st{};
        const int flags = std::invoke(::fcntl, next, F_GETFL);
        if (arg != std::to_string(next) || fstat(next, &st) != 0 || !S_ISREG(st.st_mode) ||
            flags < 0 || (flags & O_ACCMODE) != O_RDONLY) {
            return false;
        }
        ++next;
    }
    return close_range(0U, 2U, 0) == 0 &&
           close_range(static_cast<unsigned>(next), ~0U, 0) == 0 && restrictCalls();
}

std::vector<u8> readLFInput(std::uintptr_t handle) {
    if (handle < 3 || handle > 255) {
        throw std::runtime_error("Decoder input descriptor");
    }
    const auto fd = static_cast<int>(handle);
    const auto length = lseek(fd, 0, SEEK_END);
    if (length <= 0 || length > 512LL * 1024 * 1024 || lseek(fd, 0, SEEK_SET) != 0) {
        throw std::runtime_error("Decoder input size");
    }
    std::vector<u8> bytes(static_cast<usize>(length));
    for (usize offset = 0; offset < bytes.size();) {
        const auto count = read(fd, std::span{bytes}.subspan(offset).data(), bytes.size() - offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            throw std::runtime_error("Decoder input truncated");
        }
        offset += static_cast<usize>(count);
    }
    return bytes;
}

}
