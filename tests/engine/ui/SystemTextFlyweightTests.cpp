#include <algorithm>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemFont.h"
#include "engine/ui/SystemTextFlyweight.h"

#include "FakeRenderDevice.h"

namespace {

using namespace gdl;
using Catch::Approx;

using Lines = std::vector<std::string>;

constexpr u32 kLetterWidth = 10;
constexpr Rect kBox{.x = 50, .y = 98, .width = 100, .height = 15};

Image blockOf(std::string_view text, u32 pixelHeight) {
    Image block =
        Image::filled(static_cast<u32>(text.size()) * kLetterWidth, pixelHeight, Color::white());
    std::ranges::copy(text, block.pixels.begin());
    return block;
}

Lines linesNumbered(usize from, usize count) {
    Lines lines;
    for (usize number = from; number < from + count; ++number) {
        lines.push_back(std::format("line {}", number));
    }
    return lines;
}

struct TextStage {
    test::FakeRenderDevice device;
    Lines asked;
    std::vector<u32> heights;
    usize failingCall = 0;
    SystemTextFlyweight text{[this](std::string_view line, u32 pixelHeight) {
        asked.emplace_back(line);
        heights.push_back(pixelHeight);
        if (asked.size() == failingCall) {
            throw FileError("no font");
        }
        return blockOf(line, pixelHeight);
    }};

    void prepare(const Lines& lines) { text.prepare(device, lines); }

    std::vector<test::RecordedDraw> drawn(std::string_view line, const Rect& box = kBox,
                                          Color color = Color::white()) {
        device.draws.clear();
        Canvas canvas;
        canvas.begin(device, Mat4{1.0f});
        text.draw(canvas, line, box, color);
        canvas.end();
        return std::exchange(device.draws, {});
    }

    bool drawsPictureOf(std::string_view line, std::string_view given) {
        const auto draws = drawn(given);
        const auto* picture = draws.size() == 1
                                  ? dynamic_cast<const test::FakeTexture*>(draws.front().texture)
                                  : nullptr;
        return picture != nullptr &&
               picture->pixels == blockOf(line, SystemTextFlyweight::kPixelHeight).pixels;
    }

    bool drawsEach(const Lines& lines) {
        return std::ranges::all_of(
            lines, [this](const std::string& line) { return drawsPictureOf(line, line); });
    }

    bool drawsNone(const Lines& lines) {
        return std::ranges::all_of(lines,
                                   [this](const std::string& line) { return drawn(line).empty(); });
    }
};

struct PictureWatch {
    bool atRest = false;
    usize goneAtRest = 0;
    usize goneInUse = 0;
};

class WatchedTexture final : public Texture {
public:
    explicit WatchedTexture(PictureWatch& watch) : m_watch(watch) {}
    ~WatchedTexture() override { ++(m_watch.atRest ? m_watch.goneAtRest : m_watch.goneInUse); }
    GDL_NON_COPYABLE_NON_MOVABLE(WatchedTexture);

    u32 width() const override { return 1; }
    u32 height() const override { return 1; }

private:
    PictureWatch& m_watch;
};

class WatchedDevice final : public RenderDevice {
public:
    explicit WatchedDevice(PictureWatch& watch) : m_watch(watch) {}

    bool beginFrame() override { return true; }
    void endFrame() override {}
    void setClearColor(const Vec4& /*rgba*/) override {}
    Extent2D framebufferExtent() const override { return {}; }
    void setPresentation(bool /*vsync*/, u32 /*sampleCount*/) override {}
    u32 presentationSampleCount() const override { return 1; }
    void setTextureFiltering(u32 /*filtering*/) override {}
    void setSmoothSprites(bool /*enabled*/) override {}
    void setAuthoredSilhouettes(bool /*enabled*/) override {}
    std::unique_ptr<Texture> createTexture(const TextureDesc& /*desc*/,
                                           std::span<const u8> /*rgba8Pixels*/) override {
        if (failing) {
            throw std::runtime_error("no memory");
        }
        m_watch.atRest = false;
        return std::make_unique<WatchedTexture>(m_watch);
    }
    void updateTexture(Texture& /*texture*/, std::span<const u8> /*rgba8Pixels*/) override {}
    const Texture& whiteTexture() const override { return m_white; }
    void draw(const ImmediateBatch& /*batch*/, const Texture& /*texture*/,
              const Mat4& /*transform*/, const DrawState& /*state*/) override {}
    void waitIdle() override { m_watch.atRest = true; }
    bool applyDepthOfField(const DepthOfField& /*settings*/) override { return false; }
    bool applyBloom() override { return false; }
    void addHeatSource(const HeatSource& /*source*/) override {}
    bool applyAmbientOcclusion(const AmbientOcclusion& /*settings*/) override { return false; }

    bool failing = false;

private:
    PictureWatch& m_watch;
    test::FakeTexture m_white{1, 1};
};

TEST_CASE("a line of system text is made once", "[ui][system-text]") {
    TextStage stage;
    stage.prepare({"night-watch", "night-watch"});
    stage.prepare({"night-watch"});
    CHECK(stage.asked == Lines{"night-watch"});
    CHECK(stage.device.texturesCreated == 1);
    CHECK(stage.text.kept() == 1);
    stage.prepare({"night-watch", "day-watch"});
    CHECK(stage.asked == Lines{"night-watch", "day-watch"});
    CHECK(stage.device.texturesCreated == 2);
    CHECK(stage.drawsEach({"night-watch", "day-watch"}));
    CHECK(stage.device.texturesCreated == 2);
}

TEST_CASE("each line is drawn from its own picture", "[ui][system-text]") {
    TextStage stage;
    const Lines lines{"dawn-watch", "dusk-watch", "watch"};
    stage.prepare(lines);
    REQUIRE(stage.text.kept() == 3);
    for (const std::string& line : lines) {
        CAPTURE(line);
        CHECK(stage.drawsPictureOf(line, line));
        const auto draws = stage.drawn(line);
        REQUIRE(draws.size() == 1);
        const f32 width = test::maxCorner(draws.front()).x - test::minCorner(draws.front()).x;
        CHECK(width == Approx(static_cast<f64>(line.size() * kLetterWidth) * 15.0 / 32.0));
    }
}

TEST_CASE("the picture is smooth and does not repeat", "[ui][system-text]") {
    TextStage stage;
    stage.prepare({"abc"});
    CHECK(stage.heights == std::vector<u32>{SystemTextFlyweight::kPixelHeight});
    CHECK(SystemTextFlyweight::kPixelHeight == 32);
    CHECK(stage.device.lastTextureDesc.width == 3 * kLetterWidth);
    CHECK(stage.device.lastTextureDesc.height == 32);
    CHECK(stage.device.lastTextureDesc.filter == TextureFilter::Linear);
    CHECK(stage.device.lastTextureDesc.wrap == TextureWrap::ClampToEdge);
    CHECK(stage.device.lastTextureDesc.wrapDown() == TextureWrap::ClampToEdge);
    CHECK(stage.drawsPictureOf("abc", "abc"));
}

TEST_CASE("a character that cannot be drawn becomes a question mark", "[ui][system-text]") {
    for (const char outside : {'\x01', '\n', '\x1F', '\x7F', '\x80', '\xFF'}) {
        CAPTURE(static_cast<s32>(outside));
        TextStage stage;
        const std::string given{'a', outside, 'b'};
        stage.prepare({given});
        CHECK(stage.asked == Lines{"a?b"});
        CHECK(stage.drawsPictureOf("a?b", given));
        CHECK(stage.drawsPictureOf("a?b", "a?b"));
    }
    TextStage stage;
    stage.prepare({" ~"});
    CHECK(stage.asked == Lines{" ~"});
}

TEST_CASE("an empty line makes and draws nothing", "[ui][system-text]") {
    TextStage stage;
    stage.prepare({"", ""});
    CHECK(stage.asked.empty());
    CHECK(stage.device.texturesCreated == 0);
    CHECK(stage.text.kept() == 0);
    CHECK(stage.drawsNone({""}));
}

TEST_CASE("a line that nobody prepared is not drawn", "[ui][system-text]") {
    TextStage stage;
    stage.prepare({"night-watch"});
    CHECK(stage.drawsNone({"night-watch-", "night-watc"}));
    CHECK(stage.asked == Lines{"night-watch"});
}

TEST_CASE("a line is never cut", "[ui][system-text]") {
    TextStage stage;
    const std::string longest(257, 'm');
    stage.prepare({longest});
    CHECK(stage.asked == Lines{longest});

    SystemTextFlyweight text;
    CHECK_THROWS_AS(text.prepare(stage.device, Lines{longest}), FormatError);
    CHECK(text.kept() == 0);
}

TEST_CASE("a wide line shrinks into its box", "[ui][system-text]") {
    TextStage stage;
    const std::string wide(40, 'm');
    const Color color = Color::rgba(1, 2, 3, 4);
    stage.prepare({wide});
    const auto draws = stage.drawn(wide, kBox, color);
    REQUIRE(draws.size() == 1);
    const Vec2 corner = test::minCorner(draws.front());
    const Vec2 size = test::maxCorner(draws.front()) - corner;
    CHECK(corner.x == Approx(kBox.x));
    CHECK(corner.y == Approx(kBox.y));
    CHECK(size.x == Approx(100));
    CHECK(size.y == Approx(8));
    CHECK(std::ranges::all_of(draws.front().vertices, [&color](const ImmediateVertex& vertex) {
        return vertex.color == color;
    }));
}

TEST_CASE("a short line keeps the height of its box", "[ui][system-text]") {
    TextStage stage;
    stage.prepare({"ab"});
    const auto draws = stage.drawn("ab");
    REQUIRE(draws.size() == 1);
    const Vec2 corner = test::minCorner(draws.front());
    const Vec2 size = test::maxCorner(draws.front()) - corner;
    CHECK(corner.x == Approx(kBox.x));
    CHECK(corner.y == Approx(kBox.y));
    CHECK(size.x == Approx(20.0 * 15.0 / 32.0));
    CHECK(size.y == Approx(15));
}

TEST_CASE("lines are let go together and only when the device rests", "[ui][system-text]") {
    CHECK(SystemTextFlyweight::kMostKept == 64);
    TextStage stage;
    const Lines before = linesNumbered(0, 60);
    stage.prepare(before);
    REQUIRE(stage.text.kept() == 60);

    SECTION("one line too many lets go of all that the view does not name") {
        const Lines after = linesNumbered(60, 10);
        stage.prepare(after);
        CHECK(stage.device.idleWaits == 1);
        CHECK(stage.text.kept() == 10);
        CHECK(stage.drawsEach(after));
        CHECK(stage.drawsNone(before));
    }
    SECTION("a line that the view still names stays and is not made again") {
        const Lines after = linesNumbered(55, 10);
        stage.prepare(after);
        CHECK(stage.device.idleWaits == 1);
        CHECK(stage.text.kept() == 10);
        CHECK(stage.asked.size() == 65);
        CHECK(stage.drawsEach(after));
    }
    SECTION("as many lines as are kept let go of nothing") {
        const Lines after = linesNumbered(60, 4);
        stage.prepare(after);
        CHECK(stage.device.idleWaits == 0);
        CHECK(stage.text.kept() == 64);
        CHECK(stage.drawsEach(before));
        CHECK(stage.drawsEach(after));
    }
}

TEST_CASE("the device rests before a picture goes", "[ui][system-text]") {
    PictureWatch watch;
    WatchedDevice device(watch);
    SystemTextFlyweight text(blockOf);
    text.prepare(device, linesNumbered(0, 64));
    CHECK(watch.goneInUse == 0);
    CHECK(watch.goneAtRest == 0);

    text.prepare(device, linesNumbered(64, 1));
    CHECK(watch.goneInUse == 0);
    CHECK(watch.goneAtRest == 64);

    text.prepare(device, linesNumbered(65, 1));
    text.release(device);
    CHECK(watch.goneInUse == 0);
    CHECK(watch.goneAtRest == 66);
}

TEST_CASE("a view with more lines than are kept stays whole", "[ui][system-text]") {
    TextStage stage;
    const Lines view = linesNumbered(0, 65);
    for (s32 step = 0; step < 2; ++step) {
        stage.prepare(view);
        CHECK(stage.asked.size() == 65);
        CHECK(stage.device.texturesCreated == 65);
        CHECK(stage.device.idleWaits == 0);
        CHECK(stage.text.kept() == 65);
    }
    CHECK(stage.drawsEach(view));
}

TEST_CASE("a font that fails leaves what stands", "[ui][system-text]") {
    TextStage stage;
    const Lines before = linesNumbered(0, 60);
    stage.prepare(before);
    stage.failingCall = 62;
    const Lines after = linesNumbered(60, 10);
    CHECK_THROWS_AS(stage.prepare(after), FileError);
    CHECK(stage.asked.size() == 62);
    CHECK(stage.device.idleWaits == 0);
    CHECK(stage.drawsEach(before));
    CHECK(stage.drawsNone({after[1]}));

    stage.prepare(after);
    CHECK(stage.device.idleWaits == 1);
    CHECK(stage.text.kept() == 10);
    CHECK(stage.drawsEach(after));
}

TEST_CASE("a device that fails leaves what stands", "[ui][system-text]") {
    PictureWatch watch;
    WatchedDevice device(watch);
    SystemTextFlyweight text(blockOf);
    text.prepare(device, linesNumbered(0, 60));
    device.failing = true;
    CHECK_THROWS_AS(text.prepare(device, linesNumbered(60, 10)), std::runtime_error);
    CHECK(watch.goneInUse == 0);
    CHECK(watch.goneAtRest == 0);
    CHECK(text.kept() == 60);
    text.release(device);
}

TEST_CASE("letting go waits once", "[ui][system-text]") {
    TextStage stage;
    stage.text.release(stage.device);
    CHECK(stage.device.idleWaits == 0);
    stage.prepare({"night-watch", "day-watch"});
    stage.text.release(stage.device);
    stage.text.release(stage.device);
    CHECK(stage.device.idleWaits == 1);
    CHECK(stage.text.kept() == 0);
    CHECK(stage.drawsNone({"night-watch", "day-watch"}));
}

TEST_CASE("the system's own font gives a picture", "[ui][system-text]") {
    test::FakeRenderDevice device;
    device.logCreatedTextures = true;
    SystemTextFlyweight text;
    text.prepare(device, Lines{"night-watch"});
    REQUIRE(device.createdTextures.size() == 1);
    CHECK(std::ranges::equal(
        device.createdTextures.front().pixels,
        rasterizeSystemText("night-watch", SystemTextFlyweight::kPixelHeight).pixels));
    CHECK(device.lastTextureDesc.width > 0);
    CHECK(device.lastTextureDesc.height >= SystemTextFlyweight::kPixelHeight);
    CHECK(text.kept() == 1);
    text.release(device);
}

} // namespace
