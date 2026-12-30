#include <filesystem>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

std::string fromUnits(std::initializer_list<char16_t> units) {
    return FileNameTextAdapter::fromUtf16(std::u16string(units)).text();
}

std::string fileInFolder(std::string_view folder, std::string_view file) {
    return FileNameTextAdapter::fileInFolder(FileNameTextAdapter::fromBytes(folder),
                                             FileNameTextAdapter::fromBytes(file))
        .text();
}

} // namespace

TEST_CASE("every byte of a file's name but visible ASCII and the percent sign is escaped",
          "[addons][names]") {
    constexpr std::string_view kDigits = "0123456789ABCDEF";
    for (u32 byte = 0; byte <= std::numeric_limits<u8>::max(); ++byte) {
        CAPTURE(byte);
        const std::string name(1, static_cast<char>(byte));
        const std::string escaped{'%', kDigits.at(byte / 16), kDigits.at(byte % 16)};
        const bool visible = byte > 0x20 && byte < 0x7F && byte != 0x25;
        CHECK(FileNameTextAdapter::fromBytes(name).text() == (visible ? name : escaped));
    }
}

TEST_CASE("a file's name cannot start a line or end the field that holds it", "[addons][names]") {
    CHECK(FileNameTextAdapter::fromBytes("").text().empty());
    CHECK(FileNameTextAdapter::fromBytes("a.gwad\n-:0:0 note check.accepted").text() ==
          "a.gwad%0A-:0:0%20note%20check.accepted");
    CHECK(FileNameTextAdapter::fromBytes("\x1B[31mred\x7F").text() == "%1B[31mred%7F");
    CHECK(FileNameTextAdapter::fromBytes("%41").text() == "%2541");
    CHECK(FileNameTextAdapter::fromBytes("--Report").text() == "--Report");
}

TEST_CASE("a file's name is never cut", "[addons][names]") {
    const std::string plain(5000, 'A');
    CHECK(FileNameTextAdapter::fromBytes(plain).text() == plain);

    std::string escaped;
    for (usize byte = 0; byte < 5000; ++byte) {
        escaped += "%20";
    }
    CHECK(FileNameTextAdapter::fromBytes(std::string(5000, ' ')).text() == escaped);
}

TEST_CASE("a path keeps its capitals, its colon and its separators", "[addons][names]") {
    CHECK(FileNameTextAdapter::fromPath("C:\\work\\my addon").text() == "C:\\work\\my%20addon");
    CHECK(FileNameTextAdapter::fromPath("/home/Ann/walk/").text() == "/home/Ann/walk/");
    CHECK(FileNameTextAdapter::fromPath(std::filesystem::path(u8"my walks/soir\u00E9e 100%.gwad"))
              .text() == "my%20walks/soir%C3%A9e%20100%25.gwad");
}

TEST_CASE("a file of a folder is joined with one slash whatever the folder ends with",
          "[addons][names]") {
    CHECK(fileInFolder("walk", "README.md") == "walk/README.md");
    CHECK(fileInFolder("walk/", "shared/stages.json") == "walk/shared/stages.json");
    CHECK(fileInFolder("C:\\work\\walk\\", "addon.json") == "C:\\work\\walk/addon.json");
    CHECK(fileInFolder("walk//", "addon.json") == "walk/addon.json");
    CHECK(fileInFolder("/", "addon.json") == "/addon.json");
}

TEST_CASE("a folder and its file are not escaped again when they are joined", "[addons][names]") {
    CHECK(fileInFolder("my walks", "5% off.json") == "my%20walks/5%25%20off.json");
}

TEST_CASE("a path's own bytes are given as UTF-8 without an escape", "[addons][names]") {
    CHECK(FileNameTextAdapter::utf8Of(std::filesystem::path(u8"my walks/soir\u00E9e 100%.gwad")) ==
          "my walks/soir\xC3\xA9"
          "e 100%.gwad");
}

TEST_CASE("16-bit units become UTF-8 before they are escaped", "[addons][names]") {
    CHECK(FileNameTextAdapter::fromUtf16(u"walk me%.gwad").text() == "walk%20me%25.gwad");
    CHECK(fromUnits({0x007F}) == "%7F");
    CHECK(fromUnits({0x0080}) == "%C2%80");
    CHECK(fromUnits({0x07FF}) == "%DF%BF");
    CHECK(fromUnits({0x0800}) == "%E0%A0%80");
    CHECK(fromUnits({0xD7FF}) == "%ED%9F%BF");
    CHECK(fromUnits({0xE000}) == "%EE%80%80");
    CHECK(fromUnits({0xFFFF}) == "%EF%BF%BF");
}

TEST_CASE("a pair of 16-bit units becomes one character of four bytes", "[addons][names]") {
    CHECK(fromUnits({0xD800, 0xDC00}) == "%F0%90%80%80");
    CHECK(fromUnits({0xD83D, 0xDE00, 'a'}) == "%F0%9F%98%80a");
    CHECK(fromUnits({0xDBFF, 0xDFFF}) == "%F4%8F%BF%BF");
}

TEST_CASE("a unit without its other half becomes the replacement character", "[addons][names]") {
    CHECK(fromUnits({0xD800}) == "%EF%BF%BD");
    CHECK(fromUnits({0xDBFF, 'a'}) == "%EF%BF%BDa");
    CHECK(fromUnits({0xD800, 0xE000}) == "%EF%BF%BD%EE%80%80");
    CHECK(fromUnits({0xDC00, 'a'}) == "%EF%BF%BDa");
    CHECK(fromUnits({0xDFFF}) == "%EF%BF%BD");
    CHECK(fromUnits({0xDC00, 0xD800}) == "%EF%BF%BD%EF%BF%BD");
    CHECK(fromUnits({0xDC00, 0xDC00}) == "%EF%BF%BD%EF%BF%BD");
    CHECK(fromUnits({0xD800, 0xD800, 0xDC00}) == "%EF%BF%BD%F0%90%80%80");
}

#ifdef _WIN32
TEST_CASE("a path with a unit that has no UTF-8 form is still written", "[addons][names]") {
    const std::wstring name{L'a', static_cast<wchar_t>(0xD800), L'b'};
    CHECK(FileNameTextAdapter::fromPath(std::filesystem::path(name)).text() == "a%EF%BF%BDb");
    CHECK(FileNameTextAdapter::utf8Of(std::filesystem::path(name)) == "a\xEF\xBF\xBD"
                                                                      "b");
}
#else
TEST_CASE("a path with bytes that are not UTF-8 is written byte for byte", "[addons][names]") {
    CHECK(FileNameTextAdapter::fromPath(std::filesystem::path("a\xFF\nb")).text() == "a%FF%0Ab");
    CHECK(FileNameTextAdapter::utf8Of(std::filesystem::path("a\xFF\nb")) == "a\xFF\nb");
}
#endif
