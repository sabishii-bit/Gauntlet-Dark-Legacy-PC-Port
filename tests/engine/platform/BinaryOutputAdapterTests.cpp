#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"
#include "engine/platform/BinaryOutputAdapter.h"

#include "LogCapture.h"
#include "TestSupport.h"

namespace {

using namespace gdl;

std::string bytesOfTextStream(std::string_view name, const std::function<void(std::FILE*)>& write) {
    const std::filesystem::path file = test::scratchDirectory(name) / "output.txt";
    {
        const std::unique_ptr<std::FILE, test::error_stream::FileCloser> stream{
            test::error_stream::openForWriting(file)};
        REQUIRE(stream != nullptr);
        write(stream.get());
    }
    return readTextFile(file);
}

TEST_CASE("a binary stream keeps a line feed as one byte", "[platform][binary-output]") {
    const std::string bytes = bytesOfTextStream("binary-output", [](std::FILE* stream) {
        const BinaryOutputAdapter binary(stream);
        CHECK(std::fputs("a\nb\n", stream) >= 0);
    });
    CHECK(bytes == "a\nb\n");
}

TEST_CASE("a stream gets its own mode back", "[platform][binary-output]") {
    const std::string bytes = bytesOfTextStream("binary-output-end", [](std::FILE* stream) {
        CHECK(std::fputs("before\n", stream) >= 0);
        {
            const BinaryOutputAdapter binary(stream);
            CHECK(std::fputs("within\n", stream) >= 0);
        }
        CHECK(std::fputs("after\n", stream) >= 0);
    });
#ifdef _WIN32
    CHECK(bytes == "before\r\nwithin\nafter\r\n");
#else
    CHECK(bytes == "before\nwithin\nafter\n");
#endif
}

} // namespace
