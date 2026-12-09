#include "expansions/n64/level/LegendsTowerCeremony.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <random>
#include <utility>

#include "engine/io/ByteReader.h"
#include "engine/math/PortableMath.h"

#include "expansions/n64/level/LegendsTowerProgress.h"

namespace gdl::game {
namespace {
constexpr f32 kTick = 1.0f / 30;
/// Caption slots the overlay's tables name whose lines are empty continuations.
constexpr std::array<u32, 3> kEmptyCaptions{521, 522, 526};
bool captionHasText(u32 id) {
    return id != 0 && std::ranges::find(kEmptyCaptions, id) == kEmptyCaptions.end();
}
std::vector<u32> captions(std::span<const u16> ids) {
    std::vector<u32> result;
    for (const auto id : ids) {
        if (captionHasText(id)) {
            result.push_back(id);
        }
    }
    return result;
}

// Sumner's WIZMOVES gestures.
constexpr std::string_view kReady = "REDY";
constexpr std::string_view kRuneSpell = "MKRU";
constexpr std::string_view kDoorSpell = "STRT";
constexpr std::string_view kDoorRelease = "ODOR";
constexpr std::string_view kShardSpell = "SHD1";
constexpr std::string_view kShardRestore = "SHDR";
// The ending's: Sumner's spell and his banishing stroke, Garm's struggle and his death.
constexpr std::string_view kEndingSpell = "MAGC";
constexpr std::string_view kBanish = "APBR";
constexpr std::string_view kGarmStruggle = "WEBR";
constexpr std::string_view kGarmDeath = "DETH";
/// The shortest frame period a bound sequence may claim.
constexpr f32 kMinimumPeriod = .0001f;

/** The bound gesture e002f708 would start: named and with frames to play. */
const LegendsTowerCeremony::Sequence*
findSequence(std::span<const LegendsTowerCeremony::Sequence> sequences, std::string_view name) {
    const auto found = std::ranges::find(sequences, name, &LegendsTowerCeremony::Sequence::name);
    return found != sequences.end() && found->frames > 0 ? &*found : nullptr;
}

// Shots: e007d53c's distance, pitch and yaw, as WorldCamera has them, and e007d584's point.
constexpr f32 kShotDistance = 30;
constexpr auto kSumnerShotPitch = std::bit_cast<f32>(0x3f060a92U); ///< pi / 6
constexpr auto kSumnerShotYaw = std::bit_cast<f32>(0x3f860a92U);   ///< pi / 3
constexpr f32 kSumnerFocusHeight = 3;
constexpr auto kRuneShotPitch = std::bit_cast<f32>(0x3edf66f3U); ///< 25 degrees
constexpr f32 kRuneShotYaw = 0;
/// 25 degrees, one ulp above the rune's.
constexpr auto kDoorShotPitch = std::bit_cast<f32>(0x3edf66f4U);
constexpr auto kShardShotPitch = std::bit_cast<f32>(0x3e32b8c3U); ///< 10 degrees
constexpr f32 kShardShotYaw = kPi;
constexpr f32 kWindowShotDistance = 38;
constexpr f32 kWindowShotPitch = kSumnerShotPitch;
constexpr f32 kWindowShotYaw = kPi;
/// The scripts look 5 over the overlay's rune, door and shard points, the window 2 under the
/// shard's.
constexpr f32 kFocusLift = 5;
constexpr f32 kWindowFocusDrop = 2;
/// e0865c98 turns a door row's degrees to radians as degrees * pi * (1 / 180).
constexpr auto kRadiansPerDegree = std::bit_cast<f32>(0x3bb60b61U);
// Camera times (e007cfd0): e08694e4 sets the shots', case 0x28 the return's.
constexpr LegendsCameraChannel::Times kShotTimes{.acceleration = .7f, .cruise = 1, .braking = .3f};
constexpr LegendsCameraChannel::Times kReturnTimes{
    .acceleration = .5f, .cruise = 1, .braking = .3f};

// e0866624's time line, in updates from its setup (its clock adds dt * 30).
constexpr s32 kEndingShotTime = 390;
constexpr s32 kEndingSpellTime = 540;
constexpr s32 kEndingStruggleTime = 840;
constexpr s32 kEndingDeathTime = 930;
constexpr s32 kEndingGoneTime = 960;
constexpr s32 kEndingEndTime = 1110;
constexpr s32 kEndingSwellUpdates = kEndingDeathTime - kEndingStruggleTime;
constexpr s32 kEndingFadeUpdates = kEndingGoneTime - kEndingDeathTime;
/// Its four captions (strlib 556 to 559) and the seconds e08608e8 keeps each.
struct EndingCaption {
    u32 id = 0;
    f32 seconds = 0;
};
constexpr std::array<EndingCaption, 4> kEndingCaptions{{{556, 10}, {557, 8}, {558, 8}, {559, 10}}};
/// The native top; the size is a little under the native .8 and the container three
/// quarters of the 416-wide frame, which keeps the lines clear of the scene below them.
constexpr LegendsTowerCeremony::CaptionLayout kEndingCaptionLayout{
    .top = 15, .scale = .65f, .width = 312};
/// Its first shot turns about the party and Sumner from behind to before them; its second
/// looks down on the circle.
constexpr f32 kEndingOrbitDistance = 20;
constexpr f32 kEndingOrbitPitch = 10 * kRadiansPerDegree;
constexpr f32 kEndingOrbitFrom = 200 * kRadiansPerDegree;
constexpr f32 kEndingOrbitTo = 80 * kRadiansPerDegree;
constexpr f32 kEndingCirclePitch = 25 * kRadiansPerDegree;
constexpr LegendsCameraChannel::Times kEndingOrbitTimes{
    .acceleration = 2, .cruise = 6, .braking = 2};
constexpr LegendsCameraChannel::Times kEndingCircleTimes{
    .acceleration = 2, .cruise = 4, .braking = 1};
/// BOSSDEATHFX burns a fifth of its height from the first (e0866624 writes .2 to the Y of its
/// node's matrix at time 0), rises to six fifths as Garm struggles and burns down with him;
/// its node then drops under the floor.
constexpr f32 kEndingFlameHeight = .2f;
constexpr f32 kEndingFlameSwell = 1.2f;
constexpr f32 kEndingFlameDrop = 2;

Vec3 above(const Vec3& point, f32 height) {
    return {point.x, point.y + height, point.z};
}

// e086239c's time line, in updates from its setup.
constexpr s32 kRuneShotTime = 20;
constexpr s32 kRuneSpellTime = 50;
/// e086239c halves MKRU's speed (+0x14) as it starts it.
constexpr f32 kRuneSpellSpeed = .5f;
constexpr f32 kRuneReleaseFrame = 14;
constexpr s32 kRuneSettleUpdates = 30;
constexpr u32 kRuneSpellSound = 0x68;
constexpr u32 kRuneLandingSound = 0x8a;
/// The flight fades in over .8 s; e00137d0 scales the stone 1.8 times.
constexpr f32 kRuneFadeSeconds = .8f;
constexpr f32 kRuneFlightScale = 1.8f;
constexpr u64 kAllRunestones = 0x1fff;

/// Door indices in e08653bc's priority: it assigns Town, Ice, Battlefield, then Castle, and the
/// last assignment wins.
constexpr std::array<usize, 4> kDoorPriority{1, 3, 2, 0};

// e0865c98's counts and frames.
constexpr s32 kOpeningCount = 41;
constexpr s32 kDoorSpellCount = 6;
constexpr f32 kDoorChimeFrame = 30;
constexpr u32 kDoorChimeSound = 0xb9;
constexpr f32 kDoorHoldFrame = 15;
constexpr s32 kDoorHoldUpdates = 50;
constexpr f32 kDoorShimmerFrame = 16;
constexpr u32 kDoorShimmerSound = 0x6e;
constexpr f32 kDoorReleaseFrame = 19;
constexpr s32 kClosingCount = 41;

// e0863440's counts.
constexpr s32 kShardSpellCount = 51;
constexpr s32 kShardRestCount = 20;
constexpr u32 kShardChimeSound = 0x68;
/// The count at which e0863440 case 6 settles the pane and moves on.
constexpr s32 kShardSettleCount = 25;
/// Case 6's pane is opaque at count 4 and fades its white over the 20 counts after.
constexpr s32 kPaneOpaqueCount = 4;
constexpr s32 kPaneFadeCount = 20;
constexpr s32 kWindowWaitCount = 51;
constexpr s32 kWindowFadeCount = 40;
constexpr s32 kPortalFadeCount = 80;
constexpr u64 kWholeWindow = 15;

// e086098c's caption fades and the drawables' bytes.
constexpr f32 kCaptionFade = .3f;
constexpr u8 kWhite = 255;
constexpr f32 kByteScale = 255;

/// e0860d1c turns Sumner at most .2 rad an update (0x3e4ccccd).
constexpr f32 kSumnerTurn = .2f;
/// e0860198's podium point stands 1.8 (0x3fe66666) before Sumner.
constexpr f32 kPodiumReach = 1.8f;
// e086107c..e08611dc: the staff shrinks over a second of e086ade4 and thins once less than .3
// (0x3e99999a) of its length is left.
constexpr f32 kStaffSeconds = 1;
constexpr f32 kStaffKnee = .3f;

/** e0860d1c's wrap of a turn: once each way past float pi, its compares strict. */
f32 wrapped(f32 turn) {
    if (kPi < turn) {
        turn -= kTwoPi;
    }
    if (turn < -kPi) {
        turn += kTwoPi;
    }
    return turn;
}

/** The party's Tower pieces less `withheld`. */
LegendsProgress without(const LegendsProgress& party, const LegendsProgress& withheld) {
    auto result = LegendsTowerCeremony::pieces(party);
    result.runestones &= ~withheld.runestones;
    result.shards &= ~withheld.shards;
    result.obelisks &= ~withheld.obelisks;
    return result;
}
} // namespace

LegendsTowerCeremony LegendsTowerCeremony::decode(std::span<const u8> overlay) {
    LegendsTowerCeremony result;
    result.m_native = formats::decodeLegendsN64Tower(overlay); // Revision authentication.
    // e0860198 stands Sumner at his yaw (e002fcf8) and aims his turn at his podium (e08605ec).
    result.m_sumnerYaw = result.m_native.sumner.yaw;
    result.m_sumnerTarget = result.podium();
    const auto vector = [&](usize at) {
        return Vec3{std::bit_cast<f32>(readU32BE(overlay, at)),
                    std::bit_cast<f32>(readU32BE(overlay, at + 4)),
                    std::bit_cast<f32>(readU32BE(overlay, at + 8))};
    };
    result.m_runePoint = vector(0x967c);
    result.m_shardPoint = vector(0x9670);
    constexpr std::array<usize, 4> kDoorRows{3, 1, 2, 4};
    /// e08696c4: each door row's shot yaw in degrees.
    constexpr usize kDoorDegrees = 0x96c4;
    for (usize i = 0; i < 13; ++i) {
        result.m_runeCaptions[i] = readU16BE(overlay, 0x9700 + 2 * i);
    }
    for (usize i = 0; i < 4; ++i) {
        result.m_doorPoints[i] = vector(0x9634 + kDoorRows[i] * 12);
        const auto degrees =
            std::bit_cast<f32>(readU32BE(overlay, kDoorDegrees + 4 * kDoorRows[i]));
        result.m_doorYaws[i] = degrees * kPi * kRadiansPerDegree;
        for (usize line = 0; line < 2; ++line) {
            result.m_shardCaptions[i][line] = readU16BE(overlay, 0x96ec + 4 * i + 2 * line);
            result.m_doorCaptions[i][line] =
                readU16BE(overlay, 0x96d8 + 4 * kDoorRows[i] + 2 * line);
        }
    }
    result.m_windowCaptions = {readU16BE(overlay, 0x96fc), readU16BE(overlay, 0x96fe)};
    return result;
}

void LegendsTowerCeremony::bindSequences(std::vector<Sequence> sequences) {
    m_sequences = std::move(sequences);
}

void LegendsTowerCeremony::begin(const LegendsProgress& before, const LegendsProgress& after) {
    m_started = false;
    m_entries.clear();
    m_next = 0;
    m_headings.fill(std::nullopt);
    m_owned = pieces(after);
    m_withheld = {};
    m_unrevealed = {};
    m_captions.clear();
    m_sounds.clear();
    m_banishing = false;
    m_garmShown = false;
    // e0862fc4 shows CATH_BEAM and the whole panes only when the seen shards make the window.
    const bool window = (before.shards & kWholeWindow) == kWholeWindow;
    m_windowReveal = window ? 1.0f : 0.0f;
    m_beamShown = window;
    m_beamTransparency = 0;
    if (!before.valid() || !after.valid()) {
        return;
    }
    m_owned.runestones |= before.runestones;
    m_owned.shards |= before.shards;
    m_owned.obelisks |= before.obelisks;
    // e0862220 selects the lowest new stone, captioned by e086aec8's count of the seen ones, and
    // sets e086af00 when the stones make all thirteen.
    if (const u64 runes = after.runestones & ~before.runestones & kAllRunestones; runes != 0) {
        const auto seen = static_cast<usize>(std::popcount(before.runestones & kAllRunestones));
        const bool whole = (m_owned.runestones & kAllRunestones) == kAllRunestones;
        m_entries.push_back({.kind = Kind::Rune,
                             .index = static_cast<usize>(std::countr_zero(runes)),
                             .captions = {m_runeCaptions[seen]},
                             .completesRunes = whole});
        m_withheld.runestones = runes;
        m_unrevealed.runestones = whole ? runes : 0;
    }
    // e08653bc selects the newly opened door it ranks first; e0864e7c builds the others open.
    for (const usize i : kDoorPriority) {
        const auto required = LegendsTowerProgress::kDoorObelisks[i];
        if ((after.obelisks & required) == required && (before.obelisks & required) != required) {
            m_entries.push_back({Kind::Door, i, captions(m_doorCaptions[i])});
            m_withheld.obelisks = required & ~before.obelisks;
            break;
        }
    }
    // e0863364 selects the highest new shard and sets e086ae04 when the shards make the window.
    if (const u64 shards = after.shards & ~before.shards & kWholeWindow; shards != 0) {
        const auto index = static_cast<usize>(std::bit_width(shards)) - 1;
        const bool whole = (m_owned.shards & kWholeWindow) == kWholeWindow;
        m_entries.push_back({.kind = Kind::Shard,
                             .index = index,
                             .captions = captions(m_shardCaptions[index]),
                             .completesWindow = whole});
        m_withheld.shards = shards;
        m_unrevealed.shards = whole ? shards : 0;
    }
}

LegendsProgress LegendsTowerCeremony::pieces(const LegendsProgress& party) {
    LegendsProgress result;
    result.runestones = party.runestones;
    result.shards = party.shards;
    result.obelisks = party.obelisks;
    return result;
}

LegendsProgress LegendsTowerCeremony::displayed(const LegendsProgress& party) const {
    return without(party, m_withheld);
}

LegendsProgress LegendsTowerCeremony::completed(const LegendsProgress& party) const {
    return without(party, m_unrevealed);
}

const LegendsTowerCeremony::Entry* LegendsTowerCeremony::current() const {
    return pending() ? &m_entries[m_next] : nullptr;
}

void LegendsTowerCeremony::start(const WorldCamera& camera, const Vec3& attention,
                                 const Vec3& party) {
    if (!pending() || active()) {
        return;
    }
    m_started = true;
    m_remainder = 0;
    m_dispatch = Dispatch::Select;
    m_returnCamera = camera;
    m_returnFocus = attention;
    m_party = party;
    // Case 0 installs no view: the gameplay one stays until a script's e007dd70 builds the cut.
    m_camera = m_previousCamera = camera;
    m_cameraFocus = attention;
    m_cutShown = false;
    m_reportedFocus = LegendsCameraChannel{};
    // e08694e4 set the shots' times. e007de28 settles the channels on the gameplay view, then
    // e0860620 cuts the centre between the party and Sumner, the orbit and distance to his
    // shot and the attention over him, and turns the rotation off.
    m_rig.setTimes(kShotTimes);
    m_rig.settle(camera);
    const Vec3& sumner = m_native.sumner.position;
    m_rig.setCentre((party + sumner) * .5f, true);
    m_rig.setOrbit(kShotDistance, kSumnerShotPitch, kSumnerShotYaw, true);
    m_rig.setAttention(above(sumner, kSumnerFocusHeight), true);
    m_rig.setRotation(std::nullopt, true);
    // It aims Sumner's turn at the party's mean feet (e0860684) and the party's at his
    // (e08606a0), leaving his own yaw (e08608b8 passes +0x28). The staff stands raised while
    // the scripts run: a visit's ceremonies open it, before anything writes e086add4.
    m_sumnerTarget = party;
    m_partyTarget = sumner;
    m_staff = Staff::Raised;
    m_lookDown = false;
    // It also empties the caption queue and lifts the ready suppression.
    m_captions.clear();
    m_readySuppressed = false;
    m_flightFrame = -1;
    m_paneBytes.reset();
    m_gesture = {};
    play(kReady);
    passGesture();
}

f32 LegendsTowerCeremony::partyFacing(const Vec3& position) const {
    // e0860620 passes e0010e50 Sumner's +0x1c and +0x24 less the player's +0x24 and +0x2c.
    const Vec3 offset = m_native.sumner.position - position;
    return portable::atan2(offset.x, offset.z);
}

std::optional<Vec3> LegendsTowerCeremony::partyFacingTarget() const {
    return m_started ? std::optional{m_partyTarget} : std::nullopt;
}

std::optional<f32> LegendsTowerCeremony::hold(usize seat, const Vec3& feet, f32 heading) {
    if (seat >= m_headings.size()) {
        return std::nullopt;
    }
    auto& kept = m_headings[seat];
    if (!m_started && !pending()) {
        return std::exchange(kept, std::nullopt);
    }
    if (!kept) {
        kept = heading;
    }
    if (!m_started) {
        return std::nullopt;
    }
    // e0860dc0: e0010e50 of the target's x and z less the player's +0x24 and +0x2c builds the
    // matrix. The record's own yaw (+0xa4), which the turn steps .05 toward that angle
    // (e0860e08..e0860eb8), is not drawn, and the hand-back's update replaces it: e0048b2c
    // with +0xa8, or e0048a24 with the stick's heading for a player who steers.
    return portable::atan2(m_partyTarget.x - feet.x, m_partyTarget.z - feet.z);
}

f32 LegendsTowerCeremony::turnSumner(f32 yaw, const Vec3& sumner, const Vec3& target) {
    // e0860ef0: e0010e50 of the target's x and z less his +0x1c and +0x24, negated, less his
    // yaw; a turn that is not 0 goes to e002fcf8 clamped.
    const f32 turn = wrapped(-portable::atan2(target.x - sumner.x, target.z - sumner.z) - yaw);
    return turn == 0 ? yaw : yaw + std::clamp(turn, -kSumnerTurn, kSumnerTurn);
}

Vec3 LegendsTowerCeremony::podium() const {
    // e0014364 turns (0, 0, 1.8) to (-1.8 sin yaw, 0, 1.8 cos yaw), which e0860198 adds to
    // Sumner's feet in float, untruncated (e086049c..e08604b0).
    const auto& sumner = m_native.sumner;
    return {sumner.position.x - kPodiumReach * portable::sin(sumner.yaw), sumner.position.y,
            sumner.position.z + kPodiumReach * portable::cos(sumner.yaw)};
}

void LegendsTowerCeremony::play(std::string_view name) {
    start(m_gesture, name);
}

void LegendsTowerCeremony::start(Gesture& gesture, std::string_view name) const {
    // e002f708 leaves the current sequence ended and frozen (0x9000) when it finds none.
    const auto* found = findSequence(m_sequences, name);
    if (!found) {
        gesture.done = true;
        gesture.frozen = true;
        return;
    }
    // e002f7a0: frame 0, held through the next pass, at 16 / rate frames a pass. Its
    // mask 0xfffb6f00 keeps the Tower's once flag and the previous frame (+0x30).
    gesture.name = found->name;
    gesture.frames = found->frames;
    gesture.step = kTick / std::max(found->secondsPerFrame, kMinimumPeriod);
    gesture.repeats = found->repeats;
    gesture.frame = 0;
    gesture.reversed = false;
    gesture.held = true;
    gesture.done = false;
    gesture.frozen = false;
}

void LegendsTowerCeremony::perform(std::string_view name) {
    // e0860ca4 plays every gesture but REDY once; REDY keeps the flag it inherits, so
    // the REDY after MKRU plays once too.
    play(name);
    if (name != kReady) {
        m_gesture.once = true;
    }
}

void LegendsTowerCeremony::passGesture() {
    pass(m_gesture);
    if (m_banishing && m_garmShown) {
        pass(m_garm);
    }
}

void LegendsTowerCeremony::pass(Gesture& gesture) {
    // e00327e4 as e0032c80 runs it after the callback, skipping a frozen object.
    if (gesture.frozen || gesture.frames <= 0) {
        return;
    }
    const auto count = static_cast<f32>(gesture.frames);
    f32 frame = gesture.held ? gesture.frame : gesture.frame + gesture.step;
    bool ended = count <= frame;
    gesture.previousFrame = gesture.frame;
    if (ended) {
        frame -= count;
    }
    gesture.frame = frame;
    // A loop wraps and raises only the end flag; a once-sequence clamps at its last
    // frame and freezes on the pass that reaches it.
    const bool once = gesture.once || !gesture.repeats;
    if (once && (count - 1 <= frame || ended)) {
        gesture.frame = count - 1;
        ended = true;
    }
    gesture.held = false;
    if (ended) {
        gesture.done = true;
        gesture.frozen = once;
    }
}

bool LegendsTowerCeremony::crossed(f32 frame) const {
    return m_gesture.previousFrame < frame && frame <= m_gesture.frame;
}

f32 LegendsTowerCeremony::gestureFrame() const {
    if (!m_gesture.reversed) {
        return m_gesture.frame;
    }
    // e00327e4 shows a reversed once-sequence from its last frame, a loop from its count.
    if (m_gesture.frames < 2) {
        return 0;
    }
    const bool once = m_gesture.once || !m_gesture.repeats;
    const f32 shown = static_cast<f32>(m_gesture.frames - (once ? 1 : 0)) - m_gesture.frame;
    return shown < 0 ? shown + static_cast<f32>(m_gesture.frames) : shown;
}

void LegendsTowerCeremony::queueCaptions(std::span<const u32> ids) {
    for (const u32 id : ids) {
        if (captionHasText(id)) {
            m_captions.push_back({.id = id});
        }
    }
}

void LegendsTowerCeremony::stepCaptions() {
    // e086098c runs the front caption's float32 clock: it fades in over its first .3 s,
    // fades out over its last and goes when its time reaches 0, on its 91st update.
    if (m_captions.empty()) {
        return;
    }
    auto& front = m_captions.front();
    front.remaining = std::max(front.remaining - kTick, 0.0f);
    const auto faded = [](f32 seconds) {
        return static_cast<u8>(static_cast<s32>((1 - seconds / kCaptionFade) * kByteScale));
    };
    switch (front.stage) {
    case Caption::Stage::Queued: front.stage = Caption::Stage::FadingIn; [[fallthrough]];
    case Caption::Stage::FadingIn: {
        const f32 elapsed = front.seconds - front.remaining;
        if (elapsed >= kCaptionFade) {
            front.transparency = 0;
            front.stage = Caption::Stage::Shown;
        } else {
            front.transparency = faded(elapsed);
        }
        break;
    }
    case Caption::Stage::Shown:
        // The update that starts the fade-out keeps the caption's transparency.
        if (front.remaining < kCaptionFade) {
            front.stage = Caption::Stage::FadingOut;
        }
        break;
    case Caption::Stage::FadingOut: front.transparency = faded(front.remaining); break;
    }
    if (front.remaining <= 0) {
        m_captions.erase(m_captions.begin());
    }
}

void LegendsTowerCeremony::attend() {
    // e0860d1c draws each held player facing e086adb0 (e0860d54..e0860ed8), which hold() gives
    // from the target a script has just set, and turns Sumner toward e086adbc
    // (e0860ef0..e0861020), then restarts REDY, looping, once a gesture that plays once has
    // ended (0x9000), unless the shard spell suppresses it. Its staff block scales states 1 and
    // 2 alone, so the raised staff keeps its size.
    m_sumnerYaw = turnSumner(m_sumnerYaw, m_native.sumner.position, m_sumnerTarget);
    if (!m_readySuppressed && m_gesture.done && m_gesture.frozen) {
        play(kReady);
        m_gesture.once = false;
    }
    stepCaptions();
}

void LegendsTowerCeremony::select() {
    // Case 1 runs the next pending entry's setup, or picks the return (0x28).
    const auto* entry = current();
    if (!entry) {
        m_dispatch = Dispatch::PlanReturn;
        return;
    }
    m_dispatch = Dispatch::Script;
    m_count = 0;
    m_paneBytes.reset();
    switch (entry->kind) {
    case Kind::Rune:
        // e08622f4 records the flight (e08618a8), then runs e086239c's time-0 events
        // with no time step: the caption is queued here and shown on the next update, and
        // the camera step by 0 builds the view.
        makeRuneFlight(entry->index);
        m_runeTime = 0;
        m_runeStage = RuneStage::Waiting;
        m_spellAt = -1;
        m_flightStart = -1;
        m_settledAt = -1;
        m_flightFrame = -1;
        stepCamera(0);
        runeScript(*entry);
        break;
    case Kind::Door:
        // e086544c, then one e0865c98 call: a camera step, the captions, the first count.
        m_doorCase = DoorCase::Captions;
        m_doorHold = -1;
        m_doorBolt = false;
        stepCamera(kTick);
        doorScript(*entry);
        break;
    case Kind::Shard:
        // e0863410 only resets the script; the camera steps from its next update.
        m_shardCase = ShardCase::Captions;
        break;
    case Kind::Ending:
        // e08665fc resets the script, whose first call (e0866624) stands Garm in his flames
        // at the rune circle, queues the four captions, sets the first shot's times and cuts
        // the orbit behind the party and Sumner before starting it round, and starts Garm
        // and Sumner on REDY.
        m_endingTime = 0;
        m_banishing = true;
        m_garmShown = true;
        m_garmOpacity = 1;
        m_flameHeight = kEndingFlameHeight;
        m_flameDrop = 0;
        m_garm = {};
        start(m_garm, kReady);
        for (const EndingCaption& line : kEndingCaptions) {
            m_captions.push_back(
                {.id = line.id, .seconds = line.seconds, .remaining = line.seconds});
        }
        m_rig.setTimes(kEndingOrbitTimes);
        m_rig.setOrbit(kEndingOrbitDistance, kEndingOrbitPitch, kEndingOrbitFrom, true);
        m_rig.setOrbit(kEndingOrbitDistance, kEndingOrbitPitch, kEndingOrbitTo, false);
        play(kReady);
        stepCamera(0);
        break;
    }
}

bool LegendsTowerCeremony::runScript(const Entry& entry) {
    // Each script steps the camera (e007dd70) before its own case.
    stepCamera(kTick);
    switch (entry.kind) {
    case Kind::Rune: ++m_runeTime; return runeScript(entry);
    case Kind::Door: return doorScript(entry);
    case Kind::Shard: return shardScript(entry);
    case Kind::Ending: ++m_endingTime; return endingScript();
    }
    return false;
}

bool LegendsTowerCeremony::endingScript() {
    // e0866624's events fall on whole updates since its setup; a signal raised on one update
    // (Garm's struggle and his death) acts on the next.
    const s32 now = m_endingTime;
    if (now == kEndingShotTime) {
        const Vec3 focus = above(m_runePoint, kFocusLift);
        m_rig.setTimes(kEndingCircleTimes);
        shot(kShotDistance, kEndingCirclePitch, 0, focus);
        face(focus);
    }
    if (now == kEndingSpellTime) {
        perform(kEndingSpell);
    }
    if (now == kEndingStruggleTime + 1) {
        start(m_garm, kGarmStruggle);
        perform(kBanish);
    }
    if (now >= kEndingStruggleTime && now < kEndingDeathTime) {
        m_flameHeight =
            static_cast<f32>(now - kEndingStruggleTime) / static_cast<f32>(kEndingSwellUpdates) +
            kEndingFlameHeight;
    }
    if (now == kEndingDeathTime + 1) {
        start(m_garm, kGarmDeath);
    }
    if (now >= kEndingDeathTime && now < kEndingGoneTime) {
        const f32 left =
            1 - static_cast<f32>(now - kEndingDeathTime) / static_cast<f32>(kEndingFadeUpdates);
        m_garmOpacity = left;
        m_flameHeight = left * kEndingFlameSwell;
    }
    if (now == kEndingGoneTime) {
        // Garm's actor is freed and the spent flames' node sinks out of sight.
        m_garmShown = false;
        m_garmOpacity = 0;
        m_flameHeight = 0;
        m_flameDrop = kEndingFlameDrop;
    }
    if (now >= kEndingEndTime) {
        m_banishing = false;
        return true;
    }
    return false;
}

void LegendsTowerCeremony::queueEnding() {
    m_entries.push_back({.kind = Kind::Ending});
}

std::optional<LegendsTowerCeremony::Banishment> LegendsTowerCeremony::banishment() const {
    if (!m_banishing) {
        return std::nullopt;
    }
    return Banishment{.position = m_runePoint,
                      .yaw = kPi,
                      .garmShown = m_garmShown,
                      .gesture = m_garm.name,
                      .gestureFrame = m_garm.frame,
                      .garmOpacity = m_garmOpacity,
                      .flameHeight = m_flameHeight,
                      .flameDrop = m_flameDrop};
}

LegendsTowerCeremony::CaptionLayout LegendsTowerCeremony::captionLayout() const {
    return m_banishing ? kEndingCaptionLayout : CaptionLayout{};
}

bool LegendsTowerCeremony::runeScript(const Entry& entry) {
    // e086239c's events fall on whole updates since its setup. An event slot marked
    // on one update is stamped and acts on the next (-0x29a, 0x1046a, then 1).
    const s32 now = m_runeTime;
    if (now == 0) {
        queueCaptions(entry.captions);
    }
    if (now == kRuneShotTime) {
        const Vec3 focus = above(m_runePoint, kFocusLift);
        shot(kShotDistance, kRuneShotPitch, kRuneShotYaw, focus);
        face(focus);
    }
    if (now == kRuneSpellTime) {
        m_sounds.push_back(kRuneSpellSound);
        m_spellAt = now + 1;
    }
    if (m_flightStart >= 0 && now >= m_flightStart) {
        const s32 pose = now - m_flightStart;
        if (pose < static_cast<s32>(kFlightPoses)) {
            m_flightFrame = pose;
        } else if (pose == static_cast<s32>(kFlightPoses)) {
            // The stone lands in its final pose with 0x8a; the settle slot follows.
            m_flightFrame = -1;
            m_withheld.runestones &= ~(u64{1} << entry.index);
            m_sounds.push_back(kRuneLandingSound);
            m_settledAt = now + 1;
        }
    }
    // The thirteenth stone returns at its settle stamp (slot 0), the others 30 later. That
    // stamp also turns the rune portal on (e086aec0).
    if (m_settledAt >= 0 && now == m_settledAt + (entry.completesRunes ? 0 : kRuneSettleUpdates)) {
        m_unrevealed.runestones = 0;
        return true;
    }
    // The stage is read before MKRU starts, so the release test first runs on the next update.
    const RuneStage stage = m_runeStage;
    if (now == m_spellAt) {
        perform(kRuneSpell);
        m_gesture.step *= kRuneSpellSpeed;
        m_runeStage = RuneStage::Spell;
    }
    if (stage == RuneStage::Spell) {
        // The release test reads frame 14 of whatever Sumner plays: MKRU, or the REDY that
        // e0860d1c starts when MKRU is absent. A gesture that ends short of it would leave
        // retail waiting forever; the stone goes as it ends instead.
        if (m_flightStart < 0 && (crossed(kRuneReleaseFrame) || m_gesture.done)) {
            m_flightStart = now + 1;
        }
        if (m_gesture.done) {
            perform(kReady);
            m_runeStage = RuneStage::Ready;
        }
    }
    return false;
}

bool LegendsTowerCeremony::doorScript(const Entry& entry) {
    switch (m_doorCase) {
    case DoorCase::Captions:
        queueCaptions(entry.captions);
        m_count = 0;
        m_doorCase = DoorCase::Opening;
        [[fallthrough]];
    case DoorCase::Opening:
        if (++m_count >= kOpeningCount) {
            m_doorCase = DoorCase::Shot;
        }
        break;
    case DoorCase::Shot: {
        const Vec3 focus = above(m_doorPoints[entry.index], kFocusLift);
        shot(kShotDistance, kDoorShotPitch, m_doorYaws[entry.index], focus);
        face(focus);
        m_count = 0;
        m_doorCase = DoorCase::Spell;
        break;
    }
    case DoorCase::Spell:
        if (++m_count >= kDoorSpellCount) {
            perform(kDoorSpell);
            m_gesture.reversed = true;
            m_doorCase = DoorCase::SpellReversed;
        }
        break;
    case DoorCase::SpellReversed:
        // The chime comes as the reversed STRT's own count passes 30; its end starts STRT forward.
        if (crossed(kDoorChimeFrame)) {
            m_sounds.push_back(kDoorChimeSound);
        }
        if (m_gesture.done) {
            perform(kDoorSpell);
            m_doorCase = DoorCase::SpellForward;
        }
        break;
    case DoorCase::SpellForward:
        if (m_gesture.done) {
            perform(kDoorRelease);
            m_count = 0;
            m_doorHold = -1;
            m_doorCase = DoorCase::Bolt;
        }
        break;
    case DoorCase::Bolt: {
        // ODOR freezes at frame 15 for a countdown taken from the update that sees it; the
        // bolt it sends chimes once past frame 16, and frame 19 lets the door go.
        if (!m_gesture.frozen && crossed(kDoorHoldFrame)) {
            m_doorHold = kDoorHoldUpdates;
            m_gesture.frozen = true;
            m_doorBolt = true;
        }
        if (m_doorHold >= 0) {
            --m_doorHold;
            if (m_doorHold < 0) {
                m_gesture.frozen = false;
            }
        }
        if (m_doorBolt && m_gesture.frame > kDoorShimmerFrame) {
            m_doorBolt = false;
            m_sounds.push_back(kDoorShimmerSound);
        }
        // Case 6 lets the door go past frame 19 of whatever Sumner plays: when ODOR ends
        // short of it or is absent, the REDY e0860d1c starts holds at 15 and passes 19.
        // The door also goes as any gesture ends with no REDY bound, and as REDY itself
        // ends, where retail would wait forever; for REDY that holds while it adds at most
        // four frames a pass, as every shipped rate does. A faster REDY can jump from under
        // 15 past 19 on a later lap, and retail lets the door go then, with a second 0x6e.
        const bool stalled = m_gesture.done && (m_gesture.name == kReady ||
                                                findSequence(m_sequences, kReady) == nullptr);
        if (m_gesture.frame > kDoorReleaseFrame || stalled) {
            m_count = 0;
            m_doorCase = DoorCase::Release;
        }
        break;
    }
    case DoorCase::Release:
        // The door's held animation goes on; the adapter plays 0x10 as the door shows open.
        m_count = 0;
        m_withheld.obelisks &= ~u64{LegendsTowerProgress::kDoorObelisks[entry.index]};
        m_doorCase = DoorCase::Closing;
        break;
    case DoorCase::Closing:
        if (++m_count >= kClosingCount) {
            m_doorCase = DoorCase::Finished;
        }
        break;
    case DoorCase::Finished: return true;
    }
    return false;
}

bool LegendsTowerCeremony::shardScript(const Entry& entry) {
    switch (m_shardCase) {
    case ShardCase::Captions:
        queueCaptions(entry.captions);
        m_count = 0;
        m_shardCase = ShardCase::Opening;
        [[fallthrough]];
    case ShardCase::Opening:
        if (++m_count >= kOpeningCount) {
            m_shardCase = ShardCase::Shot;
        }
        break;
    case ShardCase::Shot: {
        const Vec3 focus = above(m_shardPoint, kFocusLift);
        shot(kShotDistance, kShardShotPitch, kShardShotYaw, focus);
        face(focus);
        m_count = 0;
        m_shardCase = ShardCase::Spell;
        break;
    }
    case ShardCase::Spell:
        if (++m_count >= kShardSpellCount) {
            perform(kShardSpell);
            m_readySuppressed = true;
            m_shardCase = ShardCase::Install;
        }
        break;
    case ShardCase::Install:
        // The pane shows, clear and white, once SHD1 has ended.
        if (m_gesture.done) {
            m_withheld.shards &= ~(u64{1} << entry.index);
            m_paneBytes = PaneBytes{kTransparent, kWhite};
            m_count = 0;
            m_shardCase = ShardCase::Rest;
        }
        break;
    case ShardCase::Rest:
        // Counts 0 to 20 keep the clear pane; the 22nd update plays 0x68.
        if (m_count > kShardRestCount) {
            m_count = 0;
            m_shardCase = ShardCase::Settle;
            m_sounds.push_back(kShardChimeSound);
        }
        ++m_count;
        break;
    case ShardCase::Settle:
        if (m_count < kShardSettleCount) {
            m_paneBytes = paneBytes(m_count);
        } else {
            // Settled at transparency 208 and no white, as every installed pane shows.
            m_paneBytes.reset();
            m_shardCase = ShardCase::Restore;
        }
        ++m_count;
        break;
    case ShardCase::Restore:
        perform(kShardRestore);
        m_readySuppressed = false;
        m_count = 0;
        if (!entry.completesWindow) {
            m_shardCase = ShardCase::Closing;
            break;
        }
        // A shard that makes the window (e086ae04) turns to it, queues its captions and
        // unhides CATH_BEAM fully transparent; the completed window shows from here, even
        // with a new pane left for the next visit. This shot aims neither Sumner nor the party.
        shot(kWindowShotDistance, kWindowShotPitch, kWindowShotYaw,
             above(m_shardPoint, -kWindowFocusDrop));
        queueCaptions(captions(m_windowCaptions));
        m_beamShown = true;
        m_beamTransparency = kTransparent;
        m_unrevealed.shards = 0;
        m_shardCase = ShardCase::WindowWait;
        break;
    case ShardCase::WindowWait:
        // Hands over on its 52nd update.
        if (m_count < kWindowWaitCount) {
            ++m_count;
        } else {
            m_count = 0;
            m_shardCase = ShardCase::Reveal;
        }
        break;
    case ShardCase::Reveal: {
        // Counts 0 to 40 fade the beam and the panes in; the portal's parts fade on to 80.
        const s32 fading = std::min(m_count, kWindowFadeCount);
        m_windowReveal = static_cast<f32>(fading) / kWindowFadeCount;
        m_beamTransparency =
            static_cast<u8>((kWindowFadeCount - fading) * kTransparent / kWindowFadeCount);
        if (m_count < kPortalFadeCount) {
            ++m_count;
        } else {
            m_count = 0;
            m_shardCase = ShardCase::Revealed;
        }
        break;
    }
    case ShardCase::Revealed:
        m_count = 0;
        m_shardCase = ShardCase::Closing;
        break;
    case ShardCase::Closing:
        if (++m_count >= kClosingCount) {
            m_shardCase = ShardCase::Finished;
        }
        break;
    case ShardCase::Finished: return true;
    }
    return false;
}

void LegendsTowerCeremony::tick() {
    if (!m_started) {
        idle();
        return;
    }
    m_previousCamera = m_camera;
    bool attends = false;
    switch (m_dispatch) {
    case Dispatch::Select: select(); break;
    case Dispatch::Script:
        if (runScript(m_entries[m_next])) {
            // A finished script's pieces stop pending; case 1 selects on the next update.
            ++m_next;
            m_dispatch = Dispatch::Select;
        }
        attends = true;
        break;
    case Dispatch::PlanReturn:
        // Case 0x28 plans the return to the gameplay camera; it first moves next update.
        planReturn();
        m_dispatch = Dispatch::Return;
        attends = true;
        break;
    case Dispatch::Return:
        // Case 0x29 steps the camera until every channel rests.
        if (stepCamera(kTick)) {
            m_dispatch = Dispatch::HandBack;
        }
        attends = true;
        break;
    case Dispatch::HandBack:
        // Case 0x3c (e0861260) cuts the captions, lets the party go (e08612b4), restarts REDY,
        // starts the staff shrinking from 0 (e08612c8, e08612d0) and resumes play, skipping
        // e0860d1c, so the staff keeps its size this update. Ownership was committed before
        // the ceremony began; the pieces it left undrawn stay so for the rest of the visit.
        m_captions.clear();
        play(kReady);
        m_started = false;
        m_staff = Staff::Shrinking;
        m_staffSeconds = 0;
        break;
    }
    if (attends) {
        attend();
    }
    passGesture();
}

void LegendsTowerCeremony::idle() {
    // e0869494 runs e08612e0 (see takeLookDown), then e0860d1c with the party let go: Sumner
    // turns on toward his podium, and the staff's clock adds the update's time up to 1 (c.le.S
    // at e08610c8), where state 1 becomes 3 and hides it (e0861198).
    m_sumnerYaw = turnSumner(m_sumnerYaw, m_native.sumner.position, m_sumnerTarget);
    m_staffSeconds = std::min(m_staffSeconds + kTick, kStaffSeconds);
    if (m_staffSeconds >= kStaffSeconds) {
        m_staff = Staff::Hidden;
    }
}

void LegendsTowerCeremony::update(f32 seconds) {
    if (!presenting() || !std::isfinite(seconds) || seconds <= 0) {
        return;
    }
    m_remainder += std::min(seconds, 1.0f);
    while (m_remainder + 1e-9 >= kTick && presenting()) {
        m_remainder -= kTick;
        tick();
    }
}

bool LegendsTowerCeremony::takeLookDown() {
    // That first update is the one that first adds to the staff's clock, which the hand-back
    // zeroed.
    return !m_started && m_staffSeconds > 0 && std::exchange(m_lookDown, false);
}

Vec3 LegendsTowerCeremony::staffScale() const {
    if (m_staff == Staff::Raised) {
        return Vec3{1};
    }
    const f32 length = 1 - m_staffSeconds;
    const f32 girth = length < kStaffKnee ? length / kStaffKnee : 1;
    return {girth, girth, length};
}

void LegendsTowerCeremony::shot(f32 distance, f32 pitch, f32 yaw, const Vec3& focus) {
    m_rig.setOrbit(distance, pitch, yaw, false);
    m_rig.setAttention(focus, false);
}

void LegendsTowerCeremony::face(const Vec3& focus) {
    // The rune's e08625e8/e0862600, the shard's e08635a4/e08635bc and the door's
    // e0865e84/e0865e9c store the focus they hand e007d584.
    m_sumnerTarget = focus;
    m_partyTarget = focus;
}

void LegendsTowerCeremony::planReturn() {
    // Case 0x28: e0860000 drops the channels' own times and e007cfd0 sets the return's; the
    // centre moves to the party's mean (e086007c, the party held where it stood) and e007df20
    // turns back to the gameplay view saved at the cut.
    m_rig.setTimes(kReturnTimes);
    m_rig.setCentre(m_party, false);
    m_rig.returnTo(m_returnCamera.position, m_returnCamera.pitch, m_returnCamera.yaw);
    // Retail's attention goes off here; the remake's users of the camera's attention follow
    // a point gliding back to the gameplay one on the same times.
    m_reportedFocus.set(m_cameraFocus, true, kReturnTimes);
    m_reportedFocus.set(m_returnFocus, false, kReturnTimes);
    // e0861210 then aims Sumner back at his podium (e0861244) and leaves e086ade8 at -1.
    m_sumnerTarget = podium();
    m_lookDown = true;
}

bool LegendsTowerCeremony::stepCamera(f32 seconds) {
    const bool still = m_rig.step(seconds);
    m_reportedFocus.advance(seconds);
    m_camera = m_rig.view();
    m_cameraFocus = m_rig.attention().value_or(m_reportedFocus.value());
    if (!m_cutShown) {
        // The cut replaces the gameplay view whole, unblended.
        m_previousCamera = m_camera;
        m_cutShown = true;
    }
    return still;
}

WorldCamera LegendsTowerCeremony::camera(f32 alpha) const {
    return alpha < 0 ? m_camera
                     : m_camera.interpolate(m_previousCamera, std::clamp(alpha, 0.0f, 1.0f));
}

void LegendsTowerCeremony::makeRuneFlight(usize index) {
    // e08618a8 records 62 poses starting at the final floor placement, then
    // e086239c reads the recording backwards. This is not a hand-to-floor lerp.
    const auto& final = m_native.runestones[index].placement;
    FlightPose pose{Vec3{final[3]}, {kHalfPi, 0, 0}};
    const Vec3& centre = m_runePoint;
    pose.angles.y = std::atan2(centre.x - pose.position.x, centre.z - pose.position.z);
    std::minstd_rand random{static_cast<u32>(index + 1)};
    Vec3 spin;
    for (s32 axis = 0; axis < 3; ++axis) {
        do {
            spin[axis] = .08f - static_cast<f32>(random() % 32768) * .16f / 32768;
        } while (spin[axis] < .012f);
    }
    Vec3 velocity = -2.0f * spin;
    const Vec3 acceleration = -.25f * velocity;
    f32 ySpeed = .1f;
    m_flight[0] = pose;
    usize at = 1;
    for (s32 i = 0; i < 8; ++i) {
        velocity += acceleration;
        pose.angles += velocity;
        ySpeed -= .025f;
        pose.position.y += ySpeed;
        m_flight[at++] = pose;
    }
    for (s32 i = 0; i < 3; ++i) {
        pose.position.y += .1f;
        pose.angles += spin;
        m_flight[at++] = pose;
    }
    velocity = Vec3{0};
    ySpeed = .7f;
    for (s32 i = 0; i < 50; ++i) {
        velocity = glm::clamp(velocity + spin, Vec3{-kPi / 6}, Vec3{kPi / 6});
        ySpeed = std::max(0.0f, ySpeed - .04f);
        pose.position.y += ySpeed;
        pose.angles += velocity;
        m_flight[at++] = pose;
    }
}

Mat4 LegendsTowerCeremony::runePlacement() const {
    if (!current() || current()->kind != Kind::Rune || m_flightFrame < 0) {
        return Mat4{1};
    }
    // Flight pose k shows recorded pose 61 - k.
    constexpr auto kLast = static_cast<s32>(kFlightPoses) - 1;
    const auto& pose = m_flight[static_cast<usize>(kLast - std::min(m_flightFrame, kLast))];
    return glm::translate(Mat4{1}, pose.position) *
           glm::rotate(Mat4{1}, pose.angles.y, Vec3{0, 1, 0}) *
           glm::rotate(Mat4{1}, -pose.angles.x, Vec3{1, 0, 0}) *
           glm::rotate(Mat4{1}, -pose.angles.z, Vec3{0, 0, 1}) *
           glm::scale(Mat4{1}, Vec3{kRuneFlightScale});
}

f32 LegendsTowerCeremony::runeOpacity() const {
    return std::clamp(static_cast<f32>(m_flightFrame) * kTick / kRuneFadeSeconds, 0.0f, 1.0f);
}

LegendsTowerCeremony::PaneBytes LegendsTowerCeremony::paneBytes(s32 count) {
    // e0863440 case 6 stores +1, the transparency (count - 4) * 208 / 20, through sb, so
    // counts 1 to 3 wrap (Tower e08638a0..e08638d0), and +5, the white blend
    // ~((count - 4)^2 * 255 / 400). game e001ea34 draws 255 less the transparency, so
    // counts 1 to 3 flash 30, 19 and 9 before the opaque pop at 4.
    const s32 offset = count - kPaneOpaqueCount;
    return {static_cast<u8>(offset * LegendsTowerProgress::kShardTransparency / kPaneFadeCount),
            static_cast<u8>(kWhite - offset * offset * kWhite / (kPaneFadeCount * kPaneFadeCount))};
}

f32 LegendsTowerCeremony::shardOpacity() const {
    // e001ea34 draws 255 less the drawable's transparency byte.
    if (m_paneBytes) {
        return static_cast<f32>(kTransparent - m_paneBytes->transparency) / kByteScale;
    }
    return (kByteScale - LegendsTowerProgress::kShardTransparency * (1 - m_windowReveal)) /
           kByteScale;
}

f32 LegendsTowerCeremony::shardWhiteBlend() const {
    return m_paneBytes ? static_cast<f32>(m_paneBytes->white) / kByteScale : 0;
}

f32 LegendsTowerCeremony::cathedralBeamAlpha() const {
    return m_beamShown ? static_cast<f32>(kTransparent - m_beamTransparency) / kByteScale : 0;
}

std::optional<u32> LegendsTowerCeremony::caption() const {
    if (m_captions.empty() || m_captions.front().stage == Caption::Stage::Queued) {
        return std::nullopt;
    }
    return m_captions.front().id;
}

f32 LegendsTowerCeremony::captionOpacity() const {
    return caption() ? static_cast<f32>(kTransparent - m_captions.front().transparency) / kByteScale
                     : 0;
}

std::vector<u32> LegendsTowerCeremony::takeSounds() {
    return std::exchange(m_sounds, {});
}

} // namespace gdl::game
