#include "game/app/OnlinePauseGate.h"

#include <algorithm>
#include <limits>

#include "game/menu/PauseMenu.h"
#include "game/party/PlayInput.h"

namespace gdl::game {

std::optional<OnlinePauseGate::Opening> OnlinePauseGate::open(std::span<const Slot> slots,
                                                              bool recoveryKey, s32 hintOwner) {
    const auto worksHints = [hintOwner](u8 seat) { return static_cast<s32>(seat) == hintOwner; };
    const bool keyboardPlays = std::ranges::any_of(
        slots, [](const Slot& slot) { return slot.seat.has_value() && slot.keyboard; });
    for (usize index = 0; index < slots.size(); ++index) {
        const Slot& slot = slots[index];
        if (slot.asks && slot.seat) {
            if (worksHints(*slot.seat)) {
                return std::nullopt;
            }
            return Opening{static_cast<s32>(index), *slot.seat, slot.keyboard || !keyboardPlays};
        }
    }
    if (!recoveryKey) {
        return std::nullopt;
    }
    std::optional<usize> keyboard;
    std::optional<u8> lowest;
    for (usize index = 0; index < slots.size(); ++index) {
        const Slot& slot = slots[index];
        if (!slot.seat) {
            continue;
        }
        lowest = std::min(lowest.value_or(*slot.seat), *slot.seat);
        if (slot.keyboard && (!keyboard || *slot.seat < *slots[*keyboard].seat)) {
            keyboard = index;
        }
    }
    if (keyboard) {
        const u8 seat = *slots[*keyboard].seat;
        if (worksHints(seat)) {
            return std::nullopt;
        }
        return Opening{static_cast<s32>(*keyboard), seat, true};
    }
    // Nobody here plays on the keyboard: its Escape is the recovery key, which stops every
    // local player and reads them all, so that the menu stays in reach whatever the bindings.
    if (!lowest || std::ranges::any_of(slots, [&](const Slot& slot) {
            return slot.seat.has_value() && worksHints(*slot.seat);
        })) {
        return std::nullopt;
    }
    return Opening{-1, *lowest, true};
}

OnlinePauseGate::Closing OnlinePauseGate::closing(bool playing, s32 hintOwner, u32 heldSeats) {
    if (!playing) {
        return Closing::Now;
    }
    if (hintOwner >= 0 && static_cast<u32>(hintOwner) < std::numeric_limits<u32>::digits &&
        ((heldSeats >> static_cast<u32>(hintOwner)) & 1U) != 0) {
        return Closing::Burns;
    }
    return Closing::Stays;
}

PauseOutcome OnlinePauseGate::leaveOnEnd(PauseOutcome leaving) {
    return leaving == PauseOutcome::Title || leaving == PauseOutcome::Desktop
               ? leaving
               : PauseOutcome::Running;
}

void OnlinePauseGate::keepPointer(std::span<PlayInput> frame, s32 owner) {
    for (usize slot = 0; slot < frame.size(); ++slot) {
        if (static_cast<s32>(slot) != owner) {
            dropPointer(frame[slot].menu);
        }
    }
}

} // namespace gdl::game
