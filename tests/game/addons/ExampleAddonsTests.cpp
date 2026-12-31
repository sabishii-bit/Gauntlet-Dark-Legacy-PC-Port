#include <algorithm>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/platform/Paths.h"

#include "AcceptedAddonAdapter.h"
#include "RecordedVerbRun.h"
#include "TestSupport.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/FindingLineBuilder.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/AddonPlaySetBuilder.h"
#include "game/addons/play/PaletteLineBuilder.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayableAddonBuilder.h"
#include "game/addons/play/StageScheduleBuilder.h"
#include "game/addons/stage/RoomPresetConfigDecorator.h"
#include "game/config/GameConfig.h"
#include "game/enemies/Enemies.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/ScriptedAddonPlayMediator.h"

using namespace gdl;
using namespace gdl::game;

namespace {

using Names = std::vector<std::string>;

constexpr s32 kTicksOfASecond = 60;
constexpr s32 kTicksAfterTheLastTurn = 120;

struct ExampleVerdict {
    std::optional<AcceptedAddon> accepted;
    Names complaints;
};

struct PackedExample {
    ExampleVerdict verdict;
    std::vector<u8> bytes;
};

std::filesystem::path folderOf(std::string_view example) {
    return std::filesystem::path(GDL_TEST_EXAMPLES_DIR) / example;
}

Names namesIn(const std::filesystem::path& folder) {
    Names names;
    std::ranges::transform(std::filesystem::directory_iterator(folder), std::back_inserter(names),
                           [](const std::filesystem::directory_entry& entry) {
                               return paths::utf8(entry.path().filename());
                           });
    std::ranges::sort(names);
    return names;
}

Names everyExample() {
    Names examples = namesIn(GDL_TEST_EXAMPLES_DIR);
    REQUIRE_FALSE(examples.empty());
    return examples;
}

ExampleVerdict verdictOf(AddonVerbCommand& command, std::vector<std::string> arguments) {
    AddonVerbRequest request;
    request.arguments = std::move(arguments);
    const auto judged = FileNameTextAdapter::fromBytes(request.arguments.front());
    FindingListBuilder findings(judged);
    ExampleVerdict verdict{.accepted = test::AcceptedAddonAdapter::fromOutcome(
                               command.perform(request, judged, findings)),
                           .complaints = {}};
    for (const Finding& finding : findings.build()) {
        if (finding.severity() != AddonCodeSeverity::Note) {
            verdict.complaints.push_back(FindingLineBuilder::build(finding));
        }
    }
    return verdict;
}

ExampleVerdict checked(const std::filesystem::path& folderOrPackage) {
    AddonCheckCommand check{GDL_VERSION};
    return verdictOf(check, {paths::utf8(folderOrPackage)});
}

PackedExample packed(std::string_view example, const std::filesystem::path& package) {
    AddonPackCommand pack(GDL_VERSION, test::noInstallation());
    ExampleVerdict verdict =
        verdictOf(pack, {paths::utf8(folderOf(example)), paths::utf8(package)});
    REQUIRE(verdict.accepted.has_value());
    return {.verdict = std::move(verdict), .bytes = readFile(package)};
}

std::shared_ptr<const PlayableAddon> typedFormOf(std::string_view example) {
    const test::HostileFolderBuilder place("example-addon");
    const PackedExample package = packed(example, place.path() / "example.gwad");
    PackageMemoryAdapter source(package.bytes);
    PlayableReading reading = PlayableAddonBuilder::build(
        source, PackageIdTextAdapter::fromText(package.verdict.accepted.value().package).value(),
        GDL_VERSION, AddonOrigin::Folder);
    REQUIRE(reading.addon.has_value());
    return std::make_shared<const PlayableAddon>(std::move(reading.addon).value());
}

std::string settingsIn(const GameConfig& config) {
    std::string record;
    const auto add = [&record](std::string_view field, std::string_view value) {
        record.append(field).append(" ").append(value).append("\n");
    };
    const auto addSwitch = [&add](std::string_view field, bool on) {
        add(field, on ? "true" : "false");
    };
    add("difficulty", config.difficulty.level);
    add("camera", KnownWordFlyweight::kCameras.at(config.multiplayer.soloCamera ? 1 : 0));
    add("friendly-fire", MultiplayerConfig::kNames.at(static_cast<usize>(config.multiplayer.mode)));
    addSwitch("auto-melee", config.combat.autoMelee);
    addSwitch("auto-activate", config.combat.autoActivateItems);
    addSwitch("expanded-shop", config.game.expandedShop);
    addSwitch("auto-aim", config.combat.autoAim);
    return record;
}

s32 ticksUntilTheLastTurn(const StageSchedule& stage) {
    s32 last = 0;
    for (const StageArrival& arrival : stage.arrivals) {
        last = std::max(last, arrival.entry.after +
                                  arrival.entry.every.value_or(0) * (arrival.entry.limit - 1));
    }
    constexpr auto kNumbersOfASecond = static_cast<s32>(PackageLimits::kDecimalScale);
    return static_cast<s32>(static_cast<s64>(last) * kTicksOfASecond / kNumbersOfASecond);
}

std::string lineOf(const StageArrival& arrival, u16 serial) {
    const PackageManifest& manifest = arrival.addon->package->manifest;
    const std::optional<PlacementLine> line = PaletteLineBuilder::build(
        manifest.palette.at(arrival.entry.paletteEntry), manifest, arrival.entry,
        {.addon = arrival.place, .source = arrival.source, .serial = serial});
    REQUIRE(line.has_value());
    return PlacementLineTextBuilder::build(*line).value();
}

class StageListRecorder {
public:
    StageListRecorder(std::shared_ptr<const AddonPlaySet> set, std::string_view level)
        : m_stage(StageScheduleBuilder::build(*set, std::format("base:{}", level))),
          m_root(test::SyntheticStageBuilder("example-stage-list", level)
                     .everything()
                     .realm()
                     .root()) {
        m_addons.set = std::move(set);
        m_listed = open(level, &m_addons);
        m_typed = open(level, nullptr);
    }

    void playToTheEnd() {
        const s32 ticks =
            PlayScene::kSpawnTicks + ticksUntilTheLastTurn(m_stage) + kTicksAfterTheLastTurn;
        for (s32 tick = 0; tick < ticks; ++tick) {
            playTick();
        }
        CHECK(m_addons.findings.empty());
        CHECK(m_typed->bodies() == m_listed->bodies());
        CHECK(m_typed->digest() == m_listed->digest());
    }

    usize listedArrivals() const { return m_stage.arrivals.size(); }
    const std::string& record() const { return m_record; }

private:
    std::unique_ptr<test::StepFixture> open(std::string_view level, AddonPlayMediator* addons) {
        test::StepFixture::Options options{.play = test::FixturePlay::Offline,
                                           .stage = std::string(level)};
        options.links.addons = addons;
        return std::make_unique<test::StepFixture>(m_root, options);
    }

    void playTick() {
        const usize told = m_addons.notes.size();
        CHECK(m_listed->play().empty());
        test::StepFixture::Turn turn;
        std::vector<PlacementReport> reports;
        for (usize index = told; index < m_addons.notes.size(); ++index) {
            const PlacementNote& note = m_addons.notes.at(index);
            const StageArrival& arrival = arrivalNamed(note.entry);
            const u16 serial = m_turns[note.entry]++;
            turn.lines.push_back({.seat = 0, .line = lineOf(arrival, serial)});
            reports.push_back(
                {.word = note.word,
                 .count = note.placed,
                 .origin = {.addon = arrival.place, .source = arrival.source, .serial = serial}});
            CHECK(note.word == PlacementWord::Placed);
            m_record += std::format("{}\nplaced {} of {} by {}\n", turn.lines.back().line,
                                    note.placed, note.asked, note.entry);
        }
        CHECK(m_typed->play(turn).empty());
        CHECK(m_typed->reports() == reports);
    }

    const StageArrival& arrivalNamed(std::string_view entry) const {
        const auto found =
            std::ranges::find_if(m_stage.arrivals, [entry](const StageArrival& arrival) {
                return arrival.entry.id.text() == entry;
            });
        REQUIRE(found != m_stage.arrivals.end());
        return *found;
    }

    StageSchedule m_stage;
    std::filesystem::path m_root;
    test::ScriptedAddonPlayMediator m_addons;
    std::unique_ptr<test::StepFixture> m_listed;
    std::unique_ptr<test::StepFixture> m_typed;
    std::map<std::string, u16> m_turns;
    std::string m_record;
};

std::vector<s32> newcomersOf(test::StepFixture& stage, const std::string& line) {
    const Enemies& enemies = stage.scene().enemies();
    std::vector<u64> instances;
    instances.reserve(static_cast<usize>(enemies.most()));
    for (s32 id = 0; id < enemies.most(); ++id) {
        instances.push_back(enemies.instanceOf(id));
    }
    test::StepFixture::Turn turn;
    turn.lines.push_back({.seat = 0, .line = line});
    CHECK(stage.play(turn).empty());
    std::vector<s32> newcomers;
    for (s32 id = 0; id < enemies.most(); ++id) {
        if (enemies.alive(id) && enemies.instanceOf(id) != instances.at(static_cast<usize>(id))) {
            newcomers.push_back(id);
        }
    }
    return newcomers;
}

bool standsClearOfThings(const PlayScene& scene, const Vec3& spot, f32 radius) {
    return std::ranges::none_of(scene.fixtures().obstacles(),
                                [&spot, radius](const Obstacle& thing) {
                                    return thing.solid && thing.pushOut(spot, radius) != spot;
                                });
}

bool standsClearOfWalls(const PlayScene& scene, const Vec3& front, const Vec3& spot, f32 radius) {
    constexpr f32 kWallHeight = 2.0f;
    constexpr f32 kUnmoved = 0.01f;
    const f32 height = spot.y + kWallHeight;
    const Vec3 held = scene.world()->collision().sweepWalls(front, spot, radius, height, height);
    return glm::length(held - spot) < kUnmoved;
}

} // namespace

TEST_CASE("the check accepts every example without an error or a warning", "[addons][examples]") {
    for (const std::string& example : everyExample()) {
        CAPTURE(example);
        const ExampleVerdict verdict = checked(folderOf(example));
        CAPTURE(verdict.complaints);
        CHECK(verdict.complaints.empty());
        REQUIRE(verdict.accepted.has_value());
        CHECK(verdict.accepted->addon == example);
    }
}

TEST_CASE("every example is packed twice into the same bytes, which the full intake accepts",
          "[addons][examples]") {
    for (const std::string& example : everyExample()) {
        CAPTURE(example);
        const test::HostileFolderBuilder place("example-addon");
        const PackedExample first = packed(example, place.path() / "first.gwad");
        const PackedExample second = packed(example, place.path() / "second.gwad");
        CAPTURE(first.verdict.complaints);
        CHECK(first.verdict.complaints.empty());
        CHECK_FALSE(first.bytes.empty());
        CHECK(first.bytes == second.bytes);

        const ExampleVerdict verdict = checked(place.path() / "first.gwad");
        CAPTURE(verdict.complaints);
        CHECK(verdict.complaints.empty());
        REQUIRE(verdict.accepted.has_value());
        CHECK(verdict.accepted->package == first.verdict.accepted.value().package);
        CHECK(verdict.accepted->packageClass == AddonWord::Shared);
    }
}

TEST_CASE("every example has one record of what it does, and every record has its example",
          "[addons][examples]") {
    Names recorded = namesIn(GDL_TEST_GOLDEN_DIR);
    for (std::string& name : recorded) {
        name.erase(std::ranges::find(name, '.'), name.end());
    }
    CHECK(recorded == everyExample());
}

TEST_CASE("no file or folder of an example has a name that begins with a dot",
          "[addons][examples]") {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(GDL_TEST_EXAMPLES_DIR)) {
        CAPTURE(paths::utf8(entry.path()));
        CHECK_FALSE(paths::utf8(entry.path().filename()).starts_with('.'));
    }
}

TEST_CASE("the example of a room preset gives a player's own game the settings of its record",
          "[addons][examples][room-preset]") {
    const std::vector addons{typedFormOf("friendly-brawl")};
    const PlaySetVerdict inPlay = AddonPlaySetBuilder::build(addons);
    CHECK(inPlay.findings.empty());
    REQUIRE(inPlay.set != nullptr);
    const GameConfig config = RoomPresetConfigDecorator::decorate(GameConfig{}, inPlay.set->preset);
    CHECK(settingsIn(config) ==
          readTextFile(std::filesystem::path(GDL_TEST_GOLDEN_DIR) / "friendly-brawl.settings.txt"));
}

TEST_CASE("the example of a stage list places the lines of its record in the stage that it names",
          "[addons][examples][stage-list][step-fixture]") {
    const std::vector addons{typedFormOf("ambush")};
    const PlaySetVerdict inPlay = AddonPlaySetBuilder::build(addons);
    CHECK(inPlay.findings.empty());
    REQUIRE(addons.front()->stageLists.size() == 1);
    const std::vector<ListedStage>& stages = addons.front()->stageLists.front().stages;
    REQUIRE(stages.size() == 1);
    StageListRecorder recorder(inPlay.set, stages.front().level);
    REQUIRE(recorder.listedArrivals() == stages.front().entries.size());
    recorder.playToTheEnd();
    CHECK(recorder.record() ==
          readTextFile(std::filesystem::path(GDL_TEST_GOLDEN_DIR) / "ambush.commands.txt"));
}

TEST_CASE("each walker of the example of a stage list arrives on open ground in the real stage",
          "[addons][examples][stage-list][step-fixture][assets]") {
    const std::vector addons{typedFormOf("ambush")};
    const PlaySetVerdict inPlay = AddonPlaySetBuilder::build(addons);
    REQUIRE(inPlay.set != nullptr);
    const std::string level = addons.front()->stageLists.front().stages.front().level;
    const std::filesystem::path root =
        test::assetOrSkip(std::format("LEVELS/LEVEL{}/WORLDS.PS2", level))
            .parent_path()
            .parent_path()
            .parent_path();
    const StageSchedule schedule =
        StageScheduleBuilder::build(*inPlay.set, std::format("base:{}", level));
    REQUIRE_FALSE(schedule.arrivals.empty());
    for (const StageArrival& arrival : schedule.arrivals) {
        CAPTURE(arrival.entry.id.text());
        test::StepFixture stage(root, {.play = test::FixturePlay::Offline, .stage = level});
        stage.enter();
        const std::vector<s32> walkers = newcomersOf(stage, lineOf(arrival, 0));
        REQUIRE(walkers.size() == static_cast<usize>(arrival.entry.count));
        const Enemies& enemies = stage.scene().enemies();
        const Vec3 front = enemies.presentation(walkers.front()).value().position;
        for (const s32 walker : walkers) {
            const Vec3 spot = enemies.presentation(walker).value().position;
            CAPTURE(spot.x, spot.y, spot.z);
            CHECK(standsClearOfThings(stage.scene(), spot, enemies.radiusOf(walker)));
            CHECK(standsClearOfWalls(stage.scene(), front, spot, enemies.radiusOf(walker)));
        }
    }
}
