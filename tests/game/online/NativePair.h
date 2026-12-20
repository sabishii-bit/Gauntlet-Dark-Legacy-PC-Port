#pragma once

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"

#include "FakeGameServices.h"
#include "FakeHudStyles.h"
#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "FakeSoundtracks.h"
#include "TestSupport.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/config/GameConfig.h"
#include "game/level/LevelCatalog.h"
#include "game/level/TowerAccess.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"
#include "game/netplay/OnlineSession.h"
#include "game/online/AgreedSetup.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePlaySetup.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/PlayScene.h"

namespace gdl::test {
using namespace gdl::game;

inline constexpr std::array<u8, 2> kSeats{1, 3};
inline constexpr s32 kHostDevice = 2;
inline constexpr s32 kGuestDevice = 0;
inline constexpr s32 kSecondHostDevice = 3;
inline constexpr u8 kSecondHostSeat = 2;
inline constexpr std::string_view kGuestLook =
    "fake"; ///< the HUD look a guest may draw in, its own
inline constexpr std::string_view kFakeSoundtrack = "fake"; ///< a soundtrack of the test's own
inline constexpr std::string_view kHostShopLook =
    "fake"; ///< a Shop/Results look the host may choose

/** A soundtrack of the test's own, `fake`, with a track for every level: one endless tone. */
class LevelTracks final : public LevelSoundtracks {
public:
    std::vector<SoundtrackOffer> offers(std::string_view /*level*/) override {
        return {{.id = std::string{kFakeSoundtrack},
                 .label = "soundtrack.fake",
                 .installed = true,
                 .hasTrack = true}};
    }
    std::shared_ptr<StreamSource> open(std::string_view id, std::string_view /*level*/) override {
        return id == kFakeSoundtrack ? std::make_shared<ToneTrack>() : nullptr;
    }
    std::vector<SoundtrackOffer> titleOffers() override { return {}; }
    std::shared_ptr<StreamSource> openTitle(std::string_view /*id*/) override { return nullptr; }
    SelectionMusic openSelection(std::string_view /*id*/) override { return {}; }
};

struct NativePair {
    std::filesystem::path root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    AssetLocator assets{root}; ///< where the levels' music is found, for a pair that hears it
    LevelTracks tracks;        ///< the soundtrack beside it; outlives the scenes that play it
    RoomSnapshot room{"ABCDEFGH",
                      std::string(32, 'a'),
                      1,
                      false,
                      {{std::string(32, 'a'), {1}, false}, {std::string(32, 'b'), {3}, false}}};
    test::OnlinePair::Service hostService{room, std::string(32, 'a')};
    test::OnlinePair::Service guestService{room, std::string(32, 'b')};
    test::OnlinePair::Wire hostWire, guestWire;
    OnlineSession hostSession{hostService, hostWire, true, 1};
    OnlineSession guestSession{guestService, guestWire, false, 1};
    test::FakeRenderDevice hostDevice, guestDevice;
    /// The Shop/Results looks the host's installation offers, for a pair opened with them.
    test::FakeShopStyles hostShopLooks{hostDevice.idleWaits};
    AudioMixer hostMixer{48000}, guestMixer{48000};
    SoundPlayer hostSounds{hostMixer}, guestSounds{guestMixer};
    GameConfig hostConfig, guestConfig;
    StringTable strings;
    LevelCatalog catalog;
    GameServices hostContext, guestContext;
    test::RecordingHaptics hostHaptics, guestHaptics; ///< what each machine's devices were asked
    test::RecordingUnlocks hostUnlocks, guestUnlocks;
    test::RecordingPartyStore hostStore, guestStore;
    /// The HUD looks the guest's installation offers; they outlive the scenes that draw them.
    test::FakeHudStyles guestLooks;
    OnlineParty hostParty, guestParty;
    // Only the diagnostic test opts into these catalogs. NativeOnlinePlay does
    // not require or publish old combat snapshots to run either native scene.
    NativeOnlinePlay host, guest;
    std::unique_ptr<NativePlaySetup> hostSetup, guestSetup;

    /** With `guestLook`, the guest draws its HUD in a look of its own catalog, the host in Dark
     * Legacy's. With `music`, both hear their level's music, and the soundtrack `fake` beside
     * it; it wants `withAudio`. With `expandedShop`, the room agrees to that shop rule while
     * each machine's own setting says the other. With `shopLooks`, the host's installation
     * offers the Shop/Results look `kHostShopLook`. */
    explicit NativePair(const PlayOptions& options = {}, std::string_view beatenLevel = {},
                        std::optional<bool> autoSave = {}, std::string_view initialLevel = "L1",
                        bool withAudio = false, u8 inputDelay = 1, bool secondHostPlayer = false,
                        bool guestLook = false, bool music = false,
                        std::optional<bool> expandedShop = {}, bool shopLooks = false)
        : hostSession(hostService, hostWire, true, static_cast<u8>(secondHostPlayer ? 2 : 1)) {
        if (secondHostPlayer) {
            room.members[0].seats.push_back(kSecondHostSeat);
        }
        hostWire.remote = &guestWire;
        guestWire.remote = &hostWire;
        hostDevice.recordDraws = guestDevice.recordDraws = false;
        REQUIRE(catalog.load(root));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        hostConfig.camera.horizontalFovDegrees = 42;
        guestConfig.camera.horizontalFovDegrees = 97;
        hostConfig.timing.gameplayFrameRate = 30;
        guestConfig.timing.gameplayFrameRate = 120;
        if (guestLook) {
            // This machine's own choice, as its field of view is: the room copies it as it starts.
            guestConfig.display.hudStyle = std::string{kGuestLook};
            guestLooks.offered = {
                {.id = std::string{kGuestLook}, .label = "hud.style.fake", .usable = true}};
        }
        hostConfig.game.autoSave = guestConfig.game.autoSave =
            autoSave.value_or(!beatenLevel.empty());
        if (expandedShop) {
            hostConfig.game.expandedShop = guestConfig.game.expandedShop = !*expandedShop;
        }
        hostContext.config = &hostConfig;
        guestContext.config = &guestConfig;
        if (shopLooks) {
            hostShopLooks.offered = {
                {.id = std::string{kHostShopLook}, .label = "shop.style.fake", .usable = true}};
            hostContext.shopStyles = &hostShopLooks;
        }
        if (withAudio) {
            hostContext.sounds = &hostSounds;
            guestContext.sounds = &guestSounds;
        }
        for (auto* context : {&hostContext, &guestContext}) {
            context->strings = &strings;
            context->levels = &catalog;
            context->unpackedRoot = root;
            context->assets = music ? &assets : nullptr;
        }
        hostStore.hook = [secondHostPlayer](std::span<PartyMember> members) {
            REQUIRE(members.size() == (secondHostPlayer ? 2U : 1U));
            CHECK(members[0].player == kHostDevice);
            CHECK(members[0].slot == 22);
            if (secondHostPlayer) {
                CHECK(members[1].player == kSecondHostDevice);
                CHECK(members[1].slot == 23);
            }
        };
        guestStore.hook = [](std::span<PartyMember> members) {
            REQUIRE(members.size() == 1);
            CHECK(members[0].player == kGuestDevice);
            CHECK(members[0].slot == 20);
        };
        const auto selected = [&](s32 device, s32 character, const std::string& name) {
            PartyMember result;
            result.player = device;
            result.slot = static_cast<usize>(20 + device);
            result.save.name = name;
            result.save.character = character;
            result.save.color = character;
            result.save.classUnlock = beatenLevel.empty() ? 0xFFFF : 0;
            result.save.moviesSeen = {"LOCAL"};
            result.save.classes[static_cast<usize>(character) + 2].experience = 123456;
            // Selected class is genuinely fresh: zero persisted health denotes
            // its default spawn health, not a fallen campaign continuation.
            REQUIRE(result.save.progress().health == 0);
            if (!beatenLevel.empty()) {
                const auto prior = catalog.byName(beatenLevel);
                REQUIRE(prior);
                result.save.progress().levels.recordBeaten(prior->realmId, prior->index);
                const auto gate = TowerAccess::kWorldGates[static_cast<usize>(prior->realmId)];
                REQUIRE(gate > 0);
                result.save.progress().crystals[static_cast<usize>(gate)] = -1;
            }
            return result;
        };
        std::vector<PartyMember> hostMembers{selected(kHostDevice, 0, "HOST")};
        if (secondHostPlayer) {
            hostMembers.push_back(selected(kSecondHostDevice, 2, "LOCAL"));
        }
        REQUIRE(hostParty.select(hostSession, hostMembers));
        REQUIRE(guestParty.select(guestSession, std::array{selected(kGuestDevice, 1, "GUEST")}));
        // The guest's first poll creates its connection event for the host's
        // next poll. Admission of the room is not yet authenticated readiness.
        for (u32 attempt = 0;
             attempt < 10 && (!hostSession.connected() || !guestSession.connected()); ++attempt) {
            pump();
        }
        REQUIRE(hostSession.connected());
        REQUIRE(guestSession.connected());
        const OnlineSession::NativeIdentity identity{"test-executable", "same-test-runtime",
                                                     std::string(64, 'a'), std::string(64, 'b'),
                                                     "en"};
        auto rules = OnlineSession::NativeRules{};
        rules.startupDelay = inputDelay;
        rules.expandedShop = expandedShop.value_or(rules.expandedShop);
        const auto initial = catalog.byName(initialLevel);
        REQUIRE(initial);
        const auto scene = NativeOnlinePlay::sceneId(catalog, *initial);
        REQUIRE(scene);
        rules.scene = *scene;
        REQUIRE(hostSession.configureNative(identity, rules));
        REQUIRE(guestSession.configureNative(identity));
        REQUIRE(hostSession.ready());
        REQUIRE(guestSession.ready());
        pump();
        REQUIRE(hostSession.start());
        for (u32 attempt = 0; attempt < 40; ++attempt) {
            pump();
            if (hostSession.nativeSetupPending()) {
                hostSetup = makeSetup(hostSession, hostConfig, options);
                REQUIRE(hostSession.confirmNativeSetup(hostSetup->digest()));
            }
            if (guestSession.nativeSetupPending()) {
                guestSetup = makeSetup(guestSession, guestConfig, options);
                REQUIRE(guestSession.confirmNativeSetup(guestSetup->digest()));
            }
            if (hostSession.phase() == OnlineSession::Phase::Active &&
                guestSession.phase() == OnlineSession::Phase::Active) {
                break;
            }
        }
        REQUIRE(hostSetup);
        REQUIRE(guestSetup);
        REQUIRE(hostSetup->digest() == guestSetup->digest());
        REQUIRE(hostSession.phase() == OnlineSession::Phase::Active);
        REQUIRE(guestSession.phase() == OnlineSession::Phase::Active);
        REQUIRE(hostSession.match().nativeInputs());
        REQUIRE(guestSession.match().nativeInputs());
        LevelTracks* heard = music ? &tracks : nullptr;
        REQUIRE(guest.open(
            guestDevice, guestContext, guestSession, guestParty, std::move(guestSetup),
            {&guestHaptics, &guestUnlocks, &guestStore, guestLook ? &guestLooks : nullptr, heard}));
        REQUIRE(host.open(hostDevice, hostContext, hostSession, hostParty, std::move(hostSetup),
                          {&hostHaptics, &hostUnlocks, &hostStore, nullptr, heard}));
        for (u32 frame = 0; frame < 3600 && (host.phase() != NativeOnlinePlay::Phase::Playing ||
                                             guest.phase() != NativeOnlinePlay::Phase::Playing);
             ++frame) {
            step();
        }
        REQUIRE(host.phase() == NativeOnlinePlay::Phase::Playing);
        REQUIRE(guest.phase() == NativeOnlinePlay::Phase::Playing);
        REQUIRE(host.scene());
        REQUIRE(guest.scene());
    }

    static std::unique_ptr<NativePlaySetup>
    makeSetup(OnlineSession& session, const GameConfig& config, const PlayOptions& options) {
        REQUIRE(session.nativeContract());
        REQUIRE(session.party());
        REQUIRE(session.room());
        return test::agreedSetup(session, config, options);
    }
    void pump() {
        hostSession.update(0);
        guestSession.update(0);
        REQUIRE(hostSession.phase() != OnlineSession::Phase::Failed);
        REQUIRE(guestSession.phase() != OnlineSession::Phase::Failed);
    }
    static void draw(NativeOnlinePlay& play, test::FakeRenderDevice& device, f32 blend = 1) {
        play.render(device, Mat4{1}, 1280, 720, 1.0 / 60, blend);
        REQUIRE(play.phase() != NativeOnlinePlay::Phase::Failed);
    }
    /** One application frame on each peer; `hostRead` false gives the host a frame that read
     * no controls, as while its console is open. */
    void step(const SessionInputs::Frame& first = {}, const SessionInputs::Frame& second = {},
              bool hostRead = true) {
        INFO("host failure=" << static_cast<u32>(host.failure())
                             << " guest failure=" << static_cast<u32>(guest.failure()));
        auto hostInput = first;
        auto guestInput = second;
        // Exercise the ordinary unanimous movie-skip vote, not a test-only
        // entry bypass. Each peer votes solely through its owned device.
        hostInput[kHostDevice].movieSkipPressed =
            host.entryPhase() == OnlineLevelEntry::Phase::Movie;
        guestInput[kGuestDevice].movieSkipPressed =
            guest.entryPhase() == OnlineLevelEntry::Phase::Movie;
        REQUIRE(host.update(hostInput, hostRead) != NativeOnlinePlay::Phase::Failed);
        REQUIRE(guest.update(guestInput) != NativeOnlinePlay::Phase::Failed);
        if (host.entryVisible()) {
            draw(host, hostDevice);
        }
        if (guest.entryVisible()) {
            draw(guest, guestDevice);
        }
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
            REQUIRE(host.scene());
            REQUIRE(guest.scene());
            if (!host.scene()->spawning() && !guest.scene()->spawning() &&
                !host.scene()->startCamera().active() && !guest.scene()->startCamera().active() &&
                !host.scene()->scroll().active() && !guest.scene()->scroll().active() &&
                controlsReady(*host.scene()) && controlsReady(*guest.scene())) {
                return;
            }
            SessionInputs::Frame first;
            SessionInputs::Frame second;
            first[kHostDevice].menu.select = true;
            second[kGuestDevice].menu.select = true;
            step(first, second);
        }
        FAIL("native entry did not release gameplay within its bounded test window");
    }
    void synchronize() {
        // Identical fixture mutations must occur at the same native boundary,
        // not merely in the same application loop on differently paced peers.
        // Drain the most recent press edges first: subsequent zero predictions
        // must not rewind away out-of-band test fixture changes.
        for (u32 tick = 0; tick < 3; ++tick) {
            step();
        }
        pump();
        for (u32 attempt = 0; attempt < 30 && host.simulatedTick() != guest.simulatedTick();
             ++attempt) {
            auto& behind = host.simulatedTick() < guest.simulatedTick() ? host : guest;
            REQUIRE(behind.update({}) != NativeOnlinePlay::Phase::Failed);
        }
        REQUIRE(host.simulatedTick() == guest.simulatedTick());
    }
    static void placeOnPortal(NativeOnlinePlay& play, const std::string& destination = {},
                              bool secret = false) {
        REQUIRE(play.scene());
        const auto& exits = play.scene()->portals();
        usize found = 0;
        while (found < exits.size() &&
               (!exits.portal(found).destination ||
                (!destination.empty() && exits.portal(found).destination->name != destination) ||
                exits.portal(found).secret != secret)) {
            ++found;
        }
        REQUIRE(found < exits.size());
        REQUIRE_FALSE(exits.portal(found).shut);
        const auto position = exits.portal(found).position;
        for (const auto seat : kSeats) {
            REQUIRE(play.scene()->actor(seat));
            // Identical native contact fixture on each independent scene. No
            // transition/private flag is manufactured or network input changed.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
            auto& actor = *const_cast<PlayerActor*>(play.scene()->actor(seat));
            actor.place(position);
        }
    }
};

inline PlayOptions immediateTower() {
    // The direct bootstrap fixture agrees these exact options on both peers;
    // menu sessions retain the default Tower setup.
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0, 0, 0};
    return options;
}

} // namespace gdl::test
