#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "FakeGameServices.h"
#include "FakeHudStyles.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/config/ControlProfiles.h"
#include "game/level/LevelCatalog.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePair.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/NativeDigestProfileSupport.h"
#include "game/scenes/PlayScene.h"
#include "game/tower/LevelBeaten.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::immediateTower;
using test::kFakeSoundtrack;
using test::kGuestDevice;
using test::kGuestLook;
using test::kHostDevice;
using test::kSeats;
using test::kSecondHostDevice;
using test::kSecondHostSeat;
using test::NativePair;

[[maybe_unused]] constexpr s32 kRumbleFrames = 10;
[[maybe_unused]] constexpr usize kRetailShopRows = 34;
[[maybe_unused]] constexpr usize kExpandedShopRows = 39;

[[maybe_unused]] inline std::string rumble(s32 device, s32 frames, ControlFeedback cue) {
    return std::format("device {} frames {} cue {}", device, frames, static_cast<u32>(cue));
}

[[maybe_unused]] inline std::vector<std::string> rumbles(const test::RecordingHaptics& haptics) {
    std::vector<std::string> asked;
    asked.reserve(haptics.pulses.size());
    for (const auto& pulse : haptics.pulses) {
        asked.push_back(rumble(pulse.player, pulse.frames, pulse.feedback));
    }
    return asked;
}

[[maybe_unused]] inline PlayScene::OutputLedger::Action presented(u8 seat) {
    using Ledger = PlayScene::OutputLedger;
    return {
        .kind = Ledger::ActionKind::Present,
        .event = {.id = {.epoch = 1,
                         .tick = 1,
                         .emitter = {.nameSpace = 1, .entity = seat, .generation = 1, .seat = seat},
                         .cue = static_cast<u32>(ControlFeedback::Damage) + 1,
                         .occurrence = 0},
                  .policy = Ledger::Policy::OneShot,
                  .payload = PlayScene::RumbleOutput{.player = seat,
                                                     .frames = kRumbleFrames,
                                                     .feedback = ControlFeedback::Damage},
                  .loop = std::nullopt}};
}

struct NativeCommandTrace {
    std::array<std::map<u64, InputCommand>, InputCommand::kSeats> seats;

    void observe(std::span<const u8> bytes, u8 origin) {
        if (!RollbackExchange::recognizes(bytes)) {
            return;
        }
        const auto packet = RollbackExchange::decode(bytes);
        REQUIRE(packet);
        if (packet->origin != origin) {
            return;
        }
        for (const auto& command : packet->commands) {
            auto [found, inserted] = seats[command.seat].try_emplace(command.tick, command);
            if (!inserted) {

                CHECK(InputPacket::encode(std::array{found->second}) ==
                      InputPacket::encode(std::array{command}));
            }
        }
    }
    u64 latest(u8 seat) const { return seats[seat].empty() ? 0 : seats[seat].rbegin()->first; }
};
}
