#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Error.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/AmbientOcclusion.h"
#include "engine/render/DepthOfField.h"
#include "engine/render/HeatDistortion.h"
#include "engine/render/Image.h"
#include "engine/render/ImmediateBatch.h"
#include "engine/render/RenderDevice.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemFont.h"
#include "engine/ui/SystemTextFlyweight.h"

#include "FakeRenderDevice.h"
#include "LogCapture.h"
#include "game/menu/AddonPageFacade.h"
#include "game/menu/addons/AddonPageLayout.h"
#include "game/menu/addons/AddonPageLimits.h"
#include "game/menu/addons/AddonPageWordFlyweight.h"

namespace {

using namespace gdl;
using gdl::game::AddonPageFacade;
using gdl::game::AddonPageLayout;
using gdl::game::AddonPageLimits;
using gdl::game::AddonPageLinks;
using gdl::game::AddonPageRowAreas;
using gdl::game::AddonPageWordFlyweight;
using gdl::game::rowAreas;
using gdl::game::rowsBelow;
using gdl::game::runLineArea;

using Names = std::vector<std::string>;
using Rows = std::vector<AddonRow>;
using ListPointer = std::shared_ptr<const MountedAddonList>;

constexpr u32 kLetterWidth = SystemTextFlyweight::kPixelHeight;
constexpr f32 kFrameWidth = 640.0f;
constexpr f32 kFrameHeight = 448.0f;
constexpr f32 kRounding = 0.001f;
constexpr Color kSmallText = Color::rgba(170, 170, 190);
constexpr Color kAttention = Color::rgba(235, 190, 110);
constexpr Color kMounted = Color::rgba(150, 215, 160);
constexpr Color kButton = Color::rgba(92, 25, 130, 220);
constexpr Rect kButtonText{.x = 50, .y = 305, .width = 412, .height = 18};
constexpr std::string_view kBothKinds =
    "addons.contents addons.kind.stageList, addons.kind.roomPreset";

struct PlacedText {
    std::string text;
    Vec2 corner{0.0f};

    bool operator==(const PlacedText&) const = default;
};

struct Shape {
    std::string text;
    Rect area;
    Color color;
    usize corners = 0;

    bool isText() const { return !text.empty(); }
    bool isFill() const { return text.empty() && corners == 6; }
    bool isMark() const { return corners == 3; }
};

Image pictureOf(std::string_view text, u32 pixelHeight) {
    Image picture =
        Image::filled(static_cast<u32>(text.size()) * kLetterWidth, pixelHeight, Color::white());
    std::ranges::copy(text, picture.pixels.begin());
    return picture;
}

std::string textOf(const Texture& texture) {
    const auto& picture = dynamic_cast<const test::FakeTexture&>(texture);
    const auto letters = std::span(picture.pixels).first(picture.width() / kLetterWidth);
    return {letters.begin(), letters.end()};
}

Rect areaOf(std::span<const ImmediateVertex> corners) {
    const auto [left, right] = std::ranges::minmax(
        corners, {}, [](const ImmediateVertex& corner) { return corner.position.x; });
    const auto [top, bottom] = std::ranges::minmax(
        corners, {}, [](const ImmediateVertex& corner) { return corner.position.y; });
    return {.x = left.position.x,
            .y = top.position.y,
            .width = right.position.x - left.position.x,
            .height = bottom.position.y - top.position.y};
}

PlacedText at(const Rect& area, std::string_view text) {
    return {.text = std::string(text), .corner = {area.x, area.y}};
}

bool isInside(const Rect& inner, const Rect& outer) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() + kRounding &&
           inner.bottom() <= outer.bottom() + kRounding;
}

std::string lookedUp(std::string_view id) {
    const bool takesAValue = id == "addons.contents" || id == "addons.notLoaded";
    return std::string(id) + (takesAValue ? " {}" : "");
}

AddonRow addonRow(std::string_view addon, AddonRowState state = AddonRowState::Mounted,
                  std::optional<std::string> code = std::nullopt, Names kinds = {}) {
    return {.id = {},
            .addon = std::string(addon),
            .kinds = std::move(kinds),
            .state = state,
            .code = std::move(code)};
}

ListPointer listOf(Rows rows) {
    return std::make_shared<const MountedAddonList>(
        MountedAddonList{.mode = StoreMode::Writer, .settled = true, .rows = std::move(rows)});
}

Rows numberedRows(usize count, AddonRowState state = AddonRowState::Mounted) {
    Rows rows;
    for (usize number = 0; number < count; ++number) {
        rows.push_back(addonRow("addon-" + std::to_string(number), state));
    }
    return rows;
}

struct PageStage {
    test::FakeRenderDevice device;
    ListPointer list;
    Names askedWords;
    Names madeTexts;
    usize failingText = 0;
    AddonPageFacade page;

    AddonPageLinks links() {
        return {.addons = [this] { return list; },
                .words =
                    [this](std::string_view id) {
                        askedWords.emplace_back(id);
                        return lookedUp(id);
                    },
                .rasterizer =
                    [this](std::string_view text, u32 pixelHeight) {
                        madeTexts.emplace_back(text);
                        if (madeTexts.size() == failingText) {
                            throw FileError("no font");
                        }
                        return pictureOf(text, pixelHeight);
                    }};
    }

    bool open(ListPointer shown) {
        list = std::move(shown);
        return page.open(device, links());
    }

    std::vector<test::RecordedDraw> drawn() {
        device.draws.clear();
        page.render(device, makeScreenProjection(kFrameWidth, kFrameHeight), kFrameWidth,
                    kFrameHeight);
        return std::exchange(device.draws, {});
    }

    std::vector<Shape> shapes() {
        std::vector<Shape> shapes;
        for (const test::RecordedDraw& draw : drawn()) {
            const bool isFill = draw.texture == &device.whiteTexture();
            const usize corners = draw.vertices.size() == 3 ? 3 : 6;
            for (usize first = 0; first < draw.vertices.size(); first += corners) {
                const auto shape = std::span(draw.vertices).subspan(first, corners);
                shapes.push_back({.text = isFill ? std::string{} : textOf(*draw.texture),
                                  .area = areaOf(shape),
                                  .color = shape.front().color,
                                  .corners = corners});
            }
        }
        return shapes;
    }

    std::vector<PlacedText> texts() {
        std::vector<PlacedText> texts;
        for (const Shape& shape : shapes()) {
            if (shape.isText()) {
                texts.push_back(at(shape.area, shape.text));
            }
        }
        return texts;
    }

    std::optional<Shape> textIn(const Rect& area) {
        for (Shape& shape : shapes()) {
            if (shape.isText() && shape.area.x == area.x && shape.area.y == area.y) {
                return std::move(shape);
            }
        }
        return std::nullopt;
    }

    std::string wordsIn(const Rect& area) {
        const std::optional<Shape> text = textIn(area);
        return text.has_value() ? text->text : std::string{};
    }
};

class FailingDevice final : public RenderDevice {
public:
    FailingDevice() = default;
    ~FailingDevice() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(FailingDevice);

    bool beginFrame() override { return true; }
    void endFrame() override {}
    void setClearColor(const Vec4& /*rgba*/) override {}
    Extent2D framebufferExtent() const override { return {}; }
    void setPresentation(bool /*vsync*/, u32 /*sampleCount*/) override {}
    u32 presentationSampleCount() const override { return 1; }
    void setTextureFiltering(u32 /*filtering*/) override {}
    void setSmoothSprites(bool /*enabled*/) override {}
    void setAuthoredSilhouettes(bool /*enabled*/) override {}
    std::unique_ptr<Texture> createTexture(const TextureDesc& desc,
                                           std::span<const u8> /*rgba8Pixels*/) override {
        if (picturesLeft == 0) {
            throw std::runtime_error("no memory");
        }
        --picturesLeft;
        return std::make_unique<test::FakeTexture>(desc.width, desc.height);
    }
    void updateTexture(Texture& /*texture*/, std::span<const u8> /*rgba8Pixels*/) override {}
    const Texture& whiteTexture() const override { return m_white; }
    void draw(const ImmediateBatch& /*batch*/, const Texture& /*texture*/,
              const Mat4& /*transform*/, const DrawState& /*state*/) override {}
    void waitIdle() override {
        if (isLost) {
            throw std::runtime_error("device lost");
        }
    }
    bool applyDepthOfField(const DepthOfField& /*settings*/) override { return false; }
    bool applyBloom() override { return false; }
    void addHeatSource(const HeatSource& /*source*/) override {}
    bool applyAmbientOcclusion(const AmbientOcclusion& /*settings*/) override { return false; }

    usize picturesLeft = 100;
    bool isLost = false;

private:
    test::FakeTexture m_white{1, 1};
};

} // namespace

TEST_CASE("each add-on has a row, and each fact about it a place of its own",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(
        listOf({addonRow("night-watch", AddonRowState::Mounted, std::nullopt, {"stage-list"}),
                addonRow("old-harbor", AddonRowState::LeftOut, "package.corrupt", {"room-preset"}),
                addonRow("loud-bells", AddonRowState::Stopped, "package.changed",
                         {"room-preset", "stage-list"}),
                addonRow("two-towns", AddonRowState::Pending)})));
    CHECK(stage.page.isOpen());

    const auto areas = [](usize row) { return rowAreas(rowsBelow(0), row); };
    CHECK(stage.texts() == std::vector<PlacedText>{
                               at(AddonPageLayout::kTitleArea, "addons.title"),
                               at(areas(0).id, "night-watch"),
                               at(areas(0).state, "addons.state.mounted"),
                               at(areas(0).kinds, "addons.contents addons.kind.stageList"),
                               at(areas(0).saves, "addons.saves.usual"),
                               at(areas(1).id, "old-harbor"),
                               at(areas(1).state, "addons.state.leftOut"),
                               at(areas(1).kinds, "addons.contents addons.kind.roomPreset"),
                               at(areas(1).saves, "addons.saves.usual"),
                               at(areas(1).code, "package.corrupt"),
                               at(areas(2).id, "loud-bells"),
                               at(areas(2).state, "addons.state.stopped"),
                               at(areas(2).kinds, kBothKinds),
                               at(areas(2).saves, "addons.saves.usual"),
                               at(areas(2).code, "package.changed"),
                               at(areas(3).id, "two-towns"),
                               at(areas(3).state, "addons.state.pending"),
                               at(areas(3).saves, "addons.saves.usual"),
                               at(kButtonText, "addons.back"),
                           });
}

TEST_CASE("a fact without a value leaves its place empty", "[game][menu][addon-page]") {
    PageStage stage;
    AddonRow row = addonRow("night-watch", AddonRowState::LeftOut, std::nullopt, {"night-music"});
    row.saveEffect = SaveEffect::More;
    REQUIRE(stage.open(listOf({row})));
    const AddonPageRowAreas areas = rowAreas(rowsBelow(0), 0);
    CHECK(stage.texts() == std::vector<PlacedText>{
                               at(AddonPageLayout::kTitleArea, "addons.title"),
                               at(areas.id, "night-watch"),
                               at(areas.state, "addons.state.leftOut"),
                               at(kButtonText, "addons.back"),
                           });
}

TEST_CASE("the colour of the state word shows which add-on needs a look",
          "[game][menu][addon-page]") {
    AddonRow resting = addonRow("two-towns");
    resting.note = "definition.clash";
    const std::array<std::pair<AddonRow, Color>, 6> rows{
        std::pair{addonRow("night-watch"), kMounted},
        std::pair{addonRow("old-harbor", AddonRowState::Pending), kSmallText},
        std::pair{addonRow("loud-bells", AddonRowState::Stopped, "package.changed"), kAttention},
        std::pair{addonRow("tall-grass", AddonRowState::LeftOut, "package.corrupt"), kAttention},
        std::pair{addonRow("dry-well", AddonRowState::LeftOut), kAttention},
        std::pair{resting, kAttention}};
    PageStage stage;
    for (const auto& [row, color] : rows) {
        CAPTURE(row.addon);
        AddonRow shown = row;
        shown.kinds = {"stage-list"};
        REQUIRE(stage.open(listOf({shown})));
        const AddonPageRowAreas areas = rowAreas(rowsBelow(0), 0);
        const auto colorIn = [&stage](const Rect& area) {
            const std::optional<Shape> text = stage.textIn(area);
            return text.has_value() ? text->color : Color::transparent();
        };
        CHECK(colorIn(areas.state) == color);
        CHECK(colorIn(areas.id) == Color::white());
        CHECK(colorIn(areas.kinds) == kSmallText);
        CHECK(colorIn(areas.saves) == kSmallText);
        const std::optional<std::string>& reason = row.note.has_value() ? row.note : row.code;
        CHECK(stage.wordsIn(areas.code) == reason.value_or(""));
        CHECK(colorIn(areas.code) == (reason.has_value() ? kSmallText : Color::transparent()));
    }
}

TEST_CASE("one line tells what the store is doing, and the rows stand below it",
          "[game][menu][addon-page]") {
    struct RunCase {
        std::optional<StoreMode> mode = std::nullopt;
        std::optional<std::string> code = std::nullopt;
        bool settled = false;
        std::string_view alone;
        std::string_view withARow;
    };
    const std::array<RunCase, 7> cases{
        RunCase{.mode = std::nullopt, .alone = "addons.loading", .withARow = "addons.loading"},
        RunCase{.mode = StoreMode::Writer, .alone = "addons.loading", .withARow = "addons.loading"},
        RunCase{
            .mode = StoreMode::Waiting, .alone = "addons.waiting", .withARow = "addons.waiting"},
        RunCase{.mode = StoreMode::Unavailable,
                .code = "store.index-unreadable",
                .alone = "addons.unavailable (store.index-unreadable)",
                .withARow = "addons.unavailable (store.index-unreadable)"},
        RunCase{.mode = StoreMode::Unavailable,
                .alone = "addons.unavailable",
                .withARow = "addons.unavailable"},
        RunCase{.mode = StoreMode::Writer, .settled = true, .alone = "addons.none", .withARow = ""},
        RunCase{.mode = StoreMode::Empty, .settled = true, .alone = "addons.none", .withARow = ""}};
    PageStage stage;
    for (const RunCase& run : cases) {
        CAPTURE(run.alone, run.settled);
        MountedAddonList list{
            .mode = run.mode, .modeCode = run.code, .settled = run.settled, .rows = {}};
        REQUIRE(stage.open(std::make_shared<const MountedAddonList>(list)));
        CHECK(stage.texts() == std::vector<PlacedText>{
                                   at(AddonPageLayout::kTitleArea, "addons.title"),
                                   at(runLineArea(0), run.alone), at(kButtonText, "addons.back")});

        list.rows = {addonRow("night-watch")};
        REQUIRE(stage.open(std::make_shared<const MountedAddonList>(list)));
        CHECK(stage.wordsIn(runLineArea(0)) == run.withARow);
        CHECK(stage.wordsIn(rowAreas(rowsBelow(run.withARow.empty() ? 0 : 1), 0).id) ==
              "night-watch");
    }
}

TEST_CASE("a game without a list says that nothing is on", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(nullptr));
    CHECK(stage.wordsIn(runLineArea(0)) == "addons.none");
    AddonPageLinks links = stage.links();
    links.addons = nullptr;
    const bool opened = stage.page.open(stage.device, std::move(links));
    REQUIRE(opened);
    CHECK(stage.wordsIn(runLineArea(0)) == "addons.none");
}

TEST_CASE("the widest values are whole and stay in their places", "[game][menu][addon-page]") {
    const std::string longestId(AddonPageLimits::kLongestId, 'm');
    for (const usize length : {AddonPageLimits::kLongestCode, AddonPageLimits::kLongestCode + 1}) {
        CAPTURE(length);
        const std::string code = "store." + std::string(length - 6, 'm');
        MountedAddonList list{.mode = StoreMode::Unavailable,
                              .modeCode = code,
                              .rows = numberedRows(AddonPageLimits::kMostRows)};
        for (AddonRow& row : list.rows) {
            row.addon = longestId;
            row.kinds = {"stage-list", "room-preset"};
            row.state = AddonRowState::LeftOut;
            row.code = code;
        }
        PageStage stage;
        const bool opened = stage.open(std::make_shared<const MountedAddonList>(std::move(list)));
        REQUIRE(opened);

        const auto isWholeIn = [&stage](const Rect& area, std::string_view text) {
            const std::optional<Shape> shown = stage.textIn(area);
            return shown.has_value() && shown->text == text && isInside(shown->area, area);
        };
        CHECK(isWholeIn(AddonPageLayout::kTitleArea, "addons.title"));
        CHECK(isWholeIn(runLineArea(0), "addons.unavailable (" + code + ")"));
        CHECK(isWholeIn(kButtonText, "addons.back"));
        CHECK(isWholeIn(AddonPageLayout::kFootArea, "addons.notLoaded 257"));
        for (usize row = 0; row < rowsBelow(1).inView; ++row) {
            CAPTURE(row);
            const AddonPageRowAreas areas = rowAreas(rowsBelow(1), row);
            CHECK(isWholeIn(areas.id, longestId));
            CHECK(isWholeIn(areas.state, "addons.state.leftOut"));
            CHECK(isWholeIn(areas.kinds, kBothKinds));
            CHECK(isWholeIn(areas.saves, "addons.saves.usual"));
            CHECK(isWholeIn(areas.code, code));
        }
    }
}

TEST_CASE("two ids that differ in their last character are drawn as two",
          "[game][menu][addon-page]") {
    const std::string stem(AddonPageLimits::kLongestId - 1, 'm');
    PageStage stage;
    REQUIRE(stage.open(listOf({addonRow(stem + "a"), addonRow(stem + "b")})));
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 0).id) == stem + "a");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).id) == stem + "b");
}

TEST_CASE("the foot counts the add-ons that were left out or stopped when not all are in view",
          "[game][menu][addon-page]") {
    PageStage stage;
    Rows seven = numberedRows(7);
    REQUIRE(stage.open(listOf(seven)));
    CHECK(stage.wordsIn(AddonPageLayout::kFootArea).empty());

    seven.back().state = AddonRowState::Stopped;
    REQUIRE(stage.open(listOf(seven)));
    CHECK(stage.wordsIn(AddonPageLayout::kFootArea) == "addons.notLoaded 1");
    CHECK(stage.textIn(AddonPageLayout::kFootArea).value_or(Shape{}).color == kSmallText);

    seven.front().state = AddonRowState::LeftOut;
    REQUIRE(stage.open(listOf(seven)));
    CHECK(stage.wordsIn(AddonPageLayout::kFootArea) == "addons.notLoaded 2");

    Rows six = numberedRows(6);
    six.back().state = AddonRowState::Stopped;
    REQUIRE(stage.open(listOf(six)));
    CHECK(stage.wordsIn(AddonPageLayout::kFootArea).empty());
}

TEST_CASE("the page is drawn from the back to the front", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(std::make_shared<const MountedAddonList>(
        MountedAddonList{.rows = numberedRows(7, AddonRowState::LeftOut)})));
    const std::vector<Shape> shapes = stage.shapes();
    constexpr usize kTextsAbove = 2 + 6 * 3;
    REQUIRE(shapes.size() == 2 + kTextsAbove + 6);

    CHECK(shapes.at(0).isFill());
    CHECK(shapes.at(0).area == Rect{-1, -1, 2, 2});
    CHECK(shapes.at(0).color == Color::rgba(0, 0, 0, 190));
    CHECK(shapes.at(1).isFill());
    CHECK(shapes.at(1).area == AddonPageLayout::kPanelArea);
    CHECK(shapes.at(1).color == Color::rgba(15, 15, 27, 255));
    CHECK(shapes.at(2).text == "addons.title");
    CHECK(shapes.at(3).text == "addons.loading");
    CHECK(std::ranges::all_of(std::span(shapes).subspan(2, kTextsAbove), &Shape::isText));

    const auto last = std::span(shapes).last(6);
    CHECK(last[0].isMark());
    CHECK(last[0].area == Rect{472, 292, 8, 4});
    CHECK(last[0].color == kSmallText);
    CHECK(last[1].isFill());
    CHECK(last[1].area == AddonPageLayout::kBarTrackArea);
    CHECK(last[1].color == kSmallText.withAlpha(85));
    CHECK(last[2].isFill());
    CHECK(last[2].area.y == AddonPageLayout::kBarTrackArea.y);
    CHECK(last[2].area.height < AddonPageLayout::kBarTrackArea.height);
    CHECK(last[2].color == kSmallText);
    CHECK(last[3].isFill());
    CHECK(last[3].area == AddonPageLayout::kButtonArea);
    CHECK(last[3].color == kButton);
    CHECK(last[4].text == "addons.back");
    CHECK(last[4].color == Color::white());
    CHECK(last[5].text == "addons.notLoaded 7");
}

TEST_CASE("a list that fits has no bar", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(6))));
    const std::vector<Shape> shapes = stage.shapes();
    CHECK(std::ranges::count_if(shapes, &Shape::isFill) == 3);
    CHECK(std::ranges::none_of(shapes, &Shape::isMark));
}

TEST_CASE("only fills and the page's own lines are drawn", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7, AddonRowState::LeftOut))));
    const std::vector<Shape> shapes = stage.shapes();
    CHECK(std::ranges::all_of(shapes, [&stage](const Shape& shape) {
        return !shape.isText() || std::ranges::contains(stage.madeTexts, shape.text);
    }));
    CHECK(std::ranges::all_of(stage.madeTexts, [&shapes](const std::string& text) {
        return std::ranges::contains(shapes, text, &Shape::text);
    }));
}

TEST_CASE("the page fills the frame in a space of its own, without depth or fog",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7))));
    for (const auto& [width, height] : {std::pair{640.0f, 448.0f}, std::pair{1920.0f, 1080.0f}}) {
        const Mat4 projection = makeScreenProjection(width, height);
        stage.device.draws.clear();
        stage.page.render(stage.device, projection, width, height);
        REQUIRE(stage.device.draws.size() > 2);
        const Mat4 own = makeVirtualScreenTransform(projection, 512, 384, width, height);
        for (const test::RecordedDraw& draw : std::span(stage.device.draws).subspan(1)) {
            CHECK(draw.transform == own);
            CHECK_FALSE(draw.state.depthTest);
            CHECK_FALSE(draw.state.depthWrite);
            CHECK(draw.state.fog.reciprocalScale == 0.0f);
        }
    }
}

TEST_CASE("nothing that an author wrote but the id is made into a picture",
          "[game][menu][addon-page]") {
    const test::ManifestReading reading = test::BuiltManifestFacade::read(
        R"({"format":1,"id":"night-watch","version":[1,0,0],"api":1,"draft":1,)"
        R"("title":"markoftitle","author":"markofauthor","summary":"markofsummary",)"
        R"("license":"markoflicense","uses":[],)"
        R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}]})");
    REQUIRE_FALSE(reading.refusal.has_value());
    REQUIRE(reading.characters(reading.manifest.title) == "markoftitle");
    auto package = std::make_shared<AcceptedPackage>();
    package->manifest = reading.manifest;
    AddonRow row = addonRow("night-watch", AddonRowState::Mounted, std::nullopt, {"stage-list"});
    row.mounted = std::make_shared<const MountedAddon>(MountedAddon{.id = {},
                                                                    .addon = "markofmount",
                                                                    .origin = AddonOrigin::Room,
                                                                    .package = package,
                                                                    .settingValues = {1},
                                                                    .parts = nullptr});
    PageStage stage;
    REQUIRE(stage.open(listOf({row})));
    CHECK(std::ranges::contains(stage.madeTexts, "night-watch"));
    for (const Names* given : {&stage.madeTexts, &stage.askedWords}) {
        for (const std::string& text : *given) {
            CAPTURE(text);
            CHECK_FALSE(text.contains("markof"));
        }
    }
}

TEST_CASE("no word is looked up by an add-on's id or by the name of a kind",
          "[game][menu][addon-page]") {
    PageStage stage;
    Rows rows{
        addonRow("addons-title", AddonRowState::LeftOut, "package.corrupt", {"stage-list"}),
        addonRow("netplay", AddonRowState::Stopped, "package.changed", {"room-preset"}),
        addonRow("stopped", AddonRowState::Mounted, std::nullopt, {"addons.title"}),
    };
    std::ranges::copy(numberedRows(6, AddonRowState::Pending), std::back_inserter(rows));
    REQUIRE(stage.open(listOf(rows)));
    CHECK_FALSE(stage.askedWords.empty());
    for (const std::string& id : stage.askedWords) {
        CAPTURE(id);
        CHECK(std::ranges::contains(AddonPageWordFlyweight::rows(), id,
                                    [](const auto& word) { return std::string(word.id); }));
    }
}

TEST_CASE("a value takes the first empty place of a text, and no text can fail",
          "[game][menu][addon-page]") {
    const std::array<std::pair<std::string, std::string>, 6> patterns{
        std::pair{"holds {}", "holds addons.kind.stageList"},
        std::pair{"{} and {}", "addons.kind.stageList and {}"},
        std::pair{"holds", "holds"},
        std::pair{"{0} {", "{0} {"},
        std::pair{"{:x} {}", "{:x} addons.kind.stageList"},
        std::pair{"}{", "}{"}};
    for (const auto& [pattern, shown] : patterns) {
        CAPTURE(pattern);
        PageStage stage;
        stage.list =
            listOf({addonRow("night-watch", AddonRowState::Mounted, std::nullopt, {"stage-list"})});
        AddonPageLinks links = stage.links();
        links.words = [&pattern](std::string_view id) {
            return id == "addons.contents" ? pattern : std::string(id);
        };
        const bool opened = stage.page.open(stage.device, std::move(links));
        REQUIRE(opened);
        CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 0).kinds) == shown);
    }
}

TEST_CASE("of the greatest list only the rows in view are made", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(AddonPageLimits::kMostRows))));
    Names ids;
    std::ranges::copy_if(stage.madeTexts, std::back_inserter(ids),
                         [](const std::string& text) { return text.starts_with("addon-"); });
    CHECK(ids == Names{"addon-0", "addon-1", "addon-2", "addon-3", "addon-4", "addon-5"});
    CHECK(stage.device.texturesCreated == stage.madeTexts.size());
}

TEST_CASE("drawing makes no picture, asks for no word and changes nothing",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7, AddonRowState::Stopped))));
    const usize words = stage.askedWords.size();
    const usize made = stage.madeTexts.size();
    const std::vector<PlacedText> first = stage.texts();
    CHECK(stage.texts() == first);
    CHECK(stage.askedWords.size() == words);
    CHECK(stage.madeTexts.size() == made);
    CHECK(stage.device.texturesCreated == made);
    CHECK(stage.device.idleWaits == 0);
}

TEST_CASE("an open page holds no list of the add-ons", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7))));
    CHECK(stage.list.use_count() == 1);
    const std::weak_ptr<const MountedAddonList> watched = stage.list;
    stage.list.reset();
    CHECK(watched.expired());
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 0).id) == "addon-0");
}

TEST_CASE("a closed page draws nothing and has let its pictures go", "[game][menu][addon-page]") {
    PageStage stage;
    CHECK_FALSE(stage.page.isOpen());
    CHECK(stage.drawn().empty());
    stage.page.close(stage.device);
    CHECK(stage.device.idleWaits == 0);

    REQUIRE(stage.open(listOf(numberedRows(1))));
    stage.page.close(stage.device);
    CHECK_FALSE(stage.page.isOpen());
    CHECK(stage.device.idleWaits == 1);
    CHECK(stage.drawn().empty());

    REQUIRE(stage.open(listOf(numberedRows(2))));
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).id) == "addon-1");
}

TEST_CASE("a page that is opened again shows the new list alone", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf({addonRow("night-watch"), addonRow("old-harbor")})));
    REQUIRE(stage.open(listOf({addonRow("loud-bells")})));
    CHECK(stage.device.idleWaits == 1);
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 0).id) == "loud-bells");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).id).empty());
}

TEST_CASE("a font that fails leaves the page closed and is told once", "[game][menu][addon-page]") {
    for (const usize failing : {usize{1}, usize{4}}) {
        CAPTURE(failing);
        PageStage stage;
        stage.failingText = failing;
        bool opened = true;
        const test::LoggedRun logged =
            test::logWhile([&stage, &opened] { opened = stage.open(listOf(numberedRows(2))); });
        CHECK(logged.failure == nullptr);
        REQUIRE(logged.warnings.size() == 1);
        CHECK(logged.warnings.front().contains("no font"));
        CHECK_FALSE(opened);
        CHECK_FALSE(stage.page.isOpen());
        CHECK(stage.device.texturesCreated == failing - 1);
        CHECK(stage.device.idleWaits == (failing > 1 ? 1U : 0U));
        CHECK(stage.drawn().empty());

        stage.failingText = 0;
        CHECK(stage.open(listOf(numberedRows(2))));
        CHECK(stage.page.isOpen());
    }
}

TEST_CASE("a font that fails also closes the page that was open", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(1))));
    stage.failingText = stage.madeTexts.size() + 1;
    bool opened = true;
    const test::LoggedRun logged =
        test::logWhile([&stage, &opened] { opened = stage.open(listOf(numberedRows(2))); });
    CHECK(logged.failure == nullptr);
    CHECK(logged.warnings.size() == 1);
    CHECK_FALSE(opened);
    CHECK_FALSE(stage.page.isOpen());
    CHECK(stage.drawn().empty());
}

TEST_CASE("a list or a word that cannot be had leaves the page closed",
          "[game][menu][addon-page]") {
    PageStage stage;
    const std::array<std::function<void(AddonPageLinks&)>, 3> faults{
        [](AddonPageLinks& links) {
            links.addons = []() -> ListPointer { throw std::runtime_error("no list"); };
        },
        [](AddonPageLinks& links) { links.words = nullptr; },
        [](AddonPageLinks& links) { links.rasterizer = nullptr; }};
    for (const auto& fault : faults) {
        AddonPageLinks links = stage.links();
        fault(links);
        bool opened = true;
        const test::LoggedRun logged = test::logWhile([&stage, &links, &opened] {
            opened = stage.page.open(stage.device, std::move(links));
        });
        CHECK(logged.failure == nullptr);
        CHECK(logged.warnings.size() == 1);
        CHECK_FALSE(opened);
        CHECK_FALSE(stage.page.isOpen());
    }
}

TEST_CASE("a device that fails does not leave the page", "[game][menu][addon-page]") {
    PageStage stage;
    stage.list = listOf(numberedRows(2));
    FailingDevice device;
    bool opened = false;
    const auto openWarnings = [&stage, &device, &opened] {
        const test::LoggedRun logged = test::logWhile(
            [&stage, &device, &opened] { opened = stage.page.open(device, stage.links()); });
        CHECK(logged.failure == nullptr);
        return logged.warnings;
    };

    SECTION("while a picture is made") {
        device.picturesLeft = 3;
        device.isLost = true;
        const Names warnings = openWarnings();
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().contains("no memory"));
        CHECK_FALSE(opened);
        CHECK_FALSE(stage.page.isOpen());
    }
    SECTION("while the page closes") {
        CHECK(openWarnings().empty());
        CHECK(opened);
        device.isLost = true;
        const test::LoggedRun logged =
            test::logWhile([&stage, &device] { stage.page.close(device); });
        CHECK(logged.failure == nullptr);
        REQUIRE(logged.warnings.size() == 1);
        CHECK(logged.warnings.front().contains("device lost"));
        CHECK_FALSE(stage.page.isOpen());
    }
}

TEST_CASE("the page writes in the font of the system unless a test hands in another",
          "[game][menu][addon-page]") {
    using Function = Image (*)(std::string_view, u32);
    const AddonPageLinks links{.addons = nullptr, .words = nullptr};
    const auto* const font = links.rasterizer.target<Function>();
    REQUIRE(font != nullptr);
    CHECK(*font == &rasterizeSystemText);
}
