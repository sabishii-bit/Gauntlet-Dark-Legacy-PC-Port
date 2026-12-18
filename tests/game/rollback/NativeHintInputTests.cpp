#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/SoundSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/math/Math.h"
#include "engine/world/AnimationPlayer.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/audio/SceneSoundEvents.h"
#include "game/level/LevelTriggers.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/tower/TowerWelcome.h"
#include "game/widgets/BurnDialogueScroll.h"

namespace {
using namespace gdl;
using namespace gdl::game;

BitmapFont font() {
    std::vector<BitmapGlyph> glyphs;
    for (s32 c = 33; c < 127; ++c) {
        glyphs.push_back({c, 8, 0, 0});
    }
    return BitmapFont::fromGlyphs(10, 4, std::move(glyphs));
}

MenuInput click(const OptionMenu& menu, usize row) {
    const Rect area = menu.itemArea(row);
    MenuInput input;
    input.pointer = Vec2{area.x + area.width * 0.5f, area.y + area.height * 0.5f};
    input.pointerPressed = true;
    return input;
}

struct MenuFixture {
    BitmapFont glyphs = font();
    test::FakeTexture texture{64, 64};
    TextPainter text;
    test::FakeRenderDevice device;
    HintMenu native, shared;
    MenuFixture() {
        text.setFont(&glyphs, &texture);
        HintMenuLabels labels;
        labels.title = "HELP";
        labels.topics = {{"GENERAL", 39}, {"GUARDIANS", 40}, {"LEGENDS", 41}, {"RUNES", 42}};
        REQUIRE(native.open(text, {}, labels));
        REQUIRE(shared.open(text, {}, labels));
    }
};

/** The realm whose gathered crystals bring the tower's notice of its opening due. */
constexpr s32 kNoticeRealm = 1;

struct Peer {
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    LevelWorld world;
    GameServices context; ///< what the scene reads while it stands
    PlayScene scene;
    MatchContext match;
    u8 id;
    NativeRollbackDriver driver;
    NativeRollbackDriver::Result last;
    /** `live` plays under the online match's live-hints rule, the party having just gathered
     * kNoticeRealm's crystals so that the tower's notice comes due while Sumner's scroll is
     * open. */
    Peer(u8 peer, u8 delay, bool live = false) : id(peer) {
        device.recordDraws = false;
        config.timing.tickRate = 60;
        const auto root = test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2")
                              .parent_path()
                              .parent_path()
                              .parent_path();
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        config.camera.horizontalFovDegrees = peer == 1 ? 42.0f : 97.0f;
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        std::array<PartyMember, 2> party;
        party[0].player = 1;
        party[1].player = 3;
        for (auto& member : party) {
            member.save.name = "TEST";
            member.save.character = 0;
            member.save.progress().health = 2000;
            if (live) {
                member.save.progress().crystals[kNoticeRealm] =
                    LevelTriggers::crystalsNeeded(kNoticeRealm);
            }
        }
        PlayOptions options;
        options.welcome = false;
        options.position = Vec3{3.3f, 2.1f, -49.0f};
        REQUIRE(scene.open(device, context, world, party, options));
        // The host plays seat1 and the guest seat3, as the match below hands them out.
        scene.setLocalSeats(peer == 1 ? 0b0010 : 0b1000);
        scene.setLiveHints(live);
        // The same actual native starting placement on both peers: guest seat3
        // is the visitor, and host seat1 is away from Sumner's authored trigger.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
        const_cast<PlayerActor*>(scene.actor(1))->place(Vec3{0, 2.1f, 0});
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
        const_cast<PlayerActor*>(scene.actor(3))->place(*options.position);
        match.epoch = 1;
        match.scene = 1;
        match.owners = {0, 1, 0, 2};
        match.grants = {0, 1, 0, 2};
        match.inputLead = delay;
        REQUIRE(scene.beginRecordedAudio(1));
        REQUIRE(driver.bind(scene, match, id, NativeRollbackDriver::AudioMode::Required));
    }
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;
    ~Peer() {
        driver.clear();
        scene.endRecordedAudio();
    }
    NativeRollbackDriver::Status advance(bool forward = true) {
        last = driver.advance(forward);
        return last.status;
    }
};

struct Pair {
    std::unique_ptr<Peer> host, guest;
    explicit Pair(u8 delay, bool live = false)
        : host(std::make_unique<Peer>(1, delay, live)),
          guest(std::make_unique<Peer>(2, delay, live)) {
        for (u32 tick = 0; tick < 900 && !host->scene.dialogue().hintMenu().active(); ++tick) {
            step();
        }
        REQUIRE(host->scene.dialogue().hintMenu().active());
        REQUIRE(guest->scene.dialogue().hintMenu().active());
        REQUIRE(host->scene.dialogue().hintMenu().topics().definition().playerLabel == "Player 4");
    }
    void pump() {
        using A = NativeRollbackDriver::Admission;
        for (const bool reverse : {false, true}) {
            auto& from = reverse ? *guest : *host;
            auto& to = reverse ? *host : *guest;
            if (!from.driver.redundantInputs().empty()) {
                const auto result = to.driver.submit(from.id, from.driver.redundantInputs());
                REQUIRE((result == A::Accepted || result == A::Duplicate || result == A::Stale));
            }
            const auto result = to.driver.observePeerTick(from.id, 1, from.driver.nextTick());
            REQUIRE((result == A::Accepted || result == A::Duplicate || result == A::Stale));
        }
    }
    void step(const SessionInputs::Frame& first = {}, const SessionInputs::Frame& second = {}) {
        REQUIRE(host->driver.sample(first));
        REQUIRE(guest->driver.sample(second));
        pump();
        REQUIRE(host->advance() == NativeRollbackDriver::Status::Advanced);
        REQUIRE(guest->advance() == NativeRollbackDriver::Status::Advanced);
    }
};
} // namespace

TEST_CASE("semantic Sumner choices preserve native pointer selection and cursor timing",
          "[game][hint-input]") {
    const auto row = GENERATE(usize{0}, usize{1}, usize{2}, usize{3});
    const auto ticks = GENERATE(1, 2);
    MenuFixture f;
    for (s32 frame = 0; frame < 3; ++frame) {
        f.native.update(f.device, {}, ticks);
        f.shared.update(f.device, {}, ticks);
    }
    const auto pointer = click(f.native.topics(), row);
    const u8 topic = f.shared.captureTopic(pointer);
    REQUIRE(topic == row + 1);
    const auto expected = f.native.update(f.device, pointer, ticks);
    const auto actual = f.shared.update(f.device, {}, ticks, topic, f.shared.revision());
    REQUIRE(expected.kind == HintMenuEvent::Kind::Asked);
    CHECK(actual.kind == expected.kind);
    CHECK(actual.topic == expected.topic);
    for (s32 frame = 0; frame < 12; ++frame) {
        CHECK(f.shared.topics().selection() == f.native.topics().selection());
        CHECK(f.shared.topics().time() == f.native.topics().time());
        CHECK(f.shared.topics().iconY() == f.native.topics().iconY());
        CHECK(f.shared.topics().iconAngle() == f.native.topics().iconAngle());
        f.native.update(f.device, {}, ticks);
        f.shared.update(f.device, {}, ticks);
    }
    auto outside = pointer;
    outside.pointer = Vec2{-100, -100};
    CHECK(f.shared.captureTopic(outside) == 0);
    outside = pointer;
    outside.pointerNormalized = true;
    CHECK(f.shared.captureTopic(outside) == 0);
    outside = pointer;
    outside.pointerPressed = false;
    CHECK(f.shared.captureTopic(outside) == 0);
}

TEST_CASE("Sumner topic revisions reject old pages backs closes and tolerate byte wrap",
          "[game][hint-input]") {
    MenuFixture f;
    const auto original = f.shared.revision();
    f.shared.read(f.text, "ANSWER", {"TEXT"}, 1, true, 0);
    CHECK_FALSE(f.shared.acceptsTopic(1, original));
    CHECK(f.shared.update(f.device, {}, 1, 1, original).kind == HintMenuEvent::Kind::None);
    MenuInput back;
    back.back = true;
    REQUIRE(f.shared.update(f.device, back, 1).kind == HintMenuEvent::Kind::Returned);
    CHECK_FALSE(f.shared.acceptsTopic(1, original));
    CHECK(f.shared.update(f.device, {}, 1, 1, original).kind == HintMenuEvent::Kind::None);
    CHECK_FALSE(f.shared.acceptsTopic(5, f.shared.revision()));
    bool sawZero = false;
    for (s32 page = 0; page < 256; ++page) {
        f.shared.read(f.text, "ANSWER", {"TEXT"}, 1, true, 0);
        REQUIRE(f.shared.update(f.device, back, 1).kind == HintMenuEvent::Kind::Returned);
        if (f.shared.revision() == 0) {
            sawZero = true;
            CHECK(f.shared.acceptsTopic(1, 0));
        }
    }
    REQUIRE(sawZero);
    const auto current = f.shared.revision();
    f.shared.close();
    CHECK_FALSE(f.shared.acceptsTopic(1, current));
    CHECK(f.shared.captureTopic(click(f.native.topics(), 0)) == 0);
}

TEST_CASE("native sparse-seat Sumner mouse clicks survive a stall exactly once",
          "[native-rollback-lifecycle][hint-input][assets]") {
    Pair pair(0);
    const auto& menu = pair.guest->scene.dialogue().hintMenu();
    const auto pointer = click(menu.topics(), 1);
    PlayInput clickInput;
    clickInput.menu = pointer;
    CHECK(pair.host->scene.captureNativeInput(1, clickInput).hintTopic == 0);
    CHECK(pair.guest->scene.captureNativeInput(3, clickInput).hintTopic == 2);

    // Only the guest renders. Resolve a normalized point through its actually
    // displayed letterbox/canvas; the other peer only receives the semantic row.
    const auto projection = makeLetterboxProjection(640, 480, 1280, 720);
    const auto canvas = makeVirtualScreenTransform(
        projection, static_cast<f32>(pair.guest->config.display.virtualWidth),
        static_cast<f32>(pair.guest->config.display.virtualHeight), 640, 480);
    const Vec4 clip = canvas * Vec4{*pointer.pointer, 0.5f, 1};
    clickInput.menu.pointer = Vec2{clip} / clip.w * 0.5f + Vec2{0.5f};
    clickInput.menu.pointerNormalized = true;
    CHECK(pair.guest->scene.captureNativeInput(3, clickInput).hintTopic == 0);
    pair.guest->scene.render(pair.guest->device, projection, 640, 480);
    REQUIRE(pair.guest->scene.captureNativeInput(3, clickInput).hintTopic == 2);

    REQUIRE(pair.guest->driver.sample({}));
    const auto heldTick = (pair.guest->driver.nextTick() - 1);
    for (s32 poll = 0; poll < 20; ++poll) {
        SessionInputs::Frame local;
        if (poll == 3) {
            local[0] = clickInput; // local device0 owns canonical seat3
        }
        REQUIRE(pair.guest->driver.sample(local));
        REQUIRE(pair.guest->advance(false) == NativeRollbackDriver::Status::Held);
        CHECK((pair.guest->driver.nextTick() - 1) == heldTick);
    }
    REQUIRE(pair.host->driver.sample({}));
    pair.pump();
    REQUIRE(pair.host->advance() == NativeRollbackDriver::Status::Advanced);
    REQUIRE(pair.guest->advance() == NativeRollbackDriver::Status::Advanced);
    pair.step();
    for (const auto* peer : {pair.host.get(), pair.guest.get()}) {
        REQUIRE_FALSE(peer->last.frames.empty());
        CHECK(peer->last.frames.back().input.commands[3].hintTopic == 2);
        REQUIRE(peer->scene.dialogue().hintMenu().reading());
        CHECK(peer->scene.dialogue().hintMenu().page().definition().title == "The Lich");
    }
    SessionInputs::Frame back;
    back[0].menu.back = true;
    pair.step({}, back);
    REQUIRE_FALSE(pair.host->scene.dialogue().hintMenu().reading());
    for (s32 tick = 0; tick < 8; ++tick) {
        pair.step();
        CHECK_FALSE(pair.host->scene.dialogue().hintMenu().reading());
        CHECK_FALSE(pair.guest->scene.dialogue().hintMenu().reading());
        CHECK(pair.guest->last.frames.back().input.commands[3].hintTopic == 0);
    }
    CHECK(pair.host->scene.dialogue().hintMenu().topics().selection() == 1);
    CHECK(pair.guest->scene.dialogue().hintMenu().topics().selection() == 1);
}

TEST_CASE("Sumner checks the semantic sender against the live menu owner",
          "[game][hint-input][assets]") {
    MenuFixture f;
    SumnerVisit visit;
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    REQUIRE(visit.loadTexts(root / "text/hints_e.json"));
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(visit.visit(0, 3, true, f.text, &config, &strings));
    CHECK_FALSE(visit.visit(SumnerVisit::kGreetingSeconds, 3, true, f.text, &config, &strings));
    REQUIRE(visit.owner() == 3);
    const auto pointer = click(visit.menu().topics(), 0);
    CHECK(visit.captureTopic(1, pointer) == 0);
    REQUIRE(visit.captureTopic(3, pointer) == 1);
    const u8 revision = visit.menu().revision();
    MenuInput select;
    select.select = true;
    CHECK(visit.updateNative(f.device, 1, select, 1, 1, revision).kind ==
          HintMenuEvent::Kind::None);
    CHECK(visit.updateNative(f.device, 3, {}, 1, 1, static_cast<u8>(revision + 1)).kind ==
          HintMenuEvent::Kind::None);
    const auto chosen = visit.updateNative(f.device, 3, {}, 1, 1, revision);
    REQUIRE(chosen.kind == HintMenuEvent::Kind::Asked);
    REQUIRE(chosen.topic == 39);
    visit.answer(chosen.topic, f.text, &strings, {});
    REQUIRE(visit.menu().reading());
    CHECK(visit.updateNative(f.device, 3, {}, 1, 1, revision).kind == HintMenuEvent::Kind::None);
}

TEST_CASE("online, Sumner's scroll holds only its reader while the other players play on",
          "[native-rollback-lifecycle][hint-input][live-hints][assets]") {
    constexpr s32 kReader = 3;          // the guest's seat, stood before Sumner
    constexpr s32 kPlayer = 1;          // the host's seat, away from him
    constexpr s32 kWalkTicks = 30;      // long enough to walk a character well clear
    constexpr s32 kStrikeTicks = 20;    // long enough for a blow to come out
    constexpr s32 kGreetingTicks = 180; // longer than the greeting before a scroll is handed over
    constexpr s32 kBurnTicks = 120;     // longer than the scroll takes to burn away
    constexpr s32 kNoticeTicks = 10;    // longer than the notice takes to open after it
    constexpr s32 kReadingTicks = 600;  // long enough to press through every page of the notice
    constexpr s32 kPressInterval = 20;  // ticks between the presses that turn the notice's pages
    constexpr f32 kFrameWidth = 640;    // the fake device's frame
    constexpr f32 kFrameHeight = 448;
    const Vec3 sumnerSpot{3.3f, 2.1f, -49.0f};
    const Vec3 awaySpot{0, 2.1f, 0}; // where the host's member began
    Pair pair(0, true);
    const std::array peers{pair.host.get(), pair.guest.get()};
    // The party stands in its order: seat1's member, then seat3's.
    const auto member = [](const Peer& peer, s32 seat) -> const PlayerRuntime& {
        const PlayerRuntime& runtime = peer.scene.participants()[seat == kReader ? 1 : 0];
        REQUIRE(runtime.actor.player() == seat);
        return runtime;
    };
    const auto striking = [](const Peer& peer, s32 seat) {
        const PlayerAnimator* animator = peer.scene.animator(seat);
        REQUIRE(animator != nullptr);
        return animator->meleeing() || animator->throwing();
    };
    const auto agreed = [&pair] {
        const auto host = pair.host->scene.nativeAgreementDigest();
        REQUIRE(host);
        CHECK(host == pair.guest->scene.nativeAgreementDigest());
    };
    // What a machine shows of the scroll as it renders a frame: draws of its parchment or of a
    // sheet of it burning away, and burning sheets uploaded.
    const auto& root = pair.host->context.unpackedRoot;
    TextureSet staticArt;
    REQUIRE(staticArt.load(root / "STATIC"));
    const auto parchment = staticArt.find("SCROLL_A");
    const auto masks = staticArt.find("GREENCIRCTRANSM");
    REQUIRE(parchment);
    REQUIRE(masks);
    const std::vector<u8>& parchmentPixels = staticArt.image(*parchment).pixels;
    std::vector<std::vector<u8>> burningSheets;
    for (u32 frame = 1; frame <= static_cast<u32>(BurnDialogueScroll::kFrameCount) &&
                        *masks + frame < staticArt.size();
         ++frame) {
        burningSheets.push_back(BurnDialogueScroll::composite(staticArt.image(*parchment),
                                                              staticArt.image(*masks + frame))
                                    .pixels);
    }
    REQUIRE_FALSE(burningSheets.empty());
    const auto burningSheet = [&burningSheets](const std::vector<u8>& pixels) {
        return std::ranges::find(burningSheets, pixels) != burningSheets.end();
    };
    struct Shown {
        s64 draws = 0;   ///< draws of the parchment or of a burning sheet
        s64 uploads = 0; ///< burning sheets uploaded
    };
    const Mat4 projection =
        makeLetterboxProjection(kFrameWidth, kFrameHeight, kFrameWidth, kFrameHeight);
    const auto rendered = [&](Peer& peer) {
        peer.device.draws.clear();
        peer.device.createdTextures.clear();
        peer.device.recordDraws = true;
        peer.device.logCreatedTextures = true;
        peer.scene.render(peer.device, projection, kFrameWidth, kFrameHeight);
        peer.device.recordDraws = false;
        peer.device.logCreatedTextures = false;
        Shown shown;
        shown.draws = std::ranges::count_if(peer.device.draws, [&](const test::RecordedDraw& draw) {
            const auto* sheet = dynamic_cast<const test::FakeTexture*>(draw.texture);
            return sheet != nullptr &&
                   (sheet->pixels == parchmentPixels || burningSheet(sheet->pixels));
        });
        shown.uploads = std::ranges::count_if(
            peer.device.createdTextures,
            [&](const test::CreatedTexture& created) { return burningSheet(created.pixels); });
        return shown;
    };
    // The scroll's cues a machine recorded over its last tick.
    SoundSet common;
    REQUIRE(common.load(root / "audio/COMMON"));
    const auto cue = [&common](std::string_view name) {
        const auto call = common.find(name);
        REQUIRE(call);
        return SceneSoundResource{common.sequence(*call).bank, *call};
    };
    const SceneSoundResource moveCue = cue("S_OPTMENUMOVVRT");
    const SceneSoundResource selectCue = cue("S_OPTMENUSEL");
    const SceneSoundResource exitCue = cue("S_OPTMENUEXIT");
    const SceneSoundResource burnCue = cue("S_OPTMENUSCROLL");
    const auto heard = [](const Peer& peer, const SceneSoundResource& resource) {
        REQUIRE(peer.last.audio);
        return std::ranges::count_if(peer.last.audio->actions, [&resource](const auto& action) {
            return action.kind == SceneSoundEvents::Ledger::ActionKind::Present &&
                   action.event.payload.resource == resource;
        });
    };
    const auto heardScroll = [&](const Peer& peer) {
        return heard(peer, moveCue) + heard(peer, selectCue) + heard(peer, exitCue) +
               heard(peer, burnCue);
    };
    for (const Peer* peer : peers) {
        REQUIRE(peer->scene.hintScrollOwner() == kReader);
        REQUIRE_FALSE(peer->scene.scroll().active());
    }
    // Only the reader's machine draws the scroll and plays its sounds.
    CHECK(pair.guest->scene.hintScrollShown());
    CHECK_FALSE(pair.host->scene.hintScrollShown());

    // The stick walks the other player while the reader stands, the reader's name keeping its
    // time while the other's runs down; Sumner goes on at his own pace, a tick's worth a tick.
    const Vec3 readerAt = member(*pair.host, kReader).actor.position();
    const Vec3 playerAt = member(*pair.host, kPlayer).actor.position();
    const s32 readerName = member(*pair.host, kReader).nameTicks;
    const s32 playerName = member(*pair.host, kPlayer).nameTicks;
    REQUIRE(playerName > kWalkTicks);
    const AnimationPlayer& sumner = pair.host->scene.dialogue().sumner().animation();
    REQUIRE(sumner.playing());
    const f32 tickFrames =
        1.0f / (static_cast<f32>(pair.host->scene.simulationTickRate()) * sumner.secondsPerFrame());
    SessionInputs::Frame walk;
    walk[0].move = MoveInput{Vec2{1, 0}, 1};
    bool paced = false;
    for (s32 tick = 0; tick < kWalkTicks; ++tick) {
        const u64 generation = sumner.generation();
        const bool blending = sumner.transitioning();
        const f32 frame = sumner.presentationFrame();
        pair.step(walk, walk);
        if (sumner.generation() == generation && !blending && !sumner.transitioning()) {
            const f32 moved = sumner.presentationFrame() - frame;
            CHECK(moved <= tickFrames * 1.01f);
            paced = paced || moved == Catch::Approx(tickFrames).epsilon(0.01);
        }
    }
    CHECK(paced);
    for (const Peer* peer : peers) {
        CHECK(member(*peer, kReader).actor.position() == readerAt);
        CHECK(glm::distance(member(*peer, kPlayer).actor.position(), playerAt) > 1.0f);
        CHECK(member(*peer, kReader).nameTicks == readerName);
        CHECK(member(*peer, kPlayer).nameTicks == playerName - kWalkTicks);
    }
    agreed();

    // A pad's A both asks the scroll and attacks, and its Y both backs out and strikes hard:
    // the reader's work his scroll alone, while the other player's strike.
    SessionInputs::Frame ask;
    ask[0].menu.select = true;
    ask[0].attack = true;
    ask[0].attackPressed = true;
    pair.step(ask, ask);
    CHECK(heard(*pair.guest, selectCue) == 1);
    CHECK(heardScroll(*pair.host) == 0);
    bool struck = false;
    for (s32 tick = 0; tick < kStrikeTicks; ++tick) {
        for (const Peer* peer : peers) {
            CHECK(peer->scene.dialogue().hintMenu().reading());
            CHECK_FALSE(striking(*peer, kReader));
            CHECK(member(*peer, kReader).actor.position() == readerAt);
        }
        struck = struck || striking(*pair.host, kPlayer);
        pair.step();
    }
    CHECK(struck);
    REQUIRE(pair.guest->scene.dialogue().hintMenu().reading());
    CHECK(rendered(*pair.guest).draws > 0);
    CHECK(rendered(*pair.host).draws == 0);
    SessionInputs::Frame back;
    back[0].menu.back = true;
    back[0].strongAttack = true;
    pair.step(back, back);
    CHECK(heard(*pair.guest, exitCue) == 1);
    CHECK(heardScroll(*pair.host) == 0);
    for (s32 tick = 0; tick < kStrikeTicks; ++tick) {
        for (const Peer* peer : peers) {
            REQUIRE(peer->scene.dialogue().hintMenu().active());
            CHECK_FALSE(peer->scene.dialogue().hintMenu().reading());
            CHECK_FALSE(striking(*peer, kReader));
            CHECK(member(*peer, kReader).actor.position() == readerAt);
        }
        pair.step();
    }
    agreed();

    // The reader off the spot and then the other player stood on it bring no greeting and no
    // scroll of his own: the open one stays the reader's.
    const auto put = [&peers](s32 seat, const Vec3& at) {
        for (const Peer* peer : peers) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
            const_cast<PlayerActor*>(peer->scene.actor(seat))->place(at);
        }
    };
    const u8 revision = pair.host->scene.dialogue().hintMenu().revision();
    put(kReader, awaySpot);
    pair.step();
    CHECK_FALSE(
        TowerWelcome::visitorOf(pair.host->world.triggers(), pair.host->scene.participants()));
    put(kPlayer, sumnerSpot);
    pair.step();
    CHECK(TowerWelcome::visitorOf(pair.host->world.triggers(), pair.host->scene.participants()) ==
          kPlayer);
    for (s32 tick = 0; tick < kGreetingTicks; ++tick) {
        pair.step();
        for (const Peer* peer : peers) {
            REQUIRE(peer->scene.hintScrollOwner() == kReader);
            CHECK(peer->scene.dialogue().hintMenu().revision() == revision);
            // Nor does the tower's notice, due all along, open over it.
            CHECK_FALSE(peer->scene.scroll().active());
        }
    }
    CHECK(pair.guest->scene.hintScrollShown());
    CHECK_FALSE(pair.host->scene.hintScrollShown());
    for (const Peer* peer : peers) {
        CHECK(member(*peer, kPlayer).actor.save().progress().crystals[kNoticeRealm] ==
              LevelTriggers::crystalsNeeded(kNoticeRealm));
    }
    agreed();

    // Once the scroll has burnt away, the notice opens for everyone.
    SessionInputs::Frame leave;
    leave[0].menu.back = true;
    pair.step({}, leave);
    REQUIRE(pair.host->scene.dialogue().hintMenu().burning());
    CHECK(heard(*pair.guest, burnCue) == 1);
    CHECK(heardScroll(*pair.host) == 0);
    const Shown burning = rendered(*pair.guest);
    CHECK(burning.draws > 0);
    CHECK(burning.uploads == 1);
    const Shown elsewhere = rendered(*pair.host);
    CHECK(elsewhere.draws == 0);
    CHECK(elsewhere.uploads == 0);
    for (s32 tick = 0; tick < kBurnTicks && pair.host->scene.dialogue().hintMenu().active();
         ++tick) {
        for (const Peer* peer : peers) {
            CHECK_FALSE(peer->scene.scroll().active());
        }
        pair.step();
    }
    for (s32 tick = 0; tick < kNoticeTicks && !pair.host->scene.scroll().active(); ++tick) {
        pair.step();
    }
    for (const Peer* peer : peers) {
        REQUIRE_FALSE(peer->scene.dialogue().hintMenu().active());
        REQUIRE(peer->scene.scroll().active());
        CHECK(member(*peer, kPlayer).actor.save().progress().crystals[kNoticeRealm] == -1);
    }
    agreed();

    // The notice read, the reader walks again.
    SessionInputs::Frame accept;
    accept[0].menu.select = true;
    for (s32 tick = 0; tick < kReadingTicks && pair.host->scene.scroll().active(); ++tick) {
        pair.step(tick % kPressInterval == 0 ? accept : SessionInputs::Frame{});
    }
    REQUIRE_FALSE(pair.host->scene.scroll().active());
    const Vec3 freed = member(*pair.host, kReader).actor.position();
    for (s32 tick = 0; tick < kWalkTicks; ++tick) {
        pair.step({}, walk);
    }
    for (const Peer* peer : peers) {
        CHECK(glm::distance(member(*peer, kReader).actor.position(), freed) > 1.0f);
    }
    agreed();
}
