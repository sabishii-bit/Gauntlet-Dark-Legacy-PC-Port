#include "game/menu/LFMenu.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <system_error>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "engine/core/Log.h"
#include "engine/platform/Paths.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif

namespace gdl::game {
namespace {
constexpr s32 kBrowse = 1;
constexpr s32 kBack = 2;
constexpr s32 kNext = 3;
constexpr s32 kPrevious = 4;
constexpr s32 kInstall = 5;
constexpr s32 kEnable = 6;
constexpr s32 kDisable = 7;
constexpr s32 kUninstall = 8;
constexpr s32 kConfirm = 9;
constexpr s32 kMods = 10;
constexpr s32 kCampaigns = 11;
constexpr s32 kFirst = 100;
constexpr usize kPageSize = 4;
constexpr f32 kBody = 0.53f;
constexpr s32 kLine = 19;

std::filesystem::path choose() {
#ifdef _WIN32
    std::array<wchar_t, 32768> buffer{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = L"Legacy Forge campaign\0*.lfmod\0";
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT |
                   OFN_NONETWORKBUTTON | OFN_NODEREFERENCELINKS;
    if (GetOpenFileNameW(&dialog) != 0) {
        return buffer.data();
    }
#endif
    return {};
}

std::string brief(const std::string& text) {
    if (text.size() <= 35) {
        return text;
    }
    usize length = 32;
    while ((length != 0u) && (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80) {
        --length;
    }
    return text.substr(0, length) + "...";
}
}

void LFMenu::open(const GameServices& services, OptionMenu& menu, const TextPainter& text,
                  const MenuScreen& screen, RenderDevice& device, bool launch) {
    close();
    m_menu = &menu;
    m_text = &text;
    m_screen = &screen;
    m_device = &device;
    m_offset = 0;
    m_origin = launch ? 0 : 2;
    const auto folder = LFInstall::home();
    if (!folder) {
        message(folder.error(), Page::Custom);
        return;
    }
    m_store = std::make_unique<LFInstall>(*folder, services.unpackedRoot, *services.levels);
    if (!launch) {
        custom();
        return;
    }
    std::error_code ec;
    if (std::filesystem::symlink_status(*folder / "config.json", ec).type() ==
        std::filesystem::file_type::not_found) {
        close();
        return;
    }
    start(Work::Launch);
}

void LFMenu::clearImage() {
    if (m_image) {
        m_device->waitIdle();
        m_image.reset();
    }
}

void LFMenu::close() {
    // A committed transaction must finish before a new title can use this folder.
    m_pending = {};
    clearImage();
    m_menu = nullptr;
    m_store.reset();
    m_details.reset();
    m_choices.clear();
    m_session.reset();
    m_enabled.clear();
}

void LFMenu::rows(std::vector<MainMenuEntry> items, s32 selected) {
    auto layout = MainMenuFactory::build(items, *m_text, *m_screen);
    layout.fitWidth = 0;
    layout.scale = 0.68f;
    layout.cursorScale = layout.scale;
    layout.colors.off = Color::rgba(61, 16, 2);
    const s32 center = m_screen->width / 2;
    const s32 last = 307;
    const auto count = static_cast<s32>(items.size());
    if (m_page == Page::List) {
        layout.x = center - 140;
    }
    for (s32 i = 0; i < count; ++i) {
        s32 x = -center;
        s32 y = last - (count - i - 1) * 25;
        if (m_page == Page::Custom && i < 2) {
            y = 142 + 36 * i;
        } else if (m_page == Page::List && i < count - 2) {
            x = layout.x;
            y = 80 + 22 * i;
            auto& label = layout.items[static_cast<usize>(i)].text;
            if (m_text->measure(label, layout.scale) > 260) {
                do {
                    usize end = label.size() - 1;
                    while ((end != 0u) && (static_cast<unsigned char>(label[end]) & 0xc0) == 0x80) {
                        --end;
                    }
                    label.resize(end);
                } while (!label.empty() && m_text->measure(label + "...", layout.scale) > 260);
                label += "...";
            }
        }
        layout.itemPositions.emplace_back(static_cast<f32>(x), static_cast<f32>(y));
    }
    m_menu->open(layout, *m_text, *m_screen, selected);
}

void LFMenu::custom() {
    clearImage();
    m_details.reset();
    m_page = Page::Custom;
    rows({{"Mods", kMods}, {"Campaigns", kCampaigns}, {"Back", kBack}});
}

void LFMenu::message(std::string reason, Page back) {
    log::info("Custom: {}", reason);
    m_page = Page::Message;
    m_back = back;
    wrap(reason, 0.76f);
    rows({{"Back", kBack}});
}

void LFMenu::start(Work action, LFChoice choice) {
    // The worker owns the catalog, paths and selected records. Only the title thread
    // may touch the menu, graphics objects or an active gameplay session.
    m_work = action;
    m_ticks = 0;
    auto run = [action, store = *m_store, choice = std::move(choice), offset = m_offset,
                details = std::move(m_details)]() mutable {
        Result result;
        if (action == Work::Launch) {
            auto selected = store.enabled();
            if (!selected) {
                result.error = selected.error();
            } else if (*selected) {
                auto play = store.play(**selected);
                if (!play) {
                    result.error = play.error();
                } else {
                    store.remember((*play)->campaign());
                    result.session = std::move(*play);
                }
            }
            return result;
        }
        if (action == Work::Review) {
            auto inspected = store.review(choice);
            if (inspected) {
                result.details = std::move(*inspected);
            } else {
                result.error = inspected.error();
            }
            return result;
        }
        if (action == Work::Install) {
            result.error = store.install(*details);
        } else if (action == Work::Enable || action == Work::Disable) {
            result.error = store.enable(action == Work::Enable ? &*details : nullptr);
        } else if (action == Work::Remove) {
            result.error = store.uninstall(*details);
        }
        if (!result.error.empty()) {
            return result;
        }
        auto list = store.list();
        if (!list) {
            result.error = list.error();
            result.back = Page::Custom;
            return result;
        }
        result.choices = std::move(*list);
        result.overflow = store.overflow();
        auto selected = store.enabled();
        result.unavailable = !selected;
        const auto* active = selected && *selected ? &**selected : nullptr;
        if (active) {
            result.enabled = active->digest;
        }
        std::string highlight;
        if (action == Work::Library) {
            highlight = active ? active->manifest.packageId : store.last().substr(0, 36);
        } else if (details && action != Work::Remove && action != Work::List) {
            highlight = details->manifest.packageId;
        }
        auto& choices = result.choices;
        if (!highlight.empty()) {
            const auto it = std::ranges::find(choices, highlight, &LFChoice::package);
            if (it != choices.end()) {
                const auto index = static_cast<usize>(it - choices.begin());
                offset = index / kPageSize * kPageSize;
                result.row = static_cast<s32>(index - offset);
            }
        }
        result.offset = offset < choices.size() ? offset : 0;
        const auto end = std::min(result.offset + kPageSize, choices.size());
        for (usize i = result.offset; i < end; ++i) {
            const auto& entry = choices[i];
            if (!entry.installed) {
                result.labels.push_back(brief(paths::utf8(entry.file.stem())) + ".lfmod");
            } else if (active && active->choice.file == entry.file) {
                result.enabledRow = i - result.offset;
                result.labels.push_back(brief(active->manifest.displayName));
            } else {
                const auto inspected = store.review(entry);
                result.labels.push_back(inspected ? brief(inspected->manifest.displayName) : "Unavailable");
            }
        }
        return result;
    };
    try {
        m_pending = std::async(std::launch::async, std::move(run));
    } catch (const std::system_error&) {
        message("Cannot start campaign checks", Page::Custom);
    }
}

bool LFMenu::poll(s32 ticks) {
    m_ticks = (m_ticks + ticks) % 60;
    if (m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return false;
    }
    Result ready;
    try {
        ready = m_pending.get();
    } catch (const std::exception&) {
        message("Cannot finish campaign checks", Page::Custom);
        return false;
    }
    clearImage();
    m_details.reset();
    if (!ready.error.empty()) {
        message(ready.error, m_work == Work::Launch ? Page::Custom : ready.back);
    } else if (m_work == Work::Launch) {
        close();
        m_session = std::move(ready.session);
        return true;
    } else if (ready.details) {
        m_details = std::move(ready.details);
        const auto& data = *m_details;
        if (!data.preview.empty()) {
            m_image = m_device->createTexture(TextureDesc{data.width, data.height}, data.preview);
        }
        describe();
    } else {
        list(std::move(ready));
    }
    return false;
}

void LFMenu::list(Result result) {
    m_page = Page::List;
    m_choices = std::move(result.choices);
    m_enabled = std::move(result.enabled);
    m_enabledRow = result.enabledRow;
    m_offset = result.offset;
    std::vector<MainMenuEntry> items;
    items.reserve(result.labels.size() + 4);
    for (usize i = 0; i < result.labels.size(); ++i) {
        items.push_back({std::move(result.labels[i]), kFirst + static_cast<s32>(m_offset + i)});
    }
    if (m_offset != 0u) {
        items.push_back({"Previous", kPrevious});
    }
    if (m_offset + kPageSize < m_choices.size()) {
        items.push_back({"Next", kNext});
    }
    if (result.unavailable) {
        items.push_back({"Disable unavailable campaign", kDisable});
    }
    if (result.overflow) {
        items.push_back({"Folder scan limit reached", 0, false});
    }
    items.push_back({"Browse", kBrowse});
    items.push_back({"Back", kBack});
    rows(std::move(items), result.row);
}

void LFMenu::describe() {
    const auto& data = *m_details;
    m_page = Page::Details;
    m_scroll = 0;
    m_imageRows = 0;
    wrap(data.manifest.description, kBody);
    const bool enabled = data.digest == m_enabled;
    const bool ok = data.issue.empty();
    std::vector<MainMenuEntry> actions;
    if (data.choice.installed) {
        actions.push_back(enabled ? MainMenuEntry{"Disable", kDisable} :
                                     MainMenuEntry{"Enable", kEnable, ok});
        actions.push_back({"Uninstall", kUninstall});
    } else {
        actions.push_back({"Install", kInstall, ok});
    }
    actions.push_back({"Back", kBack});
    rows(std::move(actions), ok || enabled ? 0 : 1);
}

bool LFMenu::step(const MenuEvent& event, const MenuInput& input) {
    if (m_page == Page::Details) {
        const bool down = input.right || input.pointerScroll < 0;
        const bool up = input.left || input.pointerScroll > 0;
        if (down && m_scroll + m_visible < m_imageRows + m_lines.size()) {
            ++m_scroll;
        } else if (up && (m_scroll != 0u)) {
            --m_scroll;
        }
    }
    if (event.action != MenuAction::Choice && event.action != MenuAction::Back) {
        return false;
    }
    const auto code = event.action == MenuAction::Back ? kBack : event.code;
    if (code == kBack) {
        if (m_page == Page::Custom || (m_page == Page::Message && m_back == Page::Custom)) {
            return true;
        }
        if (m_page == Page::Confirm) {
            describe();
        } else if (m_page == Page::List || m_page == Page::Mods) {
            custom();
        } else {
            start(Work::List);
        }
    } else if (code == kMods) {
        m_page = Page::Mods;
        rows({{"Back", kBack}});
    } else if (code == kCampaigns || code == kPrevious || code == kNext) {
        if (code == kPrevious && m_offset >= kPageSize) {
            m_offset -= kPageSize;
        } else if (code == kNext) {
            m_offset += kPageSize;
        }
        start(code == kCampaigns ? Work::Library : Work::List);
    } else if (code == kInstall && m_details) {
        start(Work::Install);
    } else if ((code == kEnable && m_details) || code == kDisable) {
        start(code == kEnable ? Work::Enable : Work::Disable);
    } else if (code == kUninstall && m_details) {
        m_page = Page::Confirm;
        rows({{"Cancel", kBack}, {"Uninstall", kConfirm}});
    } else if (code == kConfirm && m_details && m_page == Page::Confirm) {
        start(Work::Remove);
    } else if (code == kBrowse) {
#ifdef __linux__
        if (!m_picker) {
            message("Place a .lfmod in Campaigns/Inbox, then reopen Campaigns", Page::List);
            return false;
        }
#endif
        const auto file = m_picker ? m_picker() : choose();
        if (!file.empty()) {
            start(Work::Review, {file, {}, false});
        }
    } else if (code >= kFirst && static_cast<usize>(code - kFirst) < m_choices.size()) {
        start(Work::Review, m_choices[static_cast<usize>(code - kFirst)]);
    }
    return false;
}

// Break on a space when possible, otherwise between complete UTF-8 scalars.
void LFMenu::wrap(const std::string& value, f32 scale) {
    m_lines.clear();
    const auto width = std::min(334, m_screen->width - 166);
    const std::string_view text(value);
    for (usize start = 0; start < text.size();) {
        usize end = start;
        usize space = start;
        while (end < text.size() && text[end] != '\n') {
            usize next = end + 1;
            while (next < text.size() && (text[next] & 0xc0) == 0x80) {
                ++next;
            }
            if (text[end] == ' ') {
                space = end;
            }
            if (end > start && m_text->measure(text.substr(start, next - start), scale) > width) {
                if (space > start) {
                    end = space;
                }
                break;
            }
            end = next;
        }
        m_lines.emplace_back(text.substr(start, end - start));
        start = end;
        if (start < text.size() && (text[start] == '\n' || text[start] == ' ')) {
            ++start;
        }
    }
}

void LFMenu::drawLine(Canvas& canvas, const std::string& text, s32 y, f32 scale) const {
    const auto width = static_cast<f32>(std::min(368, m_screen->width - 144));
    scale = std::min(scale, width / static_cast<f32>(std::max(1, m_text->measure(text))));
    m_text->draw(canvas, -m_screen->width / 2, y, text, TextStyle{scale, Color::rgba(54, 13, 2)});
}

void LFMenu::preview(Canvas& canvas) {
    if (!active()) {
        return;
    }
    const auto line = [&](const std::string& text, s32 y, f32 scale = 0.87f) {
        drawLine(canvas, text, y, scale);
    };
    if (busy()) {
        const char* status = "Checking campaigns";
        switch (m_work) {
        case Work::Install: status = "Installing campaign"; break;
        case Work::Enable: status = "Enabling campaign"; break;
        case Work::Disable: status = "Disabling campaign"; break;
        case Work::Remove: status = "Removing campaign"; break;
        case Work::Launch: status = "Loading campaign"; break;
        case Work::Library:
        case Work::Review:
        case Work::List: break;
        }
        line(status, 148);
        line(std::string(1 + m_ticks / 20, '.'), 185);
        return;
    }
    switch (m_page) {
    case Page::Custom:
        line("Custom", 73, 1.05f);
        return;
    case Page::Mods:
        line("Mods", 73, 1.05f);
        return;
    case Page::List:
        line("Campaigns", 47, 0.95f);
        for (usize i = 0; i < kPageSize && m_offset + i < m_choices.size(); ++i) {
            const bool installed = m_choices[m_offset + i].installed;
            const bool enabled = m_enabledRow == i;
            const auto center = m_screen->width / 2;
            const auto x = static_cast<f32>(center + 147);
            const auto middle = m_menu->lineHeight() / 2;
            const auto y = static_cast<f32>(m_menu->itemY(i) + middle);
            const auto diamond = [&](f32 r, Color color) {
                canvas.fillTriangle({x, y-r}, {x+r, y}, {x, y+r}, color);
                canvas.fillTriangle({x, y-r}, {x, y+r}, {x-r, y}, color);
            };
            diamond(11, Color::rgba(60, 20, 2));
            diamond(9, Color::rgba(253, 197, 72));
            diamond(7, enabled ? Color::rgba(4, 101, 68) :
                       installed ? Color::rgba(101, 86, 4) : Color::rgba(101, 4, 4));
            const auto glint = enabled ? Color::rgba(116, 245, 186) :
                               installed ? Color::rgba(245, 228, 116) : Color::rgba(245, 116, 116);
            canvas.fillTriangle({x, y-5}, {x, y}, {x-5, y}, glint);
        }
        if (m_choices.empty()) {
            line("No campaigns", 158, 0.65f);
        }
        return;
    case Page::Message: {
        line("Custom Campaigns", 62);
        s32 y = 164 - static_cast<s32>(m_lines.size()) * 13;
        for (const auto& text : m_lines) {
            line(text, y, 0.76f);
            y += 26;
        }
        return;
    }
    case Page::Confirm:
        line("Uninstall campaign?", 71);
        line(m_details->manifest.displayName, 113, 0.79f);
        line("Saves and original files are kept.", 163, 0.59f);
        return;
    case Page::Details:
        break;
    }
    const auto& data = *m_details;
    const auto& info = data.manifest;
    line(info.displayName, 45);
    const auto field = [&](const std::string& label, const std::string& value, s32 y) {
        // The title font contains no colon glyph. Leave a space and draw its two dots.
        const auto row = label + "  " + value;
        const auto width = static_cast<f32>(std::min(368, m_screen->width - 144));
        const auto scale = std::min(kBody, width / static_cast<f32>(m_text->measure(row)));
        const auto pen = m_text->leftEdge(-m_screen->width / 2, row, scale);
        const auto x = static_cast<f32>(pen + m_text->measure(label, scale)) + 1;
        const auto h = static_cast<f32>(m_text->lineHeight(scale));
        line(row, y, scale);
        for (const auto offset : {0.32f, 0.68f}) {
            canvas.fill({x, static_cast<f32>(y) + h * offset, h * 0.14f, h * 0.14f},
                        Color::rgba(54, 13, 2));
        }
    };
    field("Author", info.author.empty() ? "Unknown" : info.author, 73);
    field("Version", info.displayVersion.empty() ? std::to_string(info.packageVersion) + ".0" :
                                                  info.displayVersion, 91);
    // The preview and every line of text form one scrolling document. Leave a
    // clear line above the first fixed action, even with a compatibility warning.
    constexpr s32 kTop = 111;
    const auto bottom = m_menu->itemY(0) - kLine;
    const s32 end = bottom - (data.issue.empty() ? 0 : kLine);
    if (!data.issue.empty()) {
        line(data.issue, end, 0.60f);
    }
    m_visible = static_cast<usize>(std::max(1, (end - kTop) / kLine));
    m_imageRows = 0;
    if (m_image) {
        const auto lines = std::min<usize>(2, m_lines.size());
        const auto room = static_cast<s32>(m_visible - lines) * kLine - 4;
        const auto scale = std::min(static_cast<f32>(std::min(334, m_screen->width - 166)) / static_cast<f32>(data.width),
                                    static_cast<f32>(room) / static_cast<f32>(data.height));
        const f32 w = static_cast<f32>(data.width) * scale;
        const f32 h = static_cast<f32>(data.height) * scale;
        m_imageRows = static_cast<usize>(std::ceil((h + 4) / kLine));
        const f32 cut = static_cast<f32>(m_scroll * kLine);
        if (cut < h) {
            canvas.draw(*m_image, {(static_cast<f32>(m_screen->width) - w) / 2,
                                   static_cast<f32>(kTop), w, h - cut},
                        {0, cut / h, 1, 1 - cut / h}, Color::white());
        }
    }
    const usize total = m_imageRows + m_lines.size();
    for (usize i = std::max(m_scroll, m_imageRows); i < std::min(total, m_scroll + m_visible); ++i) {
        line(m_lines[i - m_imageRows], kTop + static_cast<s32>(i - m_scroll) * kLine, kBody);
    }
    if (total > m_visible) {
        constexpr f32 kMark = OptionMenu::kScrollMarkSize;
        constexpr f32 kWidth = OptionMenu::kScrollBarWidth;
        const auto center = m_screen->width / 2;
        const f32 x = static_cast<f32>(center + 176);
        const f32 base = kTop + static_cast<f32>(m_visible * kLine);
        const f32 height = base - kTop - 2 * (kMark + 3);
        const auto ink = Color::rgba(61, 16, 2);
        if (m_scroll != 0u) {
            canvas.fillTriangle({x, kTop}, {x - kMark, kTop + kMark}, {x + kMark, kTop + kMark}, ink);
        }
        if (m_scroll + m_visible < total) {
            canvas.fillTriangle({x, base}, {x + kMark, base - kMark}, {x - kMark, base - kMark}, ink);
        }
        const f32 thumb = std::max(6.0f, height * static_cast<f32>(m_visible) / static_cast<f32>(total));
        const f32 shift = (height - thumb) * static_cast<f32>(m_scroll) / static_cast<f32>(total - m_visible);
        canvas.fill({x - 0.5f, kTop + kMark + 3, 1, height}, ink.withAlpha(90));
        canvas.fill({x - kWidth / 2, kTop + kMark + 3 + shift, kWidth, thumb}, ink);
    }
}

}
