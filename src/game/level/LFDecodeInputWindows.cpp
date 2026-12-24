#include "game/level/LFDecodeInput.h"

#include <bit>
#include <stdexcept>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace gdl::game {

bool isolateLFDecoder(int /*argc*/, char** /*argv*/) {
    DWORD isolated = 0;
    DWORD size = 0;
    BOOL job = FALSE;
    if ((IsProcessInJob(GetCurrentProcess(), nullptr, &job) == 0) || (job == 0) ||
        (GetTokenInformation(GetCurrentProcessToken(), TokenIsAppContainer, &isolated,
                             sizeof(isolated), &size) == 0) || (isolated == 0u)) {
        return false;
    }
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    return true;
}

std::vector<u8> readLFInput(std::uintptr_t handle) {
    auto* const file = std::bit_cast<HANDLE>(handle);
    LARGE_INTEGER length{};
    if (GetFileType(file) != FILE_TYPE_DISK || (GetFileSizeEx(file, &length) == 0) ||
        length.QuadPart <= 0 || length.QuadPart > 512LL * 1024 * 1024) {
        throw std::runtime_error("Decoder input size");
    }
    std::vector<u8> bytes(static_cast<usize>(length.QuadPart));
    DWORD got = 0;
    if ((ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) == 0) ||
        got != bytes.size()) {
        throw std::runtime_error("Decoder input truncated");
    }
    return bytes;
}

}
