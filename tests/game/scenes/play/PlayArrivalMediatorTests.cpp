#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/ImportedLevel.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/PlacementLineAdapter.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlayArrivalMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlaySetBuilder.h"
#include "game/scenes/play/ScriptedAddonPlayMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::PlaySetBuilder;
using test::ScriptedAddonPlayMediator;
using test::StepFixture;
using test::SyntheticStageBuilder;
using Word = PlacementWord;
using Findings = std::vector<PlayFinding>;
using Notes = std::vector<PlacementNote>;
using Reports = std::vector<PlacementReport>;
using SharedSet = std::shared_ptr<const AddonPlaySet>;

constexpr std::string_view kStageKey = "base:TEST";
constexpr s32 kSecond = 10'000;
constexpr f64 kTicksASecond = 60.0;
constexpr s32 kTicksBetweenTries = 120;

StageListEntry arrival(std::string_view id, u8 thing = PlaySetBuilder::kWalker) {
    return PlaySetBuilder::arrival(id, thing);
}

StageListEntry arrivalAfter(std::string_view id, s32 after) {
    StageListEntry entry = arrival(id);
    entry.after = after;
    return entry;
}

SharedSet setOf(std::vector<StageListEntry> arrivals) {
    return PlaySetBuilder().addon(1, std::move(arrivals)).build();
}

PlayFinding finding(AddonCode code, std::string_view subject, u8 addon = 1) {
    return {.addon = PlaySetBuilder::idOf(addon),
            .code = code,
            .subject = std::string(subject),
            .level = std::string(kStageKey)};
}

PlacementNote note(Word word, std::string_view entry, u8 placed, u8 asked, u8 addon = 1) {
    return {.addon = PlaySetBuilder::idOf(addon),
            .entry = std::string(entry),
            .level = std::string(kStageKey),
            .word = word,
            .placed = placed,
            .asked = asked};
}

std::unique_ptr<StepFixture> sceneOn(const std::filesystem::path& root,
                                     ScriptedAddonPlayMediator* addons,
                                     FixturePlay play = FixturePlay::Offline,
                                     std::string_view stage = SyntheticStageBuilder::kStage) {
    StepFixture::Options options{.play = play, .stage = std::string(stage)};
    options.links.addons = addons;
    return std::make_unique<StepFixture>(root, options);
}

std::unique_ptr<StepFixture> sceneWith(std::string_view scratchName,
                                       ScriptedAddonPlayMediator* addons,
                                       FixturePlay play = FixturePlay::Offline) {
    return sceneOn(SyntheticStageBuilder(scratchName).everything().realm().root(), addons, play);
}

class LaneStage {
public:
    LaneStage(std::string_view scratchName, SharedSet set, s32 seats = 1)
        : m_root(SyntheticStageBuilder(scratchName).everything().realm().root()) {
        REQUIRE(m_levels.load(m_root));
        m_services.config = &m_config;
        m_services.levels = &m_levels;
        m_services.unpackedRoot = m_root;
        const std::optional<LevelRef> level = m_levels.byName(SyntheticStageBuilder::kStage);
        REQUIRE(level);
        REQUIRE(parts.world.load(m_device, m_root, *level));
        parts.session.bindServices(m_services);
        parts.session.connect(&parts.world, &m_device);
        parts.party.connectLevel(&parts.world, &m_device);
        parts.combat.connectLevel(&parts.world, &m_device);
        parts.console.connectLevel(&parts.world, &m_device);
        for (s32 seat = 0; seat < seats; ++seat) {
            parts.add(seat);
        }
        parts.combat.prepareArena(m_device, parts.world, m_services, seats);
        parts.combat.bindAttacks(m_device, parts.world, m_services, m_textures, parts.output);
        addons.set = std::move(set);
        arrivals.open(&addons);
        parts.session.markOpen();
    }

    std::optional<ConsoleAction> step(Word word = Word::Placed, u8 count = 1, s32 ticks = 1) {
        std::optional<ConsoleAction> line = arrivals.offerLine();
        Reports reports;
        if (line) {
            const auto read = PlacementLineAdapter::read(*line);
            REQUIRE(read);
            reports.push_back({.word = word, .count = count, .origin = read->origin});
        }
        arrivals.settleStep(reports, ticks / kTicksASecond);
        CHECK(reports.empty());
        return line;
    }

    void letSecondsPass(f32 seconds) { parts.combat.advanceTime(seconds); }

private:
    std::filesystem::path m_root;
    test::FakeRenderDevice m_device;
    GameConfig m_config;
    LevelCatalog m_levels;
    GameServices m_services;
    TextureSet m_textures;

public:
    test::PlayFixture parts;
    ScriptedAddonPlayMediator addons;
    PlayArrivalMediator arrivals{parts.session, parts.party,     parts.combat, parts.console,
                                 parts.cameras, parts.encounter, parts.travel};
};

std::string lineOf(const std::optional<ConsoleAction>& action) {
    return action ? action->line : std::string();
}

class BorrowedLevel final : public ImportedLevel {
public:
    void capturePresentation() override {}
    void update([[maybe_unused]] f32 seconds, [[maybe_unused]] bool timeStopped) override {}
    void draw([[maybe_unused]] RenderDevice& device, [[maybe_unused]] const Mat4& clip,
              [[maybe_unused]] const WorldCamera& camera, [[maybe_unused]] TreeModel::Pass pass,
              [[maybe_unused]] f32 presentationAlpha) const override {}
};

WorldCollision wideFloor() {
    CollisionTriangle first;
    first.vertices = {{{-100, 0, -100}, {-100, 0, 100}, {100, 0, 100}}};
    first.objectFlags = 4;
    CollisionTriangle second;
    second.vertices = {{{-100, 0, -100}, {100, 0, 100}, {100, 0, -100}}};
    second.objectFlags = 4;
    WorldCollision floor;
    floor.build({first, second});
    return floor;
}

void checkNear(const Vec3& place, const Vec3& expected) {
    constexpr f64 kRounding = 0.001;
    CHECK_THAT(place.x, Catch::Matchers::WithinAbs(expected.x, kRounding));
    CHECK_THAT(place.y, Catch::Matchers::WithinAbs(expected.y, kRounding));
    CHECK_THAT(place.z, Catch::Matchers::WithinAbs(expected.z, kRounding));
}

TEST_CASE("an arrival without a delay stands before the party has arrived",
          "[game][play-scene][step-fixture][arrivals]") {
    StageListEntry entry = arrival("early");
    entry.count = 2;
    entry.point = {125'000, 0, -400'000};
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({entry});
    const auto fixture = sceneWith("arrivals-early", &addons);
    CHECK(fixture->bodies().empty());
    CHECK(addons.openedStages == std::vector{true});
    const u32 loadedAtTheOpening = fixture->texturesCreated();

    REQUIRE(fixture->scene().spawning());
    CHECK(fixture->play().empty());
    CHECK(fixture->reports().empty());
    CHECK(fixture->scene().spawning());
    const auto bodies = fixture->bodies();
    REQUIRE(bodies.size() == 2);
    checkNear(bodies.front().position, {12.5f, 0, -40});
    CHECK(addons.notes == Notes{note(Word::Placed, "early", 2, 2)});
    CHECK(addons.findings.empty());
    CHECK(fixture->texturesCreated() == loadedAtTheOpening);

    fixture->idle(10);
    CHECK(fixture->bodies().size() == 2);
    CHECK(addons.notes.size() == 1);
}

TEST_CASE("an arrival waits for its second of the stage's clock, which rests in the entrance",
          "[game][play-scene][step-fixture][arrivals]") {
    constexpr s32 kMostSteps = 200;
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrivalAfter("later", kSecond)});
    const auto fixture = sceneWith("arrivals-later", &addons);
    fixture->enter();
    REQUIRE(fixture->bodies().empty());
    f32 clock = 0;
    for (s32 steps = 0; steps < kMostSteps && fixture->bodies().empty(); ++steps) {
        clock = fixture->scene().combat().playSeconds();
        fixture->play();
    }
    REQUIRE(fixture->bodies().size() == 1);
    CHECK_THAT(clock, Catch::Matchers::WithinAbs(1.0, 0.02));
}

TEST_CASE("the arrival of a step comes after its typed lines, and its report stays out of theirs",
          "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("first"), arrival("second"), arrival("third")});
    const auto fixture = sceneWith("arrivals-typed", &addons);

    CHECK(fixture->play({.lines = {{0, "spawn enemy gru 2 1"}, {1, "spawn enemy gru 3 1"}}}) ==
          std::vector<std::string>{"Spawned 1 GRU at tier 2", "Spawned 1 GRU at tier 3"});
    CHECK(fixture->reports().empty());
    std::vector<s32> tiers;
    for (const StepFixture::Body& body : fixture->bodies()) {
        tiers.push_back(body.tier);
    }
    CHECK(tiers == std::vector<s32>{2, 3, 1});
    CHECK(addons.notes == Notes{note(Word::Placed, "first", 1, 1)});

    CHECK(fixture->play({.lines = {{0, "spawn enemy GRU 1 1 at 0 0 0 0 by 5 7 9"}}}).empty());
    CHECK(fixture->reports() == Reports{{.word = Word::Placed,
                                         .count = 1,
                                         .origin = {.addon = 5, .source = 7, .serial = 9}}});
    CHECK(addons.notes.back() == note(Word::Lane, "second", 0, 1));
    CHECK(fixture->bodies().size() == 4);

    fixture->play();
    CHECK(addons.notes.back() == note(Word::Placed, "third", 1, 1));
    fixture->play();
    CHECK(addons.notes.size() == 3);
    CHECK(fixture->bodies().size() == 5);
}

TEST_CASE("what is not there is left out and told once, and the other arrivals act",
          "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("nobody", PlaySetBuilder::kStranger), arrival("walker"),
                        arrival("nobody-again", PlaySetBuilder::kStranger),
                        arrival("bare", PlaySetBuilder::kArtless),
                        arrival("plate", PlaySetBuilder::kFloor)});
    const auto fixture = sceneWith("arrivals-missing", &addons);
    const Findings told{finding(AddonCode::OpenName, "stranger"),
                        finding(AddonCode::OpenLoad, "artless")};
    CHECK(addons.findings == told);
    fixture->idle(6);
    CHECK(addons.findings == told);
    CHECK(addons.notes ==
          Notes{note(Word::Placed, "walker", 1, 1), note(Word::Placed, "plate", 1, 1)});
    CHECK(fixture->bodies().size() == 1);
    CHECK(fixture->scene().spawnedObjects().count() == 1);
}

TEST_CASE("a set without an arrival for the moment leaves the digest and the replies alone",
          "[game][play-scene][step-fixture][arrivals]") {
    const std::array sets{SharedSet{}, PlaySetBuilder().build(),
                          PlaySetBuilder().addon(1, {arrival("elsewhere")}, "KILN").build(),
                          setOf({arrival("nobody", PlaySetBuilder::kStranger)}),
                          setOf({arrivalAfter("much-later", 7'200 * kSecond),
                                 arrivalAfter("much-later-too", 7'200 * kSecond)})};
    const auto played = [](ScriptedAddonPlayMediator* addons) {
        const auto fixture = sceneWith("arrivals-none", addons);
        auto replies = fixture->play({.lines = {{0, "spawn enemy gru 1 2"}}});
        fixture->enter();
        fixture->idle(30);
        return std::pair(std::move(replies), fixture->digest());
    };
    const auto plain = played(nullptr);
    REQUIRE(plain.first.size() == 1);
    for (const SharedSet& set : sets) {
        CAPTURE(&set - sets.data());
        ScriptedAddonPlayMediator addons;
        addons.set = set;
        CHECK(played(&addons) == plain);
        CHECK(addons.notes.empty());
        CHECK(addons.openedStages == std::vector{true});
    }
}

TEST_CASE("a stage that is opened again begins its arrivals again with the set of that moment",
          "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("first"), arrivalAfter("later", 60 * kSecond)});
    const auto fixture = sceneWith("arrivals-again", &addons);
    CHECK(addons.timesAsked == 1);
    addons.set = PlaySetBuilder().addon(2, {arrival("other")}).build();
    fixture->idle(3);
    CHECK(addons.timesAsked == 1);
    REQUIRE(addons.notes == Notes{note(Word::Placed, "first", 1, 1)});

    fixture->reopen();
    CHECK(addons.timesAsked == 2);
    CHECK(fixture->bodies().empty());
    fixture->idle(3);
    CHECK(addons.notes ==
          Notes{note(Word::Placed, "first", 1, 1), note(Word::Placed, "other", 1, 1, 2)});
    CHECK(fixture->bodies().size() == 1);

    addons.set = setOf({arrival("first")});
    const std::weak_ptr<const PlayableAddon> lent = addons.set->addons.front();
    fixture->reopen();
    addons.set.reset();
    CHECK_FALSE(lent.expired());
    fixture->scene().close();
    CHECK(lent.expired());
    fixture->play();
    CHECK(addons.notes.size() == 2);
}

TEST_CASE("a stage counts as opened once the scene is open, and an attempt that fails does not",
          "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("first")});
    const auto fixture = sceneWith("arrivals-opened", &addons);
    bool wasOpen = false;
    addons.whenOpened = [&] { wasOpen = fixture->scene().isOpen(); };
    fixture->reopen();
    CHECK(wasOpen);
    CHECK(addons.openedStages == std::vector{true, true});

    ScriptedAddonPlayMediator unused;
    unused.set = addons.set;
    test::FakeRenderDevice device;
    GameServices services;
    services.unpackedRoot = test::scratchDirectory("arrivals-nowhere");
    LevelWorld world;
    PlayScene scene;
    REQUIRE_FALSE(scene.open(device, services, world, {}, {}, {.addons = &unused}));
    CHECK(unused.openedStages.empty());
    CHECK(unused.timesAsked == 0);
}

TEST_CASE("no arrival acts in the tower", "[game][play-scene][step-fixture][arrivals]") {
    constexpr std::string_view kTowerStage = "L1";
    const auto root = SyntheticStageBuilder("arrivals-tower", kTowerStage).everything().root();
    std::filesystem::create_directories(root / "wdata");
    writeTextFile(root / "wdata/TOWER.json",
                  R"({"realm":13,"prefix":"levelL","levels":[{"name":"L1"}]})");
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder().addon(1, {arrival("intruder")}, kTowerStage).build();
    const auto fixture = sceneOn(root, &addons, FixturePlay::Offline, kTowerStage);
    REQUIRE(fixture->scene().world()->isTower());
    fixture->idle(10);
    CHECK(fixture->bodies().empty());
    CHECK(addons.notes.empty());
    CHECK(addons.findings.empty());
    CHECK(addons.openedStages == std::vector{false});
}

TEST_CASE("no arrival acts in a borrowed world", "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("intruder")});
    test::FakeRenderDevice device;
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto root = SyntheticStageBuilder("arrivals-borrowed").everything().root();
    GameServices services;
    services.config = &config;
    services.strings = &strings;
    services.unpackedRoot = root;
    LevelRef level = SyntheticStageBuilder::levelRef();
    level.realmId = -1;
    LevelWorld world;
    REQUIRE(world.loadImported(
        device, root, level,
        WorldLayout::fromDecoded({}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}},
                                 Vec3{-100}, Vec3{100}),
        wideFloor(), std::make_shared<BorrowedLevel>()));
    f32 stopTimeTotal = 0;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0, 0, 0};
    PartyMember member;
    member.player = 0;
    PlayScene scene;
    REQUIRE(scene.open(device, services, world, {&member, 1}, options,
                       {.stopTimeTotal = &stopTimeTotal, .addons = &addons}));
    REQUIRE(scene.world()->imported() != nullptr);
    for (s32 steps = 0; steps < 10; ++steps) {
        const auto step = scene.step(1.0 / kTicksASecond, {}, {});
        CHECK(step.replies.empty());
        CHECK(step.placementReports.empty());
    }
    CHECK(scene.enemies().count() == 0);
    CHECK(addons.notes.empty());
    CHECK(addons.findings.empty());
    CHECK(addons.openedStages == std::vector{false});
}

TEST_CASE("the recorded step of shared play never asks for an arrival",
          "[game][play-scene][step-fixture][arrivals]") {
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrival("intruder")});
    const auto linked = sceneWith("arrivals-shared", &addons, FixturePlay::Shared);
    const auto plain = sceneWith("arrivals-shared-plain", nullptr, FixturePlay::Shared);
    for (s32 steps = 0; steps < 30; ++steps) {
        CHECK(linked->play().empty());
        CHECK(plain->play().empty());
    }
    CHECK(linked->bodies().empty());
    CHECK(linked->reports().empty());
    CHECK(addons.notes.empty());
    CHECK(linked->digest() == plain->digest());
}

TEST_CASE("an arrival beside a typed journey is told and waits",
          "[game][play-scene][step-fixture][arrivals]") {
    constexpr std::string_view kMap = "T1";
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder().addon(1, {arrival("first")}, kMap).build();
    const auto fixture =
        sceneOn(SyntheticStageBuilder("arrivals-journey", kMap).everything().realm().root(),
                &addons, FixturePlay::Offline, kMap);
    const std::vector<ConsoleAction> journey{{0, "goto T1"}};
    CHECK(fixture->scene().step(1.0 / kTicksASecond, {}, journey).outcome == PlayOutcome::Travel);
    PlayFinding refused = finding(AddonCode::RefusedTravel, "first");
    refused.level = "base:T1";
    CHECK(addons.findings == Findings{refused});
    fixture->scene().step(1.0 / kTicksASecond, {}, {});
    CHECK(addons.findings == Findings{refused});
    CHECK(addons.notes.empty());
    CHECK(fixture->bodies().empty());

    LaneStage stage("arrivals-journey-lane", setOf({arrival("first")}));
    const std::string line = lineOf(stage.step(Word::Travel));
    REQUIRE_FALSE(line.empty());
    stage.letSecondsPass(1.9f);
    CHECK_FALSE(stage.step());
    stage.letSecondsPass(0.2f);
    CHECK(lineOf(stage.step()) == line);
    CHECK(stage.addons.findings == Findings{finding(AddonCode::RefusedTravel, "first")});
}

TEST_CASE("an arrival that finds no free place is told and comes again two seconds later",
          "[game][play-scene][step-fixture][arrivals]") {
    constexpr s32 kMostSteps = 400;
    ScriptedAddonPlayMediator addons;
    addons.set = setOf({arrivalAfter("crowded", kSecond)});
    const auto fixture = sceneWith("arrivals-crowded", &addons);
    fixture->enter();
    REQUIRE(fixture->fillPool(0) > 0);
    const usize standing = fixture->bodies().size();
    std::vector<s32> refusedAt;
    for (s32 steps = 0; steps < kMostSteps && refusedAt.size() < 2; ++steps) {
        const usize before = addons.findings.size();
        fixture->play();
        if (addons.findings.size() > before) {
            refusedAt.push_back(steps);
        }
    }
    REQUIRE(refusedAt.size() == 2);
    CHECK(refusedAt.back() - refusedAt.front() >= kTicksBetweenTries - 1);
    CHECK(refusedAt.back() - refusedAt.front() <= kTicksBetweenTries + 1);
    CHECK(addons.findings == Findings{finding(AddonCode::RefusedPool, "crowded"),
                                      finding(AddonCode::RefusedPool, "crowded")});
    CHECK(addons.notes.empty());
    CHECK(fixture->bodies().size() == standing);
}

TEST_CASE("an arrival that the stage's ceiling has no room for is told and ends its entry",
          "[game][play-scene][arrivals]") {
    constexpr u32 kAllButTwo = 254;
    StageListEntry many = arrival("many");
    many.count = 3;
    many.limit = 5;
    LaneStage stage("arrivals-ceiling", setOf({many, arrival("few")}));
    for (u32 placed = 0; placed < kAllButTwo; ++placed) {
        stage.parts.console.countSpawn();
    }
    CHECK_FALSE(stage.step());
    CHECK(stage.addons.findings == Findings{finding(AddonCode::RefusedLimit, "many")});
    CHECK(lineOf(stage.step()) == "spawn enemy GRU 1 1 at 0 0 0 0 by 0 1 0");
    CHECK_FALSE(stage.step());
    CHECK(stage.addons.findings.size() == 1);
    CHECK(stage.addons.notes == Notes{note(Word::Placed, "few", 1, 1)});
}

TEST_CASE("three words of a report become codes and every other word goes to the log alone",
          "[game][play-scene][arrivals]") {
    struct Told {
        Word word = Word::Placed;
        std::optional<AddonCode> code = std::nullopt;
    };
    constexpr std::array kTold{Told{Word::Placed},
                               Told{Word::Travel, AddonCode::RefusedTravel},
                               Told{Word::Pool, AddonCode::RefusedPool},
                               Told{Word::Limit, AddonCode::RefusedLimit},
                               Told{Word::Lane},
                               Told{Word::Stage},
                               Told{Word::Form},
                               Told{Word::Bounds},
                               Told{Word::Name}};
    StageListEntry entry = arrival("told");
    entry.count = 4;
    LaneStage stage("arrivals-words", setOf({entry}));
    for (const Told& told : kTold) {
        CAPTURE(static_cast<s32>(told.word));
        stage.addons.findings.clear();
        stage.addons.notes.clear();
        stage.arrivals.open(&stage.addons);
        CHECK(lineOf(stage.step(told.word, 2)) == "spawn enemy GRU 1 4 at 0 0 0 0 by 0 0 0");
        if (told.code) {
            CHECK(stage.addons.findings == Findings{finding(*told.code, "told")});
            CHECK(stage.addons.notes.empty());
        } else {
            CHECK(stage.addons.findings.empty());
            CHECK(stage.addons.notes == Notes{note(told.word, "told", 2, 4)});
        }
    }
}

TEST_CASE("a turn that got no report of its own is dropped, and a report of another is left",
          "[game][play-scene][arrivals]") {
    LaneStage stage("arrivals-unread", setOf({arrival("first"), arrival("second")}));
    REQUIRE(stage.arrivals.offerLine());
    const Reports others{{.word = Word::Placed, .count = 1, .origin = {.addon = 5}}};
    Reports reports = others;
    stage.arrivals.settleStep(reports, 1 / kTicksASecond);
    CHECK(reports == others);
    CHECK(stage.addons.notes == Notes{note(Word::Form, "first", 0, 1)});
    REQUIRE(stage.arrivals.offerLine());
    reports.clear();
    stage.arrivals.settleStep(reports, 1 / kTicksASecond);
    CHECK(stage.addons.notes.back() == note(Word::Form, "second", 0, 1));
    CHECK_FALSE(stage.step());
    CHECK(stage.addons.notes.size() == 2);
}

TEST_CASE("an arrival that no line can say drops its turn and leaves the next one to go",
          "[game][play-scene][arrivals]") {
    constexpr u8 kNoSuchTier = 9;
    StageListEntry unsaid = arrival("unsaid");
    unsaid.tier = kNoSuchTier;
    unsaid.count = 3;
    LaneStage stage("arrivals-unsaid", setOf({unsaid, arrival("said")}));
    CHECK_FALSE(stage.step());
    CHECK(stage.addons.notes == Notes{note(Word::Bounds, "unsaid", 0, 3)});
    CHECK(lineOf(stage.step()) == "spawn enemy GRU 1 1 at 0 0 0 0 by 0 1 0");
}

TEST_CASE("an arrival asks for as many things as its line says and not as its entry does",
          "[game][play-scene][arrivals]") {
    StageListEntry plate = arrival("plate", PlaySetBuilder::kFloor);
    plate.count = 7;
    LaneStage stage("arrivals-plate", setOf({plate}));
    CHECK(lineOf(stage.step()) == "spawn object FLOOR TEST at 0 0 0 0 by 0 0 0");
    CHECK(stage.addons.notes == Notes{note(Word::Placed, "plate", 1, 1)});
}

TEST_CASE("an arrival waits while nobody is in the party and speaks for its lowest seat",
          "[game][play-scene][arrivals]") {
    LaneStage stage("arrivals-seats", setOf({arrival("first"), arrival("second")}), 0);
    CHECK_FALSE(stage.step());
    stage.parts.add(3);
    stage.parts.add(1);
    stage.parts.add(2);
    const auto first = stage.step();
    REQUIRE(first);
    CHECK(first->line == "spawn enemy GRU 1 1 at 0 0 0 0 by 0 0 0");
    CHECK(first->seat == 1);
    stage.parts.party.cull(1);
    const auto second = stage.step();
    REQUIRE(second);
    CHECK(second->seat == 2);
}

TEST_CASE("an arrival counts only the players who are still in the party",
          "[game][play-scene][arrivals]") {
    StageListEntry forTwo = arrival("for-two");
    forTwo.players = {.least = 2, .most = 4};
    LaneStage both("arrivals-two", setOf({forTwo}), 2);
    CHECK(both.step());
    LaneStage alone("arrivals-one", setOf({forTwo}), 2);
    alone.parts.party.cull(1);
    CHECK_FALSE(alone.step());
}

TEST_CASE("nothing arrives while the party leaves and from the fall of a boss on",
          "[game][play-scene][arrivals]") {
    LaneStage stage("arrivals-held", setOf({arrival("held")}));
    stage.parts.travel.requestTravel({}, nullptr);
    CHECK_FALSE(stage.step());
    stage.parts.travel.clearRequest();
    SECTION("the leaving is over") {
        CHECK(stage.step());
    }
    SECTION("a boss has fallen") {
        stage.parts.combat.bossFallen({0, 0, 0});
        REQUIRE(stage.parts.combat.bossSequence().fallen());
        for (s32 steps = 0; steps < 5; ++steps) {
            CHECK_FALSE(stage.step());
        }
        CHECK(stage.addons.notes.empty());
        CHECK(stage.addons.findings.empty());
    }
}

TEST_CASE("arrivals take thirty of any sixty simulated ticks, also while the clock rests",
          "[game][play-scene][arrivals]") {
    constexpr s32 kShare = 30;
    constexpr s32 kWindow = 60;
    constexpr usize kDue = 40;
    std::vector<StageListEntry> due;
    for (usize number = 0; number < kDue; ++number) {
        due.push_back(arrival("due-" + std::to_string(number)));
    }
    const s32 ticks = GENERATE(1, 4);
    CAPTURE(ticks);
    LaneStage stage("arrivals-share", setOf(due));
    std::vector<s32> linesAt;
    for (s32 tick = 0; linesAt.size() < kDue && tick < 4 * kWindow; tick += ticks) {
        if (stage.step(Word::Placed, 1, ticks)) {
            linesAt.push_back(tick);
        }
    }
    REQUIRE(linesAt.size() == kDue);
    const s32 firstBeyondTheShare = linesAt.at(static_cast<usize>(kShare));
    CHECK(firstBeyondTheShare == (ticks == 1 ? kWindow : kShare * ticks));
    CHECK(linesAt.at(static_cast<usize>(kShare) - 1) == (kShare - 1) * ticks);
}

} // namespace
