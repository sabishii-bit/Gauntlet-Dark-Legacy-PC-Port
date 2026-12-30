#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeRenderDevice.h"
#include "NativeStateSupport.h"
#include "TestSupport.h"
#include "fixtures/GreatOneArchives.h"
#include "game/critters/CombatantAssets.h"
#include "game/critters/CombatantKind.h"
#include "game/critters/Critters.h"
#include "game/level/NativeStateResources.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct GreatOne {
    CombatantKind kind = CombatantKind::Unknown;
    std::string_view form;
    char realm = 0;
};

constexpr GreatOne kGolem{.kind = CombatantKind::Golem, .form = {}};
constexpr GreatOne kIceGolem{.kind = CombatantKind::Golem, .form = {}, .realm = 'I'};
constexpr GreatOne kGeneral{.kind = CombatantKind::General, .form = {}};
constexpr GreatOne kIceGeneral{.kind = CombatantKind::General, .form = {}, .realm = 'I'};

std::filesystem::path greatOneRoot() {
    const auto root = test::scratchDirectory("critters-warm");
    test::writeGreatOneArchives(root);
    return root;
}

struct Population {
    test::FakeRenderDevice device;
    Critters critters;

    explicit Population(const std::filesystem::path& root) {
        critters.open(device, root, nullptr, {}, 'G');
    }

    NativeStateDigest::Digest digest() const {
        NativeStateResources resources;
        REQUIRE(critters.registerNativeResources(resources, "critters"));
        return test::liveDigest(critters, resources.resources());
    }

    bool warm(const GreatOne& one) { return critters.warm(one.kind, one.form, one.realm); }

    std::optional<s32> stand(const GreatOne& one) {
        switch (one.kind) {
        case CombatantKind::Golem: return critters.spawnGolem({3, 0, 4}, 0, one.realm);
        case CombatantKind::General: return critters.spawnGeneral({3, 0, 4}, 0, 0, one.realm);
        case CombatantKind::Gargoyle:
            return critters.spawnGargoyle({3, 0, 4}, 0, one.form, one.realm);
        default: return std::nullopt;
        }
    }

    void step(s32 ticks) {
        EnemyView player;
        player.player = 0;
        player.position = {5, 0, 18};
        for (s32 tick = 0; tick < ticks; ++tick) {
            critters.update(1, 1.0f / 60, std::array{player});
        }
    }
};

TEST_CASE("a great one loaded ahead stands as one that was not, and loads nothing more",
          "[game][critters][critters-warm]") {
    const auto one = GENERATE(
        GreatOne{CombatantKind::Golem, "", 0}, GreatOne{CombatantKind::Golem, "", 'I'},
        GreatOne{CombatantKind::General, "", 0}, GreatOne{CombatantKind::General, "", 'I'},
        GreatOne{CombatantKind::Gargoyle, "", 0}, GreatOne{CombatantKind::Gargoyle, "LION", 0},
        GreatOne{CombatantKind::Gargoyle, "EAGL", 'I'});
    CAPTURE(combatantKindName(one.kind), one.form, static_cast<s32>(one.realm));
    const auto root = greatOneRoot();
    const auto warmed = std::make_unique<Population>(root);
    const auto plain = std::make_unique<Population>(root);
    const auto untouched = plain->digest();
    REQUIRE(warmed->warm(one));
    const auto textures = warmed->device.texturesCreated;
    CHECK(textures > 0);
    REQUIRE(warmed->warm(one));
    CHECK(warmed->device.texturesCreated == textures);
    CHECK(warmed->critters.resources().empty());
    CHECK(warmed->critters.count() == 0);
    CHECK(warmed->digest() == untouched);

    warmed->step(7);
    plain->step(7);
    CHECK(warmed->digest() == plain->digest());
    REQUIRE(warmed->stand(one) == 0);
    REQUIRE(plain->stand(one) == 0);
    CHECK(warmed->device.texturesCreated == textures);
    CHECK(plain->device.texturesCreated == textures);
    CHECK(warmed->critters.resources().size() == 1);
    CHECK(warmed->digest() == plain->digest());
    CHECK(warmed->digest() != untouched);
    warmed->step(40);
    plain->step(40);
    CHECK(warmed->digest() == plain->digest());
}

TEST_CASE("loading ahead while a great one stands leaves its texture clock and what was saved",
          "[game][critters][critters-warm][local-rewind]") {
    const auto population = std::make_unique<Population>(greatOneRoot());
    auto& critters = population->critters;
    REQUIRE(population->stand(kGeneral) == 0);
    population->step(25);
    const auto standing = population->digest();
    const auto clock = critters.resources().front()->textures.clock();
    const auto saved = std::make_unique<Critters::LocalSnapshot>();
    REQUIRE(critters.saveLocal(*saved));

    REQUIRE(population->warm(kGeneral));
    REQUIRE(population->warm(kGolem));
    CHECK(critters.resources().size() == 1);
    CHECK(critters.resources().front()->textures.clock() == clock);
    CHECK(population->digest() == standing);

    REQUIRE(population->stand(kGolem) == 1);
    population->step(9);
    const auto both = population->digest();
    CHECK(both != standing);
    REQUIRE(critters.restoreLocal(*saved));
    CHECK(population->digest() == standing);
    REQUIRE(population->stand(kGolem) == 1);
    population->step(9);
    CHECK(population->digest() == both);
}

TEST_CASE("a costume loaded ahead serves the realm it was loaded for alone",
          "[game][critters][critters-warm]") {
    const auto population = std::make_unique<Population>(greatOneRoot());
    REQUIRE(population->warm(kIceGeneral));
    const auto textures = population->device.texturesCreated;
    REQUIRE(population->stand(kGeneral) == 0);
    CHECK(population->device.texturesCreated > textures);
    const auto both = population->device.texturesCreated;
    REQUIRE(population->stand(kIceGeneral) == 1);
    CHECK(population->device.texturesCreated == both);
    CHECK(population->critters.resources().size() == 2);
}

TEST_CASE("a golem in the ice realm's costume brings that realm's own data, loaded ahead or not",
          "[game][critters][critters-warm]") {
    const bool ahead = GENERATE(true, false);
    const auto population = std::make_unique<Population>(greatOneRoot());
    if (ahead) {
        REQUIRE(population->warm(kIceGolem));
    }
    REQUIRE(population->stand(kGolem) == 0);
    REQUIRE(population->stand(kIceGolem) == 1);
    const auto stocks = population->critters.resources();
    REQUIRE(stocks.size() == 2);
    CHECK(stocks.front()->definition.name == "GOLEM");
    CHECK(stocks.back()->definition.name == "GOLEMI");
}

struct Damage {
    std::string_view file;
    bool removed = false;
};

TEST_CASE("a great one with a missing or a cut file is not loaded ahead until it is whole",
          "[game][critters][critters-warm]") {
    const auto damage =
        GENERATE(Damage{"critter/GENERAL.json", true}, Damage{"critter/GENERAL.json", false},
                 Damage{"MONSTERS/GENERAL/LEVELG/objects.ngc", true},
                 Damage{"MONSTERS/GENERAL/LEVELG/objects.ngc", false},
                 Damage{"MONSTERS/GENERAL/LEVELG/textures.ngc", true},
                 Damage{"MONSTERS/GENERAL/LEVELG/animations.json", true},
                 Damage{"MONSTERS/GENERAL/LEVELG/animations.json", false});
    CAPTURE(damage.file, damage.removed);
    const auto root = greatOneRoot();
    const auto file = root / damage.file;
    const auto whole = readFile(file);
    if (damage.removed) {
        std::filesystem::remove(file);
    } else {
        std::filesystem::resize_file(file, whole.size() / 2);
    }
    const auto population = std::make_unique<Population>(root);
    const auto untouched = population->digest();
    CHECK_FALSE(population->warm(kGeneral));
    CHECK_FALSE(population->warm(kGeneral));
    CHECK(population->digest() == untouched);
    CHECK_FALSE(population->stand(kGeneral).has_value());
    CHECK(population->digest() == untouched);
    CHECK(population->critters.resources().empty());
    CHECK(population->warm(kGolem));

    writeFile(file, whole);
    CHECK(population->warm(kGeneral));
    CHECK(population->stand(kGeneral) == 0);
}

TEST_CASE(
    "a great one whose pictures are cut short is refused ahead and leaves the stage as it was",
    "[game][critters][critters-warm]") {
    const auto root = greatOneRoot();
    const auto file = root / "MONSTERS/GENERAL/LEVELG/textures.ngc";
    const auto whole = readFile(file);
    const auto population = std::make_unique<Population>(root);
    const auto untouched = population->digest();
    for (const usize kept : {usize{0}, usize{1}, whole.size() / 2, whole.size() - 1}) {
        CAPTURE(kept);
        std::filesystem::resize_file(file, kept);
        CHECK_FALSE(population->warm(kGeneral));
        CHECK(population->digest() == untouched);
        writeFile(file, whole);
    }
    CHECK(population->warm(kGeneral));
    CHECK(population->stand(kGeneral) == 0);
}

TEST_CASE("nothing is loaded ahead for a boss, for no kind, or outside a stage",
          "[game][critters][critters-warm]") {
    const auto root = greatOneRoot();
    const auto population = std::make_unique<Population>(root);
    CHECK_FALSE(population->critters.warm(CombatantKind::Unknown));
    CHECK_FALSE(population->critters.warm(CombatantKind::Boss));
    CHECK(population->device.texturesCreated == 0);
    population->critters.close();
    CHECK_FALSE(population->warm(kGolem));
    CHECK_FALSE(std::make_unique<Critters>()->warm(CombatantKind::Golem));
    CHECK(population->device.texturesCreated == 0);
}

} // namespace
