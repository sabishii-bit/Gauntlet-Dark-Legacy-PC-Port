#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "formats/WorldFile.h"

namespace gdl::game {

struct ImportedExit;

struct LegendsDreamcastStage {
    std::string map;
    s32 world = -1;
    s32 stage = -1;
    s32 order = -1;
    std::optional<s32> coinSeconds;
    bool stuns = false;
};

/** The Dreamcast's WRLD/LEVL roster and TowerInit admission policy. Its level
 * codes and progress order are independent of N64 map names and GDL realms. */
class LegendsDreamcastPortalPolicy {
public:
    void addWorld(std::span<const u8> bytes);
    std::span<const LegendsDreamcastStage> stages() const { return m_stages; }
    const LegendsDreamcastStage* find(std::string_view map) const;
    bool allows(std::string_view map, const LegendsProgress& progress) const;
    /** Which of the Tower's entrances a party stands at that comes back from the stage `left`
     * (1ST_READ.BIN 8c065660, as TowerInit 8c065860 calls it): the entrance of that stage's
     * wing while the wing is open to the party, and the hall's, the first, from a wing's last
     * stage, from the temple, the underworld, or any stage the Tower does not know. */
    usize towerEntrance(std::string_view left, const LegendsProgress& progress) const;

private:
    std::vector<LegendsDreamcastStage> m_stages;
};

struct LegendsDreamcastPortal {
    static constexpr f32 kReach = 3;
    u32 nativeIndex = 0;
    std::string map;
    Vec3 position{0};
    f32 radius = 0;
    s32 minimumPlayers = 0;
};

/** Only ordinary authored exits are admitted. Secret/script destinations need
 * their own caller context rather than interpreting a parameter as a path. */
std::optional<LegendsDreamcastPortal>
dreamcastLegendsPortal(const formats::ItemInfoRecord& info,
                       const formats::ItemInstanceRecord& instance, u32 index,
                       const LegendsDreamcastPortalPolicy& policy);

bool touchesDreamcastPortal(const LegendsDreamcastPortal& portal, Vec3 feet, f32 radius,
                            usize partySize);

/** The exit seat `seat` stands on, for the HUD, and whether it waits there: an exit open to the
 * party (its byte of `unlocked`, in `portals`' order, not nought, and placed for a party of the
 * living's size) that the seat's living visitor touches, as touchesDreamcastPortal counts
 * contact at that size, while another living visitor is not on it. No code: the Dreamcast's HUD
 * names no exit. None without the seat's living visitor or off every open exit. */
std::optional<ImportedExit> dreamcastExitUnder(std::span<const LegendsDreamcastPortal> portals,
                                               std::span<const u8> unlocked,
                                               std::span<const LegendsPortalVisitor> visitors,
                                               s32 seat);

/** Temple, Underworld and paired Battlefield stages retain the run's tally
 * checkpoint across their intermediate exits without opening the shop. */
bool dreamcastContinuesRun(std::string_view source, std::string_view destination);

/** EXIT_PORTAL's five authored sequences, with durations in animation
 * sixtieths. Raised rings wait for every living player; ACTIVE3 must complete
 * before departure. Leaving the portal cancels departure credit. */
class LegendsDreamcastPortalMotion {
public:
    enum class Phase : u8 { Idle, Ready, Rising, Active, Closing };
    /** Native item timers round the authored duration to 30 Hz first, then
     * convert to the 60 Hz item clock. They do not ceil individual sixtieths. */
    static s32 sequenceTicks(s32 frames, s32 frameRate);
    explicit LegendsDreamcastPortalMotion(std::array<s32, 5> sequenceTicks = {});
    bool advance(f32 seconds, u8 occupants, u8 living, bool enabled);
    void reset();
    Phase phase() const { return m_phase; }
    u32 generation() const { return m_generation; }

private:
    template <class Digest>
    friend void visitNativeState(Digest& digest, const LegendsDreamcastPortalMotion& value) {
        digest.values(value.m_sequenceTicks, value.m_phase, value.m_ticks, value.m_generation,
                      value.m_remainder, value.m_departed);
    }

    void enter(Phase phase);
    bool tick(u8 occupants, u8 living);
    std::array<s32, 5> m_sequenceTicks{};
    Phase m_phase = Phase::Idle;
    s32 m_ticks = 0;
    u32 m_generation = 0;
    f64 m_remainder = 0;
    bool m_departed = false;
};

} // namespace gdl::game
