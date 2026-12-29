#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonLandmarkBuilder.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::JsonLandmarkBuilder;
using test::JsonLandmarks;
using test::JsonStretch;

namespace {

using Texts = std::vector<std::string>;

JsonLandmarks landmarksOf(std::string_view text) {
    const std::vector<u8> bytes(text.begin(), text.end());
    return JsonLandmarkBuilder(bytes).build();
}

Texts textsOf(std::string_view text, std::span<const JsonStretch> stretches) {
    Texts texts;
    for (const JsonStretch& stretch : stretches) {
        texts.emplace_back(text.substr(stretch.begin, stretch.size()));
    }
    return texts;
}

} // namespace

TEST_CASE("the landmarks of a text are its keys, strings, numbers and members",
          "[addons][package][mutation]") {
    constexpr std::string_view kText =
        R"({"a":1,"b":[-2.5,"x",{"c":"yy","d":true}],"e":{"f":[10,20]}})";
    const JsonLandmarks landmarks = landmarksOf(kText);
    CHECK(textsOf(kText, landmarks.keys) ==
          Texts{R"("a")", R"("b")", R"("c")", R"("d")", R"("e")", R"("f")"});
    CHECK(textsOf(kText, landmarks.strings) == Texts{"a", "b", "x", "c", "yy", "d", "e", "f"});
    CHECK(textsOf(kText, landmarks.numbers) == Texts{"1", "-2.5", "10", "20"});
    REQUIRE(landmarks.objects.size() == 3);
    CHECK(textsOf(kText, landmarks.objects[0]) ==
          Texts{R"("a":1)", R"("b":[-2.5,"x",{"c":"yy","d":true}])", R"("e":{"f":[10,20]})"});
    CHECK(textsOf(kText, landmarks.objects[1]) == Texts{R"("c":"yy")", R"("d":true)"});
    CHECK(textsOf(kText, landmarks.objects[2]) == Texts{R"("f":[10,20])"});
}

TEST_CASE("marks inside a string are no landmarks", "[addons][package][mutation]") {
    constexpr std::string_view kText = R"({"a":"1,{\"b\":2}[","c":"\\"})";
    const JsonLandmarks landmarks = landmarksOf(kText);
    CHECK(textsOf(kText, landmarks.strings) == Texts{"a", R"(1,{\"b\":2}[)", "c", R"(\\)"});
    CHECK(textsOf(kText, landmarks.keys) == Texts{R"("a")", R"("c")"});
    CHECK(landmarks.numbers.empty());
    REQUIRE(landmarks.objects.size() == 1);
    CHECK(textsOf(kText, landmarks.objects[0]) == Texts{R"("a":"1,{\"b\":2}[")", R"("c":"\\")"});
}

TEST_CASE("an empty object has no member and a list none of its own",
          "[addons][package][mutation]") {
    const JsonLandmarks landmarks = landmarksOf(R"([{},7,"a"])");
    CHECK(landmarks.objects == std::vector<std::vector<JsonStretch>>{{}});
    CHECK(landmarks.numbers == std::vector{JsonStretch{.begin = 4, .end = 5}});
    CHECK(landmarks.keys.empty());
}
