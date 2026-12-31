#pragma once
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "game/addons/play/PlacementReport.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/audio/SceneSoundEvents.h"
#include "game/characters/CharacterProfile.h"
#include "game/config/ControlProfiles.h"
#include "game/hud/HudStyles.h"
#include "game/level/LevelCatalog.h"
#include "game/rollback/FrameEventLedger.h"
#include "game/scenes/ClassUnlocks.h"
#include "game/scenes/Haptics.h"
#include "game/tower/LevelBeaten.h"
#include "game/tower/TowerGateways.h"

namespace gdl::game {
class AddonPlayMediator;
struct ImportedSoundFrame;
struct DroppedItem {
    std::string name;
    Vec3 position{0.0f, 0.0f, 0.0f};
};

struct ConsoleCheats {
    bool god = false;
    bool noTarget = false;
    bool noclip = false;
    template <class Visitor>
    friend void visitNativeState(Visitor& visitor, const ConsoleCheats& value) {
        visitor.template fields<3>(value);
    }
    bool operator==(const ConsoleCheats&) const = default;
};

struct PlayOptions {
    static constexpr usize kSeats = 4;
    std::optional<Vec3> position;
    std::optional<f32> yaw;
    std::optional<bool> welcome;
    std::vector<DroppedItem> items;
    u32 arrivalWorld = 0;
    bool arriving = false;
    std::optional<LevelBeaten> beaten;
    bool gatewayScroll = true;
    std::optional<s32> partyCount;
    std::array<ConsoleCheats, kSeats> consoleCheats{};
};

struct PlaySceneLinks {
    Haptics* haptics = nullptr;
    ClassUnlocks* unlocks = nullptr;
    f32* stopTimeTotal = nullptr;
    TowerGateways* gateways = nullptr;
    HudStyles* hudStyles = nullptr;
    LevelSoundtracks* soundtracks = nullptr;
    AddonPlayMediator* addons = nullptr;
};

enum class PlayOutcome : u8 { Running, Leave, Travel, GameOver, Regroup };

struct ConsoleTravelRequest {
    LevelRef destination;
    std::optional<Vec3> position;
    std::optional<f32> yaw;
    template <class Visitor>
    friend void visitNativeState(Visitor& visitor, const ConsoleTravelRequest& value) {
        visitor.template fields<3>(value);
    }
    bool operator==(const ConsoleTravelRequest&) const = default;
};

class PlayMemento {
public:
    PlayMemento();
    ~PlayMemento();
    PlayMemento(PlayMemento&&) noexcept;
    PlayMemento& operator=(PlayMemento&&) noexcept;
    PlayMemento(const PlayMemento&) = delete;
    PlayMemento& operator=(const PlayMemento&) = delete;

private:
    friend class PlayMementoOriginator;
    struct Data;
    std::unique_ptr<Data> m_data;
};

struct PlayDigestProfile {
    struct Sample {
        std::string_view owner;
        f64 microseconds = 0;

        std::optional<NativeStateDigest::Digest> runningDigest;
    };
    std::vector<Sample> samples;
};
namespace play_records {
struct RumbleCommand {
    s32 player = 0;
    s32 frames = 0;
    ControlFeedback feedback = ControlFeedback::Damage;
    void execute(const PlaySceneLinks& links) const;
    bool operator==(const RumbleCommand&) const = default;
};
struct UnlockClassesCommand {
    u16 mask = 0;
    void execute(const PlaySceneLinks& links) const;
    bool operator==(const UnlockClassesCommand&) const = default;
};
struct ShopReceipt {
    u8 seat = 0;
    bool leaves = false;
    CharacterProfile profile;
    bool operator==(const ShopReceipt&) const = default;
};
struct ImportedSoundCommand {
    std::shared_ptr<const ImportedSoundFrame> frame;
    bool operator==(const ImportedSoundCommand& other) const;
    void describe(NativeStateDigest& digest) const;
};
using OutputPayload =
    std::variant<RumbleCommand, UnlockClassesCommand, ShopReceipt, ImportedSoundCommand>;
using OutputLedger = FrameEventLedger<OutputPayload>;
struct ConsoleReply {
    u8 seat = 0;
    std::string text;
};

enum class ConsolePlay : u8 { Offline, Shared };
struct RecordedStep {
    PlayOutcome outcome = PlayOutcome::Running;
    OutputLedger::Journal journal;
    std::optional<SceneSoundEvents::Frame> audio;
    std::vector<ConsoleReply> consoleReplies;
    std::vector<PlacementReport> placementReports;
};

struct LocalStep {
    PlayOutcome outcome = PlayOutcome::Running;
    std::vector<ConsoleReply> replies;
    std::vector<PlacementReport> placementReports;
};

}
}
