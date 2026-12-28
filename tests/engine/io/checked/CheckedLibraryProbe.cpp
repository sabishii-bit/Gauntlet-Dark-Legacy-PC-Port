#include <array>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "engine/core/Types.h"
#include "engine/io/checked/CheckedLibrary.h" // IWYU pragma: keep

namespace {

using namespace gdl;

constexpr usize kElements = 4;
constexpr usize kArguments = 5;
constexpr int kFailedExit = 1;
constexpr int kUsageExit = 2;

int readSpan(usize index) {
    const std::vector<int> elements(kElements, 1);
    return std::span<const int>(elements)[index];
}

int readVector(usize index) {
    const std::vector<int> elements(kElements, 1);
    return elements[index];
}

int readArray(usize index) {
    const std::array<int, kElements> elements{1, 1, 1, 1};
    return elements[index];
}

int readEach(usize index) {
    return readSpan(index) + readVector(index) + readArray(index);
}

struct ContainerRead {
    std::string_view kind;
    int (*at)(usize index);
};

constexpr std::array kContainerReads{ContainerRead{.kind = "span", .at = readSpan},
                                     ContainerRead{.kind = "vector", .at = readVector},
                                     ContainerRead{.kind = "array", .at = readArray},
                                     ContainerRead{.kind = "none", .at = readEach}};

bool wroteMark(const char* name, int value) {
    std::ofstream out(std::filesystem::path(name), std::ios::binary);
    out << value;
    return static_cast<bool>(out.flush());
}

int readBetweenMarks(const ContainerRead& read, std::span<char*> given) {
    const usize index = std::strtoull(given[2], nullptr, 10);
    if (!wroteMark(given[3], 0)) {
        return kFailedExit;
    }
    return wroteMark(given[4], read.at(index)) ? 0 : kFailedExit;
}

int run(std::span<char*> given) {
    if (given.size() != kArguments) {
        return kUsageExit;
    }
    const std::string_view kind = given[1];
    for (const ContainerRead& read : kContainerReads) {
        if (read.kind == kind) {
            return readBetweenMarks(read, given);
        }
    }
    return kUsageExit;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
    try {
        return run(std::span(argv, static_cast<usize>(argc)));
    } catch (const std::exception&) {
        return kFailedExit;
    }
}
