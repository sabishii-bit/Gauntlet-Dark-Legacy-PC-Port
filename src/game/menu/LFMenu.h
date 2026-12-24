#pragma once

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "game/context/GameServices.h"
#include "game/level/LFInstall.h"
#include "game/menu/MainMenuFactory.h"

namespace gdl::game {
class LFMenu {
public:
    using Picker = std::function<std::filesystem::path()>;
    LFMenu() = default;
    explicit LFMenu(Picker picker) : m_picker(std::move(picker)) {}

    bool active() const { return m_menu != nullptr; }
    bool busy() const { return m_pending.valid(); }
    /** Poll from the title thread. True hands an admitted Local game to character selection. */
    bool poll(s32 ticks);
    void open(const GameServices& services, OptionMenu& menu, const TextPainter& text,
              const MenuScreen& screen, RenderDevice& device, bool launch = false);
    bool step(const MenuEvent& event, const MenuInput& input);
    void preview(Canvas& canvas);
    void close();
    s32 returnRow() const { return m_origin; }
    std::unique_ptr<LFSession> take() { return std::move(m_session); }

private:
    enum class Page { Custom, Mods, List, Details, Confirm, Message };
    void custom();
    enum class Work { Library, List, Review, Install, Enable, Disable, Remove, Launch };
    struct Result {
        std::string error;
        Page back = Page::List;
        std::unique_ptr<LFSession> session;
        std::optional<LFDetails> details;
        std::vector<LFChoice> choices;
        std::vector<std::string> labels;
        std::string enabled;
        std::optional<usize> enabledRow;
        usize offset = 0;
        s32 row = 0;
        bool overflow = false;
        bool unavailable = false;
    };
    void start(Work action, LFChoice choice = {});
    void list(Result result);
    void rows(std::vector<MainMenuEntry> items, s32 selected = 0);
    void message(std::string reason, Page back = Page::List);
    void clearImage();
    void describe();
    void wrap(const std::string& value, f32 scale);
    void drawLine(Canvas& canvas, const std::string& text, s32 y, f32 scale) const;

    Picker m_picker;
    std::unique_ptr<LFInstall> m_store;
    std::unique_ptr<LFSession> m_session;
    std::unique_ptr<Texture> m_image;
    std::vector<LFChoice> m_choices;
    std::optional<LFDetails> m_details;
    OptionMenu* m_menu = nullptr;
    const TextPainter* m_text = nullptr;
    const MenuScreen* m_screen = nullptr;
    RenderDevice* m_device = nullptr;
    Page m_page = Page::Custom;
    Page m_back = Page::List;
    s32 m_origin = 2;
    std::optional<usize> m_enabledRow;
    usize m_offset = 0;
    usize m_scroll = 0;
    usize m_visible = 1;
    usize m_imageRows = 0;
    std::string m_enabled;
    Work m_work = Work::List;
    s32 m_ticks = 0;
    std::future<Result> m_pending;
    std::vector<std::string> m_lines;
};
}
