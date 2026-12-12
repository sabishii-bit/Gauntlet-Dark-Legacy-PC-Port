#include <algorithm>
#include <array>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/render/RenderTypes.h"

#include "FakeRenderDevice.h"
#include "game/hud/LinkIndicator.h"
#include "game/hud/PeerLinkPanel.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;
using Measure = PeerLinkPanel::Measure;
using Row = PeerLinkPanel::Row;

constexpr std::array<Measure, 3> kMeasures{Measure{20, 18}, Measure{28, 12}, Measure{9, 24}};
constexpr Color kRed = Color::rgba(224, 32, 32);
constexpr Color kBlue = Color::rgba(32, 64, 240);

usize quadsOf(const test::FakeRenderDevice& device, Color color) {
    usize vertices = 0;
    for (const auto& draw : device.draws) {
        vertices += static_cast<usize>(std::ranges::count_if(
            draw.vertices, [&](const ImmediateVertex& v) { return v.color == color; }));
    }
    return vertices / 6;
}
} // namespace

TEST_CASE("the figure beside the mark is the round trip alone", "[hud][peer-links]") {
    CHECK(PeerLinkPanel::figure(12) == "12 ms");
    CHECK(PeerLinkPanel::figure(140) == "140 ms");
    CHECK(PeerLinkPanel::figure(0) == "0 ms");
    CHECK(PeerLinkPanel::figure(-1) == "ping ?");
}

TEST_CASE("connection boxes stand against the window's right edge whatever its shape",
          "[hud][peer-links]") {
    // 16:9, 16:10, 4:3 and the game's own 640:448 picture.
    for (const Extent2D extent :
         {Extent2D{1920, 1080}, Extent2D{1920, 1200}, Extent2D{1024, 768}, Extent2D{1280, 896}}) {
        CAPTURE(extent.width, extent.height);
        const f32 width = PeerLinkPanel::windowWidth(extent);
        CHECK(width == Approx(384.0 * extent.width / extent.height));
        const auto boxes = PeerLinkPanel::layout(kMeasures, extent);
        REQUIRE(boxes.size() == kMeasures.size());
        for (const auto& box : boxes) {
            CHECK(box.area.right() == Approx(width - PeerLinkPanel::kMargin));
        }
        CHECK(boxes.front().area.y == Approx(PeerLinkPanel::kMargin));
    }
    // On a 16:9 window the picture leaves a column each side, and the stack fits in it.
    const Extent2D wide{1920, 1080};
    const f32 width = PeerLinkPanel::windowWidth(wide);
    const f32 frameRight = (width + 384.0f * 640 / 448) / 2;
    for (const auto& box : PeerLinkPanel::layout(kMeasures, wide)) {
        CHECK(box.area.x > frameRight);
    }
}

TEST_CASE("connection boxes stack in order, one width, the same size in any resolution",
          "[hud][peer-links]") {
    const auto boxes = PeerLinkPanel::layout(kMeasures, {1920, 1080});
    REQUIRE(boxes.size() == 3);
    const f32 mark = LinkIndicator::size(PeerLinkPanel::kMarkScale).x;
    // The widest need is the third row's mark, gap and figure.
    const f32 inner = mark + PeerLinkPanel::kMarkGap + 24;
    REQUIRE(inner > 28);
    for (usize index = 0; index < boxes.size(); ++index) {
        CAPTURE(index);
        const auto& box = boxes[index];
        CHECK(box.area.width == Approx(inner + 2 * PeerLinkPanel::kPadding));
        CHECK(box.area.height == PeerLinkPanel::kBoxHeight);
        CHECK(box.area.y ==
              Approx(PeerLinkPanel::kMargin +
                     static_cast<f32>(index) * (PeerLinkPanel::kBoxHeight + PeerLinkPanel::kGap)));
        // The name on top, the mark under it at the left and the figure beside the mark.
        CHECK(box.name.x == Approx(box.area.x + PeerLinkPanel::kPadding));
        CHECK(box.name.y == box.area.y);
        CHECK(box.name.width == kMeasures[index].name);
        CHECK(box.mark.x == box.name.x);
        CHECK(box.mark.y > box.name.y);
        CHECK(box.mark.y + LinkIndicator::size(PeerLinkPanel::kMarkScale).y ==
              Approx(box.area.y + PeerLinkPanel::kMarkBottom));
        CHECK(box.figure.x == Approx(box.mark.x + mark + PeerLinkPanel::kMarkGap));
        CHECK(box.figure.width == kMeasures[index].figure);
        CHECK(box.figure.y > box.name.y);
        CHECK(box.figure.right() <= box.area.right() - PeerLinkPanel::kPadding + 0.001f);
        CHECK(box.name.right() <= box.area.right() - PeerLinkPanel::kPadding + 0.001f);
    }
    // 720p, 1080p and 1440p lay out alike in window units.
    for (const Extent2D extent : {Extent2D{1280, 720}, Extent2D{2560, 1440}}) {
        const auto other = PeerLinkPanel::layout(kMeasures, extent);
        REQUIRE(other.size() == boxes.size());
        for (usize index = 0; index < boxes.size(); ++index) {
            CHECK(other[index].area.x == Approx(boxes[index].area.x));
            CHECK(other[index].area.width == Approx(boxes[index].area.width));
            CHECK(other[index].area.y == Approx(boxes[index].area.y));
        }
    }
    CHECK(PeerLinkPanel::layout({}, {1920, 1080}).empty());
    CHECK(PeerLinkPanel::layout(kMeasures, {0, 0}).empty());
}

TEST_CASE("a connection box names its player in their colour over the mark and the figure",
          "[hud][peer-links]") {
    test::FakeRenderDevice device;
    PeerLinkPanel panel;
    CHECK(panel.inset() == 0);
    panel.render(device, {1920, 1080});
    CHECK(device.draws.empty()); // nothing to show
    const std::array rows{Row{"HOST", kRed, 23}, Row{"GUEST", kBlue, -1}};
    panel.update(device, rows);
    CHECK(panel.rows() == std::vector<Row>(rows.begin(), rows.end()));
    CHECK(device.texturesCreated == 4); // two names, two figures
    panel.render(device, {1920, 1080});
    REQUIRE_FALSE(device.draws.empty());
    for (const auto& draw : device.draws) {
        CHECK_FALSE(draw.state.depthTest);
        CHECK_FALSE(draw.state.depthWrite);
    }
    // Two translucent backdrops; the names tinted; a good link lit and an unknown one dark.
    CHECK(quadsOf(device, PeerLinkPanel::kBackdrop) == 2);
    CHECK(quadsOf(device, kRed) == 1);
    CHECK(quadsOf(device, kBlue) == 1);
    CHECK(quadsOf(device, LinkIndicator::color(LinkQuality::Good)) == 4);
    CHECK(quadsOf(device, LinkIndicator::unlit()) == 4);
    // The first name stands at the top of the stack, inside the window's right margin.
    const f32 right = PeerLinkPanel::windowWidth({1920, 1080}) - PeerLinkPanel::kMargin;
    for (const auto& draw : device.draws) {
        if (!draw.vertices.empty() && draw.vertices.front().color == kRed) {
            CHECK(test::maxCorner(draw).x <= right);
            CHECK(test::minCorner(draw).y == Approx(PeerLinkPanel::kMargin));
        }
    }
    CHECK(panel.inset() > PeerLinkPanel::kMargin);
    CHECK(panel.inset() < 60); // fits the column beside the picture on a 16:9 window

    // Unchanged rows rasterize nothing; a new figure rasterizes that figure alone.
    panel.update(device, rows);
    CHECK(device.texturesCreated == 4);
    auto changed = rows;
    changed[1].pingMs = 140;
    panel.update(device, changed);
    CHECK(device.texturesCreated == 5);
    device.draws.clear();
    panel.render(device, {1920, 1080});
    CHECK(quadsOf(device, LinkIndicator::color(LinkQuality::Weak)) == 2);

    // A player gone leaves one box fewer.
    panel.update(device, std::span{changed}.first(1));
    device.draws.clear();
    panel.render(device, {1920, 1080});
    CHECK(quadsOf(device, PeerLinkPanel::kBackdrop) == 1);
    CHECK(quadsOf(device, kBlue) == 0);
    panel.clear();
    CHECK(panel.inset() == 0);
    device.draws.clear();
    panel.render(device, {1920, 1080});
    CHECK(device.draws.empty());
}

TEST_CASE("connection boxes keep their width as the figures change", "[hud][peer-links]") {
    // A box keeps room for the widest figure; each figure is drawn at its own width in it.
    constexpr f32 kRoom = 40;
    const f32 mark = LinkIndicator::size(PeerLinkPanel::kMarkScale).x;
    const auto boxes = PeerLinkPanel::layout(kMeasures, {1920, 1080}, kRoom);
    REQUIRE(boxes.size() == kMeasures.size());
    for (usize index = 0; index < boxes.size(); ++index) {
        CAPTURE(index);
        CHECK(boxes[index].area.width ==
              Approx(mark + PeerLinkPanel::kMarkGap + kRoom + 2 * PeerLinkPanel::kPadding));
        CHECK(boxes[index].figure.width == kMeasures[index].figure);
    }
    // A name wider than that still widens them.
    const std::array wide{Measure{90, 10}};
    CHECK(PeerLinkPanel::layout(wide, {1920, 1080}, kRoom).front().area.width ==
          Approx(90 + 2 * PeerLinkPanel::kPadding));

    // On screen, with a short name, so that the figure decides the width: a ping crossing
    // 100 ms, going unknown, or any figure up to the slowest kept room for moves nothing.
    test::FakeRenderDevice device;
    PeerLinkPanel panel;
    CHECK(panel.figureRoom() == 0);
    const auto insetAt = [&](s32 pingMs) {
        const std::array rows{Row{"AL", kRed, pingMs}};
        panel.update(device, rows);
        return panel.inset();
    };
    const f32 inset = insetAt(24);
    REQUIRE(panel.figureRoom() > 0);
    const f32 right = PeerLinkPanel::windowWidth({1920, 1080}) - PeerLinkPanel::kMargin;
    for (const s32 pingMs : {7, 99, 100, 168, 236, 480, 888, PeerLinkPanel::kWidestPingMs, -1}) {
        CAPTURE(pingMs);
        CHECK(insetAt(pingMs) == inset);
        device.draws.clear();
        panel.render(device, {1920, 1080});
        REQUIRE_FALSE(device.draws.empty());
        for (const auto& draw : device.draws) {
            CHECK(test::minCorner(draw).x >= right + PeerLinkPanel::kMargin - inset - 0.001f);
            CHECK(test::maxCorner(draw).x <= right + 0.001f);
        }
    }
}

TEST_CASE("connection boxes give way to a scroll over the picture where no margin holds them",
          "[hud][peer-links]") {
    const Vec2 picture{640, 448};
    constexpr f32 kInset = 40; // about the stack of a box with a three-figure ping
    const std::array windows{Extent2D{1280, 896}, Extent2D{1024, 768}, Extent2D{1920, 1200},
                             Extent2D{1920, 1080}, Extent2D{2560, 1080}};
    // With nothing over the picture they stand at the right edge of every window.
    for (const Extent2D extent : windows) {
        CAPTURE(extent.width, extent.height);
        CHECK(PeerLinkPanel::shows(kInset, extent, picture, false));
    }
    // Under a scroll the default window, 4:3 and 16:10 have no margin wide enough; the
    // wide windows keep them beside the picture.
    CHECK_FALSE(PeerLinkPanel::shows(kInset, {1280, 896}, picture, true));
    CHECK_FALSE(PeerLinkPanel::shows(kInset, {1024, 768}, picture, true));
    CHECK_FALSE(PeerLinkPanel::shows(kInset, {1920, 1200}, picture, true));
    CHECK(PeerLinkPanel::shows(kInset, {1920, 1080}, picture, true));
    CHECK(PeerLinkPanel::shows(kInset, {2560, 1080}, picture, true));
    // It is the stack's width against the margin: 16:10 leaves about 33 units.
    CHECK(PeerLinkPanel::shows(30, {1920, 1200}, picture, true));
    CHECK_FALSE(PeerLinkPanel::shows(36, {1920, 1200}, picture, true));

    // A real stack fits beside the picture on a 16:9 window and covers it on the default one.
    test::FakeRenderDevice device;
    PeerLinkPanel panel;
    const std::array rows{Row{"WILLOW", kRed, 24}, Row{"MERLIN", kBlue, 95},
                          Row{"ROBIN", kRed, 168}};
    panel.update(device, rows);
    REQUIRE(panel.inset() > PeerLinkPanel::kMargin);
    CHECK(PeerLinkPanel::shows(panel.inset(), {1920, 1080}, picture, true));
    CHECK_FALSE(PeerLinkPanel::shows(panel.inset(), {1280, 896}, picture, true));
    CHECK(PeerLinkPanel::shows(panel.inset(), {1280, 896}, picture, false));
}
