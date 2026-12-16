#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/render/RenderDevice.h"

#include "game/netplay/AssetDigest.h"
#include "game/netplay/RoomService.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/PointerTargets.h"

namespace gdl::game {
/** Local online UI: the lobby and the end of a session; a game in play is paused through the
 * pause scroll. Contains no provider credentials beyond the displayed invitation and never
 * changes simulation state; the application consumes its explicit actions. */
class NetplayMenu {
public:
    enum class Page : u8 { Choose, Host, Join, Guest, Settings, Leave, Finished };
    enum class Action : u8 {
        None,
        Host,
        Join,
        LocalPlayers,
        Paste,
        Clear,
        Connect,
        Copy,
        SelectCharacters,
        Ready,
        Start,
        Capacity,
        GameSettings,
        Difficulty,
        FriendlyFire,
        Camera,
        Rule, ///< one of the mechanics the room may switch on, `Event::rule`
        SaveCompletedProgress,
        ReturnTitle,
        Leave,
        Back
    };
    struct View {
        Page page = Page::Choose;
        RoomSettings settings;
        std::vector<std::string> rules; ///< the mechanics a room may switch on, in bit order
        bool host = false; ///< this machine hosts the room, so it sets the game's rules
        u8 localPlayers = 1;
        usize players = 0;
        bool connected = false;
        bool available = true;
        bool selected = false;
        bool ready = false;
        bool canStart = false;
        bool canSaveCompletedProgress = false;
        std::string invitation;
        std::string status;
        bool operator==(const View&) const = default;
    };
    struct Event {
        Action action = Action::None;
        s32 direction = 0;
        u8 rule = 0; ///< the room rule's bit, for Action::Rule
    };
    /** How often the native asset check's words are laid out again while it runs. */
    static constexpr f64 kProgressRefreshSeconds = 0.1;
    /** Lays out `view`'s page in `strings`' words; a view already shown stays as it is. */
    void show(RenderDevice& device, const StringTable& strings, const View& view);
    /** Shows how far the native asset check has come, or nothing more once it is gone: the
     * file in hand and a bar above the status line, and its count in that line while the
     * view has no status. The bar follows every call; the words, every
     * kProgressRefreshSeconds of `deltaSeconds` or at a change of stage. */
    void progress(RenderDevice& device, const StringTable& strings,
                  const std::optional<NativeTreeProgress>& progress, f64 deltaSeconds);
    Event update(const MenuInput& raw);
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height);
    const View& view() const { return m_view; }
    usize selection() const { return m_selection; }
    static Rect rowArea(usize row);
    usize rows() const { return m_rows.size(); }
    /** What the page's title and a row read, as last shown. */
    const std::string& title() const { return m_titleText; }
    const std::string& label(usize row) const { return m_rows[row].label; }
    /** The asset check's count and the file in hand, as last laid out. */
    const std::string& progressCount() const { return m_progressCount; }
    const std::string& progressFile() const { return m_progressFile; }
    /** The bar's filled share, 0 to 1, while the asset check shows. */
    std::optional<f32> progressShare() const { return m_progressShare; }
    /** Where the file in hand and the bar stand, on the 512x384 screen. */
    static constexpr Rect kProgressFileArea{44, 297, 424, 13};
    static constexpr Rect kProgressBarArea{44, 314, 424, 10};

private:
    struct Row {
        std::string label;
        Action action = Action::None;
        bool enabled = true;
        bool adjustable = false;
        std::unique_ptr<Texture> texture;
        u8 rule = 0;
    };
    View m_view;
    std::vector<Row> m_rows;
    PointerTargets<usize> m_pointerTargets; ///< the enabled rows, each by its index
    std::string m_titleText;
    std::unique_ptr<Texture> m_title;
    std::unique_ptr<Texture> m_notice;
    std::unique_ptr<Texture> m_code;
    std::optional<NativeTreeProgress> m_progress; ///< as last laid out
    std::optional<f32> m_progressShare;
    std::string m_progressCount;
    std::string m_progressFile;
    std::unique_ptr<Texture> m_progressCountText;
    std::unique_ptr<Texture> m_progressFileText;
    f64 m_progressAge = 0; ///< seconds since the words were laid out
    Mat4 m_pointerTransform{1};
    std::optional<Vec2> m_pointer;
    usize m_selection = 0;
    bool m_open = false;
};
} // namespace gdl::game
