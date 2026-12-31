#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/assets/ItemArchive.h"
#include "engine/assets/TextureSet.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "LogCapture.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PaletteWarmCommand.h"
#include "game/addons/play/PaletteWarmStrategy.h"
#include "game/addons/play/StageScheduleBuilder.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelCatalog.h"
#include "game/level/TowerAccess.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PaletteWarmAdapter.h"
#include "game/scenes/PlacementStageFixture.h"
#include "game/scenes/play/PlayMementoOriginator.h"
#include "game/scenes/play/PlayOpponentFacade.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/scenes/play/PlayShopFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::PlacementStageFixture;
using Play = PlayOutputFacade::ConsolePlay;
using Digest = NativeStateDigest::Digest;

constexpr std::string_view kWalkPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";

struct Listed {
    std::string_view name;
    std::string_view kind;
    std::string_view reference;
    std::string_view lender;
    bool named = true;
    WarmAnswer answer = WarmAnswer::Ready;
};

constexpr std::array kListed{
    Listed{"walker", "enemy", "enemies#GRU", ""},
    Listed{"singer", "enemy", "enemies#GRU", "G1"},
    Listed{"mute", "enemy", "enemies#GRU", "E1"},
    Listed{"tag", "enemy", "enemies#IT", ""},
    Listed{"stranger", "enemy", "enemies#GRUNT", "", false, WarmAnswer::NoName},
    Listed{"lost", "enemy", "enemies#GRU", "Z9", false, WarmAnswer::NoName},
    Listed{"artless", "enemy", "enemies#DEM", "", true, WarmAnswer::LoadFailed},
    Listed{"bell", "item", "items#BELL", ""},
    Listed{"relic", "item", "items#LOST_RELIC", "", false, WarmAnswer::NoName},
    Listed{"hive", "generator", "generators#GRU", ""},
    Listed{"choir", "generator", "generators#GRU", "G1"},
    Listed{"shrine", "generator", "generators#SPECIAL", "E1"},
    Listed{"pit", "generator", "generators#SPECIAL", "F1", true, WarmAnswer::LoadFailed},
    Listed{"mill", "generator", "generators#SPECIAL", "G1", false, WarmAnswer::NoName},
    Listed{"nest", "generator", "generators#SPECIAL", "", false, WarmAnswer::NoName},
    Listed{"giant", "great-one", "great-ones#GOLEM", "G1"},
    Listed{"naked", "great-one", "great-ones#GOLEM", "", true, WarmAnswer::LoadFailed},
    Listed{"captain", "great-one", "great-ones#GENERAL", "G1"},
    Listed{"lion", "great-one", "great-ones#GARGOYLE_LION", ""},
    Listed{"snake", "great-one", "great-ones#GARGOYLE_SERP", "", true, WarmAnswer::LoadFailed},
    Listed{"exile", "great-one", "great-ones#GARGOYLE_LION", "Z9", false, WarmAnswer::NoName},
    Listed{"spire", "great-one", "great-ones#GOLEM", "TOWER", true, WarmAnswer::LoadFailed},
    Listed{"statue", "object", "objects#BODY", "G1"},
    Listed{"ghost", "object", "objects#NOBODY", "G1", false, WarmAnswer::NoName},
    Listed{"ruin", "object", "objects#BODY", "E1", true, WarmAnswer::LoadFailed},
    Listed{"island", "object", "objects#BODY", "Z9", false, WarmAnswer::NoName},
};

const PackageManifest& manifest() {
    static const PackageManifest kRead = [] {
        std::string palette = "[";
        for (const Listed& listed : kListed) {
            palette += std::format(R"({}{{"name":"{}","kind":"{}","ref":"base:{}")",
                                   palette.size() > 1 ? "," : "", listed.name, listed.kind,
                                   listed.reference);
            palette += listed.lender.empty()
                           ? std::string("}")
                           : std::format(R"(,"lender":"base:{}"}})", listed.lender);
        }
        const test::ManifestReading reading = test::BuiltManifestFacade::read(
            test::SampleTextFlyweight::changed(test::SampleTextFlyweight::kWalk, kWalkPalette,
                                               palette + "]"),
            test::GameTablesFactory::create());
        REQUIRE(reading.refusal == std::nullopt);
        REQUIRE(reading.manifest.paletteCount == kListed.size());
        return reading.manifest;
    }();
    return kRead;
}

usize placeOf(std::string_view name) {
    const auto place = static_cast<usize>(
        std::ranges::distance(kListed.begin(), std::ranges::find(kListed, name, &Listed::name)));
    REQUIRE(place < kListed.size());
    return place;
}

const PaletteEntry& entryOf(std::string_view name) {
    return manifest().palette.at(placeOf(name));
}

class WarmStage {
public:
    explicit WarmStage(std::string_view scratchName, s32 realm = 0) : m_placing(scratchName) {
        test::PlayFixture& parts = m_placing.parts;
        const GameServices& services = parts.session.services();
        LevelRef level = parts.world.ref();
        level.realmId = realm;
        REQUIRE(parts.world.load(m_device, services.unpackedRoot, level));
        parts.session.connect(&parts.world, &m_device);
        parts.party.connectLevel(&parts.world, &m_device);
        parts.combat.connectLevel(&parts.world, &m_device);
        parts.console.connectLevel(&parts.world, &m_device);
        parts.combat.prepareArena(m_device, parts.world, services, 1);
        m_originator.connectLevel(&parts.world, &m_device);
        m_placing.seat(0, {0, 0, 0}, 0);
    }

    bool names(std::string_view name) { return adapter.names(entryOf(name), manifest()); }
    WarmAnswer warm(std::string_view name) { return adapter.warm(entryOf(name), manifest()); }

    std::string say(std::string_view line) {
        const ConsoleAction action{.seat = 0, .line = std::string(line)};
        REQUIRE(action.valid());
        return m_stage.apply(action);
    }

    Digest digest() {
        const auto digest = m_originator.nativeAgreementDigest();
        REQUIRE(digest);
        return *digest;
    }

    PlayMemento saved() const {
        PlayMemento memento;
        REQUIRE(m_originator.saveLocal(memento));
        return memento;
    }
    bool restore(const PlayMemento& memento) { return m_originator.restoreLocal(memento); }

    const std::filesystem::path& root() const {
        return m_placing.parts.session.services().unpackedRoot;
    }
    PaletteWarmAdapter adapterOver(LevelOpponents& opponents) {
        return {m_stage, m_placing.parts.console, PlayOpponentFacade(opponents)};
    }
    u32 texturesCreated() const { return m_device.texturesCreated; }
    u32 consoleSpawns() const { return m_placing.parts.console.consoleSpawns(); }

private:
    test::FakeRenderDevice m_device;
    PlacementStageFixture m_placing;
    TextureSet m_textures;
    PlayShopFacade m_shop{m_placing.parts.session, m_placing.parts.party, m_placing.parts.output};
    PlayMementoOriginator m_originator{m_placing.parts.audio,
                                       m_textures,
                                       m_placing.parts.session,
                                       m_placing.parts.party,
                                       m_placing.parts.combat,
                                       m_placing.parts.dialogue,
                                       m_placing.parts.travel,
                                       m_placing.parts.cameras,
                                       m_placing.parts.hudLayer,
                                       m_placing.parts.console,
                                       m_shop};
    ConsoleStageFacade m_stage = m_placing.stage(Play::Shared);

public:
    PaletteWarmAdapter adapter{m_stage, m_placing.parts.console,
                               m_placing.parts.combat.opponentFacade()};
};

std::unique_ptr<WarmStage> stageNamed(std::string_view scratchName, s32 realm = 0) {
    return std::make_unique<WarmStage>(scratchName, realm);
}

std::string infoWhile(const std::function<void()>& run) {
    log::setRoute(log::Route::ErrorStream);
    const std::string text = test::errorTextWhile(run);
    log::setRoute(log::Route::Split);
    return text;
}

struct TypedThing {
    std::string_view name;
    std::string_view line;
    std::string_view reply;
    s32 realm = 0;
};

TypedThing typedThing() {
    return GENERATE(TypedThing{"walker", "spawn enemy GRU 1 2", "Spawned 2 GRU at tier 1"},
                    TypedThing{"singer", "spawn enemy GRU 1 2 G1", "Spawned 2 GRU at tier 1"},
                    TypedThing{"tag", "spawn enemy IT", "Spawned 1 IT at tier 1"},
                    TypedThing{"giant", "spawn critter golem G1", "Spawned a golem"},
                    TypedThing{"lion", "spawn critter gargoyle lion", "Spawned a gargoyle"},
                    TypedThing{"statue", "spawn object BODY G1", "Stood BODY of G1"});
}

void describeBrood(const WarmStage& stage) {
    const std::filesystem::path temple = stage.root() / "LEVELS/LEVELE1";
    std::filesystem::create_directories(temple);
    writeTextFile(temple / "world.json",
                  std::format(R"({{"objects":[{{"name":"FLOOR","position":[0,0,0],"next":-1}}],
      "itemInfos":[{{"type":{},"name":"SPECIAL","radius":7,"height":9}}]}})",
                              ItemInfo::kGenerator));
    WorldLayout layout;
    REQUIRE(layout.load(temple));
    REQUIRE(layout.itemInfos().size() == 1);
}

void giveTempleVoices(const WarmStage& stage) {
    writeTextFile(stage.root() / "wdata/TEMPLE.json", R"({"realm":5,"prefix":"levelE",
      "levels":[{"name":"E1","audioIndex":0}],"audio":[{"bank":"LENT"}]})");
}

} // namespace

TEST_CASE("a palette name is known from the game's tables, the stage and the level that lends it",
          "[addons][palette-warm]") {
    const auto stage = stageNamed("palette-warm-names");
    const Digest before = stage->digest();
    const u32 textures = stage->texturesCreated();
    for (const Listed& listed : kListed) {
        CAPTURE(listed.name);
        CHECK(stage->names(listed.name) == listed.named);
    }
    CHECK(stage->texturesCreated() == textures);
    CHECK(stage->digest() == before);
}

TEST_CASE("each thing answers whether it is ready, has no such name or did not load",
          "[addons][palette-warm]") {
    const auto stage = stageNamed("palette-warm-answers");
    const Digest before = stage->digest();
    for (const Listed& listed : kListed) {
        CAPTURE(listed.name);
        CHECK(stage->warm(listed.name) == listed.answer);
        CHECK(stage->digest() == before);
    }
    CHECK(stage->consoleSpawns() == 0);
}

TEST_CASE("a line finds all that was loaded ahead and leaves the stage as a line without that",
          "[addons][palette-warm]") {
    const TypedThing typed = typedThing();
    CAPTURE(typed.name);
    const auto warmed = stageNamed("palette-warm-ahead");
    const auto plain = stageNamed("palette-warm-plain");
    REQUIRE(warmed->digest() == plain->digest());
    REQUIRE(warmed->names(typed.name));
    REQUIRE(warmed->warm(typed.name) == WarmAnswer::Ready);
    CHECK(warmed->digest() == plain->digest());

    const u32 textures = warmed->texturesCreated();
    const Digest untouched = plain->digest();
    std::filesystem::remove_all(warmed->root());
    const std::string reply = plain->say(typed.line);
    CHECK(reply.starts_with(typed.reply));
    CHECK(warmed->say(typed.line) == reply);
    CHECK(warmed->texturesCreated() == textures);
    CHECK(warmed->digest() == plain->digest());
    CHECK(plain->digest() != untouched);
}

TEST_CASE("a generator loaded ahead stands as one that was not, with the files of its art gone",
          "[addons][palette-warm]") {
    const TypedThing typed = GENERATE(
        TypedThing{"hive", "spawn generator GRU 2", "Stood a tier 2 GRU generator"},
        TypedThing{"choir", "spawn generator GRU 2 G1", "Stood a tier 2 GRU generator"},
        TypedThing{"shrine", "spawn generator SPECIAL E1", "Stood a tier"},
        TypedThing{"nest", "spawn generator SPECIAL", "Stood a tier", TowerAccess::kTempleWorld});
    const bool described = GENERATE(false, true);
    const bool voiced = GENERATE(false, true);
    CAPTURE(typed.name, described, voiced);
    const auto warmed = stageNamed("palette-warm-brood-ahead", typed.realm);
    const auto plain = stageNamed("palette-warm-brood-plain", typed.realm);
    for (const WarmStage* const stage : {warmed.get(), plain.get()}) {
        if (described) {
            describeBrood(*stage);
        }
        if (voiced) {
            giveTempleVoices(*stage);
        }
    }
    REQUIRE(warmed->names(typed.name));
    REQUIRE(warmed->warm(typed.name) == WarmAnswer::Ready);
    CHECK(warmed->digest() == plain->digest());
    std::filesystem::remove_all(warmed->root());
    const std::string reply = plain->say(typed.line);
    CHECK(reply.starts_with(typed.reply));
    CHECK(warmed->say(typed.line) == reply);
    CHECK(warmed->digest() == plain->digest());
}

TEST_CASE("a mixed brood without a lender is the brood of the stage's own realm",
          "[addons][palette-warm]") {
    struct RealmBrood {
        s32 realm = 0;
        WarmAnswer answer = WarmAnswer::NoName;
    };
    const RealmBrood brood = GENERATE(
        RealmBrood{0, WarmAnswer::NoName}, RealmBrood{TowerAccess::kTempleWorld, WarmAnswer::Ready},
        RealmBrood{TowerAccess::kUnderworldWorld, WarmAnswer::LoadFailed});
    CAPTURE(brood.realm);
    const auto stage = stageNamed("palette-warm-own-brood", brood.realm);
    const Digest before = stage->digest();
    CHECK(stage->names("nest") == (brood.answer != WarmAnswer::NoName));
    CHECK(stage->warm("nest") == brood.answer);
    CHECK(stage->digest() == before);
}

TEST_CASE("a rewind over the line of a thing loaded ahead comes back to the same stage",
          "[addons][palette-warm][local-rewind]") {
    const TypedThing typed = typedThing();
    CAPTURE(typed.name);
    const auto stage = stageNamed("palette-warm-rewind");
    const PlayMemento unwarmed = stage->saved();
    REQUIRE(stage->warm(typed.name) == WarmAnswer::Ready);
    const Digest before = stage->digest();
    const PlayMemento saved = stage->saved();
    const std::string reply = stage->say(typed.line);
    const Digest after = stage->digest();
    const u32 textures = stage->texturesCreated();
    REQUIRE(after != before);

    for (const PlayMemento* const memento : {&saved, &unwarmed}) {
        REQUIRE(stage->restore(*memento));
        CHECK(stage->digest() == before);
        CHECK(stage->say(typed.line) == reply);
        CHECK(stage->digest() == after);
        CHECK(stage->texturesCreated() == textures);
    }
}

TEST_CASE("damaged or missing art is a failed load and never ends the opening of a stage",
          "[addons][palette-warm]") {
    enum class Damage { Halved, Emptied, Removed };
    struct DamagedFile {
        std::string_view name;
        std::string_view file;
        WarmAnswer halved = WarmAnswer::LoadFailed;
    };
    const DamagedFile damaged =
        GENERATE(DamagedFile{"walker", "MONSTERS/GRU/objects.ngc"},
                 DamagedFile{"walker", "MONSTERS/GRU/textures.ngc", WarmAnswer::Ready},
                 DamagedFile{"hive", "MONSTERS/GRU/objects.ngc"},
                 DamagedFile{"giant", "MONSTERS/GOLEM/LEVELG/textures.ngc"},
                 DamagedFile{"giant", "critter/GOLEM.json"},
                 DamagedFile{"shrine", "ITEMS/LEVELE/objects.ngc"},
                 DamagedFile{"statue", "LEVELS/LEVELG1/objects.ngc"},
                 DamagedFile{"statue", "LEVELS/LEVELG1/textures.ngc"},
                 DamagedFile{"statue", "LEVELS/LEVELG1/world.json"});
    const Damage damage = GENERATE(Damage::Halved, Damage::Emptied, Damage::Removed);
    CAPTURE(damaged.name, damaged.file, static_cast<int>(damage));
    const auto stage = stageNamed("palette-warm-damage");
    const std::filesystem::path file = stage->root() / damaged.file;
    REQUIRE(std::filesystem::exists(file));
    if (damage == Damage::Removed) {
        std::filesystem::remove(file);
    } else {
        std::filesystem::resize_file(
            file, damage == Damage::Halved ? std::filesystem::file_size(file) / 2 : 0);
    }
    const Digest before = stage->digest();
    CHECK(stage->names(damaged.name));
    CHECK(stage->warm(damaged.name) ==
          (damage == Damage::Halved ? damaged.halved : WarmAnswer::LoadFailed));
    CHECK(stage->digest() == before);
    CHECK(stage->warm("lion") == WarmAnswer::Ready);
}

TEST_CASE("an archive that ends its reading with an error is a failed load of its own thing alone",
          "[addons][palette-warm]") {
    const auto stage = stageNamed("palette-warm-error");
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.enemies().open(device, stage->root(), nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().setArchiveLoader([](s32 kind) -> std::unique_ptr<ItemArchive> {
        throw std::runtime_error(std::format("kind {} is cut", kind));
    }));
    PaletteWarmAdapter adapter = stage->adapterOver(opponents);
    WarmAnswer answer = WarmAnswer::Ready;
    const std::string told = test::errorTextWhile(
        [&] { REQUIRE_NOTHROW(answer = adapter.warm(entryOf("walker"), manifest())); });
    CHECK(answer == WarmAnswer::LoadFailed);
    CHECK(told.contains(
        std::format("GRU could not be loaded ahead for an add-on: kind {} is cut", kGruntKind)));
    CHECK(adapter.warm(entryOf("bell"), manifest()) == WarmAnswer::Ready);
}

TEST_CASE("a level without voices, or with a damaged bank, still lends its name to a thing",
          "[addons][palette-warm]") {
    const bool removed = GENERATE(false, true);
    CAPTURE(removed);
    const auto stage = stageNamed("palette-warm-voices");
    const Digest before = stage->digest();
    const std::filesystem::path bank = stage->root() / "audio/LENT.VBK";
    REQUIRE(std::filesystem::exists(bank));
    if (removed) {
        std::filesystem::remove(bank);
    } else {
        std::filesystem::resize_file(bank, std::filesystem::file_size(bank) / 2);
    }
    CHECK(stage->warm("singer") == WarmAnswer::Ready);
    CHECK(stage->warm("choir") == WarmAnswer::Ready);
    CHECK(stage->warm("mute") == WarmAnswer::Ready);
    CHECK(stage->digest() == before);
    CHECK(infoWhile([&] { stage->adapter.logWarmed(); }).contains("voice banks 0;"));
}

TEST_CASE("one line of the log counts each thing once and tells the time",
          "[addons][palette-warm]") {
    const auto stage = stageNamed("palette-warm-log");
    CHECK(infoWhile([&] { stage->adapter.logWarmed(); })
              .contains("Level TEST: loaded ahead for add-ons: enemy kinds 0, great ones 0, "
                        "objects 0, voice banks 0; 0.0 ms"));
    const std::string silent = infoWhile([&] {
        for (const Listed& listed : kListed) {
            stage->warm(listed.name);
            stage->warm(listed.name);
        }
    });
    CHECK_FALSE(silent.contains("loaded ahead for add-ons:"));
    const std::string told = infoWhile([&] { stage->adapter.logWarmed(); });
    CHECK(told.contains("Level TEST: loaded ahead for add-ons: enemy kinds 6, great ones 3, "
                        "objects 1, voice banks 1; "));
    CHECK_FALSE(told.contains("; 0.0 ms"));
    CHECK(told.contains(" ms"));
    CHECK(std::ranges::count(told, '\n') == 1);
}

TEST_CASE("what is missing and what did not load are left out of an add-on's own list",
          "[addons][palette-warm]") {
    const auto stage = stageNamed("palette-warm-command");
    AcceptedPackage package;
    package.manifest = manifest();
    PlayableAddon addon;
    addon.addon = "evening-walk";
    addon.package = std::make_shared<const AcceptedPackage>(package);
    AddonPlaySet set;
    set.addons.push_back(std::make_shared<const PlayableAddon>(addon));
    std::vector<StagePaletteRow> rows;
    rows.reserve(kListed.size());
    std::vector<std::string> expected;
    for (usize entry = 0; entry < kListed.size(); ++entry) {
        rows.push_back({.addon = 0, .paletteEntry = static_cast<u8>(entry)});
    }
    for (const auto& [answer, code] :
         {std::pair{WarmAnswer::NoName, "name"}, std::pair{WarmAnswer::LoadFailed, "load"}}) {
        for (const Listed& listed : kListed) {
            if (listed.answer == answer) {
                expected.push_back(std::format("{} {}", code, listed.name));
            }
        }
    }
    const WarmedPalette palette =
        PaletteWarmCommand(set, "base:TEST", stage->adapter).execute(rows);
    std::vector<std::string> found;
    found.reserve(palette.findings.size());
    for (const PlayFinding& finding : palette.findings) {
        found.push_back(std::format("{} {}", finding.code == AddonCode::OpenName ? "name" : "load",
                                    finding.subject));
    }
    CHECK(found == expected);
    CHECK(palette.dropped.size() == expected.size());
}
