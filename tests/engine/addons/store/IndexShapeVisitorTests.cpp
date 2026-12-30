#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

using namespace gdl;
using namespace std::string_view_literals;

namespace {

std::string repeated(std::string_view text, usize count) {
    std::string all;
    all.reserve(text.size() * count);
    for (usize number = 0; number < count; ++number) {
        all += text;
    }
    return all;
}

std::string arraysAtDepth(usize depth) {
    return repeated("[", depth) + repeated("]", depth);
}

std::string objectsAtDepth(usize depth) {
    return repeated(R"({"a":)", depth) + "1" + repeated("}", depth);
}

std::string objectWithMembers(usize count) {
    std::string members;
    for (usize number = 0; number < count; ++number) {
        members += (members.empty() ? "\"k" : ",\"k") + std::to_string(number) + "\":0";
    }
    return "{" + members + "}";
}

IndexDamage damageOf(std::string_view text) {
    return IndexShapeVisitor::visit(text).damage;
}

std::vector<usize> brokenElementsOf(std::string_view text) {
    const IndexShape shape = IndexShapeVisitor::visit(text);
    CHECK(shape.damage == IndexDamage::None);
    CHECK_FALSE(shape.repeatsAKey);
    return shape.brokenElements;
}

} // namespace

TEST_CASE("a text of sound shape has no fault whatever it holds", "[addons][store]") {
    for (const std::string_view text :
         {"{}"sv, "[]"sv, "null"sv, "true"sv, "-1"sv, "1"sv, "1.5"sv, R"("text")"sv,
          R"([{"a":1},{"a":2}])"sv,
          R"({"a":{"b":1},"b":{"b":2},"packages":[{"a":1},[],{"a":{"a":1}},0,"a",null]})"sv}) {
        CAPTURE(text);
        CHECK(IndexShapeVisitor::visit(text) == IndexShape{});
    }
}

TEST_CASE("a text that is not JSON is told apart", "[addons][store]") {
    for (const std::string_view text :
         {""sv, " "sv, "{"sv, "}"sv, R"({"a":1,})"sv, "[1 2]"sv, "{a:1}"sv, R"({"a":1}{})"sv,
          "// a\n{}"sv, "{}/* a */"sv, "{}\0"sv, "{}\0{}"sv, "\0"sv, "\"\xFF\""sv,
          R"(["\uD800"])"sv, "\"a\nb\""sv, "\xEF\xBB{}"sv, "NaN"sv, "01"sv}) {
        CAPTURE(text);
        CHECK(damageOf(text) == IndexDamage::Json);
    }
}

TEST_CASE("sixteen levels are read and the seventeenth is not", "[addons][store]") {
    CHECK(damageOf(arraysAtDepth(16)) == IndexDamage::None);
    CHECK(damageOf(arraysAtDepth(17)) == IndexDamage::Depth);
    CHECK(damageOf(objectsAtDepth(16)) == IndexDamage::None);
    CHECK(damageOf(objectsAtDepth(17)) == IndexDamage::Depth);
    CHECK(damageOf("[" + repeated(arraysAtDepth(15) + ",", 40) + "1]") == IndexDamage::None);
}

TEST_CASE("two megabytes of opening brackets end at the depth and not in a crash",
          "[addons][store]") {
    constexpr std::string_view kMember = R"({"a":)";
    CHECK(damageOf(std::string(StoreLimits::kMostIndexBytes, '[')) == IndexDamage::Depth);
    CHECK(damageOf(repeated(kMember, StoreLimits::kMostIndexBytes / kMember.size())) ==
          IndexDamage::Depth);
}

TEST_CASE("an object has 1,024 members at most", "[addons][store]") {
    const std::string most = objectWithMembers(1'024);
    const std::string tooMany = objectWithMembers(1'025);
    CHECK(damageOf(most) == IndexDamage::None);
    CHECK(damageOf(tooMany) == IndexDamage::Members);
    CHECK(damageOf("[" + most + "," + most + "]") == IndexDamage::None);
    CHECK(damageOf(R"({"packages":[)" + tooMany + "]}") == IndexDamage::Members);
    CHECK(damageOf("[" + repeated("0,", 5'000) + "0]") == IndexDamage::None);
}

TEST_CASE("a key that stands twice outside the listed entries is a fault of the whole",
          "[addons][store]") {
    for (const std::string_view text :
         {R"({"a":1,"a":1})", R"({"a":1,"b":2,"a":3})", R"({"a":1,"\u0061":1})",
          R"({"later":{"a":1,"a":2}})", R"([{"a":1,"a":2}])", R"({"packages":{"a":1,"a":2}})",
          R"({"packages":[],"later":[{"a":1,"a":2}]})", R"({"packages":[],"packages":[]})",
          R"({"later":{"packages":[{"a":1,"a":2}]}})", R"({"packages":{"b":[{"a":1,"a":2}]}})"}) {
        CAPTURE(text);
        const IndexShape shape = IndexShapeVisitor::visit(text);
        CHECK(shape.damage == IndexDamage::None);
        CHECK(shape.repeatsAKey);
        CHECK(shape.brokenElements.empty());
    }
}

TEST_CASE("a key that stands twice inside a listed entry is a fault of that entry",
          "[addons][store]") {
    CHECK(brokenElementsOf(R"({"packages":[{"a":1,"a":2}]})") == std::vector<usize>{0});
    CHECK(brokenElementsOf(R"({"packages":[{},1,"x",[1,2],null,1.5,-1,true,{"a":1,"a":2},{}]})") ==
          std::vector<usize>{8});
    CHECK(
        brokenElementsOf(
            R"({"packages":[{"b":{"a":1,"a":1,"a":1},"b":0},{"a":1},[[{"a":1,"a":2}]]],"z":1})") ==
        std::vector<usize>{0, 2});
}

TEST_CASE("each kind of damage has a word of its own for the log", "[addons][store]") {
    const auto wordOf = [](IndexDamage damage) {
        return kIndexDamageWords.at(std::to_underlying(damage));
    };
    CHECK(wordOf(IndexDamage::None) == "none");
    CHECK(wordOf(IndexDamage::Length) == "length");
    CHECK(wordOf(IndexDamage::Json) == "json");
    CHECK(wordOf(IndexDamage::Depth) == "depth");
    CHECK(wordOf(IndexDamage::Members) == "members");
    CHECK(wordOf(IndexDamage::NoObject) == "no-object");
    CHECK(wordOf(IndexDamage::Schema) == "schema");
    CHECK(wordOf(IndexDamage::MinGame) == "min-game");
    CHECK(wordOf(IndexDamage::RepeatedKey) == "repeated-key");
    CHECK(wordOf(IndexDamage::Packages) == "packages");
}
