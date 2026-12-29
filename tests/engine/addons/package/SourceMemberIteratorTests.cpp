#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

constexpr std::array kRows{JsonKeyRow{.key = "a"}, JsonKeyRow{.key = "b"}, JsonKeyRow{.key = "c"}};

class OpenedText {
public:
    explicit OpenedText(std::string_view text)
        : m_bytes(text.begin(), text.end()),
          m_tokens(JsonTokenIterator::overSourceText(CheckedBytesProxy(m_bytes))) {}

    JsonTokenIterator& tokens() { return m_tokens; }
    CheckedBytesProxy text() const { return CheckedBytesProxy(m_bytes); }

    std::string characters(const std::optional<JsonText>& text) const {
        std::string out;
        if (text.has_value()) {
            appendCharacters(out, JsonTextIterator(this->text(), *text));
        }
        return text.has_value() ? out : "-";
    }

    std::string walked(SourceMemberIterator& members) {
        std::string out;
        while (const std::optional<SourceMember> member = members.next()) {
            m_tokens.returnTo(member->value);
            out += std::to_string(member->number) + characters(member->text) + "=" +
                   std::to_string(m_tokens.readInteger().value_or(-1)) + " ";
        }
        return out;
    }

private:
    std::vector<u8> m_bytes;
    JsonTokenIterator m_tokens;
};

std::string mapOf(std::string_view keys) {
    std::string text = "{";
    for (const char key : keys) {
        text += text.size() == 1 ? "\"" : ",\"";
        text += key;
        text += "\":1";
    }
    return text + "}";
}

std::string keysOf(const OpenedText& document, SourceMemberIterator& members) {
    std::string keys;
    while (const std::optional<SourceMember> member = members.next()) {
        keys += document.characters(member->text);
    }
    return keys;
}

} // namespace

TEST_CASE("the members of a record come in the order of its rows, the first of each",
          "[addons][package]") {
    OpenedText document(R"({ "c": 1, "x": 2, "a": 3, "c": 4 })");
    document.tokens().beginObject();
    SourceMemberIterator members = SourceMemberIterator::overRecord(
        document.text(), document.tokens(), JsonRecordShape{.rows = kRows});
    CHECK(members.peek()->number == 0);
    CHECK(document.walked(members) == "0a=3 2c=1 ");
    CHECK(members.peek() == std::nullopt);
    document.tokens().returnTo(members.closing());
    CHECK(document.tokens().endDocument());
}

TEST_CASE("the pairs of a map come sorted by key, and a repeated key stands apart",
          "[addons][package]") {
    OpenedText document(R"({"b":1,"d":2,"a":3,"b":4,"c":5})");
    document.tokens().beginObject();
    SourceMemberIterator members =
        SourceMemberIterator::overMap(document.text(), document.tokens(), 4);
    CHECK(document.walked(members) == "0a=3 1b=1 2c=5 3d=2 ");
    CHECK_FALSE(members.leavesSomeOut());
    REQUIRE(members.repeats().size() == 1);
    CHECK(document.characters(members.repeats().front().text) == "b");
    CHECK(members.repeats().front().value.place == 19);
}

TEST_CASE("a map keeps its smallest keys and one more than it may hold", "[addons][package]") {
    OpenedText document(R"({"e":1,"d":2,"c":3,"b":4,"a":5})");
    document.tokens().beginObject();
    SourceMemberIterator members =
        SourceMemberIterator::overMap(document.text(), document.tokens(), 2);
    CHECK(document.walked(members) == "0a=5 1b=4 2c=3 ");
    CHECK(members.leavesSomeOut());
    document.tokens().returnTo(members.closing());
    CHECK(document.tokens().endDocument());
}

TEST_CASE("a full map still tells a repeat of its first, a middle and its last key",
          "[addons][package]") {
    OpenedText document(mapOf("cebdaebdac"));
    document.tokens().beginObject();
    SourceMemberIterator members =
        SourceMemberIterator::overMap(document.text(), document.tokens(), 4);
    CHECK(keysOf(document, members) == "abcde");
    CHECK_FALSE(members.leavesSomeOut());
    std::string repeated;
    for (const SourceMember& repeat : members.repeats()) {
        repeated += document.characters(repeat.text);
    }
    CHECK(repeated == "ebdac");
}

TEST_CASE("a key behind the last of a full map is left out and is no repeat", "[addons][package]") {
    OpenedText document(mapOf("bacdd"));
    document.tokens().beginObject();
    SourceMemberIterator members =
        SourceMemberIterator::overMap(document.text(), document.tokens(), 2);
    CHECK(keysOf(document, members) == "abc");
    CHECK(members.leavesSomeOut());
    CHECK(members.repeats().empty());
    document.tokens().returnTo(members.closing());
    CHECK(document.tokens().endDocument());
}

TEST_CASE("a map keeps the same smallest keys in whatever order they are written",
          "[addons][package]") {
    for (const std::string_view keys :
         {"abcdefghijklmnopq", "qponmlkjihgfedcba", "ahovelsbipwfmtcjqdkrgn"}) {
        CAPTURE(keys);
        OpenedText document(mapOf(keys));
        document.tokens().beginObject();
        SourceMemberIterator members =
            SourceMemberIterator::overMap(document.text(), document.tokens(), 7);
        CHECK(keysOf(document, members) == "abcdefgh");
        CHECK(members.leavesSomeOut());
        CHECK(members.repeats().empty());
    }
}

TEST_CASE("the elements of a set come sorted, and what is no string comes last",
          "[addons][package]") {
    OpenedText document(R"({"s":[7,"b",["a"],"a","b",{"k":"0"}]})");
    document.tokens().beginObject();
    document.tokens().nextKey();
    document.tokens().beginArray();
    SourceMemberIterator members =
        SourceMemberIterator::overSet(document.text(), document.tokens());
    std::string shown;
    while (const std::optional<SourceMember> member = members.next()) {
        shown += document.characters(member->text) + "@" + std::to_string(member->value.at) + " ";
    }
    CHECK(shown == "a@18 b@8 b@22 -@6 -@12 -@26 ");
    CHECK_FALSE(members.leavesSomeOut());
}

TEST_CASE("a set keeps one element more than any set may hold", "[addons][package]") {
    std::string text = R"({"s":[)";
    for (usize index = 0; index < SourceMemberIterator::kMostSetElements + 2; ++index) {
        text += (index == 0 ? "\"" : ",\"") + std::string(1, static_cast<char>('z' - index)) + "\"";
    }
    OpenedText document(text + "]}");
    document.tokens().beginObject();
    document.tokens().nextKey();
    document.tokens().beginArray();
    SourceMemberIterator members =
        SourceMemberIterator::overSet(document.text(), document.tokens());
    usize kept = 0;
    while (members.next().has_value()) {
        ++kept;
    }
    CHECK(kept == SourceMemberIterator::kMostSetElements + 1);
    CHECK(members.leavesSomeOut());
}

TEST_CASE("the row of a map says so, because an empty map is not an empty list",
          "[addons][package]") {
    CHECK(JsonKeyRow::of(KindField{.key = "m", .form = KindFieldForm::LevelMap}).isMap);
    CHECK_FALSE(JsonKeyRow::of(KindField{.key = "l", .form = KindFieldForm::RecordList}).isMap);
}
