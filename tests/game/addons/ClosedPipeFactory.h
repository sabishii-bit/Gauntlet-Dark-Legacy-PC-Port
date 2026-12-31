#pragma once

#include <array>
#include <cstdio>
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "LogCapture.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace gdl::test {

using OutputFile = std::unique_ptr<std::FILE, error_stream::FileCloser>;

class ClosedPipeFactory {
public:
    static OutputFile create(int buffering) {
        constexpr usize kBufferedBytes = 4096;
        OutputFile output = openPipe();
        REQUIRE(output != nullptr);
        REQUIRE(std::setvbuf(output.get(), nullptr, buffering, kBufferedBytes) == 0);
        return output;
    }

private:
    static OutputFile openPipe() {
        std::array<int, 2> ends{};
#ifdef _WIN32
        constexpr unsigned kPipeBytes = 512;
        REQUIRE(_pipe(ends.data(), kPipeBytes, _O_BINARY) == 0);
        REQUIRE(_close(ends[0]) == 0);
        return OutputFile(_fdopen(ends[1], "wb"));
#else
        REQUIRE(pipe(ends.data()) == 0);
        REQUIRE(close(ends[0]) == 0);
        return OutputFile(fdopen(ends[1], "wb"));
#endif
    }
};

} // namespace gdl::test
