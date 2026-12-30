#include <array>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/platform/SystemRefusal.h"

namespace {

using namespace gdl;

#ifdef _WIN32
constexpr std::array kKnownNumbers{
    RefusalNumber{.number = ERROR_SHARING_VIOLATION, .meaning = RefusalMeaning::Held},
    RefusalNumber{.number = ERROR_LOCK_VIOLATION, .meaning = RefusalMeaning::Held},
    RefusalNumber{.number = ERROR_ACCESS_DENIED, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = ERROR_HANDLE_DISK_FULL, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ERROR_DISK_FULL, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ERROR_DISK_QUOTA_EXCEEDED, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ERROR_FILE_NOT_FOUND, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = ERROR_PATH_NOT_FOUND, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = ERROR_DIRECTORY, .meaning = RefusalMeaning::Gone}};
constexpr std::array<u32, 4> kOtherNumbers{0, ERROR_WRITE_PROTECT, ERROR_FILE_EXISTS,
                                           ERROR_NOT_SAME_DEVICE};
#else
constexpr std::array kKnownNumbers{
    RefusalNumber{.number = EWOULDBLOCK, .meaning = RefusalMeaning::Held},
    RefusalNumber{.number = EACCES, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = EPERM, .meaning = RefusalMeaning::Denied},
    RefusalNumber{.number = ENOSPC, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = EDQUOT, .meaning = RefusalMeaning::Full},
    RefusalNumber{.number = ENOENT, .meaning = RefusalMeaning::Gone},
    RefusalNumber{.number = ENOTDIR, .meaning = RefusalMeaning::Gone}};
constexpr std::array<u32, 4> kOtherNumbers{0, EROFS, EEXIST, EXDEV};
#endif

TEST_CASE("a number of the system tells held, denied, full and gone apart",
          "[platform][system-refusal]") {
    for (const RefusalNumber& known : kKnownNumbers) {
        CAPTURE(known.number);
        CHECK(SystemRefusal{.number = known.number}.meaning() == known.meaning);
    }
    CHECK(kRefusalNumbers.size() == kKnownNumbers.size());
}

TEST_CASE("a number of the system that has no meaning of its own is another refusal",
          "[platform][system-refusal]") {
    for (const u32 number : kOtherNumbers) {
        CAPTURE(number);
        CHECK(SystemRefusal{.number = number}.meaning() == RefusalMeaning::Other);
    }
}

} // namespace
