#pragma once

#include <filesystem>
#include <span>
#include <string>

#include "engine/core/Types.h"

namespace gdl::game {

/** One isolated process per stage, one aggregate CPU budget per admission. */
class LFDecoder {
public:
    LFDecoder() = default;
    ~LFDecoder();
    LFDecoder(const LFDecoder&) = delete;
    LFDecoder& operator=(const LFDecoder&) = delete;

    bool prepare(const std::filesystem::path& scratch);
    std::string run(unsigned role, u32 index, std::span<const std::filesystem::path> files,
                    unsigned& result);

private:
    std::filesystem::path m_executable;
    u64 m_remainingCpu = 300ULL * 10'000'000;
#ifdef _WIN32
    void* m_sid = nullptr;
    std::wstring m_profile;
#endif
};

}
