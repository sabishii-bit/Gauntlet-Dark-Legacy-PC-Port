#pragma once

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/MeshRoom.h"
#include "game/config/GameConfig.h"
#include "game/level/LevelCatalog.h"
#include "game/netplay/OnlineParty.h"
#include "game/netplay/OnlineSession.h"
#include "game/netplay/RoomService.h"
#include "game/online/AgreedSetup.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePlaySetup.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/PlayScene.h"

namespace gdl::test {
using namespace gdl::game;

struct NativeRoomOptions {
    usize machines = 2;
    std::string_view initialLevel = "L1";
    bool soloCamera = true;
    u8 inputDelay = 1;
    u8 expansions = 0;
    PlayOptions play{};
};

class NativeRoom {
public:
    static constexpr s32 kDevice = 0;

    struct Machine {
        Machine(RoomSnapshot& room, std::vector<MeshTransport*>& mesh, std::string peer,
                bool isHost)
            : service(room, std::move(peer)), wire(mesh), session(service, wire, isHost, 1) {}

        SharedRoomService service;
        MeshTransport wire;
        OnlineSession session;
        FakeRenderDevice device;
        GameConfig config;
        GameServices context;
        RecordingHaptics haptics;
        RecordingUnlocks unlocks;
        RecordingPartyStore store;
        OnlineParty party;
        std::unique_ptr<NativePlaySetup> setup;
        NativeOnlinePlay play;
    };

    explicit NativeRoom(const NativeRoomOptions& options) {
        REQUIRE(options.machines >= 1);
        REQUIRE(options.machines <= InputCommand::kSeats);
        REQUIRE(catalog.load(root));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        room.code = "ABCDEFGH";
        room.revision = 1;
        room.settings.camera = options.soloCamera ? 1 : 0;
        room.settings.expansions = options.expansions;
        for (usize index = 0; index < options.machines; ++index) {
            const std::string peer(32, static_cast<char>('a' + index));
            if (index == 0) {
                room.hostEndpointId = peer;
            }
            room.members.push_back({peer, {static_cast<u8>(index)}, false});
        }
        for (usize index = 0; index < options.machines; ++index) {
            auto machine =
                std::make_unique<Machine>(room, mesh, room.members[index].endpointId, index == 0);
            machine->wire.identity = room.members[index].endpointId;
            mesh.push_back(&machine->wire);
            machine->device.recordDraws = false;
            machine->config.camera.horizontalFovDegrees = 42.0f + (15.0f * static_cast<f32>(index));
            machine->config.game.autoSave = false;
            machine->context.config = &machine->config;
            machine->context.strings = &strings;
            machine->context.levels = &catalog;
            machine->context.unpackedRoot = root;
            machines.push_back(std::move(machine));
        }
        for (usize index = 0; index < machines.size(); ++index) {
            REQUIRE(machines[index]->party.select(machines[index]->session,
                                                  std::array{member(static_cast<s32>(index))}));
        }
        for (u32 attempt = 0; attempt < 20 && !allConnected(); ++attempt) {
            pump();
        }
        REQUIRE(allConnected());
        const OnlineSession::NativeIdentity identity{"test-executable", "same-test-runtime",
                                                     std::string(64, 'a'), std::string(64, 'b'),
                                                     "en"};
        auto rules = OnlineSession::NativeRules{};
        rules.startupDelay = options.inputDelay;
        const auto initial = catalog.byName(options.initialLevel);
        REQUIRE(initial);
        const auto scene = NativeOnlinePlay::sceneId(catalog, *initial);
        REQUIRE(scene);
        rules.scene = *scene;
        REQUIRE(host().session.configureNative(identity, rules));
        for (usize index = 1; index < machines.size(); ++index) {
            REQUIRE(machines[index]->session.configureNative(identity));
        }
        for (auto& machine : machines) {
            REQUIRE(machine->session.ready());
        }
        pump();
        REQUIRE(host().session.start());
        for (u32 attempt = 0; attempt < 60 && !allActive(); ++attempt) {
            pump();
            for (auto& machine : machines) {
                if (machine->session.nativeSetupPending()) {
                    machine->setup =
                        test::agreedSetup(machine->session, machine->config, options.play);
                    REQUIRE(machine->session.confirmNativeSetup(machine->setup->digest()));
                }
            }
        }
        REQUIRE(allActive());
        for (auto& machine : machines) {
            REQUIRE(machine->setup);
            REQUIRE(machine->setup->digest() == host().setup->digest());
        }
        for (usize index = machines.size(); index-- > 0;) {
            auto& machine = *machines[index];
            REQUIRE(machine.play.open(
                machine.device, machine.context, machine.session, machine.party,
                std::move(machine.setup),
                {&machine.haptics, &machine.unlocks, &machine.store, nullptr, nullptr}));
        }
        arrive(options.initialLevel);
    }
    ~NativeRoom() {
        for (auto& machine : machines) {
            machine->play.close();
        }
        for (auto& machine : machines) {
            machine->session.leave();
        }
        for (auto& machine : machines) {
            machine->wire.detach();
        }
        while (!machines.empty()) {
            machines.pop_back();
        }
    }
    NativeRoom(const NativeRoom&) = delete;
    NativeRoom& operator=(const NativeRoom&) = delete;
    NativeRoom(NativeRoom&&) = delete;
    NativeRoom& operator=(NativeRoom&&) = delete;

    void setLatency(u64 polls) {
        for (auto& machine : machines) {
            machine->wire.latency = polls;
        }
    }
    Machine& host() { return *machines.front(); }
    MatchSession& hostMatch() { return host().session.match(); }
    u64 epoch() { return hostMatch().context().epoch; }

    static PartyMember member(s32 index) {
        PartyMember result;
        result.player = kDevice;
        result.slot = static_cast<usize>(20 + index);
        result.save.name = std::string(1, static_cast<char>('A' + index));
        result.save.character = index;
        result.save.color = index;
        result.save.classUnlock = 0;
        result.save.classes[static_cast<usize>(index) + 2].experience = 123456;
        return result;
    }
    bool allConnected() const {
        return std::ranges::all_of(
            machines, [](const auto& machine) { return machine->session.connected(); });
    }
    bool allActive() const {
        return std::ranges::all_of(machines, [](const auto& machine) {
            return machine->session.phase() == OnlineSession::Phase::Active;
        });
    }
    bool allPlaying() const {
        return std::ranges::all_of(machines, [](const auto& machine) {
            return machine->play.phase() == NativeOnlinePlay::Phase::Playing;
        });
    }
    void pump() {
        for (auto& machine : machines) {
            machine->session.update(0);
            REQUIRE(machine->session.phase() != OnlineSession::Phase::Failed);
        }
    }
    void observe() {
        if (hostMatch().resyncing()) {
            ++resyncFrames;
        }
        for (auto& machine : machines) {
            for (usize peer = 1; peer <= machines.size(); ++peer) {
                if (machine->session.match().dropped(static_cast<u8>(peer))) {
                    ++dropSightings;
                }
            }
        }
    }
    void step(std::span<const SessionInputs::Frame> inputs = {}) {
        for (usize index = 0; index < machines.size(); ++index) {
            auto& machine = *machines[index];
            auto input = index < inputs.size() ? inputs[index] : SessionInputs::Frame{};
            input[kDevice].movieSkipPressed =
                machine.play.entryPhase() == OnlineLevelEntry::Phase::Movie;
            const auto phase = machine.play.update(input);
            INFO("machine " << index << " epoch " << machine.session.match().context().epoch
                            << " tick " << machine.play.simulatedTick() << " failure "
                            << static_cast<u32>(machine.play.failure()) << " detail "
                            << machine.play.failureDetail());
            REQUIRE(phase != NativeOnlinePlay::Phase::Failed);
            if (machine.play.entryVisible()) {
                machine.play.render(machine.device, Mat4{1}, 1280, 720, 1.0 / 60, 1.0f);
                REQUIRE(machine.play.phase() != NativeOnlinePlay::Phase::Failed);
            }
        }
        ++stepped;
        observe();
    }
    void stepPressing(bool select) {
        std::vector<SessionInputs::Frame> pressed(machines.size());
        for (auto& frame : pressed) {
            frame[kDevice].menu.select = select;
        }
        step(pressed);
    }
    void stepMoving() {
        std::vector<SessionInputs::Frame> moving(machines.size());
        for (usize index = 0; index < moving.size(); ++index) {
            const u64 phase = (stepped / 24) + index;
            const f32 x = phase % 4 == 0 ? 1.0f : phase % 4 == 2 ? -1.0f : 0.0f;
            const f32 z = phase % 4 == 1 ? 1.0f : phase % 4 == 3 ? -1.0f : 0.0f;
            moving[index][kDevice].move = {{x, z}, stepped % 50 < 40 ? 0.75f : 0.0f};
            moving[index][kDevice].attack = stepped % 37 == index;
        }
        step(moving);
    }
    void arrive(std::string_view name) {
        for (u32 frame = 0; frame < 3600 && !allPlaying(); ++frame) {
            step();
        }
        REQUIRE(allPlaying());
        for (auto& machine : machines) {
            REQUIRE(machine->play.scene());
            REQUIRE(machine->play.scene()->world()->ref().name == name);
        }
        settle();
        synchronize();
    }
    void settle() {
        const auto controlsReady = [](const PlayScene& scene) {
            return std::ranges::all_of(scene.participants(), [](const PlayerRuntime& player) {
                return player.life != PlayerLife::Standing ||
                       (player.figure && !player.figure->animator().entering() &&
                        player.figure->animator().moveScale() > 0);
            });
        };
        for (u32 frame = 0; frame < 1200; ++frame) {
            const bool ready = std::ranges::all_of(machines, [&](const auto& machine) {
                const auto* scene = machine->play.scene();
                return scene != nullptr && !scene->spawning() && !scene->startCamera().active() &&
                       !scene->scroll().active() && controlsReady(*scene);
            });
            if (ready) {
                return;
            }
            stepPressing(true);
        }
        FAIL("native entry did not release gameplay within its bounded test window");
    }
    void synchronize() {
        for (u32 tick = 0; tick < 3; ++tick) {
            step();
        }
        pump();
        const auto ticks = [&] {
            std::vector<u64> result;
            result.reserve(machines.size());
            for (const auto& machine : machines) {
                result.push_back(machine->play.simulatedTick());
            }
            return result;
        };
        for (u32 attempt = 0; attempt < 60; ++attempt) {
            const auto current = ticks();
            if (std::ranges::all_of(current, [&](u64 tick) { return tick == current.front(); })) {
                return;
            }
            const auto behind = std::ranges::min_element(current) - current.begin();
            REQUIRE(machines[static_cast<usize>(behind)]->play.update({}) !=
                    NativeOnlinePlay::Phase::Failed);
        }
        FAIL("the machines' simulated ticks did not meet");
    }
    static PlayerActor& mutableActor(const NativeOnlinePlay& play, s32 seat) {
        REQUIRE(play.scene());
        REQUIRE(play.scene()->actor(seat));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        return *const_cast<PlayerActor*>(play.scene()->actor(seat));
    }
    void placeEveryone(const Vec3& position) {
        for (auto& machine : machines) {
            for (usize seat = 0; seat < machines.size(); ++seat) {
                mutableActor(machine->play, static_cast<s32>(seat)).place(position);
            }
        }
    }
    bool placeOnPortal(std::string_view destination, bool secret) {
        REQUIRE(host().play.scene());
        const auto& exits = host().play.scene()->portals();
        for (usize index = 0; index < exits.size(); ++index) {
            const auto& portal = exits.portal(index);
            if (portal.destination && portal.destination->name == destination &&
                portal.secret == secret && !portal.shut) {
                placeEveryone(portal.position);
                return true;
            }
        }
        return false;
    }

    std::filesystem::path root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    StringTable strings;
    LevelCatalog catalog;
    RoomSnapshot room;
    std::vector<MeshTransport*> mesh;
    std::vector<std::unique_ptr<Machine>> machines;
    u64 stepped = 0;
    u64 resyncFrames = 0;
    u64 dropSightings = 0;
};

}
