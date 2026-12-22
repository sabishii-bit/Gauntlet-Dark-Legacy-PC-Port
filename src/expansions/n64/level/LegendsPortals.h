#pragma once

#include <optional>
#include <span>

#include "engine/core/Types.h"

#include "expansions/n64/formats/LegendsN64Portal.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"

namespace gdl::game {

struct ImportedExit;

/** Cylinder/cylinder contact, with the same feet/height convention as native
 * player bodies. Invalid visitors are never admitted to an exit. */
bool touchesLegendsPortal(const formats::LegendsN64Portal& portal,
                          const LegendsPortalVisitor& visitor);

/** The exit seat `seat`'s visitor touches, as touchesLegendsPortal counts contact, a locked one
 * too (the N64's contact list has no lock test): its destination code, none for code 0, and
 * whether the seat waits there, on it while another living visitor is not. None without the
 * seat's visitor or off every exit. */
std::optional<ImportedExit> legendsN64ExitUnder(std::span<const formats::LegendsN64Portal> portals,
                                                std::span<const LegendsPortalVisitor> visitors,
                                                s32 seat);

inline constexpr f32 kLegendsPortalDepartureSeconds = 2.0f;

struct LegendsPortalDeparture {
    f32 yaw = 0;   ///< additional radians about the player's feet
    f32 scale = 1; ///< relative to the character's existing authored scale
    bool finished = false;
};

/** N64 player substate0x12: spin and shrink in place for two seconds. There is
 * no vertical displacement, unlike Dark Legacy's sinking departure. */
LegendsPortalDeparture legendsPortalDeparture(f32 seconds);

class LegendsPortalMotion {
public:
    enum class Phase { Idle, Starting, Active, Closing, Departed };
    static constexpr s32 kHold = 30;
    static constexpr s32 kChangeHold = 60;
    explicit LegendsPortalMotion(u32 startingFrames = 0, bool hasStarting = false,
                                 bool hasClosing = false, s32 hold = kHold,
                                 s32 changeHold = kChangeHold);
    bool advance(f32 seconds, u8 occupied, u8 living, bool enabled = true);
    /** Losing permission discards all readiness, including partial 30Hz time. */
    void reset();
    void finishPresentation();
    Phase phase() const { return m_phase; }
    u32 generation() const { return m_generation; }
    s32 waitingTicks() const { return m_waiting; } ///< native 30Hz ticks

private:
    template <class Digest>
    friend void visitNativeState(Digest& digest, const LegendsPortalMotion& value) {
        digest.values(value.m_phase, value.m_startingFrames, value.m_generation, value.m_waiting,
                      value.m_previousOccupants, value.m_hasStarting, value.m_hasClosing,
                      value.m_accumulator);
    }

    bool tick(u8 occupied, u8 living);
    Phase m_phase = Phase::Idle;
    u32 m_startingFrames = 0;
    s32 m_hold = kHold;
    s32 m_changeHold = kChangeHold;
    u32 m_generation = 0;
    s32 m_waiting = 0;
    u8 m_previousOccupants = 0;
    bool m_hasStarting = false;
    bool m_hasClosing = false;
    f64 m_accumulator = 0;
};

LegendsPortalMotion legendsN64PortalMotion(const formats::LegendsN64Portal& portal,
                                           u32 startingFrames, bool hasStarting, bool hasClosing);

} // namespace gdl::game
