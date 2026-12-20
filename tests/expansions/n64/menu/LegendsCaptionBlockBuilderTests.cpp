#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/StringTable.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/ui/TextPainter.h"
#include "engine/world/WorldCamera.h"

#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Font.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/level/LegendsTowerCeremony.h"
#include "expansions/n64/menu/LegendsCaptionBlockBuilder.h"
#include "expansions/n64/scenes/LegendsSumnerText.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr s32 kFrameWidth = static_cast<s32>(LegendsN64Frame::kWidth);

BitmapFont syntheticFont() {
    return BitmapFont::fromGlyphs(
        4, 3,
        {{.code = 'A', .width = 4, .lead = 1, .columns = 3, .rows = 4},
         {.code = 'B', .width = 6, .x = 4, .lead = 1, .columns = 5, .rows = 4}});
}

std::vector<std::string> texts(const LegendsCaptionBlock& block) {
    std::vector<std::string> result;
    result.reserve(block.lines.size());
    for (const auto& line : block.lines) {
        result.push_back(line.text);
    }
    return result;
}

std::vector<std::string> authoredLines(std::string_view text) {
    std::vector<std::string> result{{}};
    for (const char c : text) {
        if (c == '\n') {
            result.emplace_back();
        } else {
            result.back() += c;
        }
    }
    return result;
}

struct NativeCaptions {
    formats::LegendsN64Font glfm3;
    TextPainter painter;
    StringTable strings;

    NativeCaptions() {
        const auto font =
            test::dataDirectory().parent_path() / "assets/n64/extracted/Font/glfm3.fnt";
        if (!std::filesystem::is_regular_file(font)) {
            SKIP("Native N64 fonts are not installed");
        }
        glfm3 = formats::LegendsN64Font::parse(readFile(font));
        painter.setFont(&glfm3.font, nullptr);
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    }

    GDL_NON_COPYABLE_NON_MOVABLE(NativeCaptions);
    ~NativeCaptions() = default;

    std::string caption(u32 id) const {
        const auto key = legendsN64CeremonyCaptionKey(id);
        REQUIRE(strings.has(key));
        return std::string{strings.get(key)};
    }
};

LegendsTowerCeremony::CaptionLayout endingLayout() {
    LegendsTowerCeremony ceremony;
    ceremony.bindSequences({{"REDY", 60, 1.0f / 30, true}});
    ceremony.begin({}, {});
    ceremony.queueEnding();
    ceremony.start(WorldCamera{}, Vec3{0, 0, 1}, Vec3{0, 0, -10});
    ceremony.update(1.0f / 30);
    return ceremony.captionLayout();
}
} // namespace

TEST_CASE("N64 caption blocks break only at line feeds", "[legends][dialogue][tower-ceremony]") {
    const BitmapFont font = syntheticFont();
    TextPainter painter;
    painter.setFont(&font, nullptr);
    const auto lines = [&](std::string_view text) {
        return texts(LegendsCaptionBlockBuilder{painter}.text(text).build());
    };
    CHECK(lines("AB\nBA") == std::vector<std::string>{"AB", "BA"});
    CHECK(lines("A\rB") == std::vector<std::string>{"A\rB"});
    CHECK(lines("A|B") == std::vector<std::string>{"A|B"});
    CHECK(lines("A^B") == std::vector<std::string>{"A^B"});
    CHECK(lines("A\n\nB") == std::vector<std::string>{"A", "", "B"});
    CHECK(LegendsCaptionBlockBuilder{painter}.build().lines.empty());
}

TEST_CASE("N64 caption blocks keep their authored spaces and measure them",
          "[legends][dialogue][tower-ceremony]") {
    const BitmapFont font = syntheticFont();
    TextPainter painter;
    painter.setFont(&font, nullptr);
    const auto block = LegendsCaptionBlockBuilder{painter}.text("  B\nA ").build();
    CHECK(texts(block) == std::vector<std::string>{"  B", "A "});
    CHECK(block.widest == 12);
    CHECK(LegendsCaptionBlockBuilder{painter}.text("A ").build().widest == 7);
}

TEST_CASE("N64 caption blocks stand every line on one left edge about the frame's middle",
          "[legends][dialogue][tower-ceremony]") {
    const BitmapFont font = syntheticFont();
    TextPainter painter;
    painter.setFont(&font, nullptr);
    const auto block = LegendsCaptionBlockBuilder{painter}.text("AAA\nA").top(30).build();
    CHECK(block.widest == 12);
    CHECK(block.left == kFrameWidth / 2 - 6);
    REQUIRE(block.lines.size() == 2);
    CHECK(block.lines[0].top == 30);
    CHECK(block.lines[1].top == 34);
    const auto odd = LegendsCaptionBlockBuilder{painter}.text("AAA ").build();
    CHECK(odd.widest == 15);
    CHECK(odd.left == kFrameWidth / 2 - 7);
}

TEST_CASE("N64 caption blocks rewrap only a line wider than their container",
          "[legends][dialogue][tower-ceremony]") {
    const BitmapFont font = syntheticFont();
    TextPainter painter;
    painter.setFont(&font, nullptr);
    const auto block = LegendsCaptionBlockBuilder{painter}.text("AA AA\n  A").container(10).build();
    CHECK(texts(block) == std::vector<std::string>{"AA", "AA", "  A"});
    CHECK(block.lines[2].top == 8);
    CHECK(block.widest == 10);

    const std::string word(105, 'A');
    const auto overlong = LegendsCaptionBlockBuilder{painter}.text(word + " A").build();
    CHECK(texts(overlong) == std::vector<std::string>{word, "A"});
    CHECK(overlong.widest == 420);
    CHECK(overlong.left == 0);
    CHECK(texts(LegendsCaptionBlockBuilder{painter}.text(word + " A").container(2000).build()) ==
          texts(overlong));
}

TEST_CASE("N64 caption blocks centre their drawn width and pitch at a scale",
          "[legends][dialogue][tower-ceremony]") {
    const BitmapFont font = syntheticFont();
    TextPainter painter;
    painter.setFont(&font, nullptr);
    const auto block =
        LegendsCaptionBlockBuilder{painter}.text("AAAA\nA").top(15).scale(.65f).build();
    CHECK(block.widest == 8);
    CHECK(block.left == kFrameWidth / 2 - 4);
    REQUIRE(block.lines.size() == 2);
    CHECK(block.lines[1].top == 17);
}

TEST_CASE("N64 Tower captions take e086098c's left edge and the bank's own lines",
          "[legends][assets][native-dialogue][tower-ceremony]") {
    const NativeCaptions native;
    struct Native {
        u32 id;
        s32 x;
    };
    constexpr std::array<Native, 32> kCaptions{
        {{523, 67},  {524, 72}, {525, 114}, {527, 75}, {528, 81},  {529, 117}, {530, 19},
         {531, 61},  {532, 92}, {533, 92},  {534, 93}, {535, 32},  {536, 104}, {537, 48},
         {538, 159}, {539, 75}, {540, 40},  {541, 42}, {542, 63},  {543, 36},  {544, 73},
         {545, 99},  {546, 47}, {547, 112}, {548, 69}, {549, 104}, {550, 74},  {551, 68},
         {552, 71},  {553, 37}, {554, 65},  {555, 55}}};
    for (const auto& [id, x] : kCaptions) {
        CAPTURE(id);
        const std::string text = native.caption(id);
        const auto block =
            LegendsCaptionBlockBuilder{native.painter}.text(text).top(30).scale(1).build();
        CHECK(block.left == x);
        CHECK(texts(block) == authoredLines(text));
        for (usize i = 0; i < block.lines.size(); ++i) {
            CHECK(block.lines[i].top == 30 + 11 * static_cast<s32>(i));
        }
    }
}

TEST_CASE("N64 Tower captions keep exactly their authored lines inside the frame",
          "[legends][assets][native-dialogue][tower-ceremony][ending]") {
    const NativeCaptions native;
    const auto ending = endingLayout();
    REQUIRE(ending.top == 15);
    REQUIRE(ending.width > 0);
    for (u32 id = kLegendsN64FirstCeremonyCaption;
         id < kLegendsN64FirstCeremonyCaption + kLegendsN64CeremonyCaptionCount; ++id) {
        CAPTURE(id);
        const std::string text = native.caption(id);
        if (text.empty()) {
            continue;
        }
        const auto layout = id >= 556 ? ending : LegendsTowerCeremony::CaptionLayout{};
        const f32 container = layout.width > 0 ? layout.width : LegendsN64Frame::kWidth;
        const auto block = LegendsCaptionBlockBuilder{native.painter}
                               .text(text)
                               .top(layout.top)
                               .scale(layout.scale)
                               .container(layout.width)
                               .build();
        CHECK(texts(block) == authoredLines(text));
        CHECK(block.left >= 0);
        CHECK(block.left + block.widest <= kFrameWidth);
        for (const auto& line : block.lines) {
            CHECK(static_cast<f32>(native.painter.measure(line.text, layout.scale)) <= container);
        }
    }
}

TEST_CASE("N64 ending captions keep their top strip and break where the bank breaks them",
          "[legends][assets][native-dialogue][tower-ceremony][ending]") {
    const NativeCaptions native;
    const auto ending = endingLayout();
    constexpr std::array<std::pair<u32, usize>, 4> kLines{{{556, 3}, {557, 3}, {558, 2}, {559, 3}}};
    for (const auto& [id, count] : kLines) {
        CAPTURE(id);
        const auto block = LegendsCaptionBlockBuilder{native.painter}
                               .text(native.caption(id))
                               .top(ending.top)
                               .scale(ending.scale)
                               .container(ending.width)
                               .build();
        REQUIRE(block.lines.size() == count);
        for (usize i = 0; i < count; ++i) {
            CHECK(block.lines[i].top == 15 + 7 * static_cast<s32>(i));
        }
    }
}
