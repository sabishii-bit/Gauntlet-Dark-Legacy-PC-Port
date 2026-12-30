#pragma once

#include <array>

#ifndef _WIN32
#include <cerrno>
#endif

#include "engine/core/Types.h"

namespace gdl {

enum class RefusalMeaning : u8 { Held, Denied, Full, Gone, Other };

struct RefusalNumber {
    u32 number = 0;
    RefusalMeaning meaning = RefusalMeaning::Other;
};

#ifdef _WIN32
inline constexpr std::array kRefusalNumbers{
    RefusalNumber{.number = 2, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = 3, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = 5, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = 32, .meaning = RefusalMeaning::Held},
    RefusalNumber{.number = 33, .meaning = RefusalMeaning::Held},
    RefusalNumber{.number = 39, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = 112, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = 267, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = 1295, .meaning = RefusalMeaning::Full}};
#else
inline constexpr std::array kRefusalNumbers{
    RefusalNumber{.number = EACCES, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = EDQUOT, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ENOENT, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = ENOSPC, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ENOTDIR, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = EPERM, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = EWOULDBLOCK, .meaning = RefusalMeaning::Held}};
#endif

struct SystemRefusal {
    u32 number = 0;

    constexpr RefusalMeaning meaning() const noexcept {
        for (const RefusalNumber& known : kRefusalNumbers) {
            if (known.number == number) {
                return known.meaning;
            }
        }
        return RefusalMeaning::Other;
    }

    bool operator==(const SystemRefusal&) const = default;
};

} // namespace gdl
