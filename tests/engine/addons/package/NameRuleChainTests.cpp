#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using Fault = std::optional<PartNameFault>;
using Folder = std::optional<PartFolder>;
using Reason = std::optional<AddonWord>;

struct NameVector {
    std::string_view vector;
    std::string_view name;
    PartNameFault fault;
};

constexpr std::string_view kPartNameCharacters = "abcdefghijklmnopqrstuvwxyz0123456789-_./";
constexpr std::string_view kNameCharacters = "abcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr std::string_view kIdCharacters = "abcdefghijklmnopqrstuvwxyz0123456789-";
constexpr std::string_view kLetters = "abcdefghijklmnopqrstuvwxyz";

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

Fault firstFault(std::string_view name) {
    const std::vector<u8> bytes = bytesOf(name);
    return firstPartNameFault(CheckedBytesProxy(bytes));
}

Fault laterFault(std::string_view name) {
    const std::vector<u8> bytes = bytesOf(name);
    return laterPartNameFault(CheckedBytesProxy(bytes));
}

Folder folderOf(std::string_view name) {
    const std::vector<u8> bytes = bytesOf(name);
    return partFolder(CheckedBytesProxy(bytes));
}

Reason idFault(std::string_view id) {
    const std::vector<u8> bytes = bytesOf(id);
    return addonIdFault(WrittenText(CheckedBytesProxy(bytes), id.size()));
}

bool wellFormed(std::string_view name) {
    const std::vector<u8> bytes = bytesOf(name);
    return isWellFormedName(WrittenText(CheckedBytesProxy(bytes), name.size()));
}

Reason faultOfText(std::string_view written, usize characters, usize longest) {
    const std::vector<u8> bytes = bytesOf(written);
    return textFault(WrittenText(CheckedBytesProxy(bytes), characters), longest);
}

Fault alphabet(usize at) {
    return PartNameFault{.code = AddonCode::NameAlphabet, .at = at};
}

Fault segment(usize at) {
    return PartNameFault{.code = AddonCode::NameSegment, .at = at};
}

const Fault kFirst = PartNameFault{.code = AddonCode::IndexFirst};
const Fault kRoot = PartNameFault{.code = AddonCode::NameRoot};
const Fault kSuffix = PartNameFault{.code = AddonCode::NameSuffix};

} // namespace

TEST_CASE("each of the 17 hostile part names is refused with its code and its place",
          "[addons][package]") {
    using enum AddonCode;
    constexpr std::array kVectors{
        NameVector{"traversal", "local/../x.qoi", {NameSegment, 6}},
        NameVector{"absolute", "/etc/x.json", {NameSegment, 0}},
        NameVector{"drive", "c:/x.json", {NameAlphabet, 1}},
        NameVector{"backslash", "local\\a.qoi", {NameAlphabet, 5}},
        NameVector{"stream", "local/a.qoi:x", {NameAlphabet, 11}},
        NameVector{"upper-case", "local/A.qoi", {NameAlphabet, 6}},
        NameVector{"nul", {"local/a\0.qoi", 12}, {NameAlphabet, 7}},
        NameVector{"utf8", "local/\xC3\xA9.qoi", {NameAlphabet, 6}},
        NameVector{"space", "local/a b.qoi", {NameAlphabet, 7}},
        NameVector{"hidden", "local/.a.qoi", {NameSegment, 6}},
        NameVector{"double-slash", "local//a.qoi", {NameSegment, 6}},
        NameVector{"trailing-slash", "local/a/", {NameSegment, 8}},
        NameVector{"root-file", "readme.json", {NameRoot, 0}},
        NameVector{"other-folder", "assets/a.qoi", {NameRoot, 0}},
        NameVector{"no-suffix", "local/readme", {NameSuffix, 0}},
        NameVector{"trailing-dot", "local/a.qoi.", {NameSuffix, 0}},
        NameVector{"long-suffix", "local/a.abcdefghi", {NameSuffix, 0}},
    };
    STATIC_REQUIRE(kVectors.size() == 17);
    for (const NameVector& hostile : kVectors) {
        CAPTURE(hostile.vector);
        CHECK(laterFault(hostile.name) == Fault(hostile.fault));
    }
}

TEST_CASE("a part name holds small letters, digits and four marks, and no other byte",
          "[addons][package]") {
    for (u32 byte = 0; byte <= std::numeric_limits<u8>::max(); ++byte) {
        CAPTURE(byte);
        const char character = static_cast<char>(byte);
        const std::string name = std::string("local/a") + character + "b.json";
        const bool allowed = std::ranges::contains(kPartNameCharacters, character);
        CHECK(laterFault(name) == (allowed ? Fault() : alphabet(7)));
    }
}

TEST_CASE("the first fault of a part name wins, the alphabet before the segments",
          "[addons][package]") {
    CHECK(laterFault("//A") == alphabet(2));
    CHECK(laterFault("local/A/B.json") == alphabet(6));
    CHECK(laterFault("assets//.a") == segment(7));
    CHECK(laterFault("assets/readme") == kRoot);
    CHECK(laterFault("shared/../stages.json") == segment(7));
    CHECK(laterFault("./a.json") == segment(0));
    CHECK(laterFault("/") == segment(0));
    CHECK(laterFault("") == segment(0));
}

TEST_CASE("the first part is the manifest and no later part has its name", "[addons][package]") {
    CHECK(firstFault("addon.json") == Fault());
    CHECK(firstFault("addon.jso") == kFirst);
    CHECK(firstFault("addon.jsonx") == kFirst);
    CHECK(firstFault("bddon.json") == kFirst);
    CHECK(firstFault("shared/addon.json") == kFirst);
    CHECK(firstFault("Addon.json") == alphabet(0));
    CHECK(firstFault(".addon.json") == segment(0));
    CHECK(firstFault("") == segment(0));
    CHECK(laterFault("addon.json") == kRoot);
}

TEST_CASE("every later part lies in one of the two class folders", "[addons][package]") {
    CHECK(laterFault("local/a.json") == Fault());
    CHECK(laterFault("shared/a/b/c.json") == Fault());
    CHECK(laterFault("local") == kRoot);
    CHECK(laterFault("shared") == kRoot);
    CHECK(laterFault("a.b") == kRoot);
    CHECK(laterFault("locals/a.json") == kRoot);
    CHECK(laterFault("share/a.json") == kRoot);

    CHECK(folderOf("local/a.json") == Folder(PartFolder::Local));
    CHECK(folderOf("shared/a.json") == Folder(PartFolder::Shared));
    CHECK(folderOf("addon.json") == Folder());
    CHECK(folderOf("local") == Folder());
    CHECK(folderOf("shared") == Folder());
    CHECK(folderOf("") == Folder());
}

TEST_CASE("a part name ends in a suffix of one to eight small letters and digits",
          "[addons][package]") {
    CHECK(laterFault("shared/a.") == kSuffix);
    CHECK(laterFault("shared/a.b") == Fault());
    CHECK(laterFault("shared/a.12345678") == Fault());
    CHECK(laterFault("shared/a.123456789") == kSuffix);
    CHECK(laterFault("shared/a.b-c") == kSuffix);
    CHECK(laterFault("shared/a.b_c") == kSuffix);
    CHECK(laterFault("shared/a-b.c") == Fault());
    CHECK(laterFault("shared/a.b/c") == kSuffix);
    CHECK(laterFault("shared/a.b/c.d") == Fault());
    CHECK(laterFault("shared/a.b-c.json") == Fault());
    CHECK(laterFault("shared/a..json") == Fault());
}

TEST_CASE("names that only a file system would misread are sound inside a package",
          "[addons][package]") {
    CHECK(laterFault("shared/con.json") == Fault());
    CHECK(laterFault("shared/a./b.json") == Fault());
    CHECK(laterFault("shared/a.json/b.json") == Fault());
}

TEST_CASE("an add-on id is refused for its length, then its alphabet, its first letter or a "
          "reserved word",
          "[addons][package]") {
    CHECK(idFault("abc") == Reason());
    CHECK(idFault("lantern-room-2") == Reason());
    CHECK(idFault(std::string(32, 'a')) == Reason());

    CHECK(idFault("") == Reason(AddonWord::Length));
    CHECK(idFault("ab") == Reason(AddonWord::Length));
    CHECK(idFault("A_") == Reason(AddonWord::Length));
    CHECK(idFault(std::string(33, 'a')) == Reason(AddonWord::Length));
    CHECK(idFault(std::string(33, 'A')) == Reason(AddonWord::Length));

    CHECK(idFault("1aB") == Reason(AddonWord::Alphabet));
    CHECK(idFault("a_b") == Reason(AddonWord::Alphabet));
    CHECK(idFault("1ab") == Reason(AddonWord::First));
    CHECK(idFault("-ab") == Reason(AddonWord::First));
}

TEST_CASE("the reserved add-on ids are refused and longer ids that hold them are not",
          "[addons][package]") {
    constexpr std::array<std::string_view, 11> kExpected{
        "game", "base", "self", "gdl", "n64", "dc", "addon", "assets", "local", "shared", "end"};
    CHECK(kReservedAddonIds == kExpected);
    for (const std::string_view reserved : kExpected) {
        CAPTURE(reserved);
        const AddonWord reason = reserved == "dc" ? AddonWord::Length : AddonWord::Reserved;
        CHECK(idFault(reserved) == Reason(reason));
        CHECK(idFault(std::string(reserved) + "-") == Reason());
    }
    CHECK(idFault("gam") == Reason());
}

TEST_CASE("an id and a name hold exactly the characters of their alphabets", "[addons][package]") {
    for (u32 byte = 0; byte <= std::numeric_limits<u8>::max(); ++byte) {
        CAPTURE(byte);
        const char character = static_cast<char>(byte);
        const std::string inside = std::string("a") + character + "b";
        const std::string leading = character + std::string("ab");
        const bool inId = std::ranges::contains(kIdCharacters, character);
        const bool letter = std::ranges::contains(kLetters, character);
        CHECK(idFault(inside) == (inId ? Reason() : Reason(AddonWord::Alphabet)));
        CHECK(idFault(leading).has_value() != letter);
        CHECK(wellFormed(inside) == std::ranges::contains(kNameCharacters, character));
        CHECK(wellFormed(leading) == letter);
    }
}

TEST_CASE("a name has one to 32 characters", "[addons][package]") {
    CHECK_FALSE(wellFormed(""));
    CHECK(wellFormed("a"));
    CHECK(wellFormed(std::string(32, 'a')));
    CHECK_FALSE(wellFormed(std::string(33, 'a')));
}

TEST_CASE("a text is refused when it is empty, too long or has a space at an edge",
          "[addons][package]") {
    constexpr usize kLongest = PackageLimits::kLongestTitle;
    CHECK(faultOfText("Evening walk", 12, kLongest) == Reason());
    CHECK(faultOfText("", 0, kLongest) == Reason(AddonWord::Empty));
    CHECK(faultOfText(" ", 1, kLongest) == Reason(AddonWord::EdgeSpace));
    CHECK(faultOfText(" a", 2, kLongest) == Reason(AddonWord::EdgeSpace));
    CHECK(faultOfText("a ", 2, kLongest) == Reason(AddonWord::EdgeSpace));
    CHECK(faultOfText(std::string(48, 'a'), 48, kLongest) == Reason());
    CHECK(faultOfText(std::string(49, 'a'), 49, kLongest) == Reason(AddonWord::Length));
    CHECK(faultOfText(std::string(49, ' '), 49, kLongest) == Reason(AddonWord::Length));
    CHECK(faultOfText(std::string(49, 'a'), 49, PackageLimits::kLongestSummary) == Reason());
}

TEST_CASE("the length of an id and of a text counts characters and not the bytes that write them",
          "[addons][package]") {
    std::string escaped;
    for (usize character = 0; character < 32; ++character) {
        escaped += "\\\"";
    }
    CHECK(faultOfText(escaped, 32, 32) == Reason());
    CHECK(faultOfText(escaped, 32, 31) == Reason(AddonWord::Length));

    const std::vector<u8> bytes = bytesOf(escaped);
    const WrittenText word(CheckedBytesProxy(bytes), 32);
    CHECK(addonIdFault(word) == Reason(AddonWord::Alphabet));
    CHECK_FALSE(isWellFormedName(word));
}

TEST_CASE("judging a name asks for no memory", "[addons][package]") {
    const std::vector<u8> part = bytesOf("shared/a.123456789");
    const std::vector<u8> word = bytesOf("shared");
    const CheckedBytesProxy partView(part);
    const WrittenText text(CheckedBytesProxy(word), word.size());
    test::AllocationLedgerObserver ledger;
    const bool refused = firstPartNameFault(partView).has_value() &&
                         laterPartNameFault(partView).has_value() &&
                         addonIdFault(text).has_value() && isWellFormedName(text) &&
                         !textFault(text, PackageLimits::kLongestTitle).has_value();
    const test::AllocationAccount account = ledger.finish();
    CHECK(refused);
    CHECK(account.requests == 0);
}
