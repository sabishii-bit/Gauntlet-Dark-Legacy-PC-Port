#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Input.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/TextPainter.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Progression.h"
#include "game/combat/ArmorFlags.h"
#include "game/config/GameConfig.h"
#include "game/hud/ScriptedControlLabels.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/SelectLane.h"
#include "game/widgets/MenuInput.h"

namespace {

using namespace gdl;
using namespace gdl::game;

/** Every printable ASCII glyph is 8 pixels wide on a 10 pixel line. */
BitmapFont fullFont() {
    std::vector<BitmapGlyph> glyphs;
    for (s32 c = '!'; c <= '~'; ++c) {
        glyphs.push_back({c, 8, 0, 0});
    }
    return BitmapFont::fromGlyphs(10, 4, std::move(glyphs));
}

struct Fixture {
    BitmapFont font = fullFont();
    test::FakeTexture sheet{64, 64};
    TextPainter painter;
    ClassDataSet classes;
    SaveSlots slots;
    LaneServices services;
    std::vector<SelectSound> sounds;
    s32 greetedClass = -1;
    s32 greetedColor = -1;
    SelectLane lane;

    explicit Fixture(std::string_view scratch = "select-lane", bool withSlots = true) {
        painter.setFont(&font, &sheet);
        const auto dir = test::scratchDirectory(scratch);
        writeTextFile(dir / "WAR.json",
                      R"({"fight": [600, 999], "speed": [350, 750], "armor": [300, 700],
                          "magic": [100, 500]})");
        classes.load(dir);
        if (withSlots) {
            slots.open(dir / "saves", 3);
            services.slots = &slots;
        }
        services.classes = &classes;
        services.menuPainter = &painter;
        services.smallPainter = &painter;
        services.initialsPainter = &painter;
        services.largePainter = &painter;
        services.selectTexture = [this](std::string_view) { return &sheet; };
        services.staticTexture = [this](std::string_view) { return &sheet; };
        services.menuTextures.font = &sheet;
        services.playSound = [this](SelectSound sound, const SelectLane& from) {
            sounds.push_back(sound);
            if (sound == SelectSound::Welcome || sound == SelectSound::WelcomeBack) {
                greetedClass = from.save().character;
                greetedColor = from.save().color;
            }
        };
        lane.reset(1, &services);
    }

    /** Steps the lane once with `input` and a frame where nobody else plays. */
    SelectLane::Result step(const MenuInput& input, s32 ticks = 1,
                            const SelectLane::Frame& frame = {}) {
        return lane.update(input, ticks, frame);
    }

    /** Takes the lane from the New/Load menu through a name to the class picker. */
    void createCharacter() {
        step(MenuInput{.select = true}); // New
        REQUIRE(lane.state() == SelectLane::State::NameEntry);
        step(MenuInput{.up = true});     // letter A
        step(MenuInput{.right = true});  // enter it
        step(MenuInput{.select = true}); // accept the end mark
        step(MenuInput{}, NameEntry::kFlashTicks + 1);
        REQUIRE(lane.state() == SelectLane::State::ClassPick);
    }

    /** Joins the lane and opens its Load list, Load preselected once a file is saved. */
    void openLoadList() {
        lane.activate();
        step(MenuInput{.select = true});
        REQUIRE(lane.state() == SelectLane::State::LoadPick);
    }

    /** Opens the Save list of a character in play from its save menu, Done to Save. */
    void openSaveList(std::optional<usize> slot = std::nullopt) {
        CharacterSave playing;
        playing.name = "PLAYER";
        lane.resume(playing, slot);
        lane.manage();
        step(MenuInput{.down = true}); // Done wraps round to Save
        step(MenuInput{.select = true});
        REQUIRE(lane.state() == SelectLane::State::SavePick);
    }
};

/** A file named `name` in `slot`. */
void saveFile(SaveSlots& slots, usize slot, std::string_view name) {
    CharacterSave save;
    save.name = std::string(name);
    REQUIRE(slots.write(slot, save));
}

TEST_CASE("mouse menus and a typed name create and save a character without click through",
          "[select][mouse]") {
    Fixture f("select-mouse-create");
    f.lane.activate();
    const auto clickAt = [&](const Rect& area,
                             const SelectLane::Frame& frame = SelectLane::Frame{}) {
        MenuInput input;
        input.pointer = Vec2{area.x + area.width / 2, area.y + area.height / 2};
        input.pointerPressed = true;
        return f.step(input, 1, frame);
    };
    const auto clickControl = [&](SelectLane::PointerAction action) {
        const auto targets = f.lane.pointerTargets();
        const auto it = std::ranges::find_if(
            targets, [&](const auto& target) { return target.action == action; });
        REQUIRE(it != targets.end());
        clickAt(it->area);
    };
    clickAt(f.lane.menu().itemArea(0));
    REQUIRE(f.lane.state() == SelectLane::State::NameEntry);
    CHECK(f.lane.nameEntry().name().empty());
    MenuInput typed;
    typed.typed = "az";
    f.step(typed);
    CHECK(f.lane.nameEntry().name() == "AZ");
    MenuInput erase;
    erase.erase = true;
    f.step(erase);
    CHECK(f.lane.nameEntry().name() == "A");
    typed.typed = "b";
    f.step(typed);
    CHECK(f.lane.nameEntry().name() == "AB");
    REQUIRE(f.lane.pointerTargets().empty());
    f.step(MenuInput{.select = true});
    f.step({}, NameEntry::kFlashTicks + 1);
    REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
    f.step(MenuInput{.right = true});
    CHECK(f.lane.pickedClass() == 1);
    f.step(MenuInput{.up = true});
    CHECK(f.lane.pickedColor() == 1);
    clickControl(SelectLane::PointerAction::Select);
    REQUIRE(f.lane.lockedIn());
    CHECK(f.lane.save().name == "AB");
    f.lane.manage();
    clickAt(f.lane.menu().itemArea(0));
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    SelectLane::Frame reserved;
    reserved.slotsInUse = {0};
    clickAt(f.lane.menu().itemArea(0), reserved);
    CHECK(f.lane.state() == SelectLane::State::SavePick);
    CHECK_FALSE(f.slots.slot(0).occupied);
    clickAt(f.lane.menu().itemArea(0));
    REQUIRE(f.lane.state() == SelectLane::State::Saving);
    f.step({}, SelectLane::kOperationStepTicks * 3);
    CHECK(f.slots.slot(0).name == "AB");
    f.step({}, SelectLane::kNoticeTicks);
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    clickAt(f.lane.menu().itemArea(0));
    clickAt(f.lane.menu().itemArea(0));
    REQUIRE(f.lane.state() == SelectLane::State::OverwriteConfirm);
    CHECK(f.lane.menu().selection() == 1); // the slot click never confirms the new page
    clickAt(f.lane.menu().itemArea(1));
    CHECK(f.lane.state() == SelectLane::State::SavePick);
}

TEST_CASE("moving or clicking the mouse never replaces name entry with a character map",
          "[select][mouse]") {
    Fixture f("select-mouse-grid");
    f.lane.activate();
    f.step(MenuInput{.select = true});
    MenuInput hover;
    hover.pointer = Vec2{static_cast<f32>(f.lane.x()) + 1, 150};
    f.step(hover);
    CHECK(f.lane.pointerTargets().empty());
    test::FakeRenderDevice device;
    Canvas canvas;
    canvas.begin(device, Mat4{1});
    f.lane.drawText(canvas, 0);
    canvas.end();
    CHECK_FALSE(std::ranges::any_of(device.draws, [&](const auto& draw) {
        return std::ranges::any_of(draw.vertices, [&](const auto& vertex) {
            return vertex.position.y >= 144 && vertex.position.y < 180;
        });
    }));
    hover.pointerPressed = true;
    f.step(hover);
    CHECK(f.lane.nameEntry().name().empty());
    hover.typed = "wasd";
    f.step(hover);
    CHECK(f.lane.nameEntry().name() == "WASD");
}

TEST_CASE("name entry keeps the caption and letters without control help text", "[select][name]") {
    for (const bool keyboard : {false, true}) {
        Fixture f("select-name-no-help");
        test::FakeTexture helpSheet{64, 64};
        TextPainter helpPainter;
        helpPainter.setFont(&f.font, &helpSheet);
        f.services.smallPainter = &helpPainter;
        f.services.keyboardLane = keyboard ? f.lane.index() : -1;
        f.lane.activate();
        f.step(MenuInput{.select = true});
        REQUIRE(f.lane.state() == SelectLane::State::NameEntry);
        MenuInput typed;
        typed.typed = "ace";
        f.step(typed);
        CHECK(f.lane.nameEntry().name() == "ACE");

        test::FakeRenderDevice device;
        Canvas canvas;
        canvas.begin(device, Mat4{1});
        f.lane.drawText(canvas, 0);
        canvas.end();
        CHECK_FALSE(std::ranges::any_of(
            device.draws, [&](const auto& draw) { return draw.texture == &helpSheet; }));
        bool caption = false;
        bool letters = false;
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                caption = caption || (vertex.position.y >= 64 && vertex.position.y < 80);
                letters = letters || vertex.position.y >= 340;
            }
        }
        CHECK(caption);
        CHECK(letters);
        f.step(MenuInput{.select = true});
        f.step({}, NameEntry::kFlashTicks + 1);
        CHECK(f.lane.state() == SelectLane::State::ClassPick);
        CHECK(f.lane.save().name == "ACE");
    }
}

TEST_CASE("stationary mouse preserves keyboard focus and unavailable load rows stay inert",
          "[select][mouse]") {
    Fixture f("select-mouse-focus");
    CharacterSave saved;
    saved.name = "SAVED";
    REQUIRE(f.slots.write(0, saved));
    f.lane.activate();
    const auto area = f.lane.menu().itemArea(0);
    MenuInput input;
    input.pointer = Vec2{area.x + 1, area.y + 1};
    f.step(input);
    CHECK(f.lane.menu().selection() == 0);
    input.down = true;
    f.step(input);
    CHECK(f.lane.menu().selection() == 1);
    input.down = false;
    f.step(input);
    CHECK(f.lane.menu().selection() == 1);
    input.select = true;
    f.step(input);
    REQUIRE(f.lane.state() == SelectLane::State::LoadPick);
    const auto empty = f.lane.menu().itemArea(1);
    input.select = false;
    input.pointerPressed = true;
    input.pointer = Vec2{empty.x + 1, empty.y + 1};
    f.step(input);
    CHECK(f.lane.state() == SelectLane::State::LoadPick);
    CHECK_FALSE(f.lane.reservedSlot());
}

TEST_CASE("name cheats enter through the ordinary character selection flow",
          "[game][select][cheats]") {
    Fixture f;
    f.lane.activate();
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::NameEntry);
    MenuInput name;
    SECTION("powerup names apply only when the class is committed") {
        name.typed = "invuln";
        f.step(name);
        f.step({}, NameEntry::kFlashTicks + 1);
        REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
        CHECK(f.lane.save().progress().inventory.powerupCount() == 0);
        f.step(MenuInput{.select = true});
        REQUIRE(f.lane.lockedIn());
        CHECK(f.lane.save().name == "INVULN");
        CHECK((PowerupEffects::of(f.lane.save().progress().inventory).armor &
               armor::kInvulnerable) != 0);
    }
    SECTION("costume names force the authored class and colour before greeting") {
        name.typed = "ICE600";
        f.step(name);
        f.step({}, NameEntry::kFlashTicks + 1);
        f.step(MenuInput{.select = true});
        REQUIRE(f.lane.lockedIn());
        CHECK(f.lane.save().character == 4);
        CHECK(f.lane.save().color == 2);
        CHECK(f.lane.pickedClass() == 4);
        CHECK(f.lane.pickedColor() == 2);
        CHECK(f.greetedClass == 4);
        CHECK(f.greetedColor == 2);
    }
}

TEST_CASE("select lanes retain actions without drawing mapped button prompts",
          "[game][select][prompts]") {
    Fixture f;
    std::vector<std::string> actions;
    test::ScriptedControlLabels labels;
    labels.answer = [&](s32 player, std::string_view action) {
        CHECK(player == 1);
        actions.emplace_back(action);
        return std::string("F2");
    };
    f.services.controlLabels = &labels;
    f.services.staticTexture = {};
    f.lane.activate();
    test::FakeRenderDevice device;
    Canvas canvas;
    canvas.begin(device, Mat4{1});
    f.lane.drawText(canvas, 0);
    canvas.end();
    CHECK(actions.empty());
}

TEST_CASE("select lanes remove footer labels and their invisible mouse targets",
          "[game][select][prompts][mouse]") {
    Fixture f("select-no-footer");
    f.lane.activate();
    test::FakeTexture helpSheet{64, 64};
    TextPainter helpPainter;
    helpPainter.setFont(&f.font, &helpSheet);
    f.services.smallPainter = &helpPainter;
    REQUIRE(f.lane.pointerTargets().empty());
    for (const f32 y : {255.0f, 275.0f}) {
        MenuInput mouse;
        mouse.pointer = Vec2{static_cast<f32>(f.lane.x()) + 65, y};
        mouse.pointerPressed = true;
        CHECK(f.step(mouse) == SelectLane::Result::None);
        CHECK(f.lane.state() == SelectLane::State::TopMenu);
        test::FakeRenderDevice device;
        Canvas canvas;
        canvas.begin(device, Mat4{1});
        f.lane.drawText(canvas, 0);
        canvas.end();
        CHECK_FALSE(device.draws.empty());
        CHECK_FALSE(std::ranges::any_of(device.draws, [&](const auto& draw) {
            return draw.texture == &helpSheet || draw.texture == &device.whiteTexture();
        }));
    }
    CHECK(f.step(MenuInput{.back = true}) == SelectLane::Result::Leave);
}

TEST_CASE("a class is mouse-selected on its portrait instead of the removed footer",
          "[game][select][mouse]") {
    Fixture f("select-portrait-confirm");
    f.lane.activate();
    f.createCharacter();
    const auto targets = f.lane.pointerTargets();
    const auto select = std::ranges::find_if(targets, [](const auto& target) {
        return target.action == SelectLane::PointerAction::Select;
    });
    REQUIRE(select != targets.end());
    CHECK(select->area.y == 28);
    CHECK(select->area.bottom() == 162);
    MenuInput click;
    click.pointerPressed = true;
    click.pointer = Vec2{static_cast<f32>(f.lane.x()) + 65, 255};
    f.step(click);
    CHECK(f.lane.state() == SelectLane::State::ClassPick);
    click.pointer =
        Vec2{select->area.x + select->area.width / 2, select->area.y + select->area.height / 2};
    f.step(click);
    CHECK(f.lane.lockedIn());
}

TEST_CASE("keyboard arrows and WASD navigate character selection through menu bindings",
          "[game][select][input]") {
    for (const auto& keys : {std::array{Key::Right, Key::Up, Key::Left, Key::Down},
                             std::array{Key::D, Key::W, Key::A, Key::S}}) {
        Fixture f("select-keyboard-navigation");
        f.lane.activate();
        f.createCharacter();
        const auto key = [&](Key pressed) {
            Input input;
            input.setKey(pressed, true);
            f.step(readMenuInput(input, MenuBindings{}));
        };
        key(keys[0]);
        CHECK(f.lane.pickedClass() == 1);
        key(keys[1]);
        CHECK(f.lane.pickedColor() == 1);
        key(keys[2]);
        CHECK(f.lane.pickedClass() == 0);
        key(keys[3]);
        CHECK(f.lane.pickedColor() == 0);
        key(Key::Enter);
        CHECK(f.lane.lockedIn());
    }
}

TEST_CASE("the character wheel matches vertical keys without double stepping or stale input",
          "[game][select][mouse]") {
    Fixture f("select-wheel");
    f.lane.activate();
    f.createCharacter();
    MenuInput wheel;
    wheel.pointer = Vec2{static_cast<f32>(f.lane.x()) + 50, 100};
    wheel.pointerScroll = 1;
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 1);
    CHECK(f.lane.pickedClass() == 0);
    wheel.pointerScroll = 0;
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 1);
    wheel.pointerScroll = -1;
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 0);
    wheel.pointerScroll = 1;
    wheel.up = true;
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 1);
    wheel.up = false;
    wheel.down = true;
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 0);
    wheel.down = false;
    wheel.pointer.reset();
    f.step(wheel);
    CHECK(f.lane.pickedColor() == 0);
}

TEST_CASE("character selection has no direction icons or legend in either input mode",
          "[game][select][prompts]") {
    Fixture f("select-no-directions");
    f.lane.activate();
    f.createCharacter();
    for (const bool mouse : {false, true}) {
        MenuInput input;
        if (mouse) {
            input.pointer = Vec2{static_cast<f32>(f.lane.x()) + 15, 235};
            input.pointerPressed = true;
        }
        f.step(input);
        CHECK(f.lane.pickedClass() == 0);
        CHECK(f.lane.pickedColor() == 0);
        REQUIRE(f.lane.pointerTargets().size() == 1);
        CHECK(f.lane.pointerTargets().front().action == SelectLane::PointerAction::Select);
        test::FakeRenderDevice device;
        Canvas canvas;
        canvas.begin(device, Mat4{1});
        f.lane.drawText(canvas, 0);
        canvas.end();
        CHECK_FALSE(device.draws.empty());
        CHECK_FALSE(std::ranges::any_of(device.draws, [](const auto& draw) {
            return std::ranges::any_of(draw.vertices, [](const auto& vertex) {
                return vertex.position.y >= 232 && vertex.position.y < 280;
            });
        }));
    }
}

TEST_CASE("a lane joins on activation and leaves from the first menu", "[game][select]") {
    Fixture f;
    REQUIRE_FALSE(f.lane.active());
    REQUIRE(f.lane.x() == SelectLane::kWidth);
    f.lane.activate();
    REQUIRE(f.lane.state() == SelectLane::State::TopMenu);
    REQUIRE(f.lane.selecting());
    REQUIRE(f.step(MenuInput{.back = true}) == SelectLane::Result::Leave);
    REQUIRE_FALSE(f.lane.active());

    f.lane.activate();
    SelectLane::Frame others;
    others.othersActive = true;
    REQUIRE(f.step(MenuInput{.back = true}, 1, others) == SelectLane::Result::Cleared);
    REQUIRE_FALSE(f.lane.active());
}

TEST_CASE("a character in play resumes its lane locked in, and Start still changes it",
          "[game][select]") {
    Fixture f;
    CharacterSave save;
    save.name = "PLAYING";
    save.character = 2;
    save.color = 3;
    f.lane.resume(save, std::optional<usize>{4});
    CHECK(f.lane.lockedIn());
    CHECK(f.lane.save().name == "PLAYING");
    CHECK(f.lane.slotInUse() == std::optional<usize>{4});
    CHECK(f.lane.saved());
    CHECK(f.lane.boxClass() == 2);
    CHECK(f.lane.boxColor() == 3);
    // Unsaved, it is resumed as such.
    f.lane.resume(save, std::nullopt);
    CHECK_FALSE(f.lane.saved());
    // Start takes it back to its save menu, as any locked-in lane.
    MenuInput start;
    start.start = true;
    f.step(start);
    CHECK(f.lane.state() == SelectLane::State::SaveMenu);
}

TEST_CASE("a new character is named, given a class and locked in", "[game][select]") {
    Fixture f;
    f.lane.activate();
    f.createCharacter();
    REQUIRE(f.lane.save().name == "A");
    REQUIRE(f.lane.pickedClass() == 0);
    f.step(MenuInput{.right = true}); // next class
    REQUIRE(f.lane.pickedClass() == 1);
    f.step(MenuInput{.left = true}); // previous class
    f.step(MenuInput{.left = true});
    REQUIRE(f.lane.pickedClass() == kClassCount - 2); // Sumner is skipped while locked
    f.step(MenuInput{.up = true});                    // next colour
    REQUIRE(f.lane.pickedColor() == 1);
    f.step(MenuInput{.down = true});
    f.step(MenuInput{.down = true});
    REQUIRE(f.lane.pickedColor() == 3);
    REQUIRE(f.sounds.back() == SelectSound::ClassChange);

    // Hidden classes cannot be taken.
    REQUIRE(f.step(MenuInput{.select = true}) == SelectLane::Result::None);
    REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
    REQUIRE(f.sounds.back() == SelectSound::Buzzer);

    f.step(MenuInput{.right = true}); // wraps to the warrior
    REQUIRE(f.lane.pickedClass() == 0);
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::LockedIn);
    REQUIRE_FALSE(f.lane.selecting());
    REQUIRE(f.lane.save().character == 0);
    REQUIRE(f.lane.save().color == 3);
    REQUIRE_FALSE(f.lane.saved());
    REQUIRE(f.sounds.back() == SelectSound::Welcome);
    REQUIRE(f.greetedClass == 0); // the greeting can name the character
    REQUIRE(f.greetedColor == 3);
    REQUIRE(f.lane.animating());
    f.step(MenuInput{}, 80);
    REQUIRE_FALSE(f.lane.animating());

    f.step(MenuInput{.start = true}); // Start opens the save menu
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.select = true}); // Done
    REQUIRE(f.lane.state() == SelectLane::State::LockedIn);
}

TEST_CASE("a typed name is taken straight from the keyboard", "[game][select]") {
    Fixture f;
    f.lane.activate();
    f.step(MenuInput{.select = true}); // New
    REQUIRE(f.lane.typing());
    MenuInput erase;
    erase.erase = true;
    f.step(erase); // nothing to erase, and nothing else happens
    REQUIRE(f.lane.typing());
    MenuInput escape;
    escape.escape = true;
    f.step(escape); // Escape leaves the name for the menu
    REQUIRE(f.lane.state() == SelectLane::State::TopMenu);
    REQUIRE_FALSE(f.lane.typing());

    f.step(MenuInput{.select = true});
    MenuInput typed;
    typed.typed = "cj";
    f.step(typed);
    REQUIRE(f.lane.nameEntry().name() == "CJ");
    REQUIRE(f.sounds.back() == SelectSound::LetterAccept);
    f.step(erase);
    REQUIRE(f.lane.nameEntry().name() == "C");
    REQUIRE(f.sounds.back() == SelectSound::CursorHorizontal);
    typed.typed = "j";
    f.step(typed);
    f.step(MenuInput{.select = true}); // Enter takes it
    f.step(MenuInput{}, NameEntry::kFlashTicks + 1);
    REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
    REQUIRE(f.lane.save().name == "CJ");
}

TEST_CASE("backing out of the class picker returns to the first menu", "[game][select]") {
    Fixture f;
    f.lane.activate();
    f.createCharacter();
    f.step(MenuInput{.back = true});
    REQUIRE(f.lane.state() == SelectLane::State::TopMenu);
    f.step(MenuInput{.back = true});
    REQUIRE_FALSE(f.lane.active());
}

TEST_CASE("characters save to a slot and load back into the class picker", "[game][select]") {
    Fixture f("select-lane-save");
    f.lane.activate();
    f.createCharacter();
    f.step(MenuInput{.select = true}); // lock in the warrior
    f.step(MenuInput{.start = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.up = true}); // up from Done: Quit, Change (Load is off)
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.up = true}); // Save
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    f.step(MenuInput{.down = true}); // second slot
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::Saving);
    f.step(MenuInput{}, SelectLane::kOperationStepTicks * 3);
    REQUIRE(f.slots.slot(1).exists);
    REQUIRE(f.slots.slot(1).name == "A");
    REQUIRE(f.lane.saved());
    f.step(MenuInput{}, SelectLane::kNoticeTicks);
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    REQUIRE(f.lane.slotInUse() == 1U);

    // Saving again over the same slot asks first.
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::OverwriteConfirm);
    f.step(MenuInput{.select = true}); // No
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    f.step(MenuInput{.back = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);

    // A second lane loads it.
    SelectLane other;
    other.reset(2, &f.services);
    other.activate();
    REQUIRE(other.state() == SelectLane::State::TopMenu);
    other.update(MenuInput{.select = true}, 1, {}); // Load is preselected once a save exists
    REQUIRE(other.state() == SelectLane::State::LoadPick);
    SelectLane::Frame frame;
    frame.slotsInUse = {1};
    other.update(MenuInput{.down = true}, 1, frame);
    other.update(MenuInput{.select = true}, 1, frame); // in use by the first lane
    REQUIRE(other.state() == SelectLane::State::LoadPick);
    other.update(MenuInput{.select = true}, 1, {});
    REQUIRE(other.state() == SelectLane::State::Loading);
    other.update(MenuInput{}, SelectLane::kOperationStepTicks * 3, {});
    REQUIRE(other.state() == SelectLane::State::Loading);
    other.update(MenuInput{}, SelectLane::kNoticeTicks, {});
    REQUIRE(other.state() == SelectLane::State::ClassPick);
    REQUIRE(other.save().name == "A");
    REQUIRE(other.saved());
    REQUIRE(other.slotInUse() == 1U);
}

TEST_CASE("quitting an unsaved character asks first", "[game][select]") {
    Fixture f("select-lane-quit");
    f.lane.activate();
    f.createCharacter();
    f.step(MenuInput{.select = true});
    f.step(MenuInput{.start = true});
    f.step(MenuInput{.up = true}); // Quit
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::QuitConfirm);
    f.step(MenuInput{.select = true}); // No
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.select = true});
    f.step(MenuInput{.up = true}); // Yes
    REQUIRE(f.step(MenuInput{.select = true}) == SelectLane::Result::Leave);
    REQUIRE_FALSE(f.lane.active());
}

TEST_CASE("changing the selected class restores its wallet after browsing without transfer",
          "[game][select][class-wallet]") {
    Fixture f("select-class-wallet");
    CharacterSave save;
    save.name = "GOLD";
    save.gold = 800;
    save.classes[1].gold = 120;
    f.lane.resume(save, std::nullopt);
    f.lane.manage();
    const auto chooseChange = [&] {
        f.step(MenuInput{.up = true}); // Quit.
        f.step(MenuInput{.up = true}); // Change; no files to load.
        f.step(MenuInput{.select = true});
        REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
    };
    chooseChange();
    f.step(MenuInput{.right = true});
    CHECK(f.lane.save().gold == 800); // Browsing does not commit the class.
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    CHECK(f.lane.save().character == 1);
    CHECK(f.lane.save().gold == 120);
    chooseChange();
    f.step(MenuInput{.left = true});
    f.step(MenuInput{.select = true});
    CHECK(f.lane.save().character == 0);
    CHECK(f.lane.save().gold == 800);
}

TEST_CASE("loaded Sorceress draws her native stone relief after locking in",
          "[select][sorceress-plaque][assets]") {
    const auto root = test::assetOrSkip("SELECT/OBJECTS.NGC").parent_path();
    test::FakeRenderDevice device;
    TextureSet textures;
    REQUIRE(textures.load(root));
    const auto relief = textures.find("S12_WEAP_SOR");
    REQUIRE(relief);
    const auto& image = textures.image(*relief);
    REQUIRE(image.width > 0);
    REQUIRE(image.height > 0);
    CHECK(image.pixel(image.width / 2, image.height / 2).a == 255);
    const Texture* plaque = &textures.texture(device, *relief);
    Fixture f("select-sorceress-relief");
    f.services.selectTexture = [&](std::string_view name) -> const Texture* {
        const auto index = textures.find(name);
        return index ? &textures.texture(device, *index) : nullptr;
    };
    CharacterSave save;
    save.name = "SOR";
    save.character = 6;
    save.progress().health = 500;
    REQUIRE(f.slots.write(0, save));
    f.lane.activate();
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::LoadPick);
    f.step(MenuInput{.select = true});
    f.step({}, SelectLane::kOperationStepTicks * 3);
    f.step({}, SelectLane::kNoticeTicks);
    REQUIRE(f.lane.state() == SelectLane::State::ClassPick);
    REQUIRE(f.lane.pickedClass() == 6);
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.select = true}); // Done
    REQUIRE(f.lane.lockedIn());
    f.step({}, 128);
    Canvas canvas;
    canvas.begin(device, Mat4{1});
    f.lane.drawImages(canvas);
    canvas.end();
    const auto draw = std::ranges::find_if(
        device.draws, [&](const auto& entry) { return entry.texture == plaque; });
    REQUIRE(draw != device.draws.end());
    REQUIRE_FALSE(draw->vertices.empty());
    CHECK(draw->vertices.front().color.a == 255);
}

TEST_CASE("loading with nothing saved shows a notice and drawing emits the lane",
          "[game][select]") {
    Fixture f("select-lane-empty");
    f.lane.activate();
    f.step(MenuInput{.down = true}); // Load is disabled: the cursor stays
    REQUIRE(f.lane.state() == SelectLane::State::TopMenu);
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::NameEntry);
    f.step(MenuInput{.back = true});
    REQUIRE(f.lane.state() == SelectLane::State::TopMenu);
    test::FakeRenderDevice device;
    Canvas canvas;
    canvas.begin(device, Mat4{1.0f});
    f.lane.drawImages(canvas);
    f.lane.drawText(canvas, 10);
    canvas.end();
    REQUIRE_FALSE(device.draws.empty());
}

TEST_CASE("name entry letters stay inside the lane", "[game][select]") {
    Fixture f;
    f.lane.activate();
    f.step(MenuInput{.select = true}); // New
    REQUIRE(f.lane.state() == SelectLane::State::NameEntry);
    f.step(MenuInput{.up = true});    // letter A
    f.step(MenuInput{.right = true}); // enter it
    test::FakeRenderDevice device;
    Canvas canvas;
    canvas.begin(device, Mat4{1.0f});
    f.lane.drawText(canvas, 0);
    canvas.end();
    // Lane 1 spans x 128..256; the taken letter, the pending one and four blanks sit on
    // the letter row.
    f32 minX = 1e9f;
    f32 maxX = -1e9f;
    usize onRow = 0;
    for (const test::RecordedDraw& draw : device.draws) {
        for (const ImmediateVertex& v : draw.vertices) {
            if (v.position.y >= 339.0f && v.position.y <= 351.0f) {
                minX = std::min(minX, v.position.x);
                maxX = std::max(maxX, v.position.x);
                ++onRow;
            }
        }
    }
    REQUIRE(onRow == 6U * NameEntry::kMaxLength); // one quad per letter
    REQUIRE(minX >= 128.0f);
    REQUIRE(maxX <= 256.0f);
}

TEST_CASE("the status box follows the lane's state", "[game][select]") {
    Fixture f("select-lane-box");
    REQUIRE(f.lane.boxMode() == SelectLane::BoxMode::Plain);
    f.lane.activate();
    REQUIRE(f.lane.boxMode() == SelectLane::BoxMode::Plain);
    f.createCharacter();
    REQUIRE(f.lane.boxMode() == SelectLane::BoxMode::Character);
    f.step(MenuInput{.right = true});
    REQUIRE(f.lane.boxClass() == 1);
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.boxMode() == SelectLane::BoxMode::Status);
    REQUIRE(f.lane.boxClass() == 1);
    REQUIRE(f.lane.save().health() == kStartingHealth);
    f.step(MenuInput{.start = true});
    REQUIRE(f.lane.boxMode() == SelectLane::BoxMode::Status);
}

TEST_CASE("the file lists space their rows as the original does", "[game][select]") {
    // setup_file_entries gives every file entry a dy of 4, which show_optmenu adds under it.
    for (const bool saving : {false, true}) {
        Fixture f("select-list-spacing");
        saveFile(f.slots, 0, "SAVED");
        if (saving) {
            f.openSaveList();
        } else {
            f.openLoadList();
        }
        const OptionMenu& menu = f.lane.menu();
        CHECK(menu.itemY(0) == 70);
        CHECK(menu.itemY(1) - menu.itemY(0) == menu.lineHeight() + 4);
        CHECK(menu.itemY(2) - menu.itemY(1) == menu.lineHeight() + 4);
    }
}

TEST_CASE("a character in play opens its file lists on its own slot", "[game][select]") {
    // PlayerLoadSaveFile and PlayerWriteSaveFile keep the file in sel_file_cursor, where
    // setup_sel_menu opens the Load and Save lists.
    Fixture f("select-own-slot");
    REQUIRE(f.slots.open(f.slots.directory(), 8));
    saveFile(f.slots, 0, "FIRST");
    saveFile(f.slots, 5, "OWN");
    f.openSaveList(5);
    CHECK(f.lane.menu().selection() == 5);
    f.step(MenuInput{.back = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.up = true}); // Done -> Quit
    f.step(MenuInput{.up = true}); // Load
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::LoadPick);
    CHECK(f.lane.menu().selection() == 5);
}

TEST_CASE("a player who quits forgets the file cursor", "[game][select]") {
    // clear_player sets sel_file_cursor back to none; the next player starts at the top.
    Fixture f("select-forget-slot");
    saveFile(f.slots, 0, "FIRST");
    saveFile(f.slots, 2, "OWN");
    f.openSaveList(2);
    REQUIRE(f.lane.menu().selection() == 2);
    f.step(MenuInput{.back = true});
    REQUIRE(f.lane.state() == SelectLane::State::SaveMenu);
    f.step(MenuInput{.up = true}); // Done -> Quit: a saved character leaves at once
    REQUIRE(f.step(MenuInput{.select = true}) == SelectLane::Result::Leave);
    REQUIRE_FALSE(f.lane.active());
    f.openLoadList();
    CHECK(f.lane.menu().selection() == 0);
}

TEST_CASE("a save refused at execution keeps the character and its previous slot intact",
          "[game][select][post-shop]") {
    Fixture f("select-save-refused");
    CharacterSave original;
    original.name = "ORIGIN";
    original.gold = 777;
    REQUIRE(f.slots.write(2, original));
    f.lane.resume(original, 2);
    f.lane.manage();
    for (s32 i = 0; i < 4; ++i) {
        f.step(MenuInput{.up = true}); // Done -> Save.
    }
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    REQUIRE(f.lane.menu().selection() == 2); // the character's own file
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.up = true});
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.reservedSlot() == 0);
    SelectLane::Frame conflict;
    SECTION("another lane claimed the slot") {
        conflict.slotsInUse = {0};
    }
    SECTION("the filesystem rejects replacement") {
        REQUIRE(std::filesystem::create_directory(f.slots.path(0)));
    }
    f.step({}, SelectLane::kOperationStepTicks * 3, conflict);
    CHECK_FALSE(f.slots.slot(0).exists);
    CHECK(f.lane.slotInUse() == 2);
    CHECK(f.lane.save().toJson() == original.toJson());
    f.step({}, SelectLane::kNoticeTicks, conflict);
    CHECK(f.lane.state() == SelectLane::State::SaveMenu);
    CHECK_FALSE(f.lane.reservedSlot().has_value());
}

TEST_CASE("save slot ownership keeps large slot ids distinct from low slots", "[game][select]") {
    Fixture f("select-high-slots");
    REQUIRE(f.slots.open(f.slots.directory(), 40));
    CharacterSave original;
    original.name = "ORIGIN";
    f.lane.resume(original, std::nullopt);
    f.lane.manage();
    for (s32 i = 0; i < 3; ++i) {
        f.step(MenuInput{.up = true}); // Done -> Save, with no files to load.
    }
    f.step(MenuInput{.select = true});
    REQUIRE(f.lane.state() == SelectLane::State::SavePick);
    SelectLane::Frame other;
    other.slotsInUse = {32};
    SECTION("an occupied high slot does not reserve slot zero") {
        f.step(MenuInput{.select = true}, 1, other);
        REQUIRE(f.lane.state() == SelectLane::State::Saving);
        f.step({}, SelectLane::kOperationStepTicks * 3, other);
        CHECK(f.lane.slotInUse() == 0);
        CHECK(f.slots.slot(0).name == original.name);
    }
    SECTION("a high slot cannot be selected while another lane holds it") {
        for (s32 i = 0; i < 32; ++i) {
            f.step(MenuInput{.down = true}, 1, other);
        }
        f.step(MenuInput{.select = true}, 1, other);
        CHECK(f.lane.state() == SelectLane::State::SavePick);
        CHECK_FALSE(f.lane.reservedSlot());
        CHECK(f.sounds.back() == SelectSound::Buzzer);
    }
    SECTION("a high slot claimed during an operation stays protected") {
        for (s32 i = 0; i < 32; ++i) {
            f.step(MenuInput{.down = true});
        }
        f.step(MenuInput{.select = true});
        REQUIRE(f.lane.reservedSlot() == 32);
        f.step({}, SelectLane::kOperationStepTicks * 3, other);
        CHECK_FALSE(f.lane.slotInUse());
        CHECK_FALSE(f.slots.slot(32).exists);
    }
}

TEST_CASE("new characters in every lane use shared unlocks without loading their owner",
          "[select][global-unlocks]") {
    Fixture f("select-global-unlocks");
    REQUIRE(f.slots.unlockClasses(0x101)); // first bonus class and Sumner
    for (s32 player = 0; player < 4; ++player) {
        f.lane.reset(player, &f.services);
        f.lane.activate();
        f.createCharacter();
        CHECK(f.lane.save().classUnlock == 0);
        for (s32 i = 0; i < kStartingClassCount; ++i) {
            f.step(MenuInput{.right = true});
        }
        REQUIRE(f.lane.pickedClass() == kStartingClassCount);
        f.step(MenuInput{.select = true});
        CHECK(f.lane.lockedIn());
        CHECK(f.lane.save().character == kStartingClassCount);
    }
    f.lane.reset(0, &f.services);
    f.lane.activate();
    f.createCharacter();
    f.step(MenuInput{.left = true}); // wrap left to Sumner
    REQUIRE(f.lane.pickedClass() == kSumnerClass);
    f.step(MenuInput{.select = true});
    CHECK(f.lane.lockedIn());
}

} // namespace
