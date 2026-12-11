#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/TextPainter.h"

#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/hud/ControlPrompts.h"
#include "game/menu/NameEntry.h"
#include "game/widgets/ListNavigation.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace gdl::game {

/** The sounds a lane asks for; the scene maps them to the banks. */
enum class SelectSound : u8 {
    Select,
    ClassChange,
    CursorVertical,
    CursorHorizontal,
    Buzzer,
    LetterAccept,
    Welcome,
    WelcomeBack
};

class SelectLane;

/** What every lane draws with and reads from; owned by the scene. */
struct LaneServices {
    SaveSlots* slots = nullptr; ///< null when saving is unavailable
    const ClassDataSet* classes = nullptr;
    const StringTable* strings = nullptr;
    const ControlLabels* controlLabels = nullptr;
    const TextPainter* menuPainter = nullptr; ///< lays the menus out
    MenuScreen screen;
    std::function<void(SelectSound, const SelectLane&)> playSound; ///< the lane, for greetings
    std::function<const Texture*(std::string_view)> selectTexture; ///< SELECT archive lookup
    std::function<const Texture*(std::string_view)> staticTexture; ///< STATIC archive lookup
    const TextPainter* smallPainter = nullptr;                     ///< the 8x8 font
    const TextPainter* initialsPainter = nullptr;
    const TextPainter* largePainter = nullptr; ///< font32
    const Texture* glowSheet = nullptr;
    MenuTextures menuTextures; ///< sheets the lane menus draw with
    s32 keyboardLane = -1;     ///< the lane whose player can also type a name
};

/**
 * One player's column on the select screen: joins on Start, then walks the original's states
 * (the New/Load menu, name entry, class and colour choice, the save menus) until the
 * character is locked in.
 */
class SelectLane {
public:
    static constexpr s32 kWidth = 128;
    static constexpr s32 kPanelHeight = 320;
    static constexpr s32 kNoticeTicks = 120;
    static constexpr s32 kOperationStepTicks = 8;
    /** Files the Load and Save lists show at once: the eight a memory card's directory holds. */
    static constexpr s32 kListRows = 8;
    /** Where in the lane the lists' bar stands: inside its pointer region, clear of the vine. */
    static constexpr s32 kListBarX = 117;

    enum class State : u8 {
        Inactive,
        TopMenu,
        SaveMenu,
        QuitConfirm,
        NameEntry,
        ClassPick,
        LoadConfirm,
        LoadPick,
        Loading,
        NoFiles,
        SavePick,
        OverwriteConfirm,
        Saving,
        LockedIn
    };

    enum class Result : u8 { None, Cleared, Leave };

    enum class PointerAction : u8 { Select, Start };
    /** One visible mouse control in the lane's canvas coordinates. */
    struct PointerTarget {
        Rect area;
        PointerAction action = PointerAction::Select;
    };

    /** What the status box under the lane shows. */
    enum class BoxMode : u8 {
        Plain,     ///< the tinted stone panel
        Character, ///< the class icon and the name
        Status     ///< the class icon, name and level
    };

    struct Frame {
        bool othersActive = false; ///< another lane holds a player
        bool othersSelecting = false;
        std::vector<usize> slotsInUse; ///< save slots other lanes hold or are accessing
    };

    void reset(s32 index, LaneServices* services);

    /** A player joins the lane. */
    void activate();
    /** A character already in play takes the lane, locked in and quiet, as the party is
     * when a player joins in the tower (init_player_select: live players SELECTED). */
    void resume(const CharacterSave& save, std::optional<usize> slot);
    /** Reopen the existing character's save/load menu without replacing its save. */
    void manage();

    Result update(const MenuInput& input, s32 ticks, const Frame& frame);

    /** The lane's pictures: weapon relief, portrait, marks and name plate. */
    void drawImages(Canvas& canvas) const;

    /** The lane's menus, prompts and messages, over the frame. */
    void drawText(Canvas& canvas, s32 time) const;

    bool active() const { return m_state != State::Inactive; }
    bool selecting() const { return active() && m_state != State::LockedIn; }
    bool lockedIn() const { return m_state == State::LockedIn; }
    bool animating() const;
    State state() const { return m_state; }

    /** Whether the lane is taking a name, so typing keys belong to it. */
    bool typing() const { return m_state == State::NameEntry && m_nameEntry.editing(); }
    s32 index() const { return m_index; }
    s32 x() const { return m_index * kWidth; }
    const CharacterSave& save() const { return m_save; }
    bool saved() const { return m_saved; }
    bool hasCharacter() const { return m_hasCharacter; }
    bool retainsEntryCharacter() const { return m_retainsEntryCharacter; }
    /** A slot being confirmed or accessed is unavailable to the other lanes. */
    std::optional<usize> reservedSlot() const;
    s32 pickedClass() const { return m_pickClass; }
    s32 pickedColor() const { return m_pickColor; }
    std::optional<usize> slotInUse() const { return m_slotInUse; }
    const NameEntry& nameEntry() const { return m_nameEntry; }
    const OptionMenu& menu() const { return m_menu; }
    /** Whether a file list's bar is being dragged: the pointer stays with this lane. */
    bool draggingList() const;
    std::vector<PointerTarget> pointerTargets() const;
    BoxMode boxMode() const;

    /** The class the status box pictures: the one being picked, else the character's. */
    s32 boxClass() const { return m_state == State::ClassPick ? m_pickClass : m_save.character; }
    s32 boxColor() const { return m_state == State::ClassPick ? m_pickColor : m_save.color; }

private:
    enum class Sheet : u8 { Weapon, Portrait, FlyOut, QuestMark, Name };
    enum class Anim : u8 { None, FadeIn, FadeOut, DelayedFadeOut, FlyOut, Pulse };

    struct Blit {
        std::string texture;
        Anim anim = Anim::None;
        s32 timer = 0;
        bool visible = false;
        u8 opacity = 255;
    };

    void enter(State state);
    void returnBack();
    void openMenu(State state);
    /** Opens the Load or Save list on the file cursor, or with the window it had when
     * `keepWindow`. */
    void openListMenu(State state, bool keepWindow);
    void openConfirm();
    void lockIn(bool fromLoad);
    void clearPlayer();
    void showClassPick();
    void changeClass(s32 step, s32 colorStep);
    void setPortrait();
    void play(SelectSound sound) const;
    std::string text(std::string_view id) const;
    s32 wrapClass(s32 classIndex, s32 step) const;
    bool classKnown(s32 classIndex) const;
    s32 pickLevel() const;
    void stepAnimations(s32 ticks);
    Blit& blit(Sheet sheet) { return m_blits[static_cast<usize>(sheet)]; }
    const Blit& blit(Sheet sheet) const { return m_blits[static_cast<usize>(sheet)]; }

    void drawBlit(Canvas& canvas, const Blit& blit, Rect area) const;
    void drawLines(Canvas& canvas, const TextPainter& painter, s32 y, s32 lineHeight, f32 scale,
                   std::string_view lines, Color color) const;
    MenuInput pointerInput(const MenuInput& input);
    void drawStats(Canvas& canvas, s32 time) const;
    void drawNameEntry(Canvas& canvas, s32 time) const;
    void drawState(Canvas& canvas, s32 time) const;

    LaneServices* m_services = nullptr;
    s32 m_index = 0;
    State m_state = State::Inactive;
    State m_returnState = State::TopMenu;
    s32 m_step = 0;
    s32 m_timer = 0;
    bool m_saved = false;
    bool m_hasCharacter = false;          ///< a character was locked in at least once
    bool m_retainsEntryCharacter = false; ///< loading replaces session-only history
    bool m_operationFailed = false;
    bool m_promptStart = false; ///< others still choosing: show the Start prompt
    CharacterSave m_save;
    s32 m_pickClass = 0;
    s32 m_pickColor = 0;
    std::optional<usize> m_slotInUse;
    std::optional<usize> m_slotTarget; ///< the file cursor: where the file lists open
    OptionMenu m_menu;
    ListNavigation m_listNavigation;
    s32 m_listScroll = 0; ///< the file list's window when a file was last chosen
    NameEntry m_nameEntry;
    std::optional<Vec2> m_pointer;
    std::optional<Rect> m_hoverArea;
    std::array<Blit, 5> m_blits{};
    bool m_pointerMode = false;
};

} // namespace gdl::game
