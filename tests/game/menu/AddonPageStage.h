#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
#include "engine/ui/SystemTextFlyweight.h"

#include "FakeRenderDevice.h"
#include "game/menu/AddonPageFacade.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace gdl::test::addon_page {

using Names = std::vector<std::string>;
using Rows = std::vector<AddonRow>;
using ListPointer = std::shared_ptr<const MountedAddonList>;

inline constexpr u32 kLetterWidth = SystemTextFlyweight::kPixelHeight;
inline constexpr f32 kFrameWidth = 640.0f;
inline constexpr f32 kFrameHeight = 448.0f;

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

inline Image pictureOf(std::string_view text, u32 pixelHeight) {
    Image picture =
        Image::filled(static_cast<u32>(text.size()) * kLetterWidth, pixelHeight, Color::white());
    std::ranges::copy(text, picture.pixels.begin());
    return picture;
}

inline std::string textOf(const Texture& texture) {
    const auto& picture = dynamic_cast<const FakeTexture&>(texture);
    const auto letters = std::span(picture.pixels).first(picture.width() / kLetterWidth);
    return {letters.begin(), letters.end()};
}

inline Rect areaOf(std::span<const ImmediateVertex> corners) {
    const auto [left, right] = std::ranges::minmax(
        corners, {}, [](const ImmediateVertex& corner) { return corner.position.x; });
    const auto [top, bottom] = std::ranges::minmax(
        corners, {}, [](const ImmediateVertex& corner) { return corner.position.y; });
    return {.x = left.position.x,
            .y = top.position.y,
            .width = right.position.x - left.position.x,
            .height = bottom.position.y - top.position.y};
}

inline PlacedText at(const Rect& area, std::string_view text) {
    return {.text = std::string(text), .corner = {area.x, area.y}};
}

inline std::string lookedUp(std::string_view id) {
    const bool takesAValue = id == "addons.contents" || id == "addons.notLoaded";
    return std::string(id) + (takesAValue ? " {}" : "");
}

inline AddonRow addonRow(std::string_view addon, AddonRowState state = AddonRowState::Mounted,
                         std::optional<std::string> code = std::nullopt, Names kinds = {}) {
    return {.id = {},
            .addon = std::string(addon),
            .kinds = std::move(kinds),
            .state = state,
            .code = std::move(code)};
}

inline ListPointer listOf(Rows rows) {
    return std::make_shared<const MountedAddonList>(
        MountedAddonList{.mode = StoreMode::Writer, .settled = true, .rows = std::move(rows)});
}

inline Rows numberedRows(usize count, AddonRowState state = AddonRowState::Mounted) {
    Rows rows;
    for (usize number = 0; number < count; ++number) {
        rows.push_back(addonRow("addon-" + std::to_string(number), state));
    }
    return rows;
}

struct PageStage {
    FakeRenderDevice device;
    ListPointer list;
    usize askedLists = 0;
    Names askedWords;
    Names madeTexts;
    usize failingText = 0;
    game::AddonPageFacade page;

    game::AddonPageLinks links() {
        return {.addons =
                    [this] {
                        ++askedLists;
                        return list;
                    },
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

    game::MenuAction update(const game::MenuInput& input = {}, s32 ticks = 1) {
        return page.update(device, input, ticks).action;
    }

    std::vector<RecordedDraw> drawn() {
        device.draws.clear();
        page.render(device, makeScreenProjection(kFrameWidth, kFrameHeight), kFrameWidth,
                    kFrameHeight);
        return std::exchange(device.draws, {});
    }

    std::vector<Shape> shapes() {
        std::vector<Shape> shapes;
        for (const RecordedDraw& draw : drawn()) {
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

class CountedTexture final : public Texture {
public:
    CountedTexture(const TextureDesc& desc, std::shared_ptr<const usize> counter)
        : m_width(desc.width), m_height(desc.height), m_counter(std::move(counter)) {}

    u32 width() const override { return m_width; }
    u32 height() const override { return m_height; }

private:
    u32 m_width;
    u32 m_height;
    std::shared_ptr<const usize> m_counter;
};

class CountingDevice final : public RenderDevice {
public:
    CountingDevice() = default;
    ~CountingDevice() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(CountingDevice);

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
        return std::make_unique<CountedTexture>(desc, m_kept);
    }
    void updateTexture(Texture& /*texture*/, std::span<const u8> /*rgba8Pixels*/) override {}
    const Texture& whiteTexture() const override { return m_white; }
    void draw(const ImmediateBatch& /*batch*/, const Texture& /*texture*/,
              const Mat4& /*transform*/, const DrawState& /*state*/) override {}
    void waitIdle() override {
        ++idleWaits;
        if (isLost) {
            throw std::runtime_error("device lost");
        }
    }
    bool applyDepthOfField(const DepthOfField& /*settings*/) override { return false; }
    bool applyBloom() override { return false; }
    void addHeatSource(const HeatSource& /*source*/) override {}
    bool applyAmbientOcclusion(const AmbientOcclusion& /*settings*/) override { return false; }

    usize picturesKept() const { return static_cast<usize>(m_kept.use_count()) - 1; }

    usize idleWaits = 0;
    usize picturesLeft = 100;
    bool isLost = false;

private:
    std::shared_ptr<const usize> m_kept = std::make_shared<const usize>(0);
    FakeTexture m_white{1, 1};
};

} // namespace gdl::test::addon_page
