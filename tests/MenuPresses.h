#pragma once

#include <initializer_list>
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "game/config/GameConfig.h"
#include "game/widgets/MenuInput.h"

namespace gdl::test {

/** Input slot 0's own devices, pressed as its player presses them, a poll at a time: the
 * keyboard's arrows, its W, A, S and D, the first pad's D-pad, or that pad's left stick pushed
 * all the way. Keys and buttons besides the directions are the keyboard's on the keyboard and
 * the pad's else; the pad is plugged in only for the D-pad and the stick. */
class MenuPresses {
public:
    enum class Device : u8 { Keyboard, Letters, Dpad, Stick };
    enum class Way : u8 { Up, Down, Left, Right };
    /** What else is held with the directions: none, the menus' select, or the shop's sell. */
    enum class Button : u8 { None, Select, Sell };
    /** The first pad's GUID, for a profile that names it as its device. */
    static constexpr std::string_view kPadGuid = "menu-presses";

    explicit MenuPresses(Device device) : m_device(device) {}

    /** Slot 0's menu reading for a poll in which `ways` and `button` are down and nothing else:
     * what was down the poll before is held, not pressed. */
    game::MenuInput poll(const game::GameConfig& config, std::initializer_list<Way> ways = {},
                         Button button = Button::None) {
        std::vector<Key> keys;
        PadSnapshot pad = plugged();
        for (const Way way : ways) {
            switch (m_device) {
            case Device::Keyboard:
            case Device::Letters: keys.push_back(keyOf(way)); break;
            case Device::Dpad: pad.buttons[static_cast<usize>(dpadOf(way))] = true; break;
            case Device::Stick: {
                const bool across = way == Way::Left || way == Way::Right;
                const f32 push = way == Way::Up || way == Way::Left ? -1.0f : 1.0f;
                pad.axes[static_cast<usize>(across ? PadAxis::LeftX : PadAxis::LeftY)] = push;
                break;
            }
            }
        }
        if (button != Button::None) {
            if (onKeyboard()) {
                keys.push_back(button == Button::Select ? Key::Enter : Key::Backspace);
            } else {
                pad.buttons[static_cast<usize>(button == Button::Select ? PadButton::A
                                                                        : PadButton::X)] = true;
            }
        }
        return read(config, keys, pad);
    }
    /** A press of `ways`, with a poll of nothing before it so that it is fresh. */
    game::MenuInput press(const game::GameConfig& config, std::initializer_list<Way> ways,
                          Button button = Button::None) {
        poll(config);
        return poll(config, ways, button);
    }
    /** Slot 0's menu reading for a poll in which the keyboard's `keys` and the first pad's
     * `buttons` are down and nothing else, whatever the bindings make of them. */
    game::MenuInput pollBound(const game::GameConfig& config, std::initializer_list<Key> keys,
                              std::initializer_list<PadButton> buttons = {}) {
        PadSnapshot pad = plugged();
        for (const PadButton button : buttons) {
            pad.buttons[static_cast<usize>(button)] = true;
        }
        return read(config, keys, pad);
    }
    /** A press of `keys` and `buttons`, with a poll of nothing before it so that it is fresh. */
    game::MenuInput pressBound(const game::GameConfig& config, std::initializer_list<Key> keys,
                               std::initializer_list<PadButton> buttons = {}) {
        poll(config);
        return pollBound(config, keys, buttons);
    }

private:
    bool onKeyboard() const { return m_device == Device::Keyboard || m_device == Device::Letters; }
    PadSnapshot plugged() const {
        PadSnapshot pad;
        pad.connected = !onKeyboard();
        pad.guid = kPadGuid;
        return pad;
    }
    game::MenuInput read(const game::GameConfig& config, std::span<const Key> keys,
                         const PadSnapshot& pad) {
        m_devices.beginPoll();
        for (const Key key : m_down) {
            m_devices.setKey(key, false);
        }
        m_down.assign(keys.begin(), keys.end());
        for (const Key key : keys) {
            m_devices.setKey(key, true);
        }
        m_devices.setPad(0, pad);
        return game::readPlayerMenuInput(m_devices, config, 0);
    }
    Key keyOf(Way way) const {
        const bool letters = m_device == Device::Letters;
        switch (way) {
        case Way::Up: return letters ? Key::W : Key::Up;
        case Way::Down: return letters ? Key::S : Key::Down;
        case Way::Left: return letters ? Key::A : Key::Left;
        case Way::Right: break;
        }
        return letters ? Key::D : Key::Right;
    }
    static PadButton dpadOf(Way way) {
        switch (way) {
        case Way::Up: return PadButton::DpadUp;
        case Way::Down: return PadButton::DpadDown;
        case Way::Left: return PadButton::DpadLeft;
        case Way::Right: break;
        }
        return PadButton::DpadRight;
    }

    Device m_device;
    Input m_devices;
    std::vector<Key> m_down; ///< the keys the last poll put down
};

} // namespace gdl::test
