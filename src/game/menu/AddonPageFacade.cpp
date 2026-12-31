#include "game/menu/AddonPageFacade.h"

#include <algorithm>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemTextFlyweight.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageContentProxy.h"
#include "game/menu/addons/AddonPageLayout.h"
#include "game/menu/addons/AddonPageWindowIterator.h"
#include "game/menu/addons/AddonPageWordFlyweight.h"
#include "game/widgets/ListNavigation.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace gdl::game {

namespace {

using Words = AddonPageLinks::Words;
using Texts = std::vector<AddonPageText>;

constexpr Color kDimmingColor = Color::rgba(0, 0, 0, 190);
constexpr Color kPanelColor = Color::rgba(15, 15, 27);
constexpr Color kButtonColor = Color::rgba(92, 25, 130, 220);
constexpr Color kMainTextColor = Color::white();
constexpr Color kSmallTextColor = Color::rgba(170, 170, 190);
constexpr Color kAttentionColor = Color::rgba(235, 190, 110);
constexpr Color kMountedColor = Color::rgba(150, 215, 160);
constexpr Color kBarColor = kSmallTextColor;
constexpr Color kBarTrackColor = kBarColor.withAlpha(kBarColor.a / 3);

constexpr f32 kButtonTextInsetX = 6.0f;
constexpr f32 kButtonTextInsetY = 3.0f;
constexpr Rect kButtonTextArea{
    AddonPageLayout::kButtonArea.x + kButtonTextInsetX,
    AddonPageLayout::kButtonArea.y + kButtonTextInsetY,
    AddonPageLayout::kButtonArea.width - 2.0f * kButtonTextInsetX,
    AddonPageLayout::kButtonArea.height - 2.0f * kButtonTextInsetY,
};

constexpr std::string_view kPlaceholder = "{}";
constexpr std::string_view kKindSeparator = ", ";

std::string filled(std::string pattern, std::string_view value) {
    if (const usize place = pattern.find(kPlaceholder); place != std::string::npos) {
        pattern.replace(place, kPlaceholder.size(), value);
    }
    return pattern;
}

std::string runLineText(const AddonPageRunLine& line, const Words& words) {
    std::string text = words(AddonPageWordFlyweight::of(line.line).id);
    return line.code.has_value() ? std::format("{} ({})", text, *line.code) : text;
}

std::string kindsText(std::span<const AddonPageKind> kinds, const Words& words) {
    std::string names;
    for (const AddonPageKind kind : kinds) {
        if (!names.empty()) {
            names += kKindSeparator;
        }
        names += words(AddonPageWordFlyweight::of(kind).id);
    }
    return filled(words(AddonPageWordFlyweight::row(AddonPageWord::Contents).id), names);
}

Color stateColor(const AddonPageRow& row) {
    if (row.needsAttention) {
        return kAttentionColor;
    }
    return row.state == AddonRowState::Mounted ? kMountedColor : kSmallTextColor;
}

void addRow(Texts& texts, const AddonPageRow& row, const AddonPageRowAreas& areas,
            const Words& words) {
    texts.push_back({.text = row.addon, .area = areas.id, .color = kMainTextColor});
    texts.push_back({.text = words(AddonPageWordFlyweight::of(row.state).id),
                     .area = areas.state,
                     .color = stateColor(row)});
    if (!row.kinds.empty()) {
        texts.push_back(
            {.text = kindsText(row.kinds, words), .area = areas.kinds, .color = kSmallTextColor});
    }
    if (row.saves.has_value()) {
        texts.push_back({.text = words(AddonPageWordFlyweight::of(*row.saves).id),
                         .area = areas.saves,
                         .color = kSmallTextColor});
    }
    if (row.code.has_value()) {
        texts.push_back({.text = *row.code, .area = areas.code, .color = kSmallTextColor});
    }
}

Texts textsAboveTheBar(const AddonPageContent& content, const AddonPageWindowIterator& window,
                       const Words& words) {
    Texts texts{{.text = words(AddonPageWordFlyweight::row(AddonPageWord::Title).id),
                 .area = AddonPageLayout::kTitleArea,
                 .color = kMainTextColor}};
    for (usize line = 0; line < content.lines.size(); ++line) {
        texts.push_back({.text = runLineText(content.lines.at(line), words),
                         .area = runLineArea(line),
                         .color = kMainTextColor});
    }
    const AddonPageRowsPlace place = rowsBelow(content.lines.size());
    for (usize row = 0; row < window.shown(); ++row) {
        addRow(texts, content.rows.at(window.first() + row), rowAreas(place, row), words);
    }
    return texts;
}

Texts textsBelowTheBar(const AddonPageContent& content, const AddonPageWindowIterator& window,
                       const Words& words) {
    Texts texts{{.text = words(AddonPageWordFlyweight::row(AddonPageWord::Back).id),
                 .area = kButtonTextArea,
                 .color = kMainTextColor}};
    if (content.rows.size() > window.shown() && content.notLoaded != 0) {
        texts.push_back(
            {.text = filled(words(AddonPageWordFlyweight::row(AddonPageWord::NotLoadedCount).id),
                            std::to_string(content.notLoaded)),
             .area = AddonPageLayout::kFootArea,
             .color = kSmallTextColor});
    }
    return texts;
}

void drawTexts(Canvas& canvas, const SystemTextFlyweight& pictures, const Texts& texts) {
    for (const AddonPageText& text : texts) {
        pictures.draw(canvas, text.text, text.area, text.color);
    }
}

void drawBar(Canvas& canvas, const AddonPageWindowIterator& window, usize rows) {
    const std::optional<AddonPageBar> bar = window.bar();
    if (!bar.has_value()) {
        return;
    }
    constexpr f32 kX = AddonPageLayout::kBarX;
    constexpr f32 kTop = AddonPageLayout::kRowsTop;
    constexpr f32 kBottom = AddonPageLayout::kRowsBottom;
    constexpr f32 kMark = AddonPageLayout::kBarMarkSize;
    if (window.first() > 0) {
        canvas.fillTriangle({kX, kTop}, {kX - kMark, kTop + kMark}, {kX + kMark, kTop + kMark},
                            kBarColor);
    }
    if (window.first() + window.shown() < rows) {
        canvas.fillTriangle({kX, kBottom}, {kX + kMark, kBottom - kMark},
                            {kX - kMark, kBottom - kMark}, kBarColor);
    }
    canvas.fill(bar->track, kBarTrackColor);
    canvas.fill(bar->thumb, kBarColor);
}

bool leavesThePage(const MenuInput& input) {
    const bool clicksTheButton = input.pointerPressed && input.pointer.has_value() &&
                                 AddonPageLayout::kButtonArea.contains(*input.pointer);
    return input.select || input.start || input.back || input.escape || clicksTheButton;
}

s32 stepsOfTheDirection(AddonPageScrollState& scroll, const MenuInput& input, s32 ticks) {
    constexpr const auto& kLadder = ListNavigation::kRepeatLadder;
    const s32 pressed = static_cast<s32>(input.down) - static_cast<s32>(input.up);
    const s32 held = static_cast<s32>(input.downHeld) - static_cast<s32>(input.upHeld);
    if (pressed != 0 || held != scroll.heldDirection) {
        scroll.heldDirection = pressed;
        scroll.heldTicks = 0;
        scroll.repeatRung = 0;
        return pressed;
    }
    scroll.heldTicks += ticks;
    s32 steps = 0;
    while (scroll.heldTicks >= kLadder.at(scroll.repeatRung)) {
        scroll.heldTicks -= kLadder.at(scroll.repeatRung);
        scroll.repeatRung = std::min(scroll.repeatRung + 1, kLadder.size() - 1);
        ++steps;
    }
    return steps * held;
}

s32 windowsTurned(const MenuInput& input) {
    const bool isScrolling = input.up || input.down || input.upHeld || input.downHeld;
    return isScrolling ? 0 : static_cast<s32>(input.right) - static_cast<s32>(input.left);
}

s32 notchesTurned(AddonPageScrollState& scroll, const MenuInput& input) {
    const f32 turn = -input.pointerScroll;
    if (turn * scroll.partOfANotch < 0.0f) {
        scroll.partOfANotch = 0.0f;
    }
    scroll.partOfANotch += turn;
    const auto notches = static_cast<s32>(scroll.partOfANotch);
    scroll.partOfANotch -= static_cast<f32>(notches);
    return notches;
}

bool pressBar(AddonPageWindowIterator& window, AddonPageScrollState& scroll,
              const AddonPageBar& bar, f32 y) {
    scroll = {};
    if (y < bar.track.y) {
        return window.step(-1);
    }
    if (y >= bar.track.bottom()) {
        return window.step(1);
    }
    scroll.isDraggingTheBar = true;
    return false;
}

bool scrollWindow(AddonPageWindowIterator& window, AddonPageScrollState& scroll,
                  const MenuInput& input, s32 ticks) {
    const std::optional<AddonPageBar> bar = window.bar();
    const bool canPointAtTheBar = bar.has_value() && input.pointer.has_value();
    if (canPointAtTheBar && input.pointerPressed && bar->click.contains(*input.pointer)) {
        return pressBar(window, scroll, *bar, input.pointer->y);
    }
    if (canPointAtTheBar && input.pointerHeld && scroll.isDraggingTheBar) {
        return window.dragTo(input.pointer->y);
    }
    scroll.isDraggingTheBar = false;
    const s32 rows = stepsOfTheDirection(scroll, input, ticks) + notchesTurned(scroll, input) +
                     windowsTurned(input) * static_cast<s32>(window.shown());
    return window.step(rows);
}

} // namespace

bool AddonPageFacade::open(RenderDevice& device, AddonPageLinks links) {
    close(device);
    OpenPage& page = m_page.emplace(std::move(links));
    try {
        followList(page);
        arrange(page, device);
        return true;
    } catch (const std::exception& error) {
        log::warn("The page of add-ons does not open: {}", error.what());
        letGo(device);
        return false;
    }
}

void AddonPageFacade::close(RenderDevice& device) {
    if (const std::optional<std::string> fault = letGo(device); fault.has_value()) {
        log::warn("The page of add-ons closes without waiting for the device: {}", *fault);
    }
}

MenuEvent AddonPageFacade::update(RenderDevice& device, const MenuInput& rawInput, s32 ticks) {
    if (!m_page.has_value()) {
        return {};
    }
    try {
        const MenuInput input = mapMenuPointer(rawInput, m_page->pointerTransform);
        const bool isAnotherList = followList(*m_page);
        if (leavesThePage(input)) {
            close(device);
            return {.action = MenuAction::Back};
        }
        const bool hasMoved = scrollWindow(m_page->window, m_page->scroll, input, ticks);
        if (isAnotherList || hasMoved) {
            arrange(*m_page, device);
        }
        return {.action = hasMoved ? MenuAction::Moved : MenuAction::None};
    } catch (const std::exception& error) {
        log::warn("The page of add-ons closes: {}", error.what());
        letGo(device);
        return {.action = MenuAction::Back};
    }
}

void AddonPageFacade::render(RenderDevice& device, const Mat4& projection, f32 width, f32 height) {
    if (!m_page.has_value()) {
        return;
    }
    m_page->pointerTransform = makeVirtualScreenTransform(
        projection, AddonPageLayout::kCanvasWidth, AddonPageLayout::kCanvasHeight, width, height);
    Canvas canvas;
    canvas.begin(device, m_page->pointerTransform,
                 {.depthWrite = false, .depthTest = false, .fog = {}});
    canvas.fillScreen(kDimmingColor);
    canvas.fill(AddonPageLayout::kPanelArea, kPanelColor);
    drawTexts(canvas, m_page->pictures, m_page->aboveTheBar);
    drawBar(canvas, m_page->window, m_page->addons.content().rows.size());
    canvas.fill(AddonPageLayout::kButtonArea, kButtonColor);
    drawTexts(canvas, m_page->pictures, m_page->belowTheBar);
    canvas.end();
}

bool AddonPageFacade::followList(OpenPage& page) {
    if (!page.addons.refresh()) {
        return false;
    }
    const AddonPageContent& content = page.addons.content();
    page.window.take(content.rows, rowsBelow(content.lines.size()).inView);
    return true;
}

void AddonPageFacade::arrange(OpenPage& page, RenderDevice& device) {
    const AddonPageContent& content = page.addons.content();
    page.aboveTheBar = textsAboveTheBar(content, page.window, page.words);
    page.belowTheBar = textsBelowTheBar(content, page.window, page.words);
    std::vector<std::string> view;
    for (const Texts* texts : {&page.aboveTheBar, &page.belowTheBar}) {
        for (const AddonPageText& text : *texts) {
            view.push_back(text.text);
        }
    }
    page.pictures.prepare(device, view);
}

std::optional<std::string> AddonPageFacade::letGo(RenderDevice& device) {
    std::optional<std::string> fault;
    if (m_page.has_value()) {
        try {
            m_page->pictures.release(device);
        } catch (const std::exception& error) {
            fault = error.what();
        }
        m_page.reset();
    }
    return fault;
}

} // namespace gdl::game
