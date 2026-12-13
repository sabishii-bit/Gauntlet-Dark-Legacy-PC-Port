#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/ApproximateLength.h"
#include "engine/world/SampleLevel.h"

#include "FakeMechanic.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "fixtures/NativeSoundBank.h"
#include "game/bosses/Bosses.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/critters/Combatant.h"
#include "game/critters/HeadedBodyFixture.h"
#include "game/enemies/BomberTestSupport.h"
#include "game/enemies/DeathTestSupport.h"
#include "game/enemies/EnemyMind.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/enemies/StandOffTestSupport.h"
#include "game/hud/HelpMessages.h"
#include "game/level/BossKinds.h"
#include "game/level/Chests.h"
#include "game/level/ItemFigure.h"
#include "game/level/SafeRocks.h"
#include "game/level/ScriptedFixtures.h"
#include "game/party/BodyCollision.h"
#include "game/party/PartyCombo.h"
#include "game/party/PartyMotion.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PlayerAttacksFixture.h"
#include "game/party/PlayerAttacksTestPeer.h"
#include "game/party/PlayerHealth.h"
#include "game/party/PotionEmission.h"
#include "game/party/ScriptedAttacks.h"
#include "game/party/ScriptedMotion.h"
#include "game/players/ComboMove.h"
#include "game/players/MagicPerks.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/PowerupEffects.h"
namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

using Fixture = test::PlayerAttacksFixture;
using test::turboAssets;

/** Whether an aim reached the barrel of the contact-priority fixtures, set at (0, 0, 1.2) with
 * no floor in reach and so standing a tenth over that (AddItemSub), aimed at 2.5 over its feet. */
bool aimsAtBarrel(const std::optional<Vec3>& aim) {
    const Vec3 barrel{0, 2.5f + ItemFigure::kFloorLift, 1.2f};
    return aim && glm::distance(*aim, barrel) < 0.0001f;
}

TEST_CASE("native turbo volleys retain distinct duplicate-row and catch-up release identities",
          "[game][player-attacks][turbo-volley-identity][assets]") {
    const auto nativeRoot = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboB":0,"turboC1":0,"turboC2":0},"moveStrikes":[
      {"type":10,"startFrame":0,"endFrame":40,"delay":1,"angle":0.45,"flags":256}]})");
    const u32 flags = GENERATE(0U, 4U, damage::kRapidFire | damage::kFiveWayShot | 4U);
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture fixture;
    REQUIRE(fixture.classes.load(root / "pdata"));
    REQUIRE(fixture.weapons.load(nativeRoot / "WEAPONS"));
    fixture.audio.open(nativeRoot, &sounds, nullptr);
    fixture.arsenal.bind({fixture.device,
                          fixture.classes,
                          fixture.weapons,
                          fixture.world.collision(),
                          fixture.effects,
                          fixture.audio,
                          &sounds,
                          {}});
    fixture.attacks.bind({fixture.device, fixture.classes, fixture.world, fixture.weapons,
                          fixture.effects, fixture.audio, &sounds, fixture.arsenal,
                          fixture.dimmer});
    auto& player = fixture.players[0];
    const auto* stats = fixture.classes.stats(0);
    REQUIRE(stats);
    player.actor.spawn(0, {}, stats, {10, 2, 20}, 0.7f);
    player.figure =
        PlayerFigure::load(fixture.device, nativeRoot, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    if (flags != 0) {
        player.actor.save().progress().inventory.addPowerup(powerup::kWeapon, flags, 0, 30);
    }
    // A prior throw clock survives entry into turbo and still controls weapon reach.
    for (s32 tick = 0; tick < 120; ++tick) {
        player.figure->animate(0, 1, 1.0f / 60, tick == 0 ? PlayerDeed::Attack : PlayerDeed::None);
    }
    REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::Ready);
    const f32 priorAttackSeconds = player.figure->animator().attackSeconds();
    REQUIRE(priorAttackSeconds > 0);
    player.turbo.add(100);
    player.figure->animate(0, 1, 1.0f / 60, PlayerDeed::TurboFull);
    REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::TurboFull);
    const u64 generation = player.figure->animator().player().generation();
    CHECK(player.figure->animator().attackSeconds() == priorAttackSeconds);
    SoundSet common;
    REQUIRE(common.load(nativeRoot / "AUDIO/COMMON"));
    const bool fan = (flags & damage::kFiveWayShot) != 0;
    auto& bank = flags == 0 ? player.figure->voice() : common;
    const auto call = bank.find(fan ? "S_SUPERSHOT" : flags != 0 ? "S_AMULETACID" : "S_WARTHROW");
    REQUIRE(call);
    const auto cue = bank.sequence(*call);
    std::vector<SoundPlayer::Event> played;
    std::vector<PlayerArsenal::WeaponSound> observed;
    const SoundPlayer::Capture audioCapture(&sounds, [&](const auto& event) {
        if (event.kind == SoundPlayer::Event::Kind::Play) {
            played.push_back(event);
        }
    });
    const PlayerArsenal::SoundCapture releaseCapture(
        &fixture.arsenal, [&](const auto& event) { observed.push_back(event); });
    std::vector<MissileRelease> allReleases;
    for (s32 batch = 0; batch < 3; ++batch) {
        if (batch != 0) {
            for (s32 tick = 0; tick < 8; ++tick) {
                player.figure->animate(0, 1, 1.0f / 60, PlayerDeed::None);
            }
        }
        const f32 frame = player.figure->animator().player().frame();
        const s32 due = static_cast<s32>(std::floor(frame)) + 1;
        CAPTURE(flags, batch, frame, due);
        REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::TurboFull);
        REQUIRE(player.figure->animator().player().generation() == generation);
        const usize before = fixture.arsenal.missiles().count();
        const usize soundBefore = observed.size();
        fixture.attacks.updateTurbo(0, 1, 1.0f / 60, fixture.players, [](s32, usize) {});
        const usize after = fixture.arsenal.missiles().count();
        REQUIRE(after == static_cast<usize>(due) * 2);
        CHECK(observed.size() - soundBefore == after - before);
        REQUIRE(played.size() == observed.size());
        if (batch != 0) {
            CHECK(after - before > 2); // Several shots per row caught up in this one update.
        }
        for (usize index = before; index < after; ++index) {
            const auto& missile = fixture.arsenal.missiles().missile(index);
            REQUIRE(missile.release);
            const auto& release = *missile.release;
            CHECK(release.character == 0);
            CHECK(release.generation == generation);
            CHECK_FALSE(release.strong);
            CHECK(release.ordinal == 0);
            CHECK((release.emission >> 16) >= 1);
            CHECK((release.emission >> 16) <= 2);
            CHECK(std::ranges::find(allReleases, release) == allReleases.end());
            allReleases.push_back(release);
            const auto volleyIndex = release.emission & 0xFFFFU;
            CHECK(volleyIndex < static_cast<u32>(due));
            const f32 heading = player.actor.yaw() + 0.45f * static_cast<f32>(volleyIndex) / 40;
            const Vec3 direction{std::sin(heading), 0, std::cos(heading)};
            auto weapon = fixture.arsenal.weaponThrow(player.actor, priorAttackSeconds);
            REQUIRE(weapon);
            weapon->direction = direction;
            weapon->shots = 1;
            weapon->target.reset();
            const auto native = PlayerMissiles::weaponLaunches(*weapon);
            REQUIRE(native.size() == 1);
            CHECK(glm::distance(missile.position, native[0].position) < 0.0001f);
            CHECK(glm::distance(missile.velocity, PlayerMissiles::launchVelocity(
                                                      direction, native[0].speed, native[0].reach,
                                                      native[0].spec->weight)) < 0.0001f);
            CHECK(missile.scale == 1);
            // PlyrSfxDoDamage type 10 passes field_11C & 0xFFB7FFFF to
            // PlayerStartMissile: the authored volley suppresses only fan bits.
            CHECK(missile.flags == (flags & 0xFFB7FFFFU));
            CHECK((missile.flags & (damage::kThreeWayShot | damage::kFiveWayShot)) == 0);
            CHECK((missile.flags & damage::kRapidFire) == (flags & damage::kRapidFire));
            CHECK((missile.flags & 0xFU) == (flags & 0xFU));
            CHECK(observed[index].release == release);
            CHECK(observed[index].handle == played[index].handle);
            CHECK(played[index].bank == cue.bank);
            CHECK(played[index].call == *call);
        }
        if (batch != 0) {
            // After the one-tick begin latch, a repeated timeline sample has no new volley.
            fixture.attacks.updateTurbo(0, 1, 1.0f / 60, fixture.players, [](s32, usize) {});
            CHECK(fixture.arsenal.missiles().count() == after);
            CHECK(observed.size() == after);
        }
    }
    const auto first = fixture.arsenal.missiles().missile(0).release;
    player.figure->animate(0, 1, 1.0f / 60, PlayerDeed::Flinch);
    fixture.attacks.updateTurbo(0, 1, 1.0f / 60, fixture.players, [](s32, usize) {});
    CHECK(fixture.arsenal.missiles().missile(0).release == first);
    fixture.attacks.clear();
    fixture.arsenal.clear();
    fixture.audio.close();
    sounds.stopAll();
}

TEST_CASE("native full-turbo effect tags distinguish duplicate rows and missing chain artwork",
          "[game][player-attacks][effect-identity]") {
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboC1":0,"turboC2":0},"moveEffects":[
        {"tree":"NULLFX","next":1},{"tree":"BURST","next":2},{"tree":"BURST"}],
      "moveStrikes":[{"type":4,"startFrame":0,"radius":12,"arc":-1,"amount":5,"effect":0}]})");
    Fixture fixture;
    REQUIRE(fixture.classes.load(root / "pdata"));
    auto& player = fixture.players[0];
    player.figure = PlayerFigure::load(fixture.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    const auto inventory = player.actor.save().progress().inventory;
    const auto health = player.actor.save().health();
    player.turbo.add(100);
    player.figure->animate(0, 1, 1.0f / 60, PlayerDeed::TurboFull);
    REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::TurboFull);
    const auto generation = player.figure->animator().player().generation();
    fixture.attacks.updateTurbo(0, 1, 1.0f / 60, fixture.players, [](s32, usize) {});
    REQUIRE(fixture.effects.count() == 4);
    CHECK(player.turbo.held() == 0);
    for (usize index = 0; index < fixture.effects.count(); ++index) {
        const auto& effect = fixture.effects.effect(index);
        CHECK(effect.name == "BURST");
        REQUIRE(effect.provenance);
        CHECK(effect.provenance == EffectTrees::Provenance{3, generation,
                                                           static_cast<u16>(index / 2),
                                                           static_cast<u16>(index % 2 + 1)});
    }
    // Native PartyMotion advances the action before the next attack update;
    // sampling the unchanged begin latch twice is not a second simulation tick.
    player.figure->animate(0, 1, 1.0f / 60, PlayerDeed::None);
    fixture.attacks.updateTurbo(0, 1, 1.0f / 60, fixture.players, [](s32, usize) {});
    CHECK(fixture.effects.count() == 4);
    CHECK(player.actor.save().progress().inventory == inventory);
    CHECK(player.actor.save().health() == health);
    fixture.attacks.clear();
    fixture.effects.clear();
}

TEST_CASE("cursor and controller aiming reach a low snake using the native knight hand offset",
          "[game][player-attacks][cursor-projectile-aim][assets]") {
    const bool cursorAiming = GENERATE(false, true);
    CAPTURE(cursorAiming);
    const auto root =
        test::assetOrSkip("MONSTERS/SNA/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture fixture;
    REQUIRE(fixture.classes.load(root / "pdata"));
    auto& actor = fixture.players[0].actor;
    CharacterSave save;
    save.character = 1;
    save.progress().experience = levelExperience(53);
    actor.spawn(3, save, fixture.classes.stats(save.character), {10, 0, 20}, 0);
    const auto weapon = fixture.arsenal.weaponThrow(actor, 0);
    REQUIRE(weapon);
    const auto unassisted = PlayerMissiles::weaponLaunches(*weapon).front();
    auto& enemies = fixture.opponents.enemies();
    enemies.open(fixture.device, root, nullptr, 4, {}, 1);
    constexpr s32 kSnake = 6;
    REQUIRE(enemies.loadKind(kSnake));
    const Vec3 at{unassisted.position.x + 0.3f, 0, unassisted.position.z + 10};
    REQUIRE(enemies.spawn({.kind = kSnake, .position = at, .placed = true}, {}));
    const auto target = fixture.attacks.aim(actor, actor.facing(), fixture.targets, cursorAiming);
    REQUIRE(target);
    CHECK(target->y == Approx(1.5f));
    const PlayerFigure figure;
    const auto corrected = fixture.arsenal.prepareWeapon(actor, figure, actor.facing(), 1, false,
                                                         target, std::nullopt, cursorAiming);
    REQUIRE(corrected);
    REQUIRE(corrected->missiles.size() == 1);
    REQUIRE(corrected->missiles.front().velocity);
    if (cursorAiming) {
        CHECK(corrected->missiles.front().velocity->x == 0);
    }
    const auto bodies = enemies.targets();
    PlayerMissiles assistedPool;
    REQUIRE(assistedPool.launch(corrected->missiles.front()));
    for (s32 tick = 0; tick < 45; ++tick) {
        assistedPool.update(1.0f / 60, nullptr, bodies);
    }
    CHECK_FALSE(assistedPool.takeImpacts().empty());
    enemies.close();
}

TEST_CASE("touching a swarm enemy takes priority over a fresh barrel aim search",
          "[game][player-attacks][alpha-contact-target]") {
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":0}],
      "itemInstances":[{"info":0,"position":[0,0,1.2]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = {2, 0, 1.5f};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const Vec3 enemyPoint = spawn.position + Vec3{0, 3, 0};
    auto& actor = f.players[0].actor;
    // The barrel wins a fresh weighted search. PlayerCollideItems supplies a
    // touching enemy first; PlayerGetTarget accepts its wider 3D dot >= .5.
    const auto aimed = f.attacks.aim(actor, actor.facing(), f.targets);
    REQUIRE(aimed);
    CHECK(*aimed == enemyPoint);
    CHECK_FALSE(f.attacks.meleeSense(actor, true, f.targets).low);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
    // Contact is not a lock: looking away rejects it, and a different floor
    // cannot seed it merely because the horizontal footprints overlap.
    CHECK_FALSE(f.attacks.aim(actor, {0, 0, -1}, f.targets));
    actor.place({0, 10, 0});
    CHECK_FALSE(f.attacks.aim(actor, actor.facing(), f.targets));
    actor.place({0, 0, 0});
    f.targets.players = f.players;
    f.players[0].attackStep = PlayerRuntime::AttackStep{{1.5f, 2.5f, 1.0f}, actor.followPoint()};
    // Backing away escapes an overlapping contact even if the endpoint still
    // overlaps. The fresh search is then allowed to select the barrel.
    CHECK(aimsAtBarrel(f.attacks.aim(actor, actor.facing(), f.targets)));
    f.players[0].attackStep.reset();
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets) == enemyPoint);
    EnemyHit fatalHit{};
    fatalHit.damage = 100000;
    enemies.hurt(*id, fatalHit);
    CHECK_FALSE(enemies.alive(*id));
    CHECK(aimsAtBarrel(f.attacks.aim(actor, actor.facing(), f.targets)));
    enemies.close();
}

TEST_CASE("a stationary swarm contact keeps priority when a general also overlaps",
          "[game][player-attacks][alpha-contact-tie][assets]") {
    const auto nativeRoot = test::assetOrSkip("CRITTER/GENERAL.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GENERAL/LEVELG/ANIM.PS2");
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":0}],
      "itemInstances":[{"info":0,"position":[0,0,1.2]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {2, 0, 1.5f}, .placed = true}, {}));
    auto& critters = f.opponents.critters();
    critters.open(f.device, nativeRoot, nullptr, {}, 'G');
    REQUIRE(critters.spawnGeneral({0, 0, -0.5f}, 0));
    const auto& actor = f.players[0].actor;
    const Vec3 origin = actor.followPoint();
    REQUIRE(critters.struckBy(origin, origin, actor.reach()));
    // PlayerCollideItems replaces its swarm contact only for a STRICTLY nearer
    // critter contact. A stationary contact is zero from the endpoint and cannot
    // lose that comparison. Merely touching a general must not restart the
    // fresh weighted search, which would prefer the barrel in this fixture.
    const Vec3 enemyPoint{2, 3, 1.5f};
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets) == enemyPoint);
    CHECK_FALSE(f.attacks.meleeSense(actor, true, f.targets).low);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
    f.targets.players = f.players;
    f.players[0].attackStep = PlayerRuntime::AttackStep{{0, 2.5f, -0.5f}, origin};
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets) == enemyPoint);
    // A step that meets the swarm short of its end and ends inside the general meets the general
    // strictly nearer the end, which takes the pick (pmotion.c 4179-4186): no swarm seed, and
    // the fresh search prefers the barrel.
    f32 contactDistance = 0;
    const Vec3 across{4, 2.5f, 3};
    REQUIRE(enemies.playerContact(across, origin, actor.reach(), actor.height() * 0.5f,
                                  &contactDistance));
    REQUIRE(contactDistance > 0);
    f.players[0].attackStep = PlayerRuntime::AttackStep{across, origin};
    CHECK(aimsAtBarrel(f.attacks.aim(actor, actor.facing(), f.targets)));
    // A retreat still rejects the swarm seed and allows fresh selection.
    f.players[0].attackStep = PlayerRuntime::AttackStep{{1.5f, 2.5f, 1}, origin};
    CHECK(aimsAtBarrel(f.attacks.aim(actor, actor.facing(), f.targets)));
}

TEST_CASE("Death contact requires facing even when inside his radius",
          "[game][player-attacks][alpha-contact-target]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death =
        enemies.spawn({.kind = kDeathKind, .position = {0, 0, 10}, .placed = true}, {});
    REQUIRE(death);
    auto& actor = f.players[0].actor;
    REQUIRE(enemies.targets().size() == 1); // physical/projectile targets are unaffected
    // Only his acquisition asks to be faced.
    const auto geometry = enemies.meleeGeometry();
    REQUIRE(geometry.size() == 1);
    CHECK(geometry.front().requireFacing);
    actor.place({0, 0, 8});
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets) == Vec3{0, 3, 10});
    CHECK(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Swing);
    CHECK_FALSE(f.attacks.aim(actor, {0, 0, -1}, f.targets));
    actor.place({0, 0.5f, 10.5f}); // inside his radius: unlike a grunt, facing still matters
    CHECK_FALSE(f.attacks.aim(actor, actor.facing(), f.targets));
    CHECK(f.attacks.aim(actor, {0, 0, -1}, f.targets) == Vec3{0, 3, 10});
}

TEST_CASE("contact melee retains the three-dimensional distance on different step heights",
          "[game][player-attacks][alpha-contact-target]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto enemy =
        enemies.spawn({.kind = kGruntKind, .position = {0, 2.4f, 2.9f}, .placed = true}, {});
    REQUIRE(enemy);
    const auto& actor = f.players[0].actor;
    const Vec3 centre = enemies.positionOf(*enemy) + Vec3{0, 3, 0};
    REQUIRE(enemies.playerContact(actor.followPoint(), actor.followPoint(), actor.reach(),
                                  actor.height() * 0.5f) == enemy);
    REQUIRE(glm::distance(centre, actor.followPoint()) - enemies.radiusOf(*enemy) >
            actor.reach() + PlayerAttacks::kSwingReach);
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets) == centre);
    CHECK(f.attacks.meleeSense(actor, false, f.targets).range == MeleeRange::Step);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    CHECK(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Swing);
}

TEST_CASE("stationary melee snapshots preserve native fresh target selection at every bearing",
          "[game][player-attacks][melee-selection]") {
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":0},
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":-1}],
      "itemInstances":[{"info":0,"position":[0,0,3]},
        {"info":0,"position":[3,0,0]},{"info":0,"position":[0,0,-3]},
        {"info":0,"position":[-3,0,0]},{"info":0,"position":[0,20,1]},
        {"info":1,"position":[1,0,1]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    auto& actor = f.players[0].actor;
    const auto snapshot = f.attacks.meleeAcquisition(actor, f.targets);
    REQUIRE(snapshot);
    CHECK_FALSE(snapshot->contact);
    REQUIRE(snapshot->targets.size() == 4); // elevated and acquisition-disabled bodies excluded
    std::vector<MissileTarget> bodies;
    for (usize index = 0; index < f.fixtures.barrels().size(); ++index) {
        bodies.push_back(f.fixtures.barrels().target(index, static_cast<s32>(index)));
    }
    for (s32 bearing = 0; bearing < 16; ++bearing) {
        const f32 angle = static_cast<f32>(bearing) * std::numbers::pi_v<f32> / 8;
        const Vec3 facing{std::sin(angle), 0, std::cos(angle)};
        actor.turnTo(angle + 0.2f); // post-assist body heading differs from attackFacing
        for (const bool held : {false, true}) {
            CAPTURE(bearing, held);
            const f32 bias = held ? PlayerAttacks::kHeldReach : 0;
            const auto selected = TargetAssist::ahead(
                actor.position(), actor.height(), facing, bodies,
                actor.reach() + PlayerAttacks::kStepReach + bias, TargetAssist::kRange,
                &f.world.collision(), TargetAssist::kFacingDot);
            MeleeSense expected{MeleeRange::Beyond, false, 0};
            if (selected) {
                const f32 distance =
                    TargetAssist::distanceTo(actor.position(), actor.height(), *selected);
                expected.range = distance < actor.reach() + PlayerAttacks::kSwingReach + bias
                                     ? MeleeRange::Swing
                                     : MeleeRange::Step;
                expected.low = distance < actor.reach() + PlayerAttacks::kStepReach &&
                               selected->height <= PlayerAttacks::kLowThing;
                const Vec3 offset = selected->base - actor.position();
                expected.yaw = std::remainder(std::atan2(offset.x, offset.z) - actor.yaw(),
                                              2 * std::numbers::pi_v<f32>);
            }
            const auto replay = MeleeSelection::sense(*snapshot, held, facing, actor.yaw());
            CHECK(replay == expected);
            CHECK(f.attacks.meleeSense(actor, held, f.targets, facing) == expected);
        }
    }
}

TEST_CASE("stationary melee capture recomputes contact instead of serializing the previous sweep",
          "[game][player-attacks][melee-selection]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {2, 0, 1.5f}, .placed = true}, {}));
    auto& player = f.players[0];
    f.targets.players = f.players;
    player.attackStep = PlayerRuntime::AttackStep{{1.5f, 2.5f, 1}, player.actor.followPoint()};
    const auto snapshot = f.attacks.meleeAcquisition(player.actor, f.targets);
    REQUIRE(snapshot);
    REQUIRE(snapshot->contact);
    CHECK_FALSE(snapshot->contact->requireFacing);
    // On the next stationary native step, the old retreat sweep is overwritten.
    player.attackStep =
        PlayerRuntime::AttackStep{player.actor.followPoint(), player.actor.followPoint()};
    for (const Vec3 facing : {Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{0, 0, -1}}) {
        for (const bool held : {false, true}) {
            CHECK(MeleeSelection::sense(*snapshot, held, facing, player.actor.yaw()) ==
                  f.attacks.meleeSense(player.actor, held, f.targets, facing));
        }
    }
    f.targets.multiplayer = MultiplayerMode::Hurt;
    CHECK_FALSE(f.attacks.meleeAcquisition(player.actor, f.targets));
    const PlayerAttacks unbound;
    CHECK_FALSE(unbound.meleeAcquisition(player.actor, f.targets));
}

TEST_CASE("stationary Death acquisition retains the special overlapping facing requirement",
          "[game][player-attacks][melee-selection]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    REQUIRE(enemies.spawn({.kind = kDeathKind, .position = {0, 0, 10}, .placed = true}, {}));
    auto& actor = f.players[0].actor;
    actor.place({0, 0.5f, 10.5f});
    const auto snapshot = f.attacks.meleeAcquisition(actor, f.targets);
    REQUIRE(snapshot);
    REQUIRE(snapshot->contact);
    CHECK(snapshot->contact->requireFacing);
    CHECK(MeleeSelection::sense(*snapshot, true, {0, 0, 1}, actor.yaw()).range ==
          MeleeRange::Beyond);
    CHECK(MeleeSelection::sense(*snapshot, true, {0, 0, -1}, actor.yaw()).range ==
          MeleeRange::Swing);
}

TEST_CASE("moving melee capture leaves empty and ranged-only arenas on the throw path",
          "[game][player-attacks][moving-melee-capture]") {
    Fixture f;
    auto& actor = f.players[0].actor;
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, 2));
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 20}, .placed = true}, {}));
    REQUIRE(f.attacks.aim(actor, actor.facing(), f.targets));
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, 2));
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    actor.place({0, 0, 17});
    const auto close = f.attacks.meleeGeometry(actor, f.targets, 2);
    REQUIRE(close);
    CHECK(close->size() == 1);
    CHECK_FALSE(f.attacks.rangedOnly(actor, f.targets));
}

TEST_CASE("a Dark Legacy shot turns to the nearest enemy in its cone whatever stands between",
          "[game][player-attacks][target-assist]") {
    // PlayerGetTarget (0x80086C78) and its scans ask the world nothing: a fence only bodies
    // meet and a solid wall alike leave the enemy beyond them the target.
    const u32 flags = GENERATE(0x100U, 0x6U);
    CAPTURE(flags);
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", std::format(R"({{"objects":[
      {{"name":"BODY","position":[0,0,0],"flags":{}}}]}})",
                                                        flags));
    writeTextFile(directory / "collision.json", R"({"objects":[
      {"object":0,"normals":[0,0,-1],
       "vertices":[-20,0,5,20,0,5,0,20,5]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto enemy =
        enemies.spawn({.kind = kGruntKind, .position = {0, 0, 10}, .placed = true}, {});
    REQUIRE(enemy);
    auto& actor = f.players[0].actor;
    REQUIRE(f.world.collision().sweepSphere(actor.followPoint(), Vec3{0, 3, 10}, 0.25f));
    const auto aimed = f.attacks.aim(actor, actor.facing(), f.targets);
    REQUIRE(aimed);
    CHECK(aimed->z == Approx(10.0f));
    CHECK_FALSE(f.attacks.aim(actor, {0, 0, -1}, f.targets)); // the cone still holds
}

TEST_CASE("a still melee swing on a Dark Legacy level turns as a shot does, past a wall",
          "[game][player-attacks][target-assist]") {
    // PlayerMotion turns a still attack by PlayerGetTarget's pick (melee_yaw, pmotion.c
    // 1565-1591), which asks the world nothing; what the blow is for still stops at walls (the
    // melee pick's FastWallCollide at 0x13A). A grunt behind a narrow wall straight ahead is
    // nearer than one beside it: the swing is for the one beside it and turns to the one behind.
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[0,0,0],"flags":6}]})");
    writeTextFile(directory / "collision.json", R"({"objects":[
      {"object":0,"normals":[0,0,-1,0,0,-1],
       "vertices":[-0.8,0,2,0.8,0,2,0.8,8,2,-0.8,0,2,0.8,8,2,-0.8,8,2]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 4}, .placed = true}, {}));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {2.6f, 0, 3.6f}, .placed = true}, {}));
    auto& actor = f.players[0].actor;
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
    const auto turned = f.attacks.aim(actor, actor.facing(), f.targets);
    REQUIRE(turned);
    CHECK(turned->x == Approx(0.0f).margin(0.01f));
    CHECK(turned->z == Approx(4.0f));
}

TEST_CASE("moving melee capture retains ordered enemy identities behind walls and headings",
          "[game][player-attacks][moving-melee-capture]") {
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[0,0,0],"flags":6}]})");
    writeTextFile(directory / "collision.json", R"({"objects":[
      {"object":0,"normals":[0,0,-1],
       "vertices":[-20,0,2,20,0,2,0,20,2]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    constexpr std::array<Vec3, 4> kPositions{Vec3{0, 0, 4}, Vec3{0, 0, -3}, Vec3{0, 0, 20},
                                             Vec3{0, 0, 100}};
    for (const Vec3& position : kPositions) {
        REQUIRE(enemies.spawn({.kind = kGruntKind, .position = position, .placed = true}, {}));
    }
    const auto native = enemies.meleeGeometry();
    REQUIRE(native.size() == kPositions.size());
    auto& player = f.players[0];
    f.targets.players = f.players;
    player.attackStep = PlayerRuntime::AttackStep{{1, 2.5f, 0}, player.actor.followPoint()};
    REQUIRE(f.world.collision().wallBetween(player.actor.followPoint(),
                                            native.front().acquisition.point));
    const auto health = enemies.healthOf(native.front().id);
    constexpr s32 kEnemyBase = 1000;
    for (const f32 yaw : {0.0f, std::numbers::pi_v<f32>, std::numbers::pi_v<f32> * 0.5f}) {
        player.actor.turnTo(yaw);
        const auto captured = f.attacks.meleeGeometry(player.actor, f.targets, 2);
        REQUIRE(captured);
        REQUIRE(captured->size() == 3); // the distant, unacquirable enemy is excluded
        for (usize index = 0; index < captured->size(); ++index) {
            const auto& actual = (*captured)[index];
            const auto& expected = native[index];
            CHECK(actual.id == expected.id + kEnemyBase);
            CHECK(actual.instance == expected.instance);
            CHECK(actual.base == expected.base);
            CHECK(actual.radius == expected.radius);
            CHECK(actual.height == expected.height);
            CHECK(actual.acquisition.point == expected.acquisition.point);
            CHECK(actual.acquisition.radius == expected.acquisition.radius);
            CHECK(actual.acquisition.distanceScale == expected.acquisition.distanceScale);
            CHECK(actual.acquisition.maxHeight == expected.acquisition.maxHeight);
            CHECK(actual.acquisition.enabled == expected.acquisition.enabled);
            CHECK(actual.contactCell == expected.contactCell);
            CHECK(actual.contact == expected.contact);
            CHECK(actual.requireFacing == expected.requireFacing);
            CHECK(actual.low == expected.low);
        }
        CHECK(player.actor.yaw() == yaw);
        CHECK(player.actor.position() == Vec3{0});
        REQUIRE(player.attackStep);
        CHECK(player.attackStep->from == Vec3{1, 2.5f, 0});
        CHECK(player.attackStep->to == player.actor.followPoint());
    }
    CHECK(enemies.healthOf(native.front().id) == health);
    CHECK(enemies.count() == kPositions.size());
    CHECK(enemies.positionOf(native.front().id) == kPositions.front());
    CHECK(f.meleeHits.empty());
    CHECK(f.effects.count() == 0);
    CHECK(f.arsenal.missiles().count() == 0);
}

TEST_CASE("moving melee capture includes physical generators with disabled acquisition",
          "[game][player-attacks][moving-melee-capture]") {
    const bool invulnerable = GENERATE(false, true);
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    auto& generators = f.opponents.generators();
    ItemInfo info;
    info.type = ItemInfo::kGenerator;
    info.name = "BOSSGEN";
    info.hitPoints = 500;
    info.height = 6;
    info.xSize = 2;
    info.zSize = 2;
    info.armor = invulnerable ? -1 : 0;
    REQUIRE(generators.placeBoss(f.device, info, f.weapons, enemies, kGruntKind, Mat4{1}, nullptr));
    auto& actor = f.players[0].actor;
    const auto& box = generators.boxOf(0);
    actor.place(generators.positionOf(0) - Vec3{0, 0, std::max(box.halfAcross, box.halfAlong) + 1});
    constexpr s32 kGeneratorBase = 2000;
    const auto native = generators.target(0, kGeneratorBase);
    REQUIRE(native.acquisition);
    const auto captured = f.attacks.meleeGeometry(actor, f.targets, 2);
    REQUIRE(captured);
    REQUIRE(captured->size() == 1);
    const auto& target = captured->front();
    CHECK(target.id == native.id);
    CHECK(target.base == native.base);
    CHECK(target.radius == native.radius);
    CHECK(target.height == native.height);
    CHECK(target.acquisition.point == native.acquisition->point);
    CHECK(target.acquisition.radius == native.acquisition->radius);
    CHECK(target.acquisition.distanceScale == native.acquisition->distanceScale);
    CHECK(target.acquisition.maxHeight == native.acquisition->maxHeight);
    CHECK(target.acquisition.enabled == !invulnerable);
    CHECK_FALSE(target.contact);
    CHECK(generators.standing(0));
    CHECK(generators.healthOf(0) == 500);
    CHECK(enemies.count() == 0);
    CHECK(f.meleeHits.empty());
    generators.clear();
    enemies.close();
}

TEST_CASE("moving melee capture declines unsupported barrels and mesh items",
          "[game][player-attacks][moving-melee-capture]") {
    const bool mesh = GENERATE(false, true);
    Fixture f;
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    if (mesh) {
        writeTextFile(directory / "world.json", R"({"objects":[
          {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
          {"type":10,"subtype":42,"hitPoints":25,"armor":1}],
          "itemInstances":[{"info":0,"name":"BODY","position":[0,0,3],
            "collision":[{"normal":[0,0,-1],
              "vertices":[[-5,0,0],[5,0,0],[0,10,0]]}]}]})");
    } else {
        writeTextFile(directory / "world.json", R"({"objects":[
          {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
          {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
           "collisionOffset":[0,1.5,0],"armor":0}],
          "itemInstances":[{"info":0,"position":[0,0,3]}]})");
    }
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, -3}, .placed = true}, {}));
    REQUIRE(enemies.meleeGeometry().size() == 1);
    if (mesh) {
        REQUIRE(f.world.walls().size() == 1);
        REQUIRE(f.world.walls().standing(0));
        REQUIRE_FALSE(f.world.walls().target(0, 0).surface.empty());
    } else {
        REQUIRE(f.fixtures.barrels().size() == 1);
        REQUIRE(f.fixtures.barrels().standing(0));
    }
    CHECK_FALSE(f.attacks.meleeGeometry(f.players[0].actor, f.targets, 2));
    CHECK(enemies.count() == 1);
    CHECK(f.meleeHits.empty());
    CHECK(f.effects.count() == 0);
}

TEST_CASE("moving melee capture declines mixed critter contacts without dropping them",
          "[game][player-attacks][moving-melee-capture][assets]") {
    const f32 generalZ = GENERATE(-0.5f, 20.0f);
    const auto nativeRoot = test::assetOrSkip("CRITTER/GENERAL.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GENERAL/LEVELG/ANIM.PS2");
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 3}, .placed = true}, {}));
    REQUIRE(f.attacks.meleeGeometry(f.players[0].actor, f.targets, 2));
    auto& critters = f.opponents.critters();
    critters.open(f.device, nativeRoot, nullptr, {}, 'G');
    REQUIRE(critters.spawnGeneral({0, 0, generalZ}, 0));
    const auto bodies = critters.targets();
    REQUIRE_FALSE(bodies.empty());
    CHECK_FALSE(f.attacks.meleeGeometry(f.players[0].actor, f.targets, 2));
    CHECK(enemies.count() == 1);
    const auto after = critters.targets();
    REQUIRE(after.size() == bodies.size());
    for (usize index = 0; index < after.size(); ++index) {
        CHECK(after[index].id == bodies[index].id);
        CHECK(after[index].node == bodies[index].node);
        CHECK(after[index].base == bodies[index].base);
        CHECK(after[index].radius == bodies[index].radius);
        CHECK(after[index].height == bodies[index].height);
    }
    CHECK(f.meleeHits.empty());
}

TEST_CASE("moving melee capture respects dying critters' remaining solid bodies",
          "[game][player-attacks][moving-melee-capture][assets]") {
    const f32 generalZ = GENERATE(-0.5f, 20.0f);
    const auto nativeRoot = test::assetOrSkip("CRITTER/GENERAL.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GENERAL/LEVELG/ANIM.PS2");
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 3}, .placed = true}, {}));
    const auto& actor = f.players[0].actor;
    REQUIRE(f.attacks.meleeGeometry(actor, f.targets, 2));
    auto& critters = f.opponents.critters();
    critters.open(f.device, nativeRoot, nullptr, {}, 'G');
    const auto general = critters.spawnGeneral({0, 0, generalZ}, 0);
    REQUIRE(general);
    EnemyHit slay;
    slay.damage = 10000;
    slay.player = 0;
    critters.hurt(*general, slay);
    REQUIRE(critters.dying(*general));
    REQUIRE_FALSE(critters.alive(*general));
    REQUIRE(critters.targets().empty());
    const auto bodies = critters.targets(true);
    REQUIRE_FALSE(bodies.empty());
    const auto captured = f.attacks.meleeGeometry(actor, f.targets, 2);
    CHECK(captured.has_value() == (generalZ == 20.0f));
    const auto after = critters.targets(true);
    REQUIRE(after.size() == bodies.size());
    for (usize index = 0; index < after.size(); ++index) {
        CHECK(after[index].id == bodies[index].id);
        CHECK(after[index].node == bodies[index].node);
        CHECK(after[index].base == bodies[index].base);
        CHECK(after[index].radius == bodies[index].radius);
        CHECK(after[index].height == bodies[index].height);
    }
    CHECK(critters.dying(*general));
    CHECK(enemies.count() == 1);
    CHECK(f.meleeHits.empty());
}

/** A golem of its own making in scratch folder `scratch`: a one-node body that stands, is
 * knocked down and dies, its critter record `critter`; its root. */
std::filesystem::path golemAssets(std::string_view scratch, std::string_view critter) {
    const auto root = test::scratchDirectory(scratch);
    const auto archive = root / "MONSTERS/GOLEM/LEVELG";
    std::filesystem::create_directories(root / "critter");
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BODY",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[{"name":"STEP","frames":3}]}]})");
    writeTextFile(root / "critter/GOLEM.json", critter);
    return root;
}

/** A golem of its own making with no parts: one body a unit wide that stands, is knocked
 * down and dies; its root. */
std::filesystem::path plainGolemAssets() {
    return golemAssets("player-attacks-plain-golem", R"({
      "descriptors":[{"prefix":"BODY","name":"GOLEM","type":3}],
      "types":[{"moveCount":3,"maxHealth":100,"radius":1}],
      "moves":[{"name":"READY","anim":"STEP","type":32,"interrupt":60},
               {"name":"KD","anim":"STEP","type":66,"priority":100},
               {"name":"DEATH","anim":"STEP","type":17,"priority":999}]})");
}

TEST_CASE("the frame's target is seeded by what the step met as the motion picked it",
          "[game][player-attacks][alpha-contact-tie][critter-contact]") {
    // PlayerGetTarget starts from PlayerCollideItems' pick (pmotion.c 1565-1570), the one the
    // motion went by: of the swarm met nearest the step's end, unless a great one was met strictly
    // nearer (4179-4186). The player sidesteps a unit along +x facing +z, past a grunt and a golem
    // ahead to its left; a barrel nearer ahead is what the fresh search would find.
    const bool gruntNearer = GENERATE(true, false);
    CAPTURE(gruntNearer);
    Fixture f;
    const auto root = turboAssets();
    writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0]}],"itemInfos":[
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":0}],
      "itemInstances":[{"info":0,"position":[0.4,0,1.0]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    const auto& actor = f.players[0].actor;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const f32 swarmReach = actor.reach() + enemyKind(kGruntKind).radius;
    // Each is met where the step passes level with it, which lies further from the step's end
    // for the one further left.
    const f32 gruntX = gruntNearer ? -0.3f : -0.7f;
    const auto grunt = enemies.spawn(
        {.kind = kGruntKind, .position = {gruntX, 0, 0.75f * swarmReach}, .placed = true}, {});
    REQUIRE(grunt);
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    const f32 golemX = gruntNearer ? -0.9f : -0.1f;
    REQUIRE(critters.spawnGolem({golemX, 0, 0.75f * (actor.reach() + 1)}, 0));
    const Vec3 origin = actor.followPoint();
    const Vec3 from = origin - Vec3{1, 0, 0};
    f.targets.players = f.players;
    f.players[0].attackStep = PlayerRuntime::AttackStep{from, origin};
    // Both are met, at what lies between where the step passes them and where it ends.
    const ItemContact met = f.opponents.collideItems(actor, from - (origin - actor.position()),
                                                     actor.position(), actor.reach());
    REQUIRE(met.count == 2);
    CHECK(met.enemy.has_value() == gruntNearer);
    CHECK(met.endpointDistance == Catch::Approx(gruntNearer ? -gruntX : -golemX).margin(1e-4));
    REQUIRE(critters.struckBy(from, origin, actor.reach()));
    const auto aimed = f.attacks.aim(actor, actor.facing(), f.targets);
    REQUIRE(aimed);
    if (gruntNearer) {
        // The grunt the motion picked, not the barrel nearer ahead.
        CHECK(aimed->x == Catch::Approx(gruntX));
        CHECK(aimed->z == Catch::Approx(enemies.positionOf(*grunt).z));
    } else {
        // The golem took the pick, so the fresh search answers.
        CHECK(aimed->x == Catch::Approx(0.4f));
        CHECK(aimed->z == Catch::Approx(1.0f));
    }
}

TEST_CASE("moving melee capture keeps a killed great one's body off by the player's whole width",
          "[game][player-attacks][moving-melee-capture][critter-contact]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 3}, .placed = true}, {}));
    const auto& actor = f.players[0].actor;
    constexpr f32 kMovement = 2;
    REQUIRE(f.attacks.meleeGeometry(actor, f.targets, kMovement));
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    // Further off than the movement and the footprint reach, yet within the movement and the
    // whole width a great one's body meets the player by.
    constexpr f32 kGolemRadius = 1;
    constexpr f32 kBeyondFootprint = 0.3f;
    const auto golem = critters.spawnGolem(
        {-(kMovement + actor.radius() + kGolemRadius + kBeyondFootprint), 0, 0}, 0);
    REQUIRE(golem);
    EnemyHit slay;
    slay.damage = 10000;
    slay.player = 0;
    critters.hurt(*golem, slay);
    REQUIRE(critters.dying(*golem));
    REQUIRE(critters.targets().empty());
    const auto bodies = critters.targets(true);
    REQUIRE(bodies.size() == 1);
    REQUIRE(bodies.front().radius == kGolemRadius);
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, kMovement));
    CHECK(critters.dying(*golem));
    CHECK(enemies.count() == 1);
    CHECK(f.meleeHits.empty());
}

TEST_CASE("moving melee capture refuses multiplayer damage and an unbound selector",
          "[game][player-attacks][moving-melee-capture]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {0, 0, 3}, .placed = true}, {}));
    const auto& actor = f.players[0].actor;
    REQUIRE(f.attacks.meleeGeometry(actor, f.targets, 2));
    f.targets.multiplayer = MultiplayerMode::Hurt;
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, 2));
    f.targets.multiplayer = MultiplayerMode::Normal;
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, 0));
    CHECK_FALSE(f.attacks.meleeGeometry(actor, f.targets, -1));
    const PlayerAttacks unbound;
    CHECK_FALSE(unbound.meleeGeometry(actor, f.targets, 2));
}

TEST_CASE("weapon modes route player hits through health with shared contact immunity",
          "[game][screens][player-attacks][multiplayer-combat]") {
    const auto mode =
        GENERATE(MultiplayerMode::Normal, MultiplayerMode::Stun, MultiplayerMode::Hurt);
    Fixture f;
    f.mode = mode;
    std::array<PlayerRuntime, 2> party;
    party[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
    party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 4}, 0);
    for (auto& player : party) {
        player.actor.save().progress().health = 1000;
    }
    PlayerHealth health;
    PlayerHealth::Events events{.block = [](f32, f32) {},
                                .sound = [](std::string_view) {},
                                .cry = [](std::string_view) {},
                                .named = [](std::string_view, f32) {},
                                .learnBlock = [] {},
                                .vibrate = [](s32) {}};
    s32 hits = 0;
    f.targets.multiplayer = mode;
    f.targets.players = party;
    f.attackEvents.hurt = [&](usize index, f32 damage, HurtKind kind, const PlayerImpact& impact) {
        REQUIRE(index == 1);
        ++hits;
        health.hurt(party[index], damage, kind, HurtSource::Directed, {}, events, impact);
    };
    static constexpr MissileSpec kSpec{"TEST", {}, 0.5f, 0, 0, true, {}};
    MissileLaunch launch;
    launch.spec = &kSpec;
    launch.owner = 3;
    launch.position = {0, 3, 0};
    launch.velocity = Vec3{0, 0, 20};
    launch.damage = 12;
    launch.multiplayer = mode;
    REQUIRE(f.arsenal.missiles().launch(launch));
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.3f, party, f.targets);
    CHECK(hits == (mode == MultiplayerMode::Normal ? 0 : 1));
    CHECK(party[0].actor.save().health() == 1000);
    CHECK(party[1].actor.save().health() == (mode == MultiplayerMode::Hurt ? 988 : 1000));
    CHECK(party[1].reaction ==
          (mode == MultiplayerMode::Stun ? PlayerDeed::Reel : PlayerDeed::None));
    // A cooling victim still reflects a later shot before the damage-time gate.
    party[1].actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kReflect, 0, 1);
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.2f, party, f.targets);
    if (mode != MultiplayerMode::Normal) {
        REQUIRE(f.arsenal.missiles().count() == 1);
        CHECK(f.arsenal.missiles().missile(0).velocity.z < 0);
        CHECK(hits == 1);
    }
}

TEST_CASE("hurt mode adds forward player melee and aiming only as a world-target fallback",
          "[game][screens][player-attacks][multiplayer-combat]") {
    Fixture f;
    std::array<PlayerRuntime, 2> party;
    party[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
    party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 3}, 0);
    f.targets.players = party;
    for (const auto mode :
         {MultiplayerMode::Normal, MultiplayerMode::Stun, MultiplayerMode::Hurt}) {
        f.targets.multiplayer = mode;
        CHECK(f.attacks.aim(party[0].actor, Vec3{0, 0, 1}, f.targets).has_value() ==
              (mode == MultiplayerMode::Hurt));
        CHECK((f.attacks.meleeSense(party[0].actor, true, f.targets).range != MeleeRange::Beyond) ==
              (mode == MultiplayerMode::Hurt));
    }
    party[1].actor.place(Vec3{0, 0, -3});
    CHECK(f.attacks.meleeSense(party[0].actor, true, f.targets).range == MeleeRange::Beyond);
    party[1].actor.place(Vec3{0, 0, 3});
    party[1].departed = true;
    CHECK_FALSE(f.attacks.aim(party[0].actor, Vec3{0, 0, 1}, f.targets));
    party[1].departed = false;
    const auto root = turboAssets();
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 20};
    REQUIRE(enemies.spawn(spawn, {}));
    const auto aim = f.attacks.aim(party[0].actor, Vec3{0, 0, 1}, f.targets);
    REQUIRE(aim);
    CHECK(aim->z > 10);
}

TEST_CASE("attack acquisition samples Easy's wider cone without widening versus-player aim",
          "[game][player-attacks][alpha-aim-acquisition]") {
    const auto root = turboAssets();
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = {6, 0, 6};
    REQUIRE(enemies.spawn(spawn, {}));
    const auto& actor = f.players[0].actor;
    CHECK_FALSE(f.attacks.aim(actor, {0, 0, 1}, f.targets)); // default is Normal
    for (const bool easy : {true, false}) {
        f.attacks.bind({f.device, f.classes, f.world, f.weapons, f.effects, f.audio, nullptr,
                        f.arsenal, f.dimmer, &f.shake, &f.mode,
                        easy ? TargetAssist::kEasyFacingDot : TargetAssist::kFacingDot});
        CHECK(f.attacks.aim(actor, {0, 0, 1}, f.targets).has_value() == easy);
    }
    Fixture versus;
    versus.attacks.bind({versus.device, versus.classes, versus.world, versus.weapons,
                         versus.effects, versus.audio, nullptr, versus.arsenal, versus.dimmer,
                         &versus.shake, &versus.mode, TargetAssist::kEasyFacingDot});
    std::array<PlayerRuntime, 2> party;
    party[0].actor.spawn(0, {}, nullptr, {}, 0);
    party[1].actor.spawn(1, {}, nullptr, {8, 0, 6}, 0);
    versus.targets.players = party;
    versus.targets.multiplayer = MultiplayerMode::Hurt;
    CHECK_FALSE(versus.attacks.aim(party[0].actor, {0, 0, 1}, versus.targets));
}

TEST_CASE("class turbo areas harm other players only in hurt mode with shared effect cooldown",
          "[game][screens][player-attacks][multiplayer-combat]") {
    const auto root = turboAssets();
    for (const auto mode :
         {MultiplayerMode::Normal, MultiplayerMode::Stun, MultiplayerMode::Hurt}) {
        Fixture f;
        f.mode = mode;
        REQUIRE(f.classes.load(root / "pdata"));
        std::array<PlayerRuntime, 2> party;
        party[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
        party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 3}, 0);
        party[0].figure = PlayerFigure::load(f.device, root, party[0].actor.save(), Entrance::Skip);
        REQUIRE(party[0].figure);
        party[0].turbo.add(100);
        s32 hits = 0;
        f.targets.multiplayer = mode;
        f.targets.players = party;
        f.attackEvents.hurt = [&](usize index, f32 damage, HurtKind, const PlayerImpact&) {
            CHECK(index == 1);
            CHECK(damage > 0);
            ++hits;
        };
        for (s32 frame = 0; frame < 60; ++frame) {
            party[0].figure->animate(0, 2, 1.0f / 30,
                                     frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
            f.attacks.updateTurbo(0, 2, 1.0f / 30, party, [](s32, usize) {});
            if (frame == 3) {
                f.mode = MultiplayerMode::Normal; // A launched effect keeps its original mask.
            }
            f.attacks.updateStrikes(1.0f / 30, party, f.targets);
            party[1].effectGap = std::max(0.0f, party[1].effectGap - 1.0f / 30);
        }
        CHECK(hits == (mode == MultiplayerMode::Hurt ? 1 : 0));
        f.attacks.clear();
    }
}

TEST_CASE("turbo point hits show their impact and reflective armor turns their visual flight",
          "[game][screens][player-attacks][multiplayer-combat]") {
    const auto root = turboAssets();
    const bool passThrough = GENERATE(false, true);
    writeTextFile(root / "pdata/WAR.json", std::string{R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboC1":0},"moveEffects":[{"tree":"BURST"}],"moveStrikes":[
      {"type":2,"startFrame":1,"hitRadius":1,"arc":-1,"offset":[0,2,2],
       "speedMin":30,"speedMax":30,"maxTime":6,"amount":70,"flags":64,
       "effect":0,"hitEffect":0,"damageType":)"} +
                                               (passThrough ? "3145728" : "0") + "}]}");
    for (const bool reflective : {false, true}) {
        Fixture f;
        f.mode = MultiplayerMode::Hurt;
        REQUIRE(f.classes.load(root / "pdata"));
        std::array<PlayerRuntime, 2> party;
        party[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
        party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 10}, 0);
        party[0].figure = PlayerFigure::load(f.device, root, party[0].actor.save(), Entrance::Skip);
        REQUIRE(party[0].figure);
        party[0].turbo.add(100);
        if (reflective) {
            party[1].effectGap = 1;
            party[1].actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kReflect,
                                                                  0, 1);
        }
        s32 hits = 0;
        bool reflected = false;
        f.attackEvents.hurt = [&](usize index, f32 damage, HurtKind, const PlayerImpact&) {
            CHECK(index == 1);
            CHECK(damage == 70);
            ++hits;
        };
        for (s32 frame = 0; frame < 30 && hits == 0 && !reflected; ++frame) {
            party[0].figure->animate(0, 2, 1.0f / 30,
                                     frame == 0 ? PlayerDeed::TurboFull : PlayerDeed::None);
            f.attacks.updateTurbo(0, 2, 1.0f / 30, party, [](s32, usize) {});
            f.attacks.updateStrikes(1.0f / 30, party, f.targets);
            reflected =
                f.attacks.strikes().count() != 0 && f.attacks.strikes().strike(0).facing.z < 0;
            f.effects.update(1.0f / 30);
        }
        if (reflective) {
            REQUIRE(reflected);
            CHECK(hits == 0);
            REQUIRE(f.effects.count() == 1);
            CHECK(f.effects.effect(0).velocity.z == -30);
            CHECK(f.attacks.strikes().strike(0).damage == 15);
            CHECK(f.attacks.strikes().strike(0).owner == 3);
        } else {
            CHECK(hits == 1);
            if (passThrough) {
                REQUIRE(f.attacks.strikes().count() == 1);
                CHECK(party[1].effectGap == 1);
                // The reflected Super was spent despite the next contact's shared cooldown.
                f.attacks.updateStrikes(1.0f / 30, party, f.targets);
                CHECK(hits == 1);
            }
            CHECK(f.attacks.strikes().count() == 0);
            REQUIRE(f.effects.count() == (passThrough ? 2 : 1));
            CHECK(f.effects.effect(0).name == "BURST");
            CHECK(f.effects.effect(0).velocity == Vec3{0});
            CHECK(party[1].effectGap == Approx(passThrough ? 1 : 2));
        }
        f.attacks.clear();
    }
}

TEST_CASE("player turbo areas respect distant item cover but cross it within ten units",
          "[game][screens][player-attacks][multiplayer-combat][assets]") {
    const auto assets =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboB":0},"moveEffects":[{"tree":"BURST"}],"moveStrikes":[
      {"type":4,"startFrame":1,"radius":35,"arc":-1,"offset":[0,2,0],
       "amount":4,"effect":0,"damageType":368}]})");
    LevelCatalog catalog;
    REQUIRE(catalog.load(assets));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    for (const s32 scenario : {0, 1, 2}) {
        CAPTURE(scenario);
        const bool near = scenario == 2;
        const bool removed = scenario == 1;
        Fixture f;
        f.mode = MultiplayerMode::Hurt;
        REQUIRE(f.classes.load(root / "pdata"));
        REQUIRE(f.world.load(f.device, assets, *level));
        f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
        REQUIRE(f.world.walls().size() == 5);
        REQUIRE(f.world.walls().standing(0));
        if (removed) {
            f.fixtures.strikeWall(0, 1000);
            REQUIRE_FALSE(f.world.walls().standing(0));
        }
        std::array<PlayerRuntime, 2> party;
        party[0].actor.spawn(3, {}, nullptr, Vec3{55, 0, near ? -5 : 0}, 0);
        party[1].actor.spawn(1, {}, nullptr, Vec3{55, 0, near ? -12 : -20}, 0);
        party[0].figure = PlayerFigure::load(f.device, root, party[0].actor.save(), Entrance::Skip);
        REQUIRE(party[0].figure);
        party[0].turbo.add(100);
        s32 hits = 0;
        f.attackEvents.hurt = [&](usize index, f32 damage, HurtKind, const PlayerImpact& impact) {
            CHECK(index == 1);
            CHECK(damage > 0);
            CHECK(damage < 5);
            CHECK((impact.flags & 0x170) == 0);
            CHECK((impact.flags & 0x1000000) != 0); // weak areas suppress the hit effect
            ++hits;
        };
        for (s32 frame = 0; frame < 60; ++frame) {
            party[0].figure->animate(0, 2, 1.0f / 30,
                                     frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
            f.attacks.updateTurbo(0, 2, 1.0f / 30, party, [](s32, usize) {});
            f.attacks.updateStrikes(1.0f / 30, party, f.targets);
            party[1].effectGap = std::max(0.0f, party[1].effectGap - 1.0f / 30);
        }
        CHECK(hits == (removed || near ? 1 : 0));
        if (!removed) {
            CHECK(f.world.walls().standing(0));
        }
        f.attacks.clear();
    }
}

/** The warrior's costume colour's effects with the fire weapon's glow and throw trees, and a
 * wizard costume beside the warrior's. */
void addElementalEffects(const std::filesystem::path& root) {
    for (const auto* name :
         {"PLAYERS/WAR/YEL", "PLAYERS/WAR/SFXYEL", "PLAYERS/WIZ/YEL", "PLAYERS/WIZ/SFXYEL"}) {
        const auto dir = root / name;
        std::filesystem::create_directories(dir);
        writeTextFile(dir / "body.obj",
                      "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
        // The costumes have a weapon hand and the weapon it holds.
        writeTextFile(dir / "objects.json", R"({"objects":[
          {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
          {"index":1,"name":"R_WRIST","file":"body.obj","meshTriangles":1},
          {"index":2,"name":"WEAP_YEL_HD1","file":"body.obj","meshTriangles":1}]})");
        writeFile(dir / "skin.png", test::kTinyPng);
        writeTextFile(dir / "textures.json", R"({"bitmaps":[
          {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
        test::convertModelFixture(dir);
    }
    for (const auto* cls : {"WAR", "WIZ"}) {
        writeTextFile(root / "PLAYERS" / cls / "YEL/animations.json",
                      std::string{R"({"trees":[{"name":")"} + cls + R"(_YEL",
          "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]},
                   {"name":"HAND","object":"R_WRIST","parent":0,"position":[1,2,3]}],
          "sequences":[]}]})");
    }
    for (const auto* name : {"PLAYERS/WAR/SFXYEL", "PLAYERS/WIZ/SFXYEL"}) {
        writeTextFile(root / name / "animations.json", R"({"trees":[
          {"name":"WEAP_HOLD_RED",
           "nodes":[{"name":"XN","object":"BODY","parent":-1,"position":[0,0,0]}],
           "sequences":[{"name":"ACTIVE","frames":0,"rate":30}]},
          {"name":"WEAP_TW_R",
           "nodes":[{"name":"XN","object":"BODY","parent":-1,"position":[0,0,0]}],
           "sequences":[{"name":"ACTIVE","frames":0,"rate":30}]}]})");
    }
    writeTextFile(root / "pdata/WIZ.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600]})");
}

TEST_CASE("an elemental weapon glows in the hand while it is worn",
          "[game][screens][player-attacks][weapon-glow][damage-types]") {
    const auto root = turboAssets();
    addElementalEffects(root);
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& inventory = player.actor.save().progress().inventory;
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 0);
    CHECK(player.weaponGlow.effect() == 0);
    inventory.addPowerup(powerup::kWeapon, 1, 0, 1); // a fire amulet
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    REQUIRE(f.effects.count() == 1);
    CHECK(player.weaponGlow.element() == 1);
    CHECK(player.weaponGlow.effect() != 0);
    const u32 lit = player.weaponGlow.effect();
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 1);
    CHECK(player.weaponGlow.effect() == lit);
    f.targets.occupiedHand = player.actor.player() + 1; // another player's relic
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(player.weaponGlow.effect() == lit);
    f.targets.occupiedHand = player.actor.player();
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 0);
    CHECK(player.weaponGlow.effect() == 0);
    f.targets.occupiedHand = -1; // the relic has left the hand
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 1);
    CHECK(player.weaponGlow.element() == 1);
    // The super shot fills the hand instead; taking the amulet off puts the glow out.
    inventory.addPowerup(powerup::kWeapon, damage::kSuperShot, 3, 1);
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 0);
    inventory.powerups[1].on = false;
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 1);
    inventory.powerups[0].on = false;
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    CHECK(f.effects.count() == 0);
    CHECK(player.weaponGlow.effect() == 0);
    f.attacks.clear();
}

TEST_CASE("an elemental weapon's throw carries its effect, the wizard's the effect alone",
          "[game][screens][player-attacks][weapon-glow][damage-types]") {
    const auto root = turboAssets();
    addElementalEffects(root);
    for (const s32 character : {0, 2}) {
        CAPTURE(character);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        auto& player = f.players[0];
        player.actor.save().character = character;
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        f.arsenal.launchWeapon(player.actor, player.figure.get(), Vec3{0, 0, 1}, 1, false);
        REQUIRE(f.arsenal.missiles().count() == 1);
        CHECK(f.arsenal.missiles().missile(0).rider == 0);
        player.actor.save().progress().inventory.addPowerup(powerup::kWeapon, 1, 0, 1);
        f.arsenal.launchWeapon(player.actor, player.figure.get(), Vec3{0, 0, 1}, 1, false);
        REQUIRE(f.arsenal.missiles().count() == 2);
        const auto& thrown = f.arsenal.missiles().missile(1);
        CHECK(thrown.rider != 0);
        CHECK((thrown.model == nullptr) == (character == 2));
        f.attacks.clear();
    }
}

TEST_CASE("gas damage queues pain without overlapping direct choking voices",
          "[game][player-attacks][gas-feedback][speech-timing][determinism]") {
    const bool audible = GENERATE(false, true);
    const bool pojo = GENERATE(false, true);
    CAPTURE(audible, pojo);
    const auto root = turboAssets();
    const auto bank = root / "audio/WAR";
    std::filesystem::create_directories(bank);
    const std::vector<s16> tone(96000, 8192);
    const std::vector<s16> groan(24000, -4096);
    const std::array<test::NativeSoundSample, 2> bankSamples{
        {{48000, {tone.begin(), tone.end()}}, {48000, {groan.begin(), groan.end()}}}};
    test::writeNativeSoundBank(bank, R"({"sounds":[
      {"index":0,"name":"S_WARDIE1","id":0,"volume":127,"sequence":[{"sample":1}]},
      {"index":1,"name":"S_WARPOISON","id":1,"volume":127,"sequence":[{"sample":0}]},
      {"index":2,"name":"S_WARPAIN1","id":2,"volume":127,"sequence":[{"sample":0}]},
      {"index":3,"name":"S_WARPAIN2","id":3,"volume":127,"sequence":[{"sample":0}]},
      {"index":4,"name":"S_WARPAIN3","id":4,"volume":127,"sequence":[{"sample":0}]},
      {"index":5,"name":"S_WARPAIN4","id":5,"volume":127,"sequence":[{"sample":0}]}]})",
                               bankSamples);
    test::writeNativeSoundBank(root / "audio/COMMON", R"({"sounds":[
      {"index":0,"name":"S_POJOPAIN","sequence":[{"sample":0}]},
      {"index":1,"name":"S_POJOPOISON","sequence":[{"sample":0}]}]})",
                               bankSamples);
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f;
    f.audio.open(root, audible ? &sounds : nullptr, nullptr);
    f.attacks.bind({f.device, f.classes, f.world, f.weapons, f.effects, f.audio,
                    audible ? &sounds : nullptr, f.arsenal, f.dimmer, &f.shake});
    auto& player = f.players[0];
    player.actor.save().progress().health = 1000;
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    if (pojo) {
        player.actor.save().progress().inventory.addPowerup(powerup::kSpecial, powerup::kPojo, 0,
                                                            30);
    }
    PlayerHealth health;
    PlayerHealth::Events events;
    events.cry = [&](std::string_view cue) { f.attacks.cry(0, cue, f.players); };
    for (s32 pulse = 0; pulse < 6; ++pulse) {
        health.hurt(player, 10, HurtKind::Gas, HurtSource::Directed, {}, events);
    }
    CHECK(player.actor.save().health() == 940);
    CHECK(sounds.voiceCount() == (audible ? 1 : 0));
    // The two-second bark occupies the bounded logical queue, even with no output.
    CHECK(f.audio.barkBacklog() == Approx(2));
    health.hurt(player, 10, HurtKind::Pierce, HurtSource::Directed, {}, events);
    CHECK(sounds.voiceCount() == (audible ? 2 : 0)); // A spike groan is direct.
    CHECK(f.audio.barkBacklog() == Approx(2));
    sounds.stopAll();
    for (s32 tick = 0; tick < 120; ++tick) {
        f.audio.updateNarration(1.0f / 60.0f);
    }
    CHECK(f.audio.barkTiming().empty());
    f.attacks.clear();
    f.audio.close();
}

TEST_CASE("weapon throw audio follows the worn amulet or special shot",
          "[game][player-attacks][play-audio]") {
    const auto root = turboAssets();
    const auto bank = root / "audio/COMMON";
    std::filesystem::create_directories(bank);
    const std::vector<s16> tone(48000, 8192);
    const std::array<test::NativeSoundSample, 1> bankSamples{{{48000, {tone.begin(), tone.end()}}}};
    const std::array names{"S_AMULETFIRE", "S_AMULETLIGHTNI", "S_AMULETLIGHT", "S_AMULETACID",
                           "S_SUPERSHOT"};
    for (usize i = 0; i < names.size(); ++i) {
        CAPTURE(i);
        test::writeNativeSoundBank(bank,
                                   std::string{R"({"sounds":[{"index":0,"name":")"} + names[i] +
                                       R"(","id":0,"volume":127,"sequence":[{"sample":0}]}]})",
                                   bankSamples);
        AudioMixer mixer(48000);
        SoundPlayer sounds(mixer);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        f.audio.open(root, &sounds, nullptr);
        auto& player = f.players[0];
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const u32 flag = i == 4 ? damage::kSuperShot : static_cast<u32>(i + 1);
        player.actor.save().progress().inventory.addPowerup(powerup::kWeapon, flag, 3, 1);
        if (i == 4) {
            f.arsenal.launchSuperShot(player.actor, player.figure.get());
        } else {
            f.arsenal.launchWeapon(player.actor, player.figure.get(), Vec3{0, 0, 1}, 1, false);
        }
        CHECK(sounds.voiceCount() == 1);
        std::array<f32, 512> samples{};
        mixer.mix(samples);
        // Command 127 becomes 126: -3.1 dB DCS master and -3 dB center pan.
        CHECK(samples.back() == Approx(0.25f * std::pow(10.0f, -61.0f / 200.0f)));
        f.attacks.clear();
        f.audio.close();
    }
}

TEST_CASE("stationary turbo contacts use native horizontal swarm reach across floors",
          "[game][screens][player-attacks][turbo-contacts][alpha-area-height]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    std::array<s32, 6> ids{};
    const std::array positions{Vec3{0, 0, 5},   Vec3{0, 0, -5}, Vec3{0, 40, 5},
                               Vec3{0, -40, 5}, Vec3{0, 0, 50}, Vec3{0, 40, 50}};
    for (usize i = 0; i < positions.size(); ++i) {
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = positions[i];
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        ids[i] = *id;
    }
    const f32 before = enemies.healthOf(ids[0]);
    player.turbo.add(100);
    for (s32 frame = 0; frame < 30; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
    }
    CHECK(enemies.healthOf(ids[0]) < before);
    CHECK(enemies.healthOf(ids[1]) == enemies.healthOf(ids[0]));
    // ProcessEffects' StartItemGrid/NormalVector2D path has no height gate.
    CHECK(enemies.healthOf(ids[2]) == enemies.healthOf(ids[0]));
    CHECK(enemies.healthOf(ids[3]) == enemies.healthOf(ids[0]));
    CHECK(enemies.healthOf(ids[4]) == before);
    CHECK(enemies.healthOf(ids[5]) == before);
    CHECK(player.turbo.held() == 60);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("authored player effects shake the camera without requiring an effect mesh",
          "[game][player-attacks][camera-shake]") {
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboB":0},"moveStrikes":[
      {"type":4,"startFrame":1,"radius":12,"arc":-1,"delay":0.1,"amount":50,"effect":0}],
      "moveEffects":[{"flags":2,"tree":"NONE"}]})");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.turbo.add(100);
    for (s32 frame = 0; frame < 4; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
    }
    CHECK(f.shake.active());
    CHECK(glm::length(f.shake.offset()) == Approx(0.1f));
    CHECK(f.effects.count() == 0);
}

TEST_CASE("player particle records start on their strike frame and follow their attachment",
          "[game][player-attacks][player-particles]") {
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboB":0},"moveStrikes":[
      {"type":0,"startFrame":3,"effect":0}],"moveEffects":[
      {"flags":33554432,"tree":"SKIN","sound":"BODY","offset":[1,2,3],
       "lifetime":0.5,"radius":3,"alphaMod":150,"scale":2,"next":1},
      {"flags":16777216,"tree":"SKIN","sound":"MISSING_NODE","offset":[0,4,0],
       "lifetime":0.1,"radius":2,"alphaMod":300}]})");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.turbo.add(100);
    for (s32 frame = 0; frame < 2; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        CHECK(f.effects.count() == 0);
    }
    for (s32 frame = 0; frame < 4 && f.effects.count() == 0; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
    }
    REQUIRE(f.effects.count() == 2);
    const auto first = f.effects.effect(0).id;
    const auto& descriptor = f.effects.effect(0).trails.emitter(0).descriptor();
    CHECK(descriptor.emitFrames == 15);
    CHECK(descriptor.fadeFrames == 1);
    CHECK(descriptor.particleLife == 6);
    CHECK(descriptor.particleFade == 0);
    CHECK(descriptor.rate[0] == 3);
    CHECK(descriptor.speed == Approx(0.05f));
    CHECK(descriptor.width.lifeStart == 1);
    CHECK(f.effects.effect(1).trails.emitter(0).descriptor().particleLife == 15);
    CHECK(f.effects.effect(1).trails.emitter(0).descriptor().particleFade == 15);
    player.actor.spawn(3, player.actor.save(), nullptr, {12, 3, 7}, 0.8f);
    f.attacks.updateStrikes(0, f.players, f.targets);
    const Mat4 body =
        PlayerFigure::bodyPlacement(player.actor.transform(), player.actor.save(),
                                    PowerupEffects::of(player.actor.save().progress().inventory));
    const Vec3 expected = Vec3{player.figure->attachment(body, "BODY").value() * Vec4{1, 2, 3, 1}};
    CHECK(glm::distance(f.effects.effect(0).position, expected) < 0.001f);
    CHECK(glm::distance(f.effects.effect(1).position, Vec3{body * Vec4{0, 4, 0, 1}}) < 0.001f);
    f.effects.update(1.0f / 30);
    CHECK(f.effects.effect(0).trails.particleCount() == 3);
    f.device.draws.clear();
    f.effects.draw(f.device, Mat4{1}, {});
    CHECK_FALSE(f.device.draws.empty());
    for (s32 frame = 0; frame < 22; ++frame) {
        f.effects.update(1.0f / 30);
    }
    CHECK_FALSE(f.effects.playing(first));
    REQUIRE(f.effects.count() == 1); // the other kind's half-second fade survives
    f.attacks.clear();
    CHECK(f.effects.count() == 0);
}

TEST_CASE("native wizard particle chains emit visible particles from both hands",
          "[game][player-attacks][player-particles][assets]") {
    const auto root = test::assetOrSkip("PDATA/WIZ.WAD").parent_path().parent_path();
    for (const s32 character : {2, 10}) {
        CAPTURE(character);
        Fixture f;
        REQUIRE(f.classes.load(root / "PDATA"));
        REQUIRE(f.weapons.load(root / "WEAPONS"));
        auto& player = f.players[0];
        player.actor.save().character = character;
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        player.turbo.add(100);
        bool particles = false;
        bool pairedHands = false;
        for (s32 frame = 0; frame < 90; ++frame) {
            player.figure->animate(0, 2, 1.0f / 30,
                                   frame == 0 ? PlayerDeed::TurboFull : PlayerDeed::None);
            f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
            f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
            f.effects.update(1.0f / 30);
            std::optional<Vec3> hand;
            for (usize i = 0; i < f.effects.count(); ++i) {
                const auto& effect = f.effects.effect(i);
                if (effect.tree == nullptr) {
                    CHECK(effect.name == "WIZ_HEAD_Y");
                    CHECK(effect.trails.textureOf(0) != nullptr);
                    particles |= effect.trails.particleCount() > 0;
                    if (effect.trails.emitter(0).descriptor().particleLife == 6) {
                        if (hand) {
                            pairedHands |= glm::distance(*hand, effect.position) > 0.1f;
                        }
                        hand = effect.position;
                    }
                }
            }
        }
        CHECK(particles);
        CHECK(pairedHands);
        f.attacks.clear();
        for (usize i = 0; i < f.effects.count(); ++i) {
            CHECK(f.effects.effect(i).tree != nullptr);
        }
    }
}

TEST_CASE("a charge throws down the enemy it runs into, and not again at once",
          "[game][screens][player-attacks][charge]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto spawnAt = [&](const Vec3& position) {
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = position;
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        return *id;
    };
    const s32 against = spawnAt(Vec3{0, 0, 1.5f});
    const s32 afar = spawnAt(Vec3{0, 0, 20});
    const s32 twin = spawnAt(Vec3{20, 0, 20});
    const f32 whole = enemies.healthOf(against);
    REQUIRE(enemies.healthOf(twin) == whole);
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    CHECK(enemies.healthOf(afar) == whole);
    // A charge that only hurts gives a run its quiet back; it counts nothing.
    CHECK(f.players[0].streak.count() == 0);
    // What a blow of the original's 3, knocking down, costs it (0x80083020).
    const PlayerActor& actor = f.players[0].actor;
    f.opponents.strikeEnemy(twin, 3.0f, EnemyHit::kKnockDown, actor.facing(), actor.player(),
                            f.players, true, enemies.positionOf(twin));
    CHECK(enemies.healthOf(against) < whole);
    CHECK(enemies.healthOf(against) == enemies.healthOf(twin));
    enemies.update(2, 1.0f / 30, {});
    CHECK(enemies.pushCountOf(against) == 1); // thrown down, back the way the charge went
    // It waits a second for the charger (fxhittime[seat + 1], 0x80086A24).
    CHECK(enemies.hitWaiting(against, static_cast<usize>(actor.player() + 1)));
    const f32 once = enemies.healthOf(against);
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    CHECK(enemies.healthOf(against) == once);
    CHECK(f.players[0].streak.count() == 0);
    f.opponents.close();
}

TEST_CASE("a charge deals the original's 3, twice that grown, and still throws down",
          "[game][player-attacks][charge]") {
    // The shove strikes through PlayerMotion_DamageTarget with lbl_80347BF8's 3, flags 0x20
    // (0x80083020), doubled while grown (0x80347C28), its knock lifted a twentieth of the blow
    // (0x80347D50).
    const bool grown = GENERATE(false, true);
    CAPTURE(grown);
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto spawnAt = [&](const Vec3& position) {
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = position;
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        return *id;
    };
    const s32 against = spawnAt(Vec3{0, 0, 1.5f});
    const s32 twin = spawnAt(Vec3{20, 0, 20});
    const f32 whole = enemies.healthOf(against);
    REQUIRE(enemies.healthOf(twin) == whole);
    PlayerActor& actor = f.players[0].actor;
    if (grown) {
        actor.save().progress().inventory.addPowerup(powerup::kSpecial, powerup::kGrowth, 0, 60);
    }
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    // Its twin is struck so along the facing, lifted by a twentieth of the blow, at most 2.
    const f32 blow = grown ? 6.0f : 3.0f;
    Vec3 knock = actor.facing();
    knock.y = std::min(0.05f * blow, 2.0f);
    f.opponents.strikeEnemy(twin, blow, EnemyHit::kKnockDown, knock, actor.player(), f.players,
                            true, enemies.positionOf(twin));
    CHECK(enemies.healthOf(against) < whole);
    CHECK(enemies.healthOf(against) == enemies.healthOf(twin));
    REQUIRE(enemies.positionOf(against).y == 0.0f);
    enemies.update(2, 1.0f / 30, {});
    CHECK(enemies.pushCountOf(against) == 1);    // thrown down
    CHECK(enemies.positionOf(against).y > 0.0f); // and lifted off its feet
    // As far and as high as its twin.
    const Vec3 thrown = enemies.positionOf(against) - Vec3{0, 0, 1.5f};
    const Vec3 twinThrown = enemies.positionOf(twin) - Vec3{20, 0, 20};
    CHECK(thrown.x == Approx(twinThrown.x).margin(1e-4f));
    CHECK(thrown.y == Approx(twinThrown.y).margin(1e-4f));
    CHECK(thrown.z == Approx(twinThrown.z).margin(1e-4f));
    f.opponents.close();
}

TEST_CASE("a charge throws down only the creature ahead of it, one a frame",
          "[game][player-attacks][charge]") {
    // PlayerMotion asks PlayerGetTarget once a frame along the rush's way (pmotion.c 1565-1570)
    // and shoves that one pick when it is of the swarm or a great one, never a boss, within
    // col_radius and a unit (lbl_80347BD0, pmotion.c 1645, 1698-1702). The charger stands at the
    // origin rushing along +z, its frame's step having come half a unit that way.
    std::vector<Vec3> grunts;
    std::vector<bool> struck; ///< which grunts the charge strikes; none listed: any one of them
    std::optional<Vec3> boss;
    SECTION("of a grunt ahead and one beside it, only the one ahead") {
        grunts = {{0, 0, 1.5f}, {2.4f, 0, 0}};
        struck = {true, false};
    }
    SECTION("of two grunts ahead to either side, only one") {
        grunts = {{-1.6f, 0, 1.6f}, {1.6f, 0, 1.6f}};
    }
    SECTION("a grunt ahead, two units past the charger's whole width") {
        grunts = {{0, 0, 3.6f}};
        struck = {true};
    }
    SECTION("not a grunt behind, though against it") {
        grunts = {{0, 0, -2.5f}};
        struck = {false};
    }
    // A boss nearer ahead is the frame's pick, so the charge strikes nothing, unless the step met
    // a grunt no further from its end than the boss (PlayerCollideItems, pmotion.c 4146-4186).
    SECTION("not a grunt beyond the step's reach while a boss stands nearer ahead") {
        grunts = {{0, 0, 3.2f}};
        struck = {false};
        boss = Vec3{2.2f, 0, 2.8f};
    }
    SECTION("but that grunt with no boss there") {
        grunts = {{0, 0, 3.2f}};
        struck = {true};
    }
    SECTION("and a grunt the step ran into straight ahead, boss or not") {
        grunts = {{0, 0, 2.5f}};
        struck = {true};
        boss = Vec3{2.2f, 0, 2.8f};
    }
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    std::vector<s32> ids;
    for (const Vec3& at : grunts) {
        const auto id = enemies.spawn({.kind = kGruntKind, .position = at, .placed = true}, {});
        REQUIRE(id);
        ids.push_back(*id);
    }
    const f32 whole = enemies.healthOf(ids.front());
    auto& bosses = f.opponents.bosses();
    f32 bossHealth = 0;
    if (boss) {
        bosses.open(f.device, test::headedBodyAssets(), nullptr, {}, 'A');
        REQUIRE(bosses.spawn(boss_type::kChimera, *boss, 0));
        bosses.wake();
        bossHealth = bosses.view().health;
    }
    auto& charger = f.players[0];
    const Vec3 centre = charger.actor.followPoint();
    charger.attackStep = PlayerRuntime::AttackStep{centre - Vec3{0, 0, 0.5f}, centre};
    charger.meleeFacing = Vec3{0, 0, 1};
    f.targets.players = f.players;
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    s32 hurt = 0;
    for (usize i = 0; i < ids.size(); ++i) {
        CAPTURE(i);
        const bool harmed = enemies.healthOf(ids[i]) < whole;
        hurt += harmed ? 1 : 0;
        if (!struck.empty()) {
            CHECK(harmed == struck[i]);
        }
    }
    CHECK(hurt == (struck.empty() ? 1 : static_cast<s32>(std::ranges::count(struck, true))));
    if (boss) {
        CHECK(bosses.view().health == bossHealth); // a charge never strikes a boss
    }
    f.opponents.close();
}

/** turboAssets' warrior, a figure with a SHOVE of `frames` shown thirty a second to charge
 * with, at the origin rushing along +z, its frame's step having come half a unit that way, and a
 * grunt of a hundred times its health against it ahead. */
struct ChargeScene {
    static constexpr f32 kFrame = 1.0f / 30;
    Fixture f;
    s32 grunt = -1;
    explicit ChargeScene(s32 frames) {
        const auto root = turboAssets();
        writeTextFile(root / "PLAYERS/WAR/ANIM/animations.json",
                      R"({"trees":[{"name":"WAR","nodes":[{"name":"BODY","parent":-1,
          "position":[0,0,0]}],"sequences":[{"name":"READY","frames":60,"rate":30},
          {"name":"SHOVE","frames":)" +
                          std::to_string(frames) + R"(,"rate":30}]}]})");
        REQUIRE(f.classes.load(root / "pdata"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        EnemyScales scales;
        scales.health = 100;
        auto& enemies = f.opponents.enemies();
        enemies.open(f.device, root, nullptr, 8, scales, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        const auto id =
            enemies.spawn({.kind = kGruntKind, .position = {0, 0, 1.5f}, .placed = true}, {});
        REQUIRE(id);
        grunt = *id;
        auto& charger = f.players[0];
        charger.figure = PlayerFigure::load(f.device, root, charger.actor.save(), Entrance::Skip);
        REQUIRE(charger.figure);
        const Vec3 centre = charger.actor.followPoint();
        charger.attackStep = PlayerRuntime::AttackStep{centre - Vec3{0, 0, 0.5f}, centre};
        charger.meleeFacing = Vec3{0, 0, 1};
        f.targets.players = f.players;
    }
    f32 health() const { return f.opponents.enemies().healthOf(grunt); }
    bool shoving() const { return f.players[0].figure->animator().shoving(); }
    /** The charge asked for: the figure takes it up as this frame's motion ends. */
    void charge() { f.players[0].figure->animate(0, 2, kFrame, PlayerDeed::Shove); }
    /** One 30 Hz frame in the scene's order: the motion's ram while the frame begins in the
     * charge, the figure playing on, the swarm's clock, then the armour phase. The body stays
     * where it is, against the grunt. */
    void frame(bool ram = true) {
        if (ram && shoving()) {
            f.attacks.ramBarrels(0, f.players, f.targets);
        }
        f.players[0].figure->animate(0, 2, kFrame);
        f.opponents.enemies().update(0, kFrame, {});
        f.attacks.strikeFrameTargets(kFrame, f.players, f.targets);
    }
};

TEST_CASE("a charge strikes what it is still against a second later, not sooner, and a new "
          "charge no sooner",
          "[game][player-attacks][charge][hit-wait]") {
    // The shove strikes through PlayerMotion_DamageTarget with a priority of a second
    // (lbl_80347B40), which refuses the body while that player's wait on it runs and sets it
    // after every attempt (fxhittime[seat + 1], 0x80086A24), whatever charge it belongs to.
    const bool fresh = GENERATE(false, true); // a new charge taken up ten frames in
    CAPTURE(fresh);
    ChargeScene s(90);
    const f32 whole = s.health();
    s.charge();
    s.frame();
    const f32 once = s.health();
    CHECK(once < whole);
    for (s32 frame = 1; frame < 30; ++frame) {
        CAPTURE(frame);
        if (fresh && frame == 10) {
            s.f.players[0].rammed.clear(); // as the motion forgets a charge that has ended
        }
        s.frame();
        REQUIRE(s.shoving());
        CHECK(s.health() == once);
    }
    // Thirty frames' f32 seconds may fall either side of the second; by the frame after, again.
    s.frame();
    s.frame();
    CHECK(s.health() < once);
    s.f.opponents.close();
}

TEST_CASE("a lightning shield's shock and a charge's blow share one wait on what they strike",
          "[game][player-attacks][charge][shield][hit-wait]") {
    // Both go through PlayerMotion_DamageTarget with a priority of a second (pmotion.c 1655-1657,
    // 1698-1701), so either holds the body off the other for that bearer. In a charge the shock
    // comes first and takes the frame (1693-1695); one refused leaves the shove to the same wait.
    const bool shockFirst = GENERATE(false, true);
    CAPTURE(shockFirst);
    // A long charge, or a short one, which ends well within the second.
    ChargeScene s(shockFirst ? 90 : 6);
    auto& enemies = s.f.opponents.enemies();
    const auto twin =
        enemies.spawn({.kind = kGruntKind, .position = {20, 0, 20}, .placed = true}, {});
    REQUIRE(twin);
    auto& inventory = s.f.players[0].actor.save().progress().inventory;
    inventory.addPowerup(powerup::kArmor, armor::kElectricArmor, 0, 60);
    const PlayerActor& actor = s.f.players[0].actor;
    // What the shock and the shove cost the grunt, struck on its twin.
    const auto shock = [&] {
        s.f.opponents.strikeEnemy(*twin, PlayerAttacks::kLightningShieldDamage,
                                  damage::kElectric | damage::kKnockDown, actor.facing(),
                                  actor.player(), s.f.players);
    };
    const auto shove = [&] {
        s.f.opponents.strikeEnemy(*twin, 3.0f, damage::kKnockDown, actor.facing(), actor.player(),
                                  s.f.players);
    };
    const f32 whole = s.health();
    if (shockFirst) {
        s.frame(); // standing, the shield shocks it
        shock();
        s.charge();
    } else {
        inventory.powerups[0].on = false; // the shield put by, the charge shoves it
        s.charge();
        s.frame();
        shove();
        inventory.powerups[0].on = true;
    }
    REQUIRE(s.health() < whole);
    REQUIRE(s.health() == enemies.healthOf(*twin));
    const f32 once = s.health();
    for (s32 frame = 1; frame < 30; ++frame) {
        CAPTURE(frame);
        s.frame();
        CHECK(s.health() == once);
    }
    // The charge has ended or goes on: either way the shield shocks it once the second is out,
    // and only once.
    REQUIRE(s.shoving() == shockFirst);
    s.frame();
    s.frame();
    shock();
    CHECK(s.health() == enemies.healthOf(*twin));
    s.f.opponents.close();
}

TEST_CASE("a shielded charger burns or shocks the creature ahead of it, and never shoves it",
          "[game][player-attacks][charge][shield][hit-wait]") {
    // A charge's controls ask only for the rush (fn_80088938's 1, 8 or 13), so the fire shield
    // burns the frame's target, never waiting, and the lightning one shocks it; either that
    // strikes takes the frame (state_selected, pmotion.c 1647-1650, 1693-1695), and a refused
    // shock leaves the shove to the wait it shares (1698-1702). The charge is short: its last
    // frame begins in it and ends it.
    const u32 shield = GENERATE(armor::kFireArmor, armor::kElectricArmor);
    const bool fire = shield == armor::kFireArmor;
    CAPTURE(fire);
    ChargeScene s(6);
    auto& enemies = s.f.opponents.enemies();
    const auto twin =
        enemies.spawn({.kind = kGruntKind, .position = {20, 0, 20}, .placed = true}, {});
    REQUIRE(twin);
    s.f.players[0].actor.save().progress().inventory.addPowerup(powerup::kArmor, shield, 0, 60);
    const PlayerActor& actor = s.f.players[0].actor;
    // What the shield deals, struck on the grunt's twin: a burn a frame, or a shock a second.
    const f32 burn = PlayerAttacks::kFireShieldDamage * ChargeScene::kFrame * 30.0f;
    const auto shieldTwin = [&] {
        s.f.opponents.strikeEnemy(*twin, fire ? burn : PlayerAttacks::kLightningShieldDamage,
                                  fire ? damage::kFire : damage::kElectric | damage::kKnockDown,
                                  actor.facing(), actor.player(), s.f.players);
    };
    s.charge();
    for (s32 frame = 0; frame < 10; ++frame) {
        CAPTURE(frame);
        s.frame();
        if (fire || frame == 0) {
            shieldTwin();
        }
        CHECK(s.health() == enemies.healthOf(*twin));
    }
    REQUIRE_FALSE(s.shoving());
    // The burns throw nothing down, as a shove would.
    enemies.update(2, ChargeScene::kFrame, {});
    CHECK(enemies.pushCountOf(s.grunt) == (fire ? 0 : 1));
    s.f.opponents.close();
}

TEST_CASE("a lightning shield's shock holds a great one or the boss a second for its bearer",
          "[game][player-attacks][shield][hit-wait]") {
    // The shock's priority of a second refuses a great one or boss whose four waits still hold
    // the bearer's seat and one (CritterNoHit), and holds the part it struck after every attempt
    // (fn_80037ED0, pmotion.c 3633-3636): one standing against it is shocked once a second. Each
    // shock bursts as the element's hit on what it struck (CritterDamage).
    const bool boss = GENERATE(false, true);
    CAPTURE(boss);
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& bearer = f.players[0];
    bearer.figure = PlayerFigure::load(f.device, root, bearer.actor.save(), Entrance::Skip);
    REQUIRE(bearer.figure);
    bearer.actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kElectricArmor, 0,
                                                        60);
    f.targets.players = f.players;
    auto& critters = f.opponents.critters();
    auto& bosses = f.opponents.bosses();
    if (boss) {
        // Its body, of radius three, half a unit past the bearer's whole width ahead: within
        // the shield's unit.
        bosses.open(f.device, test::headedBodyAssets(), nullptr, {}, 'A');
        REQUIRE(bosses.spawn(boss_type::kChimera, {0, 0, 3 + bearer.actor.reach() + 0.5f}, 0));
        bosses.wake();
    } else {
        // A golem of radius one as far ahead, held where it stands with its clock running.
        critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
        const auto golem = critters.spawnGolem({0, 0, 1 + bearer.actor.reach() + 0.5f}, 0);
        REQUIRE(golem);
        critters.freeze(*golem, std::numeric_limits<s32>::max());
    }
    const std::string_view burst = damage::hitEffect(damage::kElectric, false);
    std::vector<s32> shocked;
    for (s32 frame = 0; frame < 40; ++frame) {
        CAPTURE(frame);
        if (boss) {
            bosses.update(2, 1.0f / 30, {});
        } else {
            critters.update(2, 1.0f / 30, {});
        }
        (void)(boss ? bosses.takeCues() : critters.takeCues());
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
        const auto cues = boss ? bosses.takeCues() : critters.takeCues();
        if (std::ranges::any_of(cues, [&](const CombatCue& cue) { return cue.tree == burst; })) {
            shocked.push_back(frame);
        }
    }
    // Thirty frames' f32 seconds may fall either side of the second.
    REQUIRE(shocked.size() == 2);
    CHECK(shocked[0] == 0);
    CHECK(shocked[1] >= 30);
    CHECK(shocked[1] <= 31);
    f.opponents.close();
}

TEST_CASE("an unshielded charger strikes the creature ahead of it from its charge's first frame",
          "[game][player-attacks][charge][hit-wait]") {
    // The shove strikes in PlayerMotion whatever the shields (pmotion.c 1698-1702), on the frames
    // that begin in the charge (anim, pmotion.c 928): not the one it is asked for in.
    ChargeScene s(90);
    auto& enemies = s.f.opponents.enemies();
    const auto twin =
        enemies.spawn({.kind = kGruntKind, .position = {20, 0, 20}, .placed = true}, {});
    REQUIRE(twin);
    const f32 whole = s.health();
    REQUIRE(enemies.healthOf(*twin) == whole);
    s.charge();
    REQUIRE(s.shoving());
    s.f.attacks.strikeFrameTargets(ChargeScene::kFrame, s.f.players, s.f.targets);
    CHECK(s.health() == whole);
    s.frame(false); // the armour phase alone, with no ram from the motion
    const PlayerActor& actor = s.f.players[0].actor;
    s.f.opponents.strikeEnemy(*twin, 3.0f, EnemyHit::kKnockDown, actor.facing(), actor.player(),
                              s.f.players, true, enemies.positionOf(*twin));
    CHECK(s.health() < whole);
    CHECK(s.health() == enemies.healthOf(*twin));
    s.f.opponents.close();
}

/** Flier 0's step from `from` to where it stands now, both its feet, met as the motion meets
 * it: between the step's collision centres, with the flier's own Auto Attack as `autoAttack`.
 * A step from where it stands is a still body. */
ComboImpact flierStep(Fixture& f, usize thrower, f32 blow, const Vec3& from,
                      bool autoAttack = false) {
    const PlayerActor& actor = f.players[0].actor;
    const Vec3 lift = actor.followPoint() - actor.position();
    return f.attacks.comboImpact(0, thrower, blow, from + lift, actor.followPoint(), autoAttack,
                                 f.players, f.targets);
}

/** What a step answers whose pick is a great one or boss: turned, and held where it was. */
constexpr ComboImpact kHeld{.turns = true, .holds = true};
/** And one that strikes only the level's things: turned, and let go on. */
constexpr ComboImpact kTurned{.turns = true};

TEST_CASE("a charger and a pinball throw down the bodies they run into and pass the swarm by",
          "[game][screens][player-attacks][combo]") {
    // PlayerMotion sweeps the swarm about a flier (three for a charger, four for a pinball)
    // and throws down what it meets, twenty for a charger, its blow for a pinball; the swarm
    // never stops it, so the pair is not held up (pmotion.c 1360, 1407).
    const bool pinball = GENERATE(false, true);
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto spawnAt = [&](const Vec3& position) {
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = position;
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        return *id;
    };
    const s32 against = spawnAt(Vec3{0, 0, 2.5f});
    const s32 afar = spawnAt(Vec3{0, 0, 20});
    const f32 whole = enemies.healthOf(against);
    ComboState& combo = f.players[0].combo;
    combo.role = ComboRole::Thrown;
    combo.partner = 1;
    combo.grabberClass = pinball ? ComboMove::kWarrior : ComboMove::kDwarf;
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const Vec3 still = f.players[0].actor.position();
    CHECK(flierStep(f, 1, blow, still) == ComboImpact{}); // not stopped
    const f32 taken = whole - enemies.healthOf(against);
    CHECK(taken > 0.0f);
    CHECK(taken <= (pinball ? ComboMove::kWarriorBlow : ComboMove::kChargerBodyBlow));
    CHECK(taken > (pinball ? ComboMove::kChargerBodyBlow : 0.0f)); // a pinball's is the heavier
    CHECK(enemies.healthOf(afar) == whole);
    enemies.update(2, 1.0f / 30, {});
    CHECK(enemies.pushCountOf(against) == 1); // thrown down
    const f32 once = enemies.healthOf(against);
    CHECK(flierStep(f, 1, blow, still) == ComboImpact{});
    CHECK(enemies.healthOf(against) == once); // it waits a second for the flier
    f.opponents.close();
}

/** A golem of its own making with a part of each kind: a fist that is not solid, one and a
 * half wide about (4, 3, 0), and a solid torso, a unit wide about (0, 3, 3); its body is a unit
 * wide and two high either side of (0, 2, 0). Its root. */
std::filesystem::path partedGolemAssets() {
    return golemAssets("player-attacks-parted-golem", R"({
      "descriptors":[{"prefix":"BODY","name":"GOLEM","type":3}],
      "types":[{"moveCount":3,"maxHealth":100,"radius":2,"wallRadius":1,
                "originOffset":[0,2,0],"typeFlags":258,"colCount":2}],
      "nodes":[{"nodeName":"BODY","position":[4,3,0],"radius":1.5,"flags":0},
               {"nodeName":"BODY","position":[0,3,3],"radius":1,"flags":8}],
      "moves":[{"name":"READY","anim":"STEP","type":32,"interrupt":60},
               {"name":"KD","anim":"STEP","type":66,"priority":100},
               {"name":"DEATH","anim":"STEP","type":17,"priority":999}]})");
}

/** turboAssets with the warrior's combo-hit row a burst, a strike set going where it lands. */
std::filesystem::path comboHitAssets() {
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"comboHit":0},"moveEffects":[{"tree":"BURST"}],"moveStrikes":[
      {"type":4,"startFrame":1,"radius":12,"arc":-1,"delay":0.1,"amount":50,"effect":0}]})");
    return root;
}

/** How many of the thrower's combo-hit bursts the attacks have set going. */
usize comboHitBursts(const PlayerAttacks& attacks) {
    constexpr usize kStrikeSources = 5;
    return PlayerAttacksTestPeer::keptValues(attacks)[kStrikeSources];
}

TEST_CASE("a pinball meets a great one by its solid parts or else its body",
          "[game][player-attacks][combo]") {
    // PlayerCollideItems meets the great ones through CritterMoveNodeCol in mode 2 (pmotion.c
    // 4170-4173): parts flagged solid (8) the sweep's reach past their own width, else the body
    // that far past its wall radius (critter.c 5689, 5826-5848), a body still dying among them.
    // Fists, wings and legs are never met. A charger's ride sweeps the same way at three. One
    // dying is answered -1 (CritterDamage's state under two, critter.c 5034), so the thrower's
    // combo-hit row bursts only on one standing (0x800827A4).
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    // The flier stands in for its thrower, the fixture's one player.
    const auto root = comboHitAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, partedGolemAssets(), nullptr, {}, 'G');
    const auto golem = critters.spawnGolem({0, 0, 0}, 0);
    REQUIRE(golem);
    // The fist, the torso and the body, where the fixture puts them.
    const auto parts = critters.targets();
    REQUIRE(parts.size() == 3);
    REQUIRE(parts[0].node == 0);
    REQUIRE(parts[0].radius == 1.5f);
    REQUIRE(parts[0].base.x == Approx(4));
    REQUIRE(parts[0].base.z == Approx(0).margin(1e-5));
    REQUIRE(parts[1].node == 1);
    REQUIRE(parts[1].radius == 1.0f);
    REQUIRE(parts[1].base.x == Approx(0).margin(1e-5));
    REQUIRE(parts[1].base.z == Approx(3));
    REQUIRE(parts[2].node == -1);
    REQUIRE(parts[2].radius == 1.0f);
    REQUIRE(parts[2].base.x == Approx(0).margin(1e-5));
    REQUIRE(parts[2].base.z == Approx(0).margin(1e-5));
    REQUIRE(critters.targets(true).size() == 2);
    ComboState& combo = f.players[0].combo;
    combo.role = ComboRole::Thrown;
    combo.partner = 1;
    combo.grabberClass = pinball ? ComboMove::kWarrior : ComboMove::kDwarf;
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const f32 reach = pinball ? ComboMove::kPinballReach : ComboMove::kChargerReach;
    auto& actor = f.players[0].actor;
    const s32 key = actor.player() + 1;
    const f32 whole = critters.healthOf(*golem);
    SECTION("a fist that is not solid is passed by") {
        // Within the sweep and its width of the fist alone.
        actor.place(Vec3{4 + reach + 1, 0, 0});
        CHECK(flierStep(f, 0, blow, actor.position()) == ComboImpact{});
        CHECK(critters.healthOf(*golem) == whole);
        CHECK_FALSE(critters.hitWaiting(*golem, key));
        CHECK(comboHitBursts(f.attacks) == 0);
    }
    SECTION("a solid torso stops it and is struck") {
        actor.place(Vec3{0, 0, 3 + reach + 0.5f});
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(critters.healthOf(*golem) < whole);
        CHECK(comboHitBursts(f.attacks) == 1);
    }
    SECTION("the body stops it and is struck") {
        actor.place(Vec3{-(reach + 0.5f), 0, 0});
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(critters.healthOf(*golem) < whole);
        CHECK(comboHitBursts(f.attacks) == 1);
    }
    SECTION("a body still dying stops it, though it takes no harm") {
        EnemyHit slay;
        slay.damage = 10000;
        slay.player = 0;
        critters.hurt(*golem, slay);
        REQUIRE(critters.dying(*golem));
        const f32 left = critters.healthOf(*golem);
        actor.place(Vec3{-(reach + 0.5f), 0, 0});
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(critters.healthOf(*golem) == left);
        CHECK(critters.dying(*golem));
        CHECK(comboHitBursts(f.attacks) == 0);
        // It waits for the flier all the same (fn_80037ED0 after CritterDamage, pmotion.c 3634).
        CHECK(critters.hitWaiting(*golem, key));
    }
    f.attacks.clear();
    f.opponents.close();
    f.effects.clear();
}

TEST_CASE("a pinball strikes a boss's body and is turned by it", "[game][player-attacks][combo]") {
    // CritterMoveNodeCol walks the whole pool, the boss among the great ones, and meets one with
    // no solid part by its body (critter.c 5811-5848). PlayerMotion strikes it as it strikes a
    // great one, knocking it down for a pinball's 50 or a ride's 20 (0x80082764-0x800827A0), and
    // stops and turns the body whatever the blow did (0x800827FC-0x80082818). Asleep or dying it
    // takes nothing: CritterDamage answers -1 (critter.c 5034), and the thrower's combo-hit row
    // bursts only where it answered (0x800827A4). Every attempt holds it a second for the flier
    // (fn_80037ED0, pmotion.c 3634), within which it refuses the blow and still turns the body.
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    // The flier stands in for its thrower, the fixture's one player.
    const auto root = comboHitAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& flier = f.players[0];
    flier.figure = PlayerFigure::load(f.device, root, flier.actor.save(), Entrance::Skip);
    REQUIRE(flier.figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    const auto bursts = [&] { return comboHitBursts(f.attacks); };
    auto& bosses = f.opponents.bosses();
    bosses.open(f.device, test::headedBodyAssets(), nullptr, {}, 'A');
    REQUIRE(bosses.spawn(boss_type::kChimera, Vec3{0}, 0));
    // Its body, three wide about its anchor, then its two heads, two wide about the same.
    const auto bodies = bosses.targets(true);
    REQUIRE(bodies.size() == 3);
    for (usize body = 0; body < bodies.size(); ++body) {
        REQUIRE(bodies[body].node == -1);
        REQUIRE(bodies[body].radius == (body == 0 ? 3.0f : 2.0f));
        REQUIRE(bodies[body].base.x == Approx(0).margin(1e-5));
        REQUIRE(bodies[body].base.z == Approx(0).margin(1e-5));
    }
    ComboState& combo = flier.combo;
    combo.role = ComboRole::Thrown;
    combo.partner = 1;
    combo.grabberClass = pinball ? ComboMove::kWarrior : ComboMove::kDwarf;
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const f32 reach = pinball ? ComboMove::kPinballReach : ComboMove::kChargerReach;
    auto& actor = flier.actor;
    const s32 key = actor.player() + 1;
    // Within the sweep of the body's near side, and beyond the heads'.
    const Vec3 near{0, 0, -(3 + reach - 0.5f)};
    REQUIRE(bursts() == 0);
    SECTION("awake, its body stops it and takes the blow") {
        bosses.wake();
        const f32 whole = bosses.view().health;
        actor.place(near);
        // Its body is the step's pick.
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        // One player in the game: the boss takes its whole share.
        const f32 struck = pinball ? ComboMove::kWarriorBlow : ComboMove::kChargerBodyBlow;
        CHECK(bosses.view().health == Approx(whole - struck));
        CHECK(bosses.hitWaiting(key, Bosses::kTargetId));
        CHECK(bursts() == 1);
        // Held a second: still the pick, refused, though it still holds and turns the body.
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(bosses.view().health == Approx(whole - struck));
        CHECK(bursts() == 1);
    }
    SECTION("beyond the sweep it is passed by") {
        bosses.wake();
        const f32 whole = bosses.view().health;
        actor.place(Vec3{0, 0, -(3 + reach + 0.5f)});
        CHECK(flierStep(f, 0, blow, actor.position()) == ComboImpact{});
        CHECK(bosses.view().health == whole);
        CHECK_FALSE(bosses.hitWaiting(key));
        CHECK(bursts() == 0);
    }
    SECTION("asleep, it stops it, though it takes no harm") {
        const f32 whole = bosses.view().health;
        actor.place(near);
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(bosses.view().health == whole);
        CHECK_FALSE(bosses.view().awake);
        CHECK(bursts() == 0);
        CHECK(bosses.hitWaiting(key));
    }
    SECTION("still dying, it stops it, though it takes no harm") {
        bosses.wake();
        EnemyHit slay;
        slay.damage = 10000;
        slay.player = 0;
        bosses.hurt(slay);
        REQUIRE_FALSE(bosses.view().alive);
        REQUIRE(bosses.targets(true).size() == 1);
        const f32 left = bosses.view().health;
        actor.place(near);
        CHECK(flierStep(f, 0, blow, actor.position()) == kHeld);
        CHECK(bosses.view().health == left);
        CHECK(bursts() == 0);
    }
    f.attacks.clear();
    f.opponents.close();
    f.effects.clear();
}

/** The fixture's player as a flier in the air: a warrior's pinball, or the ride a dwarf
 * steers. */
void throwFlier(Fixture& f, bool pinball) {
    ComboState& combo = f.players[0].combo;
    combo.role = ComboRole::Thrown;
    combo.partner = 1;
    combo.grabberClass = pinball ? ComboMove::kWarrior : ComboMove::kDwarf;
}

TEST_CASE("a pinball strikes one body a step, the nearest to where it goes",
          "[game][player-attacks][combo][hit-wait]") {
    // PlayerCollideItems answers one thing a step (pmotion.c 4101-4189): the one of the swarm
    // whose contact lies nearest the step's end, and PlayerMotion strikes only that (1389-1395).
    // A pick still waiting for the flier refuses the blow (0x80086A24), and nothing else met takes
    // it in its place. The pick goes by where each is met, whichever came into the level first.
    const bool pinball = GENERATE(true, false);
    const bool aheadFirst = GENERATE(true, false);
    CAPTURE(pinball, aheadFirst);
    const auto root = turboAssets();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const f32 reach = pinball ? ComboMove::kPinballReach : ComboMove::kChargerReach;
    // A unit along +z; one grunt level with where the step ends, one level with its middle, both
    // within the sweep of where it ends.
    const EnemySpawn atEnd{.kind = kGruntKind, .position = {0.8f * reach, 0, 1}, .placed = true};
    const EnemySpawn atMiddle{
        .kind = kGruntKind, .position = {-0.8f * reach, 0, 0.5f}, .placed = true};
    std::optional<s32> ahead;
    std::optional<s32> aside;
    if (aheadFirst) {
        ahead = enemies.spawn(atEnd, {});
        aside = enemies.spawn(atMiddle, {});
    } else {
        aside = enemies.spawn(atMiddle, {});
        ahead = enemies.spawn(atEnd, {});
    }
    REQUIRE(ahead);
    REQUIRE(aside);
    const f32 whole = enemies.healthOf(*ahead);
    REQUIRE(enemies.healthOf(*aside) == whole);
    auto& actor = f.players[0].actor;
    actor.place(Vec3{0, 0, 1});
    const Vec3 from{0, 0, 0};
    CHECK(flierStep(f, 1, blow, from) == ComboImpact{}); // the swarm never stops it
    CHECK(enemies.healthOf(*ahead) < whole);
    CHECK(enemies.healthOf(*aside) == whole);
    const f32 once = enemies.healthOf(*ahead);
    CHECK(enemies.hitWaiting(*ahead, static_cast<usize>(actor.player() + 1)));
    // The same step again within the second: the same pick, refused.
    CHECK(flierStep(f, 1, blow, from) == ComboImpact{});
    CHECK(enemies.healthOf(*ahead) == once);
    CHECK(enemies.healthOf(*aside) == whole);
    f.opponents.close();
}

TEST_CASE("a pinball strikes a great one met nearer where it goes than the swarm, else the swarm",
          "[game][player-attacks][combo][hit-wait]") {
    // The first great one or boss met takes PlayerCollideItems' pick from the swarm only when its
    // contact lies strictly nearer the step's end (pmotion.c 4179-4186), and PlayerMotion strikes
    // the pick alone (1389-1395): a great one stops and turns the flier, the swarm is passed
    // through. The step runs a unit along +z; one stands straight ahead, met where it ends, the
    // other beside its middle, met half a unit back.
    const bool pinball = GENERATE(true, false);
    const bool golemAhead = GENERATE(true, false);
    CAPTURE(pinball, golemAhead);
    const auto root = turboAssets();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const f32 reach = pinball ? ComboMove::kPinballReach : ComboMove::kChargerReach;
    const Vec3 ahead{0, 0, 2.5f};
    const Vec3 beside{-0.8f * reach, 0, 0.5f};
    const auto golem = critters.spawnGolem(golemAhead ? ahead : beside, 0);
    REQUIRE(golem);
    critters.freeze(*golem, std::numeric_limits<s32>::max());
    REQUIRE(critters.targets(true).size() == 1); // its body, a unit wide
    REQUIRE(critters.targets(true)[0].radius == 1.0f);
    const auto grunt = enemies.spawn(
        {.kind = kGruntKind, .position = golemAhead ? beside : ahead, .placed = true}, {});
    REQUIRE(grunt);
    auto& actor = f.players[0].actor;
    const s32 key = actor.player() + 1;
    const f32 golemWhole = critters.healthOf(*golem);
    const f32 gruntWhole = enemies.healthOf(*grunt);
    actor.place(Vec3{0, 0, 1});
    // Only a great one picked turns and holds it.
    CHECK(flierStep(f, 1, blow, Vec3{0}) == (golemAhead ? kHeld : ComboImpact{}));
    if (golemAhead) {
        CHECK(critters.healthOf(*golem) < golemWhole);
        CHECK(critters.hitWaiting(*golem, key));
        CHECK(enemies.healthOf(*grunt) == gruntWhole);
        CHECK_FALSE(enemies.hitWaiting(*grunt, static_cast<usize>(key)));
    } else {
        CHECK(enemies.healthOf(*grunt) < gruntWhole);
        CHECK(enemies.hitWaiting(*grunt, static_cast<usize>(key)));
        CHECK(critters.healthOf(*golem) == golemWhole);
        CHECK_FALSE(critters.hitWaiting(*golem, key));
    }
    f.opponents.close();
}

TEST_CASE("a pinball picks what it meets once the barrel it breaks has let out what it held",
          "[game][player-attacks][combo][hit-wait]") {
    // PlayerMotion's first item pass strikes the level's things along the step (pmotion.c
    // 1124-1149) before PlayerCollideItems picks the creature (1365), so what a broken barrel
    // lets out is met with the rest. Here one of the swarm comes out where the step ends, nearer
    // than a golem beside its middle, and takes the pick: the flier is turned by the barrel but
    // passes on unheld, and the golem it would have met alone is spared. Let nothing out, and the
    // golem is the pick.
    const bool letsOut = GENERATE(true, false);
    CAPTURE(letsOut);
    const auto root = turboAssets();
    Fixture f;
    writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0],"flags":4100}],"itemInfos":[
      {"type":2,"subtype":43,"name":"BARREL","radius":0.5,"height":3,"hitPoints":1,"armor":0},
      {"type":4,"name":"GRU"}],
      "itemInstances":[{"info":0,"position":[0,0,3.2],"params":[1,0,0,0,1,0,0,0,0,0,0,0]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    const auto golem = critters.spawnGolem({3, 0, 0.5f}, 0);
    REQUIRE(golem);
    critters.freeze(*golem, std::numeric_limits<s32>::max());
    std::optional<s32> released;
    f.fixtureEvents.releaseEnemy = [&](s32, const Vec3& at, s32) {
        if (letsOut) {
            released = enemies.spawn({.kind = kGruntKind, .position = at, .placed = true}, {});
        }
        return released.has_value();
    };
    throwFlier(f, true);
    auto& actor = f.players[0].actor;
    const s32 key = actor.player() + 1;
    const f32 golemWhole = critters.healthOf(*golem);
    // A unit along +z: the barrel's near side is within the flier's touch of where it ends.
    actor.place(Vec3{0, 0, 1});
    CHECK(flierStep(f, 1, ComboMove::kWarriorBlow, Vec3{0}) == (letsOut ? kTurned : kHeld));
    CHECK_FALSE(f.fixtures.barrels().standing(0));
    CHECK(released.has_value() == letsOut);
    if (letsOut) {
        CHECK(enemies.hitWaiting(*released, static_cast<usize>(key)));
        const auto fresh =
            enemies.spawn({.kind = kGruntKind, .position = {0, 0, 100}, .placed = true}, {});
        REQUIRE(fresh);
        CHECK(enemies.healthOf(*released) < enemies.healthOf(*fresh));
        CHECK(critters.healthOf(*golem) == golemWhole);
        CHECK_FALSE(critters.hitWaiting(*golem, key));
    } else {
        CHECK(critters.healthOf(*golem) < golemWhole);
        CHECK(critters.hitWaiting(*golem, key));
    }
    f.fixtures.clear();
    f.opponents.close();
}

TEST_CASE("a pinball strikes the same body again after a second",
          "[game][player-attacks][combo][hit-wait]") {
    // PlayerMotion strikes the flier's pick with a priority of a second (lbl_80347B40): the body
    // refuses that flier's blows until fxhittime[seat + 1] runs out, and a refused attempt sets
    // no new wait (0x80086A24). Over a flight of eight seconds the same body is struck again.
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    const auto root = turboAssets();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto grunt =
        enemies.spawn({.kind = kGruntKind, .position = {0, 0, 2.5f}, .placed = true}, {});
    REQUIRE(grunt);
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const auto& actor = f.players[0].actor;
    const f32 whole = enemies.healthOf(*grunt);
    flierStep(f, 1, blow, actor.position());
    const f32 once = enemies.healthOf(*grunt);
    CHECK(once < whole);
    enemies.update(0, 0.5f, {});
    flierStep(f, 1, blow, actor.position());
    CHECK(enemies.healthOf(*grunt) == once);
    enemies.update(0, 0.6f, {});
    flierStep(f, 1, blow, actor.position());
    CHECK(enemies.healthOf(*grunt) < once);
    f.opponents.close();
}

TEST_CASE("a pinball's or a ride's blow throws one of the swarm up as the charge's does",
          "[game][player-attacks][combo][charge]") {
    // PlayerMotion_DamageTarget lifts every blow it deals by a twentieth of it, at most two
    // (pmotion.c 3611-3614), the flier's (1391-1395) as much as the shove's: a pinball's 50 by
    // two, a ride's 20 by one. The swarm takes that push (damage_enemy, enemy.c 6081-6083, then
    // its cap of forty, 5636-5642), so a body struck goes up, and less far back than flat.
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    const auto root = turboAssets();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto spawnAt = [&](const Vec3& position) {
        const auto id =
            enemies.spawn({.kind = kGruntKind, .position = position, .placed = true}, {});
        REQUIRE(id);
        return *id;
    };
    const s32 met = spawnAt({0, 0, 2.5f});
    const s32 lifted = spawnAt({40, 0, 40});
    const s32 flat = spawnAt({-40, 0, 40});
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const f32 dealt = pinball ? ComboMove::kWarriorBlow : ComboMove::kChargerBodyBlow;
    const auto& actor = f.players[0].actor;
    const Vec3 facing = actor.facing();
    const Vec3 knock{facing.x, pinball ? 2.0f : 1.0f, facing.z};
    const std::array bodies{met, lifted, flat};
    std::array<Vec3, 3> starts{};
    for (usize i = 0; i < bodies.size(); ++i) {
        starts[i] = enemies.positionOf(bodies[i]);
    }
    CHECK(flierStep(f, 1, blow, actor.position()) == ComboImpact{});
    f.opponents.strikeEnemy(lifted, dealt, EnemyHit::kKnockDown, knock, actor.player(), f.players,
                            true, starts[1]);
    f.opponents.strikeEnemy(flat, dealt, EnemyHit::kKnockDown, facing, actor.player(), f.players,
                            true, starts[2]);
    enemies.update(2, 1.0f / 30, {});
    std::array<Vec3, 3> moved{};
    for (usize i = 0; i < bodies.size(); ++i) {
        moved[i] = enemies.positionOf(bodies[i]) - starts[i];
    }
    CHECK(moved[0].x == Approx(moved[1].x).margin(1e-4f));
    CHECK(moved[0].y == Approx(moved[1].y).margin(1e-4f));
    CHECK(moved[0].z == Approx(moved[1].z).margin(1e-4f));
    CHECK(moved[0].y > moved[2].y + 0.1f);
    CHECK(moved[0].z < moved[2].z - 0.1f);
    f.opponents.close();
}

TEST_CASE("the thrower's combo-hit row bursts where its flier's blow is answered, never where it "
          "is refused",
          "[game][player-attacks][combo][hit-wait]") {
    // PlayerMotion bursts the thrower's combo-hit row only where PlayerMotion_DamageTarget answers
    // (0x800827A4), which refuses a pick still waiting for the flier before it deals anything
    // (0x80086A24): of the swarm or a great one alike, a second strike within the second bursts
    // nothing, and one after it does.
    const bool pinball = GENERATE(true, false);
    const bool greatOne = GENERATE(true, false);
    CAPTURE(pinball, greatOne);
    // The flier stands in for its thrower, the fixture's one player.
    const auto root = comboHitAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    s32 id = 0;
    if (greatOne) {
        const auto golem = critters.spawnGolem({0, 0, 3}, 0);
        REQUIRE(golem);
        critters.freeze(*golem, std::numeric_limits<s32>::max());
        id = *golem;
    } else {
        const auto grunt =
            enemies.spawn({.kind = kGruntKind, .position = {0, 0, 2.5f}, .placed = true}, {});
        REQUIRE(grunt);
        id = *grunt;
    }
    const auto health = [&] { return greatOne ? critters.healthOf(id) : enemies.healthOf(id); };
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const auto& actor = f.players[0].actor;
    const f32 whole = health();
    flierStep(f, 0, blow, actor.position());
    const f32 once = health();
    CHECK(once < whole);
    CHECK(comboHitBursts(f.attacks) == 1);
    flierStep(f, 0, blow, actor.position());
    CHECK(health() == once);
    CHECK(comboHitBursts(f.attacks) == 1);
    if (greatOne) {
        critters.update(6, 1.1f, {});
    } else {
        enemies.update(0, 1.1f, {});
    }
    flierStep(f, 0, blow, actor.position());
    CHECK(health() < once);
    CHECK(comboHitBursts(f.attacks) == 2);
    f.attacks.clear();
    f.opponents.close();
    f.effects.clear();
}

TEST_CASE("the thrower's combo-hit row bursts where PlayerCollideItems puts its flier's step at "
          "the pick",
          "[game][player-attacks][combo]") {
    // PlyrSfxDoDamage bursts the pick's row at PlayerCollideItems' hit (0x800827F4 passes
    // r1+0x198, as 0x80082794 passes it to PlayerMotion_DamageTarget): with the flier's own Auto
    // Attack, where the step met the pick, its point nearest the pick's middle; without it, with
    // the one creature met, the step's end put out from its middle to the flier's sweep and its
    // width cut to a whole number, by the fast length; with two met, where the step began
    // (pmotion.c 4189-4232). The step crosses a grunt's front, passing three off its middle.
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    // The flier stands in for its thrower, the fixture's one player.
    const auto root = comboHitAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto grunt =
        enemies.spawn({.kind = kGruntKind, .position = {0, 0, 10}, .placed = true}, {});
    REQUIRE(grunt);
    REQUIRE(enemies.radiusOf(*grunt) == 1.5f);
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const Vec3 from{-2, 0, 7};
    f.players[0].actor.place(Vec3{2, 0, 7});
    const auto burst = [&] {
        REQUIRE(comboHitBursts(f.attacks) == 1);
        REQUIRE(f.attacks.strikes().count() == 1);
        return f.attacks.strikes().strike(0).position;
    };
    SECTION("with the flier's Auto Attack, where the step met the grunt") {
        flierStep(f, 0, blow, from, true);
        const Vec3 at = burst();
        CHECK(at.x == Approx(0).margin(1e-5));
        CHECK(at.y == Approx(0).margin(1e-5));
        CHECK(at.z == Approx(7));
    }
    SECTION("without it, at the point the grunt puts the step's end out to") {
        // The end lies (2, -3) off the grunt's middle, 3.666 by the fast length; it is put out to
        // the sweep and a unit, five for a pinball and four for a charger.
        flierStep(f, 0, blow, from, false);
        const f32 scale = ((pinball ? 5.0f : 4.0f) - 3.666f) / 3.666f;
        const Vec3 at = burst();
        CHECK(at.x == Approx(2 + 2 * scale));
        CHECK(at.y == Approx(0).margin(1e-5));
        CHECK(at.z == Approx(7 - 3 * scale));
    }
    SECTION("without it, with two met, where the step began") {
        REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {4, 0, 7}, .placed = true}, {}));
        flierStep(f, 0, blow, from, false);
        CHECK(burst() == from);
    }
    f.attacks.clear();
    f.opponents.close();
    f.effects.clear();
}

TEST_CASE("the thrower's combo-hit row bursts at the step's end for the level's things its flier "
          "strikes, then again for its pick",
          "[game][player-attacks][combo]") {
    // PlayerMotion bursts the thrower's row in its first item pass at the step's end (pmotion.c
    // 1145) and again in its creature pass at PlayerCollideItems' hit (0x800827F4), so a step
    // that breaks a barrel and strikes a grunt bursts twice, the barrel's first.
    const auto root = comboHitAssets();
    Fixture f;
    writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0],"flags":4100}],"itemInfos":[
      {"type":2,"subtype":43,"name":"BARREL","radius":0.5,"height":3,"hitPoints":1,"armor":0},
      {"type":4,"name":"GRU"}],
      "itemInstances":[{"info":0,"position":[0,0,3.2],"params":[1,0,0,0,1,0,0,0,0,0,0,0]}]})");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    REQUIRE(f.classes.load(root / "pdata"));
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .position = {3, 0, 1}, .placed = true}, {}));
    f.fixtureEvents.releaseEnemy = [](s32, const Vec3&, s32) { return false; };
    throwFlier(f, true);
    // A unit along +z: the barrel's near side is within the flier's touch of where it ends, and
    // the grunt three off that end is put out to a pinball's sweep and a unit, at x -2.
    f.players[0].actor.place(Vec3{0, 0, 1});
    CHECK(flierStep(f, 0, ComboMove::kWarriorBlow, Vec3{0}) == kTurned);
    CHECK_FALSE(f.fixtures.barrels().standing(0));
    REQUIRE(comboHitBursts(f.attacks) == 2);
    REQUIRE(f.attacks.strikes().count() == 2);
    CHECK(f.attacks.strikes().strike(0).position == Vec3{0, 0, 1});
    const Vec3 pick = f.attacks.strikes().strike(1).position;
    CHECK(pick.x == Approx(-2));
    CHECK(pick.y == Approx(0).margin(1e-5));
    CHECK(pick.z == Approx(1));
    f.attacks.clear();
    f.fixtures.clear();
    f.opponents.close();
    f.effects.clear();
}

TEST_CASE("a charge's blow within the second holds the pinball's",
          "[game][player-attacks][charge][combo][hit-wait]") {
    // The shove, the lightning shock and the flier all strike through PlayerMotion_DamageTarget
    // with a priority of a second (pmotion.c 1391-1395, 1655-1657, 1699-1701), so one holds the
    // body from the others for that player.
    ChargeScene s(90);
    const f32 whole = s.health();
    s.charge();
    s.frame();
    const f32 once = s.health();
    REQUIRE(once < whole);
    throwFlier(s.f, true);
    const PlayerActor& actor = s.f.players[0].actor;
    flierStep(s.f, 1, ComboMove::kWarriorBlow, actor.position());
    CHECK(s.health() == once);
    // Thirty frames' f32 seconds may fall either side of the second; by the frame after, again.
    for (s32 frame = 0; frame < 31; ++frame) {
        s.f.opponents.enemies().update(0, ChargeScene::kFrame, {});
    }
    flierStep(s.f, 1, ComboMove::kWarriorBlow, actor.position());
    CHECK(s.health() < once);
    s.f.opponents.close();
}

TEST_CASE("a great one whose own attack starts as a pinball's wait runs may be struck again "
          "within the second",
          "[game][player-attacks][combo][hit-wait]") {
    // A great one keeps four timed waits (unk4E0): the flier's hold under its seat and one takes
    // the first that has run out, else the one with the least time left (fn_80037ED0), and every
    // effect the great one starts holds one for 999 seconds (CritterDoTexmodNode, critter.c
    // 2537-2540). With all four busy the flier's second takes the place of an attack's, and the
    // next attack's takes its place in turn, so the flier strikes again within the second. A
    // great one that waits still stops and turns the flier (pmotion.c 1407-1411).
    const bool pinball = GENERATE(true, false);
    CAPTURE(pinball);
    constexpr f32 kOwnEffectWait = 999.0f; ///< what CritterDoTexmodNode holds for
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, turboAssets(), 1},
                     f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, plainGolemAssets(), nullptr, {}, 'G');
    const auto golem = critters.spawnGolem({0, 0, 3}, 0);
    REQUIRE(golem);
    critters.freeze(*golem, std::numeric_limits<s32>::max());
    for (s32 attack = 0; attack < 4; ++attack) {
        critters.holdHits(*golem, Combatant::kOwnEffectKey, kOwnEffectWait);
    }
    throwFlier(f, pinball);
    const f32 blow = pinball ? ComboMove::kWarriorBlow : ComboMove::kDwarfBlow;
    const auto& actor = f.players[0].actor;
    const s32 key = actor.player() + 1;
    const f32 whole = critters.healthOf(*golem);
    CHECK(flierStep(f, 1, blow, actor.position()) == kHeld);
    const f32 once = critters.healthOf(*golem);
    CHECK(once < whole);
    CHECK(critters.hitWaiting(*golem, key));
    // Still held: refused, though it holds and turns the flier.
    CHECK(flierStep(f, 1, blow, actor.position()) == kHeld);
    CHECK(critters.healthOf(*golem) == once);
    // The great one starts another attack's effect, which takes the flier's place.
    critters.holdHits(*golem, Combatant::kOwnEffectKey, kOwnEffectWait);
    CHECK_FALSE(critters.hitWaiting(*golem, key));
    critters.update(6, 0.1f, {});
    CHECK(flierStep(f, 1, blow, actor.position()) == kHeld);
    CHECK(critters.healthOf(*golem) < once);
    f.opponents.close();
}

TEST_CASE("a charge and a pinball still break what they are held off at a whole width",
          "[game][player-attacks][charge][combo][item-width]") {
    // The level's items hold a body its whole width off (PlayerCollideEnemies at col_radius,
    // pmotion.c 1124-1135), so the charge's ram and the combo's flier reach what they break a
    // margin past that width, not past the footprint.
    Fixture f;
    const auto root = turboAssets();
    auto& actor = f.players[0].actor;
    REQUIRE(actor.reach() == 1.5f);
    SECTION("a charge at 60 Hz from rest breaks the barrel it runs into") {
        writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
          {"name":"BODY","position":[-100,0,0],"flags":4100}],"itemInfos":[
          {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
           "hitPoints":1,"armor":0}],
          "itemInstances":[{"info":0,"position":[0,0,4]}]})");
        // Ground to stand on (a floor's flags), which the charge and the fixtures' push take
        // the body along.
        writeTextFile(root / "PLAYERS/WAR/YEL/collision.json", R"({"objects":[
          {"object":0,"normals":[0,1,0,0,1,0],
           "vertices":[-100,0,-100,100,0,100,100,0,-100,-100,0,-100,-100,0,100,100,0,100]}]})");
        LevelRef level;
        level.directory = "PLAYERS/WAR/YEL";
        REQUIRE(f.world.load(f.device, root, level));
        f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
        REQUIRE(f.fixtures.barrels().size() == 1);
        const Obstacle box = f.fixtures.barrels().barrel(0).box;
        const f32 side = box.centre.z - box.halfAlong;
        // A 60 Hz step of the charge falls short of the margin, so a ram measured from the
        // footprint would never meet a barrel the body is held a whole width off.
        constexpr f32 kStep = 1.0f / 60;
        const f32 stride = actor.speed() * PlayerAnimator::kChargePace * kStep;
        REQUIRE(stride < actor.reach() - actor.radius() - PlayerAttacks::kRamReach);
        // Each step the charge goes on along its facing, rams, then the fixtures hold the body
        // off, PartyMotion's order (the ram inside motion, LevelFixtures::update after it).
        f32 nearest = side - actor.position().z;
        for (s32 tick = 0; tick < 60 && f.fixtures.barrels().standing(0); ++tick) {
            actor.update(MoveInput{{0, 1}, 1}, 0, kStep, &f.world.collision(),
                         PlayerAnimator::kChargePace);
            f.attacks.ramBarrels(0, f.players, f.targets);
            f.fixtures.update(1, kStep, f.players, f.fixtureHost);
            if (f.fixtures.barrels().standing(0)) {
                nearest = std::min(nearest, side - actor.position().z);
            }
        }
        CHECK_FALSE(f.fixtures.barrels().standing(0));
        CHECK(nearest >= actor.reach() - 1e-4f);
        f.fixtures.clear();
    }
    SECTION("a charge at 60 Hz from rest strikes the safe rock it runs into") {
        writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
          {"name":"BODY","position":[-100,0,0],"flags":4100}],"itemInfos":[
          {"type":10,"subtype":41,"name":"ROCK","collisionType":1,
           "radius":2.3,"height":5,"hitPoints":40,"armor":10}],
          "itemInstances":[{"info":0,"position":[0,0,6],
           "params":[41,0,3,0,0,0,0,0,0,0,0,0]}]})");
        writeTextFile(root / "PLAYERS/WAR/YEL/collision.json", R"({"objects":[
          {"object":0,"normals":[0,1,0,0,1,0],
           "vertices":[-100,0,-100,100,0,100,100,0,-100,-100,0,-100,-100,0,100,100,0,100]}]})");
        LevelRef level;
        level.directory = "PLAYERS/WAR/YEL";
        REQUIRE(f.world.load(f.device, root, level));
        f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
        const SafeRocks& rocks = f.fixtures.safeRocks();
        REQUIRE(rocks.size() == 1);
        REQUIRE(rocks.standing(0));
        const s32 whole = rocks.rock(0).health;
        constexpr f32 kStep = 1.0f / 60;
        bool struck = false;
        for (s32 tick = 0; tick < 90 && !struck; ++tick) {
            actor.update(MoveInput{{0, 1}, 1}, 0, kStep, &f.world.collision(),
                         PlayerAnimator::kChargePace);
            f.attacks.ramBarrels(0, f.players, f.targets);
            f.fixtures.update(1, kStep, f.players, f.fixtureHost);
            struck = rocks.rock(0).health < whole;
        }
        CHECK(struck);
        // Held off it by the whole width, never within the footprint's reach of it.
        CHECK_FALSE(rocks.rock(0).obstacle.touchedBy(actor.position(), actor.radius(),
                                                     PlayerAttacks::kRamReach));
        f.fixtures.clear();
    }
    SECTION("a pinball strikes a barrel and a safe rock a whole width and the margin off") {
        writeTextFile(root / "PLAYERS/WAR/YEL/world.json", R"({"objects":[
          {"name":"BODY","position":[-100,0,0],"flags":4100}],"itemInfos":[
          {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
           "hitPoints":1,"armor":0},
          {"type":10,"subtype":41,"name":"ROCK","collisionType":1,
           "radius":2.3,"height":5,"hitPoints":40,"armor":10}],
          "itemInstances":[{"info":0,"position":[0,0,4]},
           {"info":1,"position":[20,0,6],"params":[41,0,3,0,0,0,0,0,0,0,0,0]}]})");
        LevelRef level;
        level.directory = "PLAYERS/WAR/YEL";
        REQUIRE(f.world.load(f.device, root, level));
        f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
        REQUIRE(f.fixtures.barrels().size() == 1);
        const SafeRocks& rocks = f.fixtures.safeRocks();
        REQUIRE(rocks.size() == 1);
        ComboState& combo = f.players[0].combo;
        combo.role = ComboRole::Thrown;
        combo.partner = 1;
        combo.grabberClass = ComboMove::kWarrior;
        const Obstacle barrel = f.fixtures.barrels().barrel(0).box;
        const f32 barrelSide = barrel.centre.z - barrel.halfAlong;
        actor.place(Vec3{0, 0, barrelSide - 1.9f});
        flierStep(f, 1, ComboMove::kWarriorBlow, actor.position());
        CHECK(f.fixtures.barrels().standing(0));
        actor.place(Vec3{0, 0, barrelSide - 1.7f});
        CHECK(flierStep(f, 1, ComboMove::kWarriorBlow, actor.position()) == kTurned);
        CHECK_FALSE(f.fixtures.barrels().standing(0));
        const s32 whole = rocks.rock(0).health;
        const Obstacle& rock = rocks.rock(0).obstacle;
        const f32 rockSide =
            rock.centre.z - (rock.cylinderRadius > 0 ? rock.cylinderRadius : rock.halfAlong);
        actor.place(Vec3{20, 0, rockSide - 1.9f});
        flierStep(f, 1, ComboMove::kWarriorBlow, actor.position());
        CHECK(rocks.rock(0).health == whole);
        actor.place(Vec3{20, 0, rockSide - 1.7f});
        CHECK(flierStep(f, 1, ComboMove::kWarriorBlow, actor.position()) == kTurned);
        CHECK(rocks.rock(0).health < whole);
        f.fixtures.clear();
    }
    SECTION("a pinball strikes a generator a whole width and the margin off") {
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        auto& enemies = f.opponents.enemies();
        enemies.open(f.device, root, nullptr, 8, EnemyScales{.health = 100}, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        ItemInfo info;
        info.type = ItemInfo::kGenerator;
        info.name = "BOSSGEN";
        info.hitPoints = 500;
        info.height = 6;
        info.xSize = 2;
        info.zSize = 2;
        Mat4 placement{1};
        placement[3] = Vec4{0, 0, 10, 1};
        auto& generators = f.opponents.generators();
        REQUIRE(generators.placeBoss(f.device, info, f.weapons, enemies, kGruntKind, placement,
                                     nullptr));
        const f32 side = generators.positionOf(0).z - generators.boxOf(0).halfAlong;
        ComboState& combo = f.players[0].combo;
        combo.role = ComboRole::Thrown;
        combo.partner = 1;
        combo.grabberClass = ComboMove::kWarrior;
        const f32 whole = generators.healthOf(0);
        actor.place(Vec3{0, 0, side - 1.9f});
        CHECK(flierStep(f, 1, ComboMove::kWarriorBlow, actor.position()) == ComboImpact{});
        CHECK(generators.healthOf(0) == whole);
        actor.place(Vec3{0, 0, side - 1.7f});
        CHECK(flierStep(f, 1, ComboMove::kWarriorBlow, actor.position()) == kTurned);
        CHECK(generators.healthOf(0) < whole);
        f.opponents.close();
    }
}

TEST_CASE("flying turbo strikes reach short enemies without dealing damage every frame",
          "[game][screens][player-attacks][turbo-contacts][alpha-area-height]") {
    const auto root = turboAssets();
    for (const s32 hz : {30, 60, 120}) {
        CAPTURE(hz);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        auto& player = f.players[0];
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        EnemyScales scales;
        scales.health = 100;
        auto& enemies = f.opponents.enemies();
        enemies.open(f.device, root, nullptr, 4, scales, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = Vec3{0, 0, 20};
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        spawn.position.y = 40;
        const auto above = enemies.spawn(spawn, {});
        REQUIRE(above);
        spawn.position.y = -40;
        const auto below = enemies.spawn(spawn, {});
        REQUIRE(below);
        const f32 before = enemies.healthOf(*id);
        player.turbo.add(100);
        const f32 seconds = 1.0f / static_cast<f32>(hz);
        s32 contacts = 0;
        for (s32 frame = 0; frame < hz * 2; ++frame) {
            player.figure->animate(0, 1, seconds,
                                   frame == 0 ? PlayerDeed::TurboFull : PlayerDeed::None);
            f.attacks.updateTurbo(0, 1, seconds, f.players, [](s32, usize) {});
            const f32 prior = enemies.healthOf(*id);
            f.attacks.updateStrikes(seconds, f.players, f.targets);
            contacts += enemies.healthOf(*id) < prior ? 1 : 0;
        }
        CHECK(enemies.healthOf(*id) < before);
        CHECK(enemies.healthOf(*above) == before);
        CHECK(enemies.healthOf(*below) == before);
        CHECK(contacts == 1);
        f.attacks.clear();
        f.opponents.close();
    }
}

TEST_CASE("native spins retain the shared invisible carrier and reach all nearby bearings",
          "[game][player-attacks][alpha-spin-contact][assets]") {
    const auto root = test::assetOrSkip("PDATA/JES.WAD").parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    using Action = PlayerAnimator::Action;
    for (s32 character = 0; character < kStartingClassCount; ++character) {
        CAPTURE(classCode(character));
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        REQUIRE(f.weapons.load(root / "WEAPONS"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        auto& player = f.players[0];
        player.actor.save().character = character;
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const auto* stats = f.classes.stats(character);
        REQUIRE(stats);
        const auto& row = stats->moveStrikes.at(static_cast<usize>(stats->moves.turboA360));
        const auto& effect = stats->moveEffects.at(static_cast<usize>(row.effect));
        CHECK(row.radius == 10);
        CHECK(row.delay == Approx(0.25f));
        CHECK(row.arc == -1);
        REQUIRE(effect.tree == "NULLFX");
        REQUIRE(player.figure->effects());
        CHECK_FALSE(player.figure->effects()->trees.find(effect.tree));
        const auto shared = f.weapons.trees.find(effect.tree);
        REQUIRE(shared);
        REQUIRE_FALSE(f.weapons.trees.tree(*shared).sequences.empty());
        CHECK(f.weapons.trees.tree(*shared).sequences.front().frames == 0);

        const auto step = [&](PlayerDeed deed) {
            player.figure->setMelee({MeleeRange::Swing, false, 0});
            player.figure->animate(0, 2, 1.0f / 30, deed);
            f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        };
        step(PlayerDeed::Melee);
        for (s32 tap = 1; tap < 3; ++tap) {
            const Action swing = player.figure->animator().action();
            step(PlayerDeed::None);
            step(PlayerDeed::Melee);
            for (s32 frame = 0; frame < 120 && player.figure->animator().action() == swing;
                 ++frame) {
                step(PlayerDeed::Melee);
            }
            REQUIRE(player.figure->animator().action() != swing);
        }
        REQUIRE(player.figure->animator().meleeChain() == 3);
        step(PlayerDeed::None);
        step(PlayerDeed::MeleeSlow);
        for (s32 frame = 0; frame < 120 && player.figure->animator().action() != Action::Spin;
             ++frame) {
            step(PlayerDeed::None);
        }
        REQUIRE(player.figure->animator().action() == Action::Spin);
        for (s32 frame = 0; frame < 30 && f.attacks.strikes().count() == 0; ++frame) {
            step(PlayerDeed::None);
        }
        REQUIRE(f.attacks.strikes().count() == 1);
        CHECK(f.attacks.strikes().strike(0).secondsLeft == Approx(1));
        CHECK(f.attacks.strikes().strike(0).damageTime == Approx(0.75f));

        EnemyScales scales;
        scales.health = 100;
        auto& enemies = f.opponents.enemies();
        enemies.open(f.device, root, nullptr, 4, scales, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        std::array<s32, 4> ids{};
        const std::array positions{Vec3{0, 0, 8}, Vec3{0, 0, -8}, Vec3{8, 0, 0}, Vec3{0, 0, 14}};
        for (usize i = 0; i < ids.size(); ++i) {
            EnemySpawn spawn;
            spawn.kind = kGruntKind;
            spawn.placed = true;
            spawn.position = positions[i];
            const auto id = enemies.spawn(spawn, {});
            REQUIRE(id);
            ids[i] = *id;
        }
        const f32 before = enemies.healthOf(ids.front());
        f.attacks.updateStrikes(0.2f, f.players, f.targets);
        CHECK(enemies.healthOf(ids.front()) == before);
        for (s32 frame = 0; frame < 30; ++frame) {
            f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
        }
        CHECK(enemies.healthOf(ids[0]) < before);
        CHECK(enemies.healthOf(ids[1]) == enemies.healthOf(ids[0]));
        CHECK(enemies.healthOf(ids[2]) == enemies.healthOf(ids[0]));
        CHECK(enemies.healthOf(ids[3]) == before);
        CHECK(f.attacks.strikes().count() == 0);
        f.attacks.clear();
        f.opponents.close();
    }
}

TEST_CASE("every native class can damage enemies with both turbo attacks",
          "[game][screens][player-attacks][turbo-roster][assets]") {
    const auto root = test::assetOrSkip("PDATA/JES.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    for (s32 character = 0; character < kSumnerClass; ++character) {
        CAPTURE(classCode(character));
        for (const auto deed : {PlayerDeed::TurboStrong, PlayerDeed::TurboFull}) {
            CAPTURE(static_cast<s32>(deed));
            Fixture f;
            REQUIRE(f.classes.load(root / "pdata"));
            f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1},
                             f.players);
            auto& player = f.players[0];
            player.actor.save().character = character;
            player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
            REQUIRE(player.figure);
            REQUIRE(player.figure->animator().canBegin(deed));
            auto& enemies = f.opponents.enemies();
            EnemyScales scales;
            scales.health = 100;
            enemies.open(f.device, root, nullptr, 4, scales, 1);
            REQUIRE(enemies.loadKind(kGruntKind));
            EnemySpawn spawn;
            spawn.kind = kGruntKind;
            spawn.placed = true;
            spawn.position = Vec3{0, 0, -5};
            const auto near = enemies.spawn(spawn, {});
            REQUIRE(near);
            spawn.position.z = 35;
            const auto far = enemies.spawn(spawn, {});
            REQUIRE(far);
            const f32 before = enemies.healthOf(*near);
            player.turbo.add(100);
            for (s32 frame = 0; frame < 150; ++frame) {
                player.figure->animate(0, 2, 1.0f / 30, frame == 0 ? deed : PlayerDeed::None);
                f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
                f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
                f.effects.update(1.0f / 30);
            }
            CHECK(enemies.healthOf(*near) < before);
            if (deed == PlayerDeed::TurboFull) {
                CHECK(enemies.healthOf(*far) < before);
            }
            f.attacks.clear();
            f.opponents.close();
        }
    }
}

TEST_CASE("strike carriers use primary SFXX duration without replacing flying maxTime",
          "[game][screens][player-attacks][alpha-effect-lifetime]") {
    const auto [kind, duration, expected] = GENERATE(
        std::tuple{MoveStrike::kBursts, 4.0f, 4.0f}, std::tuple{MoveStrike::kBursts, 0.0f, 2.0f},
        std::tuple{MoveStrike::kFlies, 4.0f, 6.0f}, std::tuple{MoveStrike::kFlies, 0.0f, 6.0f});
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json",
                  std::string{R"({"height":6,"width":2,"fight":[200,600],"speed":[200,600],
      "armor":[200,600],"magic":[200,600],"moves":{"turboB":0},
      "moveEffects":[{"tree":"BURST","lifetime":)"} +
                      std::to_string(duration) + R"(}],"moveStrikes":[{"type":)" +
                      std::to_string(kind) + R"(,"startFrame":1,"radius":12,"hitRadius":2,
      "arc":-1,"amount":10,"effect":0,"maxTime":6}]})");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.turbo.add(50);
    for (s32 frame = 0; frame < 4; ++frame) {
        player.figure->animate(0, 1, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 1, 1.0f / 30, f.players, [](s32, usize) {});
    }
    REQUIRE(f.attacks.strikes().count() == 1);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.attacks.strikes().strike(0).secondsLeft == Approx(expected));
    REQUIRE(f.effects.remaining(f.effects.effect(0).id));
    CHECK(*f.effects.remaining(f.effects.effect(0).id) == Approx(expected));
}

TEST_CASE("Warrior and Minotaur combo damage lasts for the four-second native SFXX",
          "[game][screens][player-attacks][alpha-effect-lifetime][assets]") {
    const s32 character = GENERATE(0, 8);
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    test::assetOrSkip("PDATA/MIN.WAD");
    test::assetOrSkip("PLAYERS/WAR/SFXYEL/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.actor.save().character = character;
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    const auto* stats = f.classes.stats(character);
    REQUIRE(stats);
    REQUIRE(stats->moveStrikes.size() > 9);
    const auto& row = stats->moveStrikes[9];
    CHECK(row.type == MoveStrike::kBursts);
    CHECK(row.amount == 10);
    REQUIRE(row.effect >= 0);
    const auto& setting = stats->moveEffects.at(static_cast<usize>(row.effect));
    CHECK(setting.tree == "WAR_COMBO2");
    CHECK(setting.lifetime == 4);
    auto* archive = player.figure->effects();
    REQUIRE(archive);
    const auto tree = archive->trees.find(setting.tree);
    REQUIRE(tree);
    const auto& sequences = archive->trees.tree(*tree).sequences;
    REQUIRE_FALSE(sequences.empty());
    CHECK(sequences.front().frames == 0);

    u32 shown = 0;
    player.turbo.add(100);
    for (s32 frame = 0; frame < 90 && shown == 0; ++frame) {
        player.figure->animate(0, 1, 1.0f / 30, frame == 0 ? PlayerDeed::Combo : PlayerDeed::None);
        f.attacks.updateTurbo(0, 1, 1.0f / 30, f.players, [](s32, usize) {});
        for (usize i = 0; i < f.effects.count(); ++i) {
            if (f.effects.effect(i).name == setting.tree) {
                shown = f.effects.effect(i).id;
            }
        }
        if (shown == 0) {
            f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
            f.effects.update(1.0f / 30);
        }
    }
    REQUIRE(shown != 0);
    REQUIRE(f.attacks.strikes().count() > 0);
    const auto& carrier = f.attacks.strikes().strike(f.attacks.strikes().count() - 1);
    const u32 strike = carrier.id;
    CHECK(carrier.damage == row.amount);
    CHECK(carrier.secondsLeft == Approx(4));
    REQUIRE(f.effects.remaining(shown));
    CHECK(*f.effects.remaining(shown) == Approx(4));
    for (const f32 seconds : {2.0f, 1.9f}) {
        f.attacks.updateStrikes(seconds, f.players, f.targets);
        f.effects.update(seconds);
        REQUIRE(f.attacks.strikes().find(strike));
        REQUIRE(f.effects.remaining(shown));
        CHECK(f.attacks.strikes().find(strike)->secondsLeft ==
              Approx(*f.effects.remaining(shown)).margin(0.001f));
    }
    f.attacks.updateStrikes(0.2f, f.players, f.targets);
    f.effects.update(0.2f);
    CHECK_FALSE(f.attacks.strikes().find(strike));
    CHECK_FALSE(f.effects.playing(shown));
}

TEST_CASE("area effects follow the posed root unless their SFXX requests a detached snapshot",
          "[game][screens][player-attacks][alpha-attachments]") {
    for (const s32 flags : {0, 1, 0x40}) {
        CAPTURE(flags);
        const auto root = turboAssets();
        writeTextFile(root / "PLAYERS/WAR/ANIM/animations.json", R"({"trees":[{"name":"WAR",
          "nodes":[{"name":"BODY","parent":-1,"position":[0,3,0]}],"sequences":[
          {"name":"READY","frames":60,"rate":30},
          {"name":"ATTPWRB","frames":60,"rate":30}]}]})");
        writeTextFile(root / "pdata/WAR.json",
                      std::string{R"({"height":6,"width":2,"fight":[200,600],"speed":[200,600],
          "armor":[200,600],"magic":[200,600],"moves":{"turboB":0},
          "moveEffects":[{"tree":"BURST","offset":[1,0,2],"flags":)"} +
                          std::to_string(flags) + R"(}],"moveStrikes":[
          {"type":4,"startFrame":1,"radius":12,"arc":0.7,"delay":0.1,
           "amount":50,"effect":0}]})");
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        auto& player = f.players[0];
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        player.turbo.add(100);
        for (s32 frame = 0; frame < 4; ++frame) {
            player.figure->animate(0, 1, 1.0f / 30,
                                   frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
            f.attacks.updateTurbo(0, 1, 1.0f / 30, f.players, [](s32, usize) {});
        }
        REQUIRE(f.effects.count() == 1);
        REQUIRE(f.attacks.strikes().count() == 1);
        const Vec3 start{1, flags == 0 ? 3.0f : 0.0f, 2};
        CHECK(glm::distance(f.effects.effect(0).position, start) < 0.001f);
        player.actor.place({10, 4, 5});
        player.actor.turnTo(std::numbers::pi_v<f32> / 2);
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
        const Vec3 expected = flags == 0x40 ? start : Vec3{12, flags == 0 ? 7.0f : 4.0f, 4};
        CHECK(glm::distance(f.effects.effect(0).position, expected) < 0.001f);
        CHECK(glm::distance(f.attacks.strikes().strike(0).position, expected) < 0.001f);
        const Vec3 forward = flags == 0x40 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
        CHECK(glm::distance(Vec3{f.effects.effect(0).transform()[2]}, forward) < 0.001f);
        CHECK(glm::distance(f.attacks.strikes().strike(0).facing, forward) < 0.001f);
        f.attacks.clear();
        CHECK(f.effects.count() == (flags == 0x40 ? 1 : 0));
    }
}

TEST_CASE("Sonic Boom's chained ring turns with its caster and retains its authored height",
          "[game][screens][player-attacks][alpha-attachments][assets]") {
    const auto root = test::assetOrSkip("PDATA/JES.WAD").parent_path().parent_path();
    test::assetOrSkip("PLAYERS/JES/SFXYEL/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& player = f.players[0];
    player.actor.save().character = 7;
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.turbo.add(50);
    for (s32 frame = 0; frame < 4; ++frame) {
        player.figure->animate(0, 1, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 1, 1.0f / 30, f.players, [](s32, usize) {});
    }
    REQUIRE(f.effects.count() == 2);
    REQUIRE(f.effects.effect(0).name == "JES_PWRB1");
    REQUIRE(f.effects.effect(1).name == "JES_PWRB2");
    player.actor.place({10, 4, 5});
    player.actor.turnTo(std::numbers::pi_v<f32> / 2);
    f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
    for (usize i = 0; i < f.effects.count(); ++i) {
        CHECK(glm::distance(f.effects.effect(i).position, player.actor.position()) < 0.001f);
        CHECK(glm::distance(Vec3{f.effects.effect(i).transform()[2]}, Vec3{1, 0, 0}) < 0.001f);
    }
    const auto& ring = f.effects.effect(1);
    REQUIRE(ring.pose.matrices().size() >= 2);
    CHECK((ring.transform() * ring.pose.matrices()[1])[3].y == Approx(4 + 1.92348f));
}

TEST_CASE("Sorceress power attacks draw the SFXX row's colour rather than costume white",
          "[game][screens][player-attacks][alpha-kiss-color][assets]") {
    const auto root = test::assetOrSkip("PDATA/SOR.WAD").parent_path().parent_path();
    const s32 row = GENERATE(0, 1, 2);
    const s32 costume = GENERATE(0, 2);
    CAPTURE(row, costume);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    auto& player = f.players[0];
    player.actor.save().character = 6;
    player.actor.save().color = costume;
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    const auto* stats = f.classes.stats(6);
    REQUIRE(stats);
    CHECK(stats->moves.turboAClose == 0);
    CHECK(stats->moves.turboAStep == 1);
    CHECK(stats->moves.turboAThrow == 2);
    const auto step = [&](PlayerDeed deed) {
        player.figure->animate(0, 2, 1.0f / 30, deed);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
    };
    if (row == 2) {
        step(PlayerDeed::StrongAttack);
    } else {
        step(PlayerDeed::Melee);
        if (row == 1) {
            const auto first = player.figure->animator().action();
            step(PlayerDeed::None);
            step(PlayerDeed::Melee);
            for (s32 frame = 0; frame < 120 && player.figure->animator().action() == first;
                 ++frame) {
                step(PlayerDeed::Melee);
            }
            REQUIRE(player.figure->animator().meleeChain() == 2);
        }
        step(PlayerDeed::None);
        step(PlayerDeed::MeleeSlow);
    }
    for (s32 frame = 0; frame < 180 && f.effects.count() == 0; ++frame) {
        step(PlayerDeed::None);
    }
    REQUIRE(f.effects.count() == 1);
    REQUIRE(f.effects.effect(0).name == "SOR_PWRA1");
    // Native SOR.WAD SFXX rows 0/1/2, +0x4C: 00FFFF00 / 00FF0000 / 0000FF00.
    // DoPlyrSfx -> MBTreeSetColor sets RGB; its high byte is not tree opacity.
    constexpr std::array<Color, 3> kColors{Color::rgba(255, 255, 0), Color::rgba(255, 0, 0),
                                           Color::rgba(0, 255, 0)};
    const Color expected = kColors[static_cast<usize>(row)];
    CHECK(f.effects.effect(0).tint == expected);
    f.effects.update(0.2f);
    f.device.draws.clear();
    WorldLighting lighting;
    lighting.ambient = Vec3{1};
    lighting.lightColor = Vec3{0};
    f.effects.draw(f.device, Mat4{1}, lighting);
    REQUIRE_FALSE(f.device.draws.empty());
    usize visible = 0;
    for (const auto& draw : f.device.draws) {
        REQUIRE(draw.texture != nullptr);
        CHECK(draw.texture != &f.device.whiteTexture());
        for (const auto& vertex : draw.vertices) {
            if (vertex.color.a > 0) {
                ++visible;
                CHECK(vertex.color.r == expected.r);
                CHECK(vertex.color.g == expected.g);
                CHECK(vertex.color.b == expected.b);
            }
        }
    }
    CHECK(visible > 0);
}

TEST_CASE("Acid Raid places its rain at a struck enemy's attention point",
          "[game][player-attacks][acid-rain][assets]") {
    const auto root = test::assetOrSkip("PDATA/SOR.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    auto& player = f.players[0];
    player.actor.save().character = 6;
    player.actor.save().color = GENERATE(0, 1, 2, 3);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 6};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    player.turbo.add(60);
    bool rained = false;
    for (s32 tick = 0; tick < 90; ++tick) {
        player.figure->animate(0, 2, 1.0f / 30,
                               tick == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
        for (usize i = 0; i < f.effects.count(); ++i) {
            const auto& effect = f.effects.effect(i);
            if (effect.name == "SOR_PWRB2") {
                rained = true;
                CHECK(effect.position.y == Approx(enemyKind(kGruntKind).attentionHeight));
            }
        }
        f.effects.update(1.0f / 30);
    }
    CHECK(rained);
}

TEST_CASE("Spell Storm launches three knights after birth and plays its three decoys once",
          "[game][screens][player-attacks][alpha-effects][assets]") {
    const auto root = test::assetOrSkip("PDATA/SOR.WAD").parent_path().parent_path();
    test::assetOrSkip("PLAYERS/SOR/SFXYEL/ANIM.PS2");
    for (const s32 hz : {30, 60, 120}) {
        CAPTURE(hz);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        auto& player = f.players[0];
        player.actor.save().character = 6;
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const auto* stats = f.classes.stats(6);
        REQUIRE(stats);
        const auto rows = stats->strikesOf(stats->moves.turboC2);
        REQUIRE(rows.size() == 6);
        for (usize i = 0; i < rows.size(); ++i) {
            const auto& row = stats->moveStrikes[static_cast<usize>(rows[i])];
            CHECK(row.speed == (i < 3 ? 20 : 0));
            CHECK((row.amount > 0) == (i < 3));
            CHECK((row.loopEffect >= 0) == (i < 3));
            CHECK((row.flags & 0x800) != 0);
        }
        struct Knight {
            u32 id;
            Vec3 origin;
            bool launches;
        };
        std::vector<Knight> knights;
        bool paid = false;
        player.turbo.add(100);
        const f32 seconds = 1.0f / static_cast<f32>(hz);
        for (s32 step = 0; step < hz * 9; ++step) {
            player.figure->animate(0, 1, seconds,
                                   step == 0 ? PlayerDeed::TurboFull : PlayerDeed::None);
            f.attacks.updateTurbo(0, 1, seconds, f.players, [](s32, usize) {});
            if (!paid && f.attacks.strikes().count() > 0) {
                CHECK(player.turbo.held() == 0);
                paid = true;
            }
            for (usize i = 0; i < f.effects.count(); ++i) {
                const auto& effect = f.effects.effect(i);
                if (effect.name != "SOR_PWRC3A") {
                    continue;
                }
                const auto found = std::ranges::find(knights, effect.id, &Knight::id);
                if (found == knights.end()) {
                    knights.push_back({effect.id, effect.position, !effect.then.empty()});
                } else if (effect.lived < 1) {
                    CHECK(glm::distance(effect.position, found->origin) < 0.001f);
                }
                if (effect.then.empty()) {
                    CHECK_FALSE(effect.repeats);
                    CHECK_FALSE(effect.timed);
                    if (effect.lived > 1.08f && effect.lived < 1.16f) {
                        CHECK(glm::length(Vec3{effect.transform()[0]}) < 0.85f);
                    }
                }
            }
            f.attacks.updateStrikes(seconds, f.players, f.targets);
            f.effects.update(seconds);
            if (step == hz * 2) {
                // Already detached, the knights do not turn with the caster.
                player.actor.place({100, 0, 0});
                player.actor.turnTo(std::numbers::pi_v<f32> / 2);
            }
            if (step == hz * 3 || step == hz * 7) {
                REQUIRE(f.effects.count() == 3);
                for (usize i = 0; i < f.effects.count(); ++i) {
                    CHECK(f.effects.effect(i).name == "SOR_PWRC3B");
                    CHECK(f.effects.effect(i).position.z > 5);
                    CHECK(std::abs(f.effects.effect(i).position.x) < 5);
                }
            }
        }
        REQUIRE(knights.size() == 6);
        CHECK(std::ranges::count(knights, true, &Knight::launches) == 3);
        CHECK(f.effects.count() == 0);
        CHECK(paid);
    }
}

TEST_CASE("Sonic Boom reaches distant enemies during the clap rather than the wind-up",
          "[game][screens][player-attacks][sonic-timing][assets]") {
    const auto root = test::assetOrSkip("PDATA/JES.WAD").parent_path().parent_path();
    test::assetOrSkip("PLAYERS/JES/SFXYEL/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    for (const s32 hz : {30, 60, 120}) {
        CAPTURE(hz);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        auto& player = f.players[0];
        player.actor.save().character = 7;
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const auto* stats = f.classes.stats(7);
        REQUIRE(stats);
        const auto& row = stats->moveStrikes[static_cast<usize>(stats->moves.turboB)];
        REQUIRE(row.startFrame == 1);
        REQUIRE(row.delay == Approx(0.5f));
        REQUIRE(row.radius == 12);
        auto& enemies = f.opponents.enemies();
        EnemyScales scales;
        scales.health = 100;
        enemies.open(f.device, root, nullptr, 4, scales, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = Vec3{0, 0, 3};
        const auto near = enemies.spawn(spawn, {});
        REQUIRE(near);
        spawn.position.z = 11;
        const auto far = enemies.spawn(spawn, {});
        REQUIRE(far);
        std::array<f32, 2> firstFrame{-1, -1};
        std::array<s32, 2> contacts{};
        const std::array<s32, 2> ids{*near, *far};
        player.turbo.add(50);
        const f32 seconds = 1.0f / static_cast<f32>(hz);
        for (s32 step = 0; step < hz * 3; ++step) {
            player.figure->animate(0, 1, seconds,
                                   step == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
            f.attacks.updateTurbo(0, 1, seconds, f.players, [](s32, usize) {});
            const std::array<f32, 2> before{enemies.healthOf(*near), enemies.healthOf(*far)};
            f.attacks.updateStrikes(seconds, f.players, f.targets);
            f.effects.update(seconds);
            for (usize i = 0; i < ids.size(); ++i) {
                if (enemies.healthOf(ids[i]) < before[i]) {
                    if (contacts[i]++ == 0) {
                        firstFrame[i] = player.figure->animator().player().frame();
                    }
                }
            }
        }
        CAPTURE(firstFrame, contacts);
        CHECK(firstFrame[0] >= 15);
        CHECK(firstFrame[0] <= 18);
        CHECK(firstFrame[1] >= 30);
        CHECK(firstFrame[1] <= 43);
        CHECK(contacts[0] == 1);
        CHECK(contacts[1] == 1);
        f.attacks.clear();
        f.opponents.close();
    }
}

TEST_CASE("Jester turbo damage reaches bosses great creatures and generators",
          "[game][screens][player-attacks][turbo-roster][assets]") {
    const auto root = test::assetOrSkip("PDATA/JES.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GOLEM/LEVELG/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& player = f.players[0];
    player.actor.save().character = 7;
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& bosses = f.opponents.bosses();
    auto& critters = f.opponents.critters();
    auto& enemies = f.opponents.enemies();
    auto& generators = f.opponents.generators();
    bosses.open(f.device, root, nullptr, {}, 'G');
    REQUIRE(bosses.spawn(41, {0, 0, -5}, 0));
    bosses.wake(); // asleep it takes nothing
    critters.open(f.device, root, nullptr, {}, 'G');
    const auto golem = critters.spawn(CombatantKind::Golem, {5, 0, 0}, 0);
    REQUIRE(golem);
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    ItemInfo generator;
    generator.type = ItemInfo::kGenerator;
    generator.name = "BOSSGEN";
    generator.hitPoints = 500;
    generator.height = 6;
    generator.xSize = 2;
    generator.zSize = 2;
    Mat4 placement{1};
    placement[3] = Vec4{-5, 0, 0, 1};
    REQUIRE(generators.placeBoss(f.device, generator, f.weapons, enemies, kGruntKind, placement,
                                 nullptr));
    const f32 bossHealth = bosses.view().health;
    const f32 golemHealth = critters.healthOf(*golem);
    const f32 generatorHealth = generators.healthOf(0);
    // A mechanic may guard the generators from a turbo strike; the original's rule, the
    // standard, lets it through.
    test::FakeMechanic guard;
    guard.answers.generatorTakes = false;
    bool guarded = true;
    SECTION("a mechanic guards the generators") {
        f.targets.blows = &guard;
    }
    SECTION("the original's rule lets the strike through") {
        f.targets.blows = nullptr;
        guarded = false;
    }
    player.turbo.add(100);
    for (s32 frame = 0; frame < 45; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
    }
    CHECK(bosses.view().health < bossHealth);
    CHECK(critters.healthOf(*golem) < golemHealth);
    if (guarded) {
        CHECK(generators.healthOf(0) == generatorHealth);
    } else {
        CHECK(generators.healthOf(0) < generatorHealth);
    }
    f.targets.blows = nullptr;
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("retail item attacks play authored effects and spend one charge on the animation event",
          "[game][items][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    for (const u32 mask : {powerup::kFireBreath, powerup::kAcidBreath, powerup::kLightningBreath,
                           powerup::kSkorneHorns, powerup::kSkorneMask, damage::kHammer}) {
        Fixture f;
        std::vector<s32> impacts;
        PlayerAttacks::Resources resources{f.device,  f.classes, f.world, f.weapons,
                                           f.effects, f.audio,   nullptr, f.arsenal,
                                           f.dimmer,  &f.shake,  &f.mode};
        resources.hammerImpact = [&](s32 player) { impacts.push_back(player); };
        f.attacks.bind(resources);
        CAPTURE(mask);
        LevelCatalog catalog;
        REQUIRE(catalog.load(root));
        const auto level = catalog.byName("G1");
        REQUIRE(level);
        REQUIRE(f.world.load(f.device, root, *level));
        REQUIRE(f.weapons.load(root / "WEAPONS"));
        auto& player = f.players[0];
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const bool hammer = mask == damage::kHammer;
        const s32 kind = hammer ? powerup::kWeapon : powerup::kSpecial;
        auto& inventory = player.actor.save().progress().inventory;
        inventory.addPowerup(kind, mask, 2, -1);
        const auto item = ItemAttack::select(PowerupEffects::of(inventory));
        REQUIRE(item);
        const auto deed = f.attacks.attackDeed(player.actor, false, f.targets);
        REQUIRE(deed == item->deed);
        f.attacks.useItemAttack(0, f.players);
        CHECK(impacts.empty());
        player.figure->animate(0, 2, 1.0f / 30, deed);
        for (s32 frame = 0;
             frame < 180 && player.figure->animator().itemReleased() == PlayerDeed::None; ++frame) {
            player.figure->animate(0, 2, 1.0f / 30);
        }
        REQUIRE(player.figure->animator().itemReleased() == deed);
        f.attacks.useItemAttack(0, f.players);
        CHECK(f.shake.active() == hammer);
        CHECK(impacts == (hammer ? std::vector<s32>{player.actor.player()} : std::vector<s32>{}));
        if (hammer) {
            CHECK(glm::length(f.shake.offset()) == Approx(0.3f));
        }
        REQUIRE(f.effects.count() == 1);
        CHECK(f.effects.effect(0).name == item->tree);
        CHECK(f.effects.effect(0).attachment.has_value());
        const auto* slot = inventory.powerup(kind, mask);
        REQUIRE(slot);
        CHECK(slot->charge == (item->chargeKind != 0 ? 1 : 2));
        for (s32 frame = 0; frame < 20; ++frame) {
            player.figure->animate(0, 2, 1.0f / 30);
            f.attacks.useItemAttack(0, f.players);
            f.effects.update(1.0f / 30);
            f.effects.draw(f.device, Mat4{1}, f.world.fullLighting());
        }
        CHECK_FALSE(f.device.draws.empty());
        CHECK(impacts.size() == static_cast<usize>(hammer));
        f.attacks.clear();
        CHECK(f.effects.count() == 0);
    }
}

TEST_CASE("stationary item attacks use native horizontal swarm reach and retain their cone",
          "[game][items][alpha-area-height][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    const bool hammer = GENERATE(false, true);
    Fixture f;
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& inventory = player.actor.save().progress().inventory;
    inventory.addPowerup(hammer ? powerup::kWeapon : powerup::kSpecial,
                         hammer ? damage::kHammer : powerup::kFireBreath, 2, -1);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    std::array<s32, 6> ids{};
    const std::array positions{Vec3{0, 0, 5},   Vec3{0, 0, -5}, Vec3{0, 40, 5},
                               Vec3{0, -40, 5}, Vec3{0, 0, 50}, Vec3{0, 40, 50}};
    for (usize i = 0; i < ids.size(); ++i) {
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = positions[i];
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        ids[i] = *id;
    }
    const auto deed = hammer ? PlayerDeed::Hammer : PlayerDeed::Breathe;
    player.figure->animate(0, 2, 1.0f / 30, deed);
    for (s32 frame = 0; frame < 180 && player.figure->animator().itemReleased() == PlayerDeed::None;
         ++frame) {
        player.figure->animate(0, 2, 1.0f / 30);
    }
    REQUIRE(player.figure->animator().itemReleased() == deed);
    f.attacks.useItemAttack(0, f.players);
    const f32 before = enemies.healthOf(ids[0]);
    for (s32 frame = 0; frame < 180; ++frame) {
        f.attacks.updateProjectiles(1.0f / 60, f.players, f.targets);
    }
    CHECK(enemies.healthOf(ids[0]) < before);
    CHECK(enemies.healthOf(ids[1]) == (hammer ? enemies.healthOf(ids[0]) : before));
    CHECK(enemies.healthOf(ids[2]) == enemies.healthOf(ids[0]));
    CHECK(enemies.healthOf(ids[3]) == enemies.healthOf(ids[0]));
    CHECK(enemies.healthOf(ids[4]) == before);
    CHECK(enemies.healthOf(ids[5]) == before);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("potion magic damages survivors once and drives knockdown through get-up",
          "[game][screens][player-attacks][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 10;
    f.opponents.enemies().open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(f.opponents.enemies().loadKind(13));
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 2};
    const auto enemy = f.opponents.enemies().spawn(spawn, {});
    REQUIRE(enemy);
    const f32 before = f.opponents.enemies().healthOf(*enemy);
    SECTION("used potion") {
        auto& inventory = f.players[0].actor.save().progress().inventory;
        inventory.addPotions(1, 1);
        f.attacks.usePotion(0, f.players);
        CHECK(inventory.potions.empty());
    }
    SECTION("thrown potion hits with splash rather than ordinary projectile damage") {
        MissileLaunch potion;
        potion.owner = 3;
        potion.position = Vec3{0, 1, 0};
        potion.velocity = Vec3{0, 0, 50};
        potion.spec = &MissileSpec::potion();
        potion.potion = 1;
        potion.potency = 16;
        potion.damage = 40;
        REQUIRE(f.arsenal.missiles().launch(potion));
    }
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    REQUIRE(f.opponents.enemies().healthOf(*enemy) < before);
    REQUIRE(f.opponents.enemies().healthOf(*enemy) > 0);
    const f32 after = f.opponents.enemies().healthOf(*enemy);
    // A survivor's hurt counts nothing toward the caster's run; a kill would.
    CHECK(f.players[0].streak.count() == 0);
    f.opponents.enemies().update(2, 1.0f / 30, {});
    REQUIRE(f.opponents.enemies().animatorOf(*enemy)->action() == EnemyAction::HitReact2);
    bool gotUp = false;
    for (s32 frame = 0; frame < 240; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        f.opponents.enemies().update(2, 1.0f / 30, {});
        gotUp = gotUp || f.opponents.enemies().animatorOf(*enemy)->action() == EnemyAction::GetUp;
    }
    CHECK(gotUp);
    CHECK(f.opponents.enemies().healthOf(*enemy) == after);
    CHECK(f.players[0].streak.count() == 0);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("one potion wakes and destroys an inactive placed Death without contact",
          "[game][player-attacks][death-statue-potion][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/DEATH/ANIM.PS2").parent_path().parent_path().parent_path();
    const s32 strength = GENERATE(0, 2);
    const bool shield = GENERATE(false, true);
    CAPTURE(strength, shield);
    const auto stage = test::sampleLevel("death-statue-potion");
    writeTextFile(stage / "world.json",
                  R"({"objects":[{"name":"FLOOR","position":[0,0,0],"flags":4}],
      "itemInfos":[{"type":4,"name":"DEATH","radius":1,"height":2}],
      "itemInstances":[{"info":0,"position":[0,0,0],"params":[)" +
                      std::to_string(strength) + R"(,0,3,0,0,0,128,191,0,0,0,0]}]})");
    writeTextFile(stage / "collision.json", R"({"objects":[{"object":0,
      "normals":[0,1,0],"vertices":[-50,0,-50,50,0,-50,0,0,150]}]})");
    Fixture f;
    LevelRef level;
    level.name = "G1";
    REQUIRE(f.world.load(f.device, stage, level));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    auto& player = f.players[0];
    player.actor.place({0, 0, 3});
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root}, f.players);
    REQUIRE(f.opponents.statues().count() == 1);
    REQUIRE_FALSE(f.opponents.statues().woken(0));
    test::OpponentScript events;
    test::ScriptedOpponents opponentHost{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    s32 losses = 0;
    events.award = [&](s32 owner, s32, bool) {
        CHECK(owner == player.actor.player());
        ++losses;
    };
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.help = [](s32, usize) { return true; };
    f.opponents.update(2, 1.0f / 30, f.players, {}, opponentHost, opponentHost, opponentHost);
    REQUIRE_FALSE(f.opponents.statues().woken(0));
    player.actor.save().progress().inventory.addPotions(1, 1);
    if (shield) {
        f.attacks.shieldPotion(0, f.players);
    } else {
        f.attacks.usePotion(0, f.players);
    }
    REQUIRE(player.actor.save().progress().inventory.potions.empty());
    for (s32 tick = 0; tick < 120; ++tick) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        f.attacks.updateShields(1.0f / 30, f.players, f.targets);
        f.opponents.update(2, 1.0f / 30, f.players, {}, opponentHost, opponentHost, opponentHost);
    }
    CHECK(f.opponents.statues().count() == 0);
    CHECK(losses == 1);
    CHECK(f.opponents.enemies().targets().empty());
    f.opponents.close();
}

TEST_CASE("scene projectile updates present retail world impacts once and preserve potion bursts",
          "[game][screens][player-attacks][projectile-impact][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("audio/COMMON.vbk");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.audio.open(root, &sounds, f.world.audio());
    CHECK(f.world.wallHitSound() == "S_WEAPONHITWOOD");
    f.arsenal.bind({f.device, f.classes, f.weapons, f.world.collision(), f.effects, f.audio,
                    &sounds, f.world.wallHitSound()});
    const Vec3 start{24.375f, 10, 2.5f};
    const auto floor = f.world.collision().floorAt(start, 20, 50);
    REQUIRE(floor);
    MissileLaunch launch;
    launch.position = {start.x, floor->y + 3, start.z};
    launch.velocity = Vec3{0, -5, 0};
    launch.owner = 3;
    launch.spec = &MissileSpec::of(0);
    std::string_view expected = "SPARKS";
    SECTION("ordinary weapon") {}
    SECTION("jester bomb") {
        launch.spec = &MissileSpec::of(7);
        expected = "EXPSMALL";
    }
    SECTION("potion keeps its own effect and sound without sparks") {
        launch.spec = &MissileSpec::potion();
        launch.potion = 1;
        launch.potency = 8;
        expected = "MP_FIRE";
    }
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(1, f.players, f.targets);
    REQUIRE(f.arsenal.missiles().count() == 0);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.effects.effect(0).name == expected);
    CHECK(sounds.voiceCount() == 1);
    f.attacks.updateProjectiles(1, f.players, f.targets);
    CHECK(f.effects.count() == 1);
    CHECK(sounds.voiceCount() == 1);
    f.effects.update(1.0f / 30);
    f.device.draws.clear();
    f.effects.draw(f.device, Mat4{1}, f.world.fullLighting());
    CHECK_FALSE(f.device.draws.empty());
    f.effects.clear();
    f.audio.close();
}

TEST_CASE("Temple wall projectile hits remove the mesh and collision through the scene dispatch",
          "[game][screens][player-attacks][walls][alpha-wall-contact][alpha-wall-fx][assets]") {
    const auto element = GENERATE(0U, 1U, 2U, 3U, 4U);
    constexpr std::array<std::string_view, 5> kHits{"HITCOL", "FIREHIT", "HITCOL", "HITCOL",
                                                    "HITCOL"};
    constexpr std::array<std::string_view, 5> kDeaths{"HITDIE", "FIREDIE", "ELECDIE", "LIGHTDIE",
                                                      "ACIDDIE"};
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("audio/COMMON.vbk");
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.audio.open(root, &sounds, f.world.audio());
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    const auto& walls = f.world.walls();
    REQUIRE(walls.size() == 5);
    CHECK(walls.target(0, 0).pointNear({55, 3, -5}) == Vec3{55, 3, -10});
    REQUIRE(walls.wall(0).health == 25);
    f.fixtures.strikeWall(0, 100, damage::kGas | element);
    CHECK(walls.wall(0).health == 25);
    CHECK(f.effects.count() == 0);
    CHECK(sounds.voiceCount() == 0);
    MissileSpec spec;
    spec.weight = 0;
    spec.radius = 0.25f;
    MissileLaunch launch;
    launch.position = {55, 3, -5};
    launch.velocity = Vec3{0, 0, -20};
    launch.spec = &spec;
    launch.damage = 10;
    launch.flags = element;
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.4f, f.players, f.targets);
    CHECK(walls.wall(0).health == 16);
    CHECK(f.world.collision().solid(walls.wall(0).object));
    CHECK(sounds.voiceCount() == 1);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.effects.effect(0).name == kHits[element]);
    // ItemDamage uses the item's collision centre plus two, not the missile contact.
    CHECK(f.effects.effect(0).position == Vec3{55, 6.7265625f, -10});
    CHECK(f.effects.effect(0).scale == Approx(1));
    CHECK(f.effects.effect(0).tint.a == 159); // MBTreeSetAlpha's transparency 96
    f.device.draws.clear();
    walls.draw(f.device, Mat4{1}, f.world.fullLighting());
    CHECK(std::ranges::any_of(f.device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == &f.device.whiteTexture();
    }));
    // ItemDamage's subtype-42 response is one white flash, not cover's tiered mesh.
    f.world.update(1.0f / 30);
    f.device.draws.clear();
    walls.draw(f.device, Mat4{1}, f.world.fullLighting());
    CHECK(std::ranges::none_of(
        f.device.draws, [](const auto& draw) { return draw.state.maskedTexture != nullptr; }));
    launch.damage = 17;
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.4f, f.players, f.targets);
    CHECK_FALSE(walls.standing(0));
    CHECK_FALSE(f.world.collision().solid(walls.wall(0).object));
    CHECK(sounds.voiceCount() == 2);
    // Subtype 42 has the common item death effect, not a barrel explosion or tiered mesh.
    REQUIRE(f.effects.count() == 2);
    CHECK(f.effects.effect(1).name == kDeaths[element]);
    CHECK(f.effects.effect(1).position == Vec3{55, 6.7265625f, -10});
    CHECK(f.effects.effect(1).tint.a == 159);
    f.fixtures.strikeWall(0, 100, element);
    CHECK(f.effects.count() == 2);
    CHECK(sounds.voiceCount() == 2);
    f.effects.clear();
    f.fixtures.clear();
    f.audio.close();
}

TEST_CASE("native Temple secret-wall aim uses its authored centre for every base class",
          "[game][player-attacks][walls][alpha-wall-contact][alpha-aim-acquisition][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    for (s32 character = 0; character < kStartingClassCount; ++character) {
        CAPTURE(classCode(character));
        Fixture f;
        REQUIRE(f.classes.load(root / "PDATA"));
        LevelCatalog catalog;
        REQUIRE(catalog.load(root));
        const auto level = catalog.byName("E1");
        REQUIRE(level);
        REQUIRE(f.world.load(f.device, root, *level));
        REQUIRE(f.weapons.load(root / "WEAPONS"));
        f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
        auto& player = f.players[0];
        CharacterSave save;
        save.character = character;
        player.actor.spawn(3, save, f.classes.stats(character), {55, 0, -3},
                           std::numbers::pi_v<f32>);
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        const auto target = f.attacks.aim(player.actor, {0, 0, -1}, f.targets);
        REQUIRE(target);
        CHECK(target->x == Approx(55));
        // fn_8005B274 acquires at item.objgrp.coll_pos, not the nearest mesh point.
        CHECK(target->y == Approx(4.7265625f));
        CHECK(target->z == Approx(-10));
        const auto health = f.world.walls().wall(0).health;
        f.arsenal.launchWeapon(player.actor, player.figure.get(), {0, 0, -1}, 1, false, target);
        REQUIRE(f.arsenal.missiles().count() == 1);
        for (s32 frame = 0; frame < 30 && f.arsenal.missiles().count() != 0; ++frame) {
            f.attacks.updateProjectiles(1.0f / 60, f.players, f.targets);
        }
        CHECK(f.world.walls().wall(0).health < health);
        f.attacks.clear();
        f.arsenal.clear();
        f.fixtures.clear();
    }
}

TEST_CASE("arena cover is not an aim target but still intercepts thrown weapons",
          "[game][screens][player-attacks][target-assist][safe-rocks]") {
    const auto root = turboAssets();
    writeTextFile(root / "world.json", R"({"objects":[{"name":"ROOT","position":[0,0,0]}],
      "itemInfos":[
      {"type":10,"subtype":41,"name":"ROCK","collisionType":1,
       "radius":2.3,"height":5,"hitPoints":40,"armor":10}],
      "itemInstances":[{"info":0,"position":[0,0,6],
       "params":[41,0,3,0,0,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    Fixture f;
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    ItemArchive missing;
    auto& rocks = f.fixtures.safeRocks();
    REQUIRE(rocks.bind(f.device, layout, missing));
    REQUIRE(rocks.standing(0));
    const auto& actor = f.players[0].actor;
    CHECK_FALSE(f.attacks.aim(actor, Vec3{0, 0, 1}, f.targets));

    // Aim eligibility must not remove the barrier from collision/damage targets.
    const MissileSpec spec;
    MissileLaunch launch;
    launch.spec = &spec;
    launch.owner = actor.player();
    launch.position = {0, 2.5f, 0};
    launch.velocity = {0, 0, 30};
    launch.damage = 20;
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.3f, f.players, f.targets);
    CHECK(f.arsenal.missiles().count() == 0);
    CHECK(rocks.rock(0).health == 110);
    CHECK(rocks.obstacles().size() == 1);
    CHECK(rocks.blocksBreath({0, 2, 0}, {0, 2, 12}));

    // An off-axis creature remains eligible despite the closer cover ahead.
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = {3, 0, 14};
    REQUIRE(enemies.spawn(spawn, {}));
    const auto aim = f.attacks.aim(actor, Vec3{0, 0, 1}, f.targets);
    REQUIRE(aim);
    CHECK(aim->x == Approx(3));
    CHECK(aim->z == Approx(14));
    f.fixtures.clear();
}

TEST_CASE("a blow on a secret wall tells of multiple hits; a swing passes the safe rocks by",
          "[game][screens][player-attacks][walls][melee][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("LEVELS/LEVELB6/WORLDS.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto temple = catalog.byName("E1");
    REQUIRE(temple);
    REQUIRE(f.world.load(f.device, root, *temple));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    std::vector<s32> helps;
    f.fixtureEvents.help = [&](s32 id, usize player) {
        CHECK(player == 0);
        helps.push_back(id);
        return true;
    };
    // Wall 0 faces +z at z = -10 (see the projectile test above).
    const auto& walls = f.world.walls();
    REQUIRE(walls.size() == 5);
    const s32 health = walls.wall(0).health;
    PlayerActor& actor = f.players[0].actor;
    actor.place({55, walls.target(0, 0).base.y, -9});
    actor.turnTo(std::numbers::pi_v<f32>);
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
    f.attacks.melee(0, f.players, f.targets);
    CHECK(walls.wall(0).health < health);
    CHECK(helps == std::vector<s32>{HelpMessages::kSecretWalls});
    f.fixtures.clear();

    // The dragon's lair: a swing never picks a rock, so beside one the character throws.
    const auto lair = catalog.byName("B6");
    REQUIRE(lair);
    REQUIRE(f.world.load(f.device, root, *lair));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    const SafeRocks& rocks = f.fixtures.safeRocks();
    REQUIRE(rocks.size() > 0);
    REQUIRE(rocks.standing(0));
    const Obstacle& cover = rocks.rock(0).obstacle;
    actor.place(cover.centre + Vec3{0, 0, cover.cylinderRadius + 1});
    actor.turnTo(std::numbers::pi_v<f32>);
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Attack);
    const s32 cover0 = rocks.rock(0).health;
    f.attacks.melee(0, f.players, f.targets);
    CHECK(rocks.rock(0).health == cover0);
    REQUIRE(rocks.size() == 6);
    for (usize i = 0; i < rocks.size(); ++i) {
        CAPTURE(i);
        REQUIRE(rocks.standing(i));
        const Obstacle& barrier = rocks.rock(i).obstacle;
        actor.place(barrier.centre + Vec3{0, 0, barrier.cylinderRadius + 1});
        CHECK_FALSE(f.attacks.aim(actor, Vec3{0, 0, -1}, f.targets));
    }
    f.fixtures.clear();
}

TEST_CASE("a thrown weapon stops at a chest and does it no harm",
          "[game][screens][player-attacks][item-stops][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    f.fixtures.setPlayerCount(4);
    const Chests& chests = f.fixtures.chests();
    std::optional<usize> shut;
    for (usize i = 0; i < chests.size() && !shut; ++i) {
        if (chests.chest(i).shown && chests.chest(i).state == Chests::kShut) {
            shut = i;
        }
    }
    REQUIRE(shut.has_value());
    const Obstacle& box = chests.chest(*shut).box;
    const s32 inside = chests.chest(*shut).contents;
    MissileSpec spec;
    spec.weight = 0;
    spec.radius = 0.25f;
    MissileLaunch launch;
    launch.position = box.centre + Vec3{0, 1, 4};
    launch.velocity = Vec3{0, 0, -20};
    launch.spec = &spec;
    launch.damage = 20;
    REQUIRE(f.arsenal.missiles().launch(launch));
    for (s32 frame = 0; frame < 10; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    }
    CHECK(f.arsenal.missiles().count() == 0); // it went no further
    CHECK(chests.chest(*shut).state == Chests::kShut);
    CHECK(chests.chest(*shut).contents == inside);
    CHECK_FALSE(chests.chest(*shut).gone);
    f.fixtures.clear();
}

TEST_CASE("a thrown weapon sets off a target on the wall, but gas does not",
          "[game][screens][player-attacks][triggers][alpha-switch-aim][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELC3/WORLDS.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("C3");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    const LevelTriggers& triggers = f.world.triggers();
    usize target = triggers.size();
    for (usize i = 0; i < triggers.size(); ++i) {
        if (triggers.trigger(i).shootable) {
            target = i;
        }
    }
    REQUIRE(target < triggers.size());
    const s32 required = triggers.trigger(target).minPlayers;
    REQUIRE(required > 1);
    REQUIRE(required <= 4);
    const bool eligible = GENERATE(false, true);
    f.world.setPlayerCount(eligible ? required : 1);
    const auto& trigger = triggers.trigger(target);
    const auto& instance =
        f.world.layout().itemInstances().at(static_cast<usize>(trigger.instance));
    const auto& info = f.world.layout().itemInfos().at(static_cast<usize>(instance.info));
    REQUIRE(info.armor != -1);
    const auto acquisition =
        TargetAssist::itemAcquisition(trigger.placement, info.collisionOffset, info.radius,
                                      info.height, TargetAssist::kItemDistanceScale);
    bool acquired = false;
    for (const Vec3 side : {Vec3{0, 0, 4}, Vec3{0, 0, -4}, Vec3{4, 0, 0}, Vec3{-4, 0, 0}}) {
        auto& actor = f.players[0].actor;
        actor.place(acquisition.point + side - (actor.followPoint() - actor.position()));
        const auto aim = f.attacks.aim(actor, -side, f.targets);
        acquired |= aim && glm::distance(*aim, acquisition.point) < 0.01f;
    }
    // PlayerGetTarget's item search explicitly admits type 5, subtype 31.
    // It must not acquire the same target when the joined party cannot see it.
    CHECK(acquired == eligible);
    const Vec3 spot = triggers.trigger(target).spot + Vec3{0, 1, 0};
    MissileSpec spec;
    spec.weight = 0;
    spec.radius = 0.25f;
    const auto throwAt = [&](const Vec3& from, u32 flags) {
        MissileLaunch launch;
        launch.position = from;
        launch.velocity = glm::normalize(spot - from) * 20.0f;
        launch.spec = &spec;
        launch.damage = 10;
        launch.flags = flags;
        REQUIRE(f.arsenal.missiles().launch(launch));
        f.attacks.updateProjectiles(0.4f, f.players, f.targets);
    };
    // From whichever side is open to it.
    bool shot = false;
    for (const Vec3 side : {Vec3{0, 0, 4}, Vec3{0, 0, -4}, Vec3{4, 0, 0}, Vec3{-4, 0, 0}}) {
        throwAt(spot + side, damage::kGas);
        CHECK_FALSE(triggers.trigger(target).shot); // a cloud sets nothing off
        throwAt(spot + side, 0);
        if (triggers.trigger(target).shot) {
            shot = true;
            break;
        }
    }
    CHECK(shot == eligible);
    f.fixtures.clear();
}

TEST_CASE("switch melee and ranged acquisition share the authored anchor and eligibility",
          "[game][player-attacks][alpha-switch-aim]") {
    const auto root = turboAssets();
    const auto directory = root / "PLAYERS/WAR/YEL";
    writeTextFile(directory / "world.json", R"({"objects":[
      {"name":"BODY","position":[-100,0,0]}],
      "itemInfos":[{"type":5,"subtype":31,"radius":1,"height":6,
                     "collisionOffset":[4,2,0],"armor":0}],
      "itemInstances":[{"info":0,"position":[0,0,3],"minPlayers":2,
                        "params":[0,0,8,0,0,0,1,0,0,0,0,0]}]})");
    Fixture f;
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    REQUIRE(f.world.triggers().size() == 1);
    const bool eligible = GENERATE(false, true);
    f.world.setPlayerCount(eligible ? 2 : 1);
    auto& actor = f.players[0].actor;
    actor.place({0, 3 - actor.height() * 0.5f, 0});
    REQUIRE(actor.followPoint() == Vec3{0, 3, 0});
    CHECK_FALSE(f.attacks.aim(actor, {0, 0, 1}, f.targets));
    CHECK(f.attacks.meleeSense(actor, true, f.targets, Vec3{0, 0, 1}).range == MeleeRange::Beyond);
    const Vec3 toward{4, 0, 3};
    CHECK(f.attacks.aim(actor, toward, f.targets).has_value() == eligible);
    CHECK((f.attacks.meleeSense(actor, true, f.targets, toward).range != MeleeRange::Beyond) ==
          eligible);
    if (eligible) {
        // The switch stands a tenth over its spot, the level giving it no floor (AddItemSub).
        const auto aimed = f.attacks.aim(actor, toward, f.targets);
        REQUIRE(aimed);
        CHECK(aimed->x == 4);
        CHECK(aimed->y == Approx(3 + ItemFigure::kFloorLift));
        CHECK(aimed->z == 3);
    }
}

TEST_CASE("swarm healing credit is capped incoming damage before level and armor adjustments",
          "[player-attacks][healing-magic]") {
    Fixture f;
    EnemyScales scales;
    scales.health = 100;
    scales.playerLevel = 70;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .placed = true}, {});
    REQUIRE(id);
    EnemyHit hit;
    hit.player = 3;
    hit.level = 80;
    hit.damage = 20;
    const f32 before = enemies.healthOf(*id);
    CHECK(enemies.hurt(*id, hit) == 20);
    CHECK(enemies.healthOf(*id) == Approx(before - 40));
    hit.level = 60;
    CHECK(enemies.hurt(*id, hit) == 20);
    CHECK(enemies.healthOf(*id) == Approx(before - 58));
    hit.damage = 100000;
    CHECK(enemies.hurt(*id, hit) == Approx(before - 58));
    CHECK_FALSE(enemies.alive(*id));
    CHECK(enemies.hurt(*id, hit) == 0);
    CHECK(enemies.hurt(-1, hit) == 0);
}

TEST_CASE("a healing missile earns its raw credit before elemental amplification",
          "[player-attacks][healing-magic]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    auto& save = f.players[0].actor.save();
    save.progress().experience = levelExperience(80);
    save.progress().health = 100;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, EnemyScales{.health = 100}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .position = {0, 0, 2}, .placed = true}, {});
    REQUIRE(id);
    const f32 before = enemies.healthOf(*id);
    MissileLaunch launch;
    launch.owner = 3;
    launch.position = {0, 1, 0};
    launch.velocity = Vec3{0, 0, 30};
    launch.spec = &MissileSpec::of(0);
    launch.damage = 10;
    launch.flags = damage::kHeal | 1;
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.1f, f.players, f.targets);
    CHECK(enemies.healthOf(*id) == Approx(before - 15));
    CHECK(save.health() == 102); // round(10 * .18), not round(15 * .18)
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("from level 75 magic heals its caster by a share of the harm it does",
          "[game][screens][player-attacks][healing-magic]") {
    const auto root = turboAssets();
    for (const s32 level : {74, 80}) {
        CAPTURE(level);
        Fixture f;
        REQUIRE(f.classes.load(root / "pdata"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        std::vector<s32> helps;
        f.fixtureEvents.help = [&](s32 id, usize player) {
            CHECK(player == 0);
            helps.push_back(id);
            return true;
        };
        auto& save = f.players[0].actor.save();
        save.progress().experience = levelExperience(level);
        save.progress().health = 100;
        save.progress().inventory.addPotions(1, 1);
        EnemyScales scales;
        scales.health = 100;
        auto& enemies = f.opponents.enemies();
        enemies.open(f.device, root, nullptr, 8, scales, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.placed = true;
        spawn.position = Vec3{0, 0, 2};
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        const f32 before = enemies.healthOf(*id);
        f.attacks.usePotion(0, f.players);
        for (s32 frame = 0; frame < 60; ++frame) {
            f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        }
        const f32 harm = before - enemies.healthOf(*id);
        REQUIRE(harm > 0.0f);
        const bool heals = level >= 75;
        // Swarm healing uses incoming damage before the unshielded element's 1.5 multiplier.
        const auto expected = static_cast<s32>(std::lround(harm / 1.5f * (0.1f + 0.016f * 5.0f)));
        CHECK(save.health() == (heals ? 100 + expected : 100));
        CHECK((std::ranges::find(helps, HelpMessages::kHealingMagic) != helps.end()) == heals);
        CHECK(std::ranges::find(helps, HelpMessages::kWastedMagic) == helps.end());
        f.attacks.clear();
        f.opponents.close();
    }
}

TEST_CASE("healing magic at the top level stops at 9999",
          "[player-attacks][healing-magic][health-limit]") {
    // do_heal_players tops the caster up no further than its level's most, which the limit
    // caps (0x80078348, 0x800783A8).
    const f32 step = GENERATE(1.0f / 30, 1.0f / 60);
    CAPTURE(step);
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& save = f.players[0].actor.save();
    save.progress().experience = levelExperience(kMaxLevel);
    save.progress().health = kHealthLimit - 3;
    save.progress().inventory.addPotions(1, 1);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 2};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const f32 before = enemies.healthOf(*id);
    f.attacks.usePotion(0, f.players);
    const auto frames = static_cast<s32>(std::lround(2.0f / step));
    for (s32 frame = 0; frame < frames; ++frame) {
        f.attacks.updateProjectiles(step, f.players, f.targets);
    }
    REQUIRE(enemies.healthOf(*id) < before);
    CHECK(save.health() == kHealthLimit);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("healing magic shares half with nearby living partners but never departed records",
          "[player-attacks][healing-magic][multiplayer]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    std::array<PlayerRuntime, 2> party;
    CharacterSave save;
    save.progress().experience = levelExperience(80);
    save.progress().health = 100;
    party[0].actor.spawn(3, save, nullptr, Vec3{0}, 0);
    party[1].actor.spawn(1, save, nullptr, Vec3{1, 0, 0}, 0);
    bool shared = true;
    SECTION("nearby standing partner") {}
    SECTION("dying partner") {
        party[1].life = PlayerLife::Dying;
        shared = false;
    }
    SECTION("partner waiting in the tower") {
        party[1].life = PlayerLife::InTower;
        shared = false;
    }
    SECTION("departed partner") {
        party[1].departed = true;
        shared = false;
    }
    SECTION("distant partner") {
        party[1].actor.place(Vec3{1000, 0, 0});
        shared = false;
    }
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, party);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 2};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const f32 before = enemies.healthOf(*id);
    party[0].actor.save().progress().inventory.addPotions(1, 1);
    f.attacks.usePotion(0, party);
    for (s32 frame = 0; frame < 60; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, party, f.targets);
    }
    const f32 harm = before - enemies.healthOf(*id);
    REQUIRE(harm > 0);
    const f32 given = harm / 1.5f * (0.1f + 0.016f * 5.0f);
    CHECK(party[0].actor.save().health() == 100 + static_cast<s32>(std::lround(given)));
    CHECK(party[1].actor.save().health() ==
          100 + (shared ? static_cast<s32>(std::lround(given * 0.5f)) : 0));
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("only a hit carrying DMG_HEAL feeds the healing: the shield does, a turbo strike not",
          "[game][screens][player-attacks][healing-magic][damage-types]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    std::vector<s32> helps;
    f.fixtureEvents.help = [&](s32 id, usize) {
        helps.push_back(id);
        return true;
    };
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& save = player.actor.save();
    save.progress().experience = levelExperience(80);
    save.progress().health = 100;
    save.progress().inventory.addPotions(1, 1);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 5};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    // The warrior's turbo rows carry no DMG_HEAL: the strike harms and heals nothing.
    const f32 whole = enemies.healthOf(*id);
    player.turbo.add(100);
    for (s32 frame = 0; frame < 30; ++frame) {
        player.figure->animate(0, 2, 1.0f / 30,
                               frame == 0 ? PlayerDeed::TurboStrong : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
    }
    REQUIRE(enemies.healthOf(*id) < whole);
    CHECK(save.health() == 100);
    CHECK(std::ranges::find(helps, HelpMessages::kHealingMagic) == helps.end());
    // The potion shield's magic carries it from 25 (start_magic's mode 1 shares the flags).
    const f32 before = enemies.healthOf(*id);
    f.attacks.shieldPotion(0, f.players);
    f.attacks.updateShields(0.1f, f.players, f.targets);
    const f32 harm = before - enemies.healthOf(*id);
    REQUIRE(harm > 0.0f);
    const auto expected = static_cast<s32>(std::lround(25.0f * (0.1f + 0.016f * 5.0f)));
    CHECK(save.health() == 100 + expected);
    CHECK(std::ranges::find(helps, HelpMessages::kHealingMagic) != helps.end());
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("a potion shield of the caster's own colour harms a tenth more",
          "[game][screens][player-attacks][damage-types]") {
    const auto root = turboAssets();
    Fixture f;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& save = f.players[0].actor.save();
    save.color = 0; // yellow: light, potion kind 3
    save.progress().inventory.addPotions(1, 1);
    save.progress().inventory.addPotions(3, 1);
    EnemyScales scales;
    scales.health = 100;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 3};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    // Twenty-five of magic (no armour off it), one and a half times for an element the
    // swarm has no shield against; the own colour's a tenth over that.
    const f32 whole = enemies.healthOf(*id);
    f.attacks.shieldPotion(0, f.players);
    f.attacks.updateShields(0.1f, f.players, f.targets);
    CHECK(whole - enemies.healthOf(*id) == Approx(25.0f * 1.1f * 1.5f));
    // The first shield waits a second before harming again; a second, of the other potion,
    // harms at once.
    const f32 again = enemies.healthOf(*id);
    f.attacks.shieldPotion(0, f.players);
    REQUIRE(f.attacks.shieldCount() == 2);
    f.attacks.updateShields(0.1f, f.players, f.targets);
    CHECK(again - enemies.healthOf(*id) == Approx(25.0f * 1.5f));
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("a caster whose magic strikes nothing is told not to waste it",
          "[game][screens][player-attacks][healing-magic]") {
    Fixture f;
    std::vector<s32> helps;
    f.fixtureEvents.help = [&](s32 id, usize) {
        helps.push_back(id);
        return true;
    };
    f.players[0].actor.save().progress().inventory.addPotions(1, 1);
    f.attacks.usePotion(0, f.players);
    for (s32 frame = 0; frame < 60; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    }
    CHECK(helps == std::vector<s32>{HelpMessages::kWastedMagic});
    // A bottle a blast broke is nobody's: nobody is told.
    helps.clear();
    f.attacks.shatterPotion(1, Vec3{0});
    for (s32 frame = 0; frame < 60; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    }
    CHECK(helps.empty());
}

TEST_CASE("a normal melee blow wakes a placed statue instead of dispatching it as a switch",
          "[game][player-attacks][critter-statues][alpha-statue-melee][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/LEVELA/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GAR_EAGL/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    const auto kind = GENERATE(CombatantKind::Golem, CombatantKind::Gargoyle);
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(catalog.byName("A1"));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("A1")));
    f.world.setPlayerCount(1);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    const auto& statues = f.opponents.statues();
    REQUIRE(statues.count() == 3);
    std::optional<usize> selected;
    for (usize i = 0; i < statues.count(); ++i) {
        if (statues.placement(i).kind == kind) {
            selected = i;
            break;
        }
    }
    REQUIRE(selected);
    const auto& placement = statues.placement(*selected);
    auto& player = f.players[0];
    player.actor.place(statues.positionOf(*selected) - Vec3{0, 0, placement.radius + 0.5f});
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.targets.players = f.players;
    REQUIRE(f.attacks.meleeSense(player.actor, false, f.targets).range == MeleeRange::Swing);
    REQUIRE_FALSE(statues.woken(*selected));
    // Exercise the strike dispatcher, not LevelOpponents::wakeStatue directly.
    // No opponent update/touch occurs: only the authored weapon impact wakes it.
    player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::Melee);
    s32 strikes = 0;
    for (s32 frame = 0; frame < 60 && strikes == 0; ++frame) {
        if (player.figure->animator().meleeStruck()) {
            f.attacks.melee(0, f.players, f.targets);
            ++strikes;
        }
        player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::None);
    }
    REQUIRE(strikes == 1);
    CHECK(statues.woken(*selected));
    for (usize i = 0; i < statues.count(); ++i) {
        if (i != *selected) {
            CHECK_FALSE(statues.woken(i));
        }
    }
}

TEST_CASE("potion shield artwork keeps native height and uses its actual damaging radius",
          "[game][player-attacks][potion-shield-scale][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    auto& player = f.players[0];
    const f32 radius = 0.25f * f.arsenal.potionPowerOf(player.actor, 1);
    const Vec3 expected = PotionEmission::shieldScale(radius);
    player.actor.save().progress().inventory.addPotions(1, 1);
    f.attacks.shieldPotion(0, f.players);
    REQUIRE(f.effects.count() > 0);
    for (usize index = 0; index < f.effects.count(); ++index) {
        const auto& effect = f.effects.effect(index);
        CHECK(effect.scale == Approx(1));
        CHECK(effect.stretch == expected);
        REQUIRE(effect.light);
        CHECK(effect.light->radius == Approx(radius * 1.5f));
    }
}

TEST_CASE("player shields consume one potion and expire even without artwork",
          "[game][screens][player-attacks]") {
    Fixture f;
    auto& inventory = f.players[0].actor.save().progress().inventory;
    inventory.addPotions(2, 2);
    f.attacks.shieldPotion(5, f.players);
    REQUIRE(inventory.potions.size() == 2);
    f.attacks.shieldPotion(0, f.players);
    REQUIRE(inventory.potions.size() == 1);
    REQUIRE(f.attacks.shieldCount() == 1);
    f.attacks.updateShields(2, f.players, f.targets);
    REQUIRE(f.attacks.shieldCount() == 1);
    f.attacks.updateShields(1, f.players, f.targets);
    REQUIRE(f.attacks.shieldCount() == 0);
    REQUIRE(f.effects.count() == 0);
}

TEST_CASE("player shields stop following participants who have fallen or left",
          "[game][screens][player-attacks]") {
    Fixture f;
    f.players[0].actor.save().progress().inventory.addPotions(1, 2);
    f.attacks.shieldPotion(0, f.players);
    f.players[0].life = PlayerLife::Dying;
    f.attacks.updateShields(0.1f, f.players, f.targets);
    REQUIRE(f.attacks.shieldCount() == 0);
    f.players[0].life = PlayerLife::Standing;
    f.attacks.shieldPotion(0, f.players);
    f.attacks.updateShields(0.1f, {}, f.targets);
    REQUIRE(f.attacks.shieldCount() == 0);
}

TEST_CASE("block presentation limits duration and cannot restart during its cooldown",
          "[game][screens][player-attacks]") {
    Fixture f;
    f.attacks.showBlock(0, 2, 100, f.players);
    REQUIRE(f.players[0].blockLeft == 0);
    f.attacks.showBlock(0, 3, 1, f.players);
    REQUIRE(f.players[0].blockLeft == Approx(0.333f));
    f.attacks.showBlock(0, 3, 1000, f.players);
    REQUIRE(f.players[0].blockLeft == Approx(0.333f));
    f.players[0].blockLeft = 0;
    f.attacks.showBlock(0, 3, 1000, f.players);
    REQUIRE(f.players[0].blockLeft == 1);
}

TEST_CASE("player guard flashes carry the player's color and follow the body until expiry",
          "[game][player-attacks][player-block][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const s32 color = GENERATE(0, 1, 2, 3);
    constexpr std::array<Color, 4> kExpected{Color::rgba(255, 255, 0), Color::rgba(0, 0, 255),
                                             Color::rgba(255, 0, 0), Color::rgba(0, 255, 0)};
    Fixture f;
    auto& player = f.players[0];
    player.actor.save().color = color;
    player.actor.place({12, 3, 20});
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.attacks.showBlock(0, 10, 50, f.players);
    REQUIRE(f.effects.count() == 1);
    const auto& effect = f.effects.effect(0);
    CHECK(effect.name == "BLOCKFX");
    CHECK(effect.tint.r == kExpected[static_cast<usize>(color)].r);
    CHECK(effect.tint.g == kExpected[static_cast<usize>(color)].g);
    CHECK(effect.tint.b == kExpected[static_cast<usize>(color)].b);
    CHECK(effect.unlit);
    CHECK(effect.opacity() == Approx(191.0f / 255.0f));
    REQUIRE(effect.attachment);
    CHECK(effect.position == player.actor.position());
    f.effects.update(0.2f);
    player.actor.place({15, 4, 22});
    f.attacks.updateStrikes(0.2f, f.players, f.targets);
    CHECK(effect.position == player.actor.position());
    CHECK(effect.opacity() == Approx(191.0f / 255.0f));
    f.attacks.showBlock(0, 10, 50, f.players);
    CHECK(f.effects.count() == 1); // Cooldown must not create a second flash.
    f.device.draws.clear();
    f.effects.draw(f.device, Mat4{1}, WorldLighting{});
    REQUIRE_FALSE(f.device.draws.empty());
    for (const auto& draw : f.device.draws) {
        for (const auto& vertex : draw.vertices) {
            CHECK(vertex.color.r == kExpected[static_cast<usize>(color)].r);
            CHECK(vertex.color.g == kExpected[static_cast<usize>(color)].g);
            CHECK(vertex.color.b == kExpected[static_cast<usize>(color)].b);
            CHECK(vertex.color.a == 191);
        }
    }
    CHECK(f.attacks.strikes().count() == 0); // Presentation is not a retaliatory hitbox.
    f.effects.update(0.31f);
    CHECK(f.effects.count() == 0);
    f.attacks.updateStrikes(0, f.players, f.targets); // Retired attachments are safe to remove.
}

TEST_CASE("native melee and ranged attacks use independent Strength and Magic attributes",
          "[game][player-attacks][melee-scaling][assets]") {
    const auto root = test::assetOrSkip("PDATA/WIZ.WAD").parent_path().parent_path();
    const s32 character = GENERATE(0, 2, 6, 10, 14);
    const s32 boost = GENERATE(0, 1, 2);
    const bool heavy = GENERATE(false, true);
    CAPTURE(character, boost, heavy);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    const auto* stats = f.classes.stats(character);
    REQUIRE(stats);
    std::array<PlayerRuntime, 2> party;
    CharacterSave save;
    save.character = character;
    save.progress().fightAdd = boost == 1 ? 200.0f : 0.0f;
    save.progress().magicAdd = boost == 2 ? 200.0f : 0.0f;
    party[0].actor.spawn(0, save, stats, Vec3{0}, 0);
    party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 2.5f}, 0);
    party[0].figure = PlayerFigure::load(f.device, root, save, Entrance::Skip);
    REQUIRE(party[0].figure);
    const StatBlock block = displayStats(*stats, 1, save.progress());
    REQUIRE(block.strength() != block.magic());
    // PlayerProcessPowerups derives stat_damage from att_fight for every class;
    // only stat_missile_dmg switches to att_magic for families 2 and 6.
    const f32 melee = 5.0f + 0.015f * static_cast<f32>(block.strength());
    const s32 rangedStat = character == 0 ? block.strength() : block.magic();
    const f32 ranged = 5.0f + 0.015f * static_cast<f32>(rangedStat);
    f.targets.multiplayer = MultiplayerMode::Hurt;
    f.targets.players = party;
    s32 contacts = 0;
    f.attackEvents.hurt = [&](usize index, f32 amount, HurtKind, const PlayerImpact&) {
        CHECK(index == 1);
        CHECK(amount == Approx(melee * (heavy ? 2.0f : 1.0f)));
        ++contacts;
    };
    auto& figure = *party[0].figure;
    for (s32 frame = 0; frame < 180 && contacts == 0; ++frame) {
        const auto deed = heavy ? PlayerDeed::MeleeSlow : PlayerDeed::Melee;
        figure.animate(0, 2, 1.0f / 30, frame == 0 ? deed : PlayerDeed::None);
        if (figure.animator().meleeStruck()) {
            f.attacks.melee(0, party, f.targets);
        }
    }
    REQUIRE(contacts == 1);
    f.arsenal.launchWeapon(party[0].actor, &figure, {0, 0, 1}, 1, false);
    REQUIRE(f.arsenal.missiles().count() == 1);
    CHECK(f.arsenal.missiles().missile(0).damage == Approx(ranged));
}

TEST_CASE("native power-swing and turbo effect multipliers use melee damage even for casters",
          "[game][player-attacks][melee-scaling][assets]") {
    const auto root = test::assetOrSkip("PDATA/WIZ.WAD").parent_path().parent_path();
    const s32 character = GENERATE(0, 2, 6, 10, 14);
    const s32 boost = GENERATE(0, 1, 2);
    const s32 move = GENERATE(0, 1, 2, 3, 4);
    CAPTURE(character, boost, move);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    const auto* stats = f.classes.stats(character);
    REQUIRE(stats);
    auto& player = f.players[0];
    auto& save = player.actor.save();
    save.character = character;
    save.progress().fightAdd = boost == 1 ? 200.0f : 0.0f;
    save.progress().magicAdd = boost == 2 ? 200.0f : 0.0f;
    player.figure = PlayerFigure::load(f.device, root, save, Entrance::Skip);
    REQUIRE(player.figure);
    player.turbo.add(100);
    const StatBlock block = displayStats(*stats, 1, save.progress());
    const f32 melee = 5.0f + 0.015f * static_cast<f32>(block.strength());
    const std::array<s32, 5> rows{stats->moves.turboAClose, stats->moves.turboAStep,
                                  stats->moves.turboAThrow, stats->moves.turboB,
                                  stats->moves.turboC1};
    auto expectedRows = stats->strikesOf(rows[static_cast<usize>(move)]);
    if (move == 4) {
        const auto second = stats->strikesOf(stats->moves.turboC2);
        expectedRows.insert(expectedRows.end(), second.begin(), second.end());
    }
    std::erase_if(expectedRows, [&](s32 row) {
        const auto& strike = stats->moveStrikes[static_cast<usize>(row)];
        return !strike.harms() || strike.amount == 0;
    });
    std::stable_sort(expectedRows.begin(), expectedRows.end(), [&](s32 a, s32 b) {
        return stats->moveStrikes[static_cast<usize>(a)].startFrame <
               stats->moveStrikes[static_cast<usize>(b)].startFrame;
    });
    const auto step = [&](PlayerDeed deed) {
        player.figure->animate(0, 2, 1.0f / 30, deed);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
    };
    if (move >= 2) {
        const std::array<PlayerDeed, 3> deeds{PlayerDeed::StrongAttack, PlayerDeed::TurboStrong,
                                              PlayerDeed::TurboFull};
        step(deeds[static_cast<usize>(move - 2)]);
    } else {
        step(PlayerDeed::Melee);
        if (move == 1) {
            const auto first = player.figure->animator().action();
            step(PlayerDeed::None);
            step(PlayerDeed::Melee);
            for (s32 frame = 0; frame < 180 && player.figure->animator().action() == first;
                 ++frame) {
                step(PlayerDeed::Melee);
            }
            REQUIRE(player.figure->animator().meleeChain() == 2);
        }
        step(PlayerDeed::None);
        step(PlayerDeed::MeleeSlow);
    }
    // Keep the launched volumes so every native DAMG row can be checked, including
    // fixed positive amounts that must not acquire a stat multiplier.
    for (s32 frame = 0; frame < 240; ++frame) {
        step(PlayerDeed::None);
    }
    REQUIRE(f.attacks.strikes().count() == expectedRows.size());
    for (usize i = 0; i < expectedRows.size(); ++i) {
        const auto& row = stats->moveStrikes[static_cast<usize>(expectedRows[i])];
        CAPTURE(expectedRows[i], row.amount);
        // PlyrSfxDoDamageSub 80089B30 loads Player+0x104 (stat_damage), not
        // Player+0x114 (stat_missile_dmg), before multiplying a negative amount.
        const f32 expected = row.amount < 0 ? -row.amount * melee : row.amount;
        CHECK(f.attacks.strikes().strike(i).damage == Approx(expected));
    }
}

TEST_CASE("ordinary melee and finishers preserve the weapon element while guard flashes do not",
          "[game][player-attacks][alpha-elemental-melee][assets][melee-rumble]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    const u32 element = GENERATE(0U, 1U, 2U, 3U, 4U);
    const auto blow =
        GENERATE(MeleeBlow::Plain, MeleeBlow::Heavy, MeleeBlow::Kick, MeleeBlow::Power);
    Fixture f;
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    std::array<PlayerRuntime, 2> party;
    party[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
    party[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 2.5f}, 0);
    auto& inventory = party[0].actor.save().progress().inventory;
    if (element != 0) {
        inventory.addPowerup(powerup::kWeapon, element, 0, 60);
    }
    party[0].figure = PlayerFigure::load(f.device, root, party[0].actor.save(), Entrance::Skip);
    REQUIRE(party[0].figure);
    const auto& animator = party[0].figure->animator();
    f.targets.multiplayer = MultiplayerMode::Hurt;
    f.targets.players = party;
    s32 contacts = 0;
    u32 extra = 0;
    f32 multiplier = 1;
    PlayerDeed first = PlayerDeed::Melee;
    switch (blow) {
    case MeleeBlow::Heavy:
        extra = EnemyHit::kKnockBack;
        multiplier = 2;
        first = PlayerDeed::MeleeSlow;
        break;
    case MeleeBlow::Kick: first = PlayerDeed::MeleeLow; break;
    case MeleeBlow::Power:
        extra = EnemyHit::kKnockDown;
        multiplier = 3;
        break;
    default: break;
    }
    // PlayerMotion +0x3824 begins with field_11C for all melee damage, then ORs
    // knockback/down for heavy/power swings. The guard flash is a separate path.
    f.attackEvents.hurt = [&](usize index, f32 amount, HurtKind, const PlayerImpact& impact) {
        CHECK(index == 1);
        ++contacts;
        CHECK(impact.flags == (element | extra));
        CHECK(amount == Approx(PlayerMissiles::kLeastDamage * multiplier));
    };
    const auto advance = [&](PlayerDeed deed) {
        party[0].figure->animate(0, 2, 1.0f / 30, deed);
        if (animator.meleeBlow() == blow) {
            f.attacks.melee(0, party, f.targets);
        }
    };
    advance(first);
    if (blow == MeleeBlow::Power) {
        advance(PlayerDeed::MeleeSlow); // buffered strong press after the first quick swing
    }
    for (s32 frame = 0; frame < 120 && contacts == 0; ++frame) {
        advance(PlayerDeed::None);
    }
    REQUIRE(contacts == 1);
    // StartBlockFX (8009233C) always chooses FX_BLOCK; it never reads the
    // weapon's low-nibble element or creates a retaliatory elemental attack.
    f.attacks.showBlock(0, 10, 20, party);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.effects.effect(0).name == "BLOCKFX");
    CHECK(contacts == 1);
    CHECK(f.meleeHits.empty()); // Friendly-player contacts do not report enemy-hit feedback.
    f.effects.clear();
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, party);
    auto& enemies = f.opponents.enemies();
    // Exercise both surviving and lethal enemy routes at this same completed
    // contact, including the finisher's elemental death burst and skin choice.
    for (const bool lethal : {false, true}) {
        CAPTURE(lethal);
        EnemyScales scales;
        scales.health = lethal ? 0.01f : 10.0f;
        enemies.open(f.device, root, nullptr, 4, scales, 7);
        REQUIRE(enemies.loadKind(13));
        EnemySpawn spawn;
        spawn.kind = 13;
        spawn.tier = 3;
        spawn.placed = true;
        spawn.position = {0, 0, 2.5f};
        REQUIRE(enemies.spawn(spawn, {}));
        f.meleeHits.clear();
        f.attacks.melee(0, party, f.targets);
        CHECK(f.meleeHits == std::vector<s32>{3});
        const auto feedback = enemies.takeFeedback();
        REQUIRE(feedback.size() == 1);
        CHECK(feedback[0].close);
        CHECK(feedback[0].killed == lethal);
        CHECK(damage::element(feedback[0].flags) == element);
        CHECK(feedback[0].effect() == damage::hitEffect(element, lethal));
        constexpr std::array<std::string_view, 5> kSkins{"DEATHBLOOD", "DEATHFIRE", "DEATHELEC",
                                                         "DEATHLIGHT", "DEATHACID"};
        CHECK(feedback[0].deathSkin() == kSkins[element]);
        CHECK(contacts == 1); // An enemy target takes priority over player fallback.
    }
    f.attacks.clear();
    f.opponents.close();
    f.arsenal.clear();
    f.effects.clear();
}

TEST_CASE("player attacks clear transient state and safely ignore closed or missing figures",
          "[game][screens][player-attacks]") {
    Fixture f;
    f.players[0].actor.save().progress().inventory.addPotions(1, 2);
    f.attacks.shieldPotion(0, f.players);
    f.attacks.updateTurbo(0, 2, 0.1f, f.players,
                          [](s32, usize) { FAIL("No figure, no turbo announcement"); });
    REQUIRE(f.attacks.strikes().count() == 0);
    f.attacks.clear();
    f.attacks.clear();
    f.attacks.shieldPotion(0, f.players);
    REQUIRE(f.attacks.shieldCount() == 0);
    REQUIRE(f.players[0].actor.save().progress().inventory.potions.size() == 1);
}
TEST_CASE("close attacks resolve to melee while distant attacks still throw",
          "[game][screens][player-attacks][melee][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = {0, 0, 2.5f};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    CHECK(f.attacks.attackDeed(f.players[0].actor, false, f.targets) == PlayerDeed::Melee);
    CHECK(f.attacks.attackDeed(f.players[0].actor, true, f.targets) == PlayerDeed::MeleeSlow);
    f.players[0].actor.place({0, 0, -20});
    CHECK(f.attacks.attackDeed(f.players[0].actor, false, f.targets) == PlayerDeed::Attack);
    CHECK(f.attacks.attackDeed(f.players[0].actor, true, f.targets) == PlayerDeed::StrongAttack);
    f.players[0].actor.place({0, 0, 0});
    auto& figure = *f.players[0].figure;
    bool contacted = false;
    for (s32 frame = 0; frame < 30 && !contacted; ++frame) {
        figure.animate(0, 2, 1.0f / 30, f.attacks.attackDeed(f.players[0].actor, false, f.targets));
        CHECK_FALSE(figure.animator().released());
        contacted = figure.animator().meleeStruck();
    }
    CHECK(contacted);
    enemies.close();
}

TEST_CASE("a halo wearer drains Death only while touching the nearest target ahead",
          "[game][screens][player-attacks][death][assets]") {
    const s32 tier = GENERATE(1, 2);
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    Fixture f;
    const auto audioRoot = test::scratchDirectory("halo-contact-audio");
    const std::array<test::NativeSoundSample, 1> samples{{{24000, std::vector<s16>(240, 4096)}}};
    test::writeNativeSoundBank(audioRoot / "audio/COMMON", R"({"sounds":[
        {"name":"S_HALO","sequence":[{"sample":0}]}]})",
                               samples);
    AudioMixer mixer(24000);
    SoundPlayer sounds(mixer);
    f.audio.open(audioRoot, &sounds, nullptr);
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    EnemyScales scales;
    scales.health = 20;
    enemies.open(f.device, test::deathArchive(), nullptr, 2, scales, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death = enemies.spawn(
        {.kind = kDeathKind, .tier = tier, .position = {0, 0, 2}, .placed = true}, {});
    REQUIRE(death);
    PlayerActor& actor = f.players[0].actor;
    actor.turnTo(0.0f); // facing him
    // Without a halo there is no hold.
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets).has_value());
    actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0, 60);
    const f32 full = enemies.healthOf(*death);
    REQUIRE(f.attacks.deathContact(0, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == full);
    CHECK(f.players[0].deathHeld == -1);
    CHECK_FALSE(f.players[0].deathHaloHeard);
    CHECK(sounds.voiceCount() == 0);
    const auto held = f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets);
    REQUIRE(held.has_value());
    CHECK(*held == enemies.positionOf(*death));
    CHECK(f.players[0].deathHeld == *death);
    CHECK(f.players[0].deathHaloHeard);
    CHECK(sounds.voiceCount() == 1);
    CHECK(f.effects.count() == 1); // his drain, about the one holding him
    for (s32 frame = 0; frame < 9; ++frame) {
        REQUIRE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets).has_value());
    }
    CHECK(enemies.healthOf(*death) == full - 10); // a point a 30 Hz frame
    const auto cues = enemies.takeDeathEvents();
    CHECK(std::ranges::count_if(cues, [](const DeathEvent& cue) {
              return cue.kind == DeathEvent::Kind::Return;
          }) == 10);
    // Turned away, or not allowed, the hold is let go.
    actor.turnTo(std::numbers::pi_v<f32>);
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets).has_value());
    CHECK(f.players[0].deathHeld == -1);
    actor.turnTo(0.0f);
    REQUIRE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets).has_value());
    CHECK_FALSE(f.attacks.grabDeath(0, 2, false, actor.yaw(), f.players, f.targets).has_value());
    const f32 beforeEscape = enemies.healthOf(*death);
    actor.place({12, 0, -10});
    // Far off, he is no contact for the step to hold.
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == beforeEscape);
    actor.place({0, -11, 0});
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    actor.place({0, 0, 0});
    REQUIRE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    const f32 beforeVerticalEscape = enemies.healthOf(*death);
    actor.place({0, -40, 0});
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == beforeVerticalEscape);
    CHECK(f.players[0].deathHeld == -1);
    CHECK(f.players[0].deathHeldEffect == 0);
    actor.place({0, 0, -40});
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    actor.place({0, 0, 0});
    const std::array views{EnemyView{.player = 0, .position = actor.position(), .antiDeath = true}};
    const Vec3 beforeRetreat = enemies.positionOf(*death);
    for (s32 frame = 0; frame < 45; ++frame) {
        enemies.update(2, 1.0f / 30, views);
    }
    REQUIRE(enemies.positionOf(*death).z > beforeRetreat.z);
    // A valid ranged target is not a valid drain contact, including after retreat.
    actor.place(enemies.positionOf(*death) - Vec3{0, 0, 10});
    const f32 beforeRetreatDrain = enemies.healthOf(*death);
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == beforeRetreatDrain);
    actor.place(enemies.positionOf(*death) - Vec3{0, 0, 2});
    REQUIRE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == beforeRetreatDrain - 1);
    actor.place({0, 0, -100});
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.healthOf(*death) == beforeRetreatDrain - 1);
    CHECK(f.players[0].deathHeld == -1);
    CHECK(sounds.voiceCount() == 1); // reacquiring and escaping do not replay activation
    auto& inventory = actor.save().progress().inventory;
    const auto haloIndex =
        static_cast<usize>(std::ranges::find_if(inventory.powerups,
                                                [](const PowerupSlot& item) {
                                                    return item.flags == DeathRules::kProtection;
                                                }) -
                           inventory.powerups.begin());
    REQUIRE(haloIndex < inventory.powerups.size());
    auto& halo = inventory.powerups[haloIndex];
    halo.on = false;
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK_FALSE(f.players[0].deathHaloHeard);
    halo.on = true;
    actor.place(enemies.positionOf(*death) - Vec3{0, 0, 2});
    REQUIRE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(sounds.voiceCount() == 2); // a new use of the item can announce again
    EnemyHit drained;
    drained.antiDeath = true;
    while (enemies.healthOf(*death) > 1) {
        enemies.hurt(*death, drained);
    }
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets));
    CHECK(enemies.dying(*death));
    CHECK(f.players[0].deathHeld == -1);
    CHECK(f.players[0].deathHeldEffect == 0);
    CHECK(f.players[0].deathHeldSuck == kNoSound);
    CHECK(f.players[0].deathHeldCry == kNoSound);
    f.opponents.close();
    f.audio.close();
}

TEST_CASE("a halo wearer holds Death from its whole width, as the step's contact finds him",
          "[game][player-attacks][death]") {
    // PlayerGetTarget finds Death only as PlayerCollideItems' contact, met at the character's
    // whole width and his radius, and he stands still while a hold met there lasts.
    const auto root = test::deathArchive();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 2, {.health = 20}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death =
        enemies.spawn({.kind = kDeathKind, .tier = 1, .position = {0, 0, 3}, .placed = true}, {});
    REQUIRE(death);
    auto& player = f.players[0];
    PlayerActor& actor = player.actor;
    actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0, 60);
    f.targets.players = f.players;
    // A placed Death stands stunned at first; let him come to and go his way.
    for (s32 frame = 0; frame < 30; ++frame) {
        enemies.update(2, 1.0f / 30, LevelOpponents::enemyViews(f.players));
    }
    const Vec3 at = enemies.positionOf(*death);
    constexpr f32 kGap = 2.9f;
    actor.place(at - Vec3{0, 0, kGap});
    actor.turnTo(0.0f);
    // Past the footprint's touch, inside the whole width's.
    REQUIRE(kGap > actor.radius() + enemies.radiusOf(*death) + 0.001f);
    REQUIRE(kGap < actor.reach() + enemies.radiusOf(*death));
    player.attackStep = PlayerRuntime::AttackStep{actor.followPoint(), actor.followPoint()};
    CHECK(f.attacks.deathContact(0, actor.yaw(), f.players, f.targets) == at);
    const f32 full = enemies.healthOf(*death);
    const auto held = f.attacks.grabDeath(0, 2, true, actor.yaw(), f.players, f.targets);
    REQUIRE(held);
    CHECK(*held == at);
    CHECK(player.deathHeld == *death);
    CHECK(enemies.healthOf(*death) == full - 1); // the first point at once
    for (s32 frame = 0; frame < 10; ++frame) {
        enemies.update(2, 1.0f / 30, LevelOpponents::enemyViews(f.players));
        CHECK(enemies.positionOf(*death) == at);
    }
    f.opponents.close();
}

TEST_CASE("a halo wearer holds Death only along the step's heading and within a quarter turn of "
          "its start",
          "[game][player-attacks][death]") {
    // The seed's cone is taken about the frame's heading (pmotion.c 1564-1566, 3682-3700), the
    // quarter turn from the body's yaw as the step began (melee_yaw, pmotion.c 1621).
    const auto root = test::deathArchive();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 2, {.health = 20}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death =
        enemies.spawn({.kind = kDeathKind, .tier = 1, .position = {0, 0, 2}, .placed = true}, {});
    REQUIRE(death);
    auto& player = f.players[0];
    PlayerActor& actor = player.actor;
    actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0, 60);
    actor.turnTo(0.0f); // facing him
    f.targets.players = f.players;
    // The stick heading away from him lets him go, though the body still faces him.
    player.meleeFacing = Vec3{1, 0, 0};
    CHECK_FALSE(f.attacks.deathContact(0, 0.0f, f.players, f.targets));
    CHECK_FALSE(f.attacks.grabDeath(0, 2, true, 0.0f, f.players, f.targets));
    player.meleeFacing = Vec3{0, 0, 1};
    for (const f32 startYaw : {0.0f, 0.45f * kPi, -0.45f * kPi}) {
        CAPTURE(startYaw);
        CHECK(f.attacks.deathContact(0, startYaw, f.players, f.targets));
        CHECK(f.attacks.grabDeath(0, 2, true, startYaw, f.players, f.targets));
    }
    // Turned more than a quarter from him as the step began, it holds him not.
    for (const f32 startYaw : {0.55f * kPi, -0.55f * kPi, kPi}) {
        CAPTURE(startYaw);
        CHECK_FALSE(f.attacks.deathContact(0, startYaw, f.players, f.targets));
        CHECK_FALSE(f.attacks.grabDeath(0, 2, true, startYaw, f.players, f.targets));
        CHECK(player.deathHeld == -1);
    }
    f.opponents.close();
}

TEST_CASE("a halo wearer can catch and drain a retreating Death during resolved movement",
          "[game][player-attacks][party-motion][death][death-pursuit][assets]") {
    const s32 tier = GENERATE(1, 2);
    const s32 ticks = GENERATE(1, 2);
    const f32 seconds = static_cast<f32>(ticks) / 60;
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    Fixture f;
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    WorldCollision floor;
    CollisionTriangle first;
    first.vertices = {Vec3{-500, 0, -500}, Vec3{500, 0, -500}, Vec3{500, 0, 500}};
    first.normal = Vec3{0, 1, 0};
    first.object = 0;
    CollisionTriangle second = first;
    second.vertices = {Vec3{-500, 0, -500}, Vec3{500, 0, 500}, Vec3{-500, 0, 500}};
    floor.build({first, second});
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), &floor, 2, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death = enemies.spawn(
        {.kind = kDeathKind, .tier = tier, .position = {0, 0, 3}, .placed = true}, {});
    REQUIRE(death);
    auto& actor = f.players[0].actor;
    ClassStats stats;
    stats.speedMin = 1000;
    actor.spawn(3, {}, &stats, Vec3{0}, 0);
    actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0, 60);
    // A placed Death initially stands stunned. Begin the chase only after he is
    // already retreating, otherwise the test can drain him during that startup.
    for (s32 frame = 0; frame < 30; ++frame) {
        enemies.update(2, 1.0f / 30, LevelOpponents::enemyViews(f.players));
    }
    const Vec3 start = enemies.positionOf(*death);
    // The step meets him at the wearer's whole width and his radius; begin three quarters out.
    const f32 hold = actor.reach() + enemies.radiusOf(*death);
    actor.place(start - Vec3{0, 0, hold + 0.75f});
    SECTION("movement without an animation model") {}
    SECTION("native player grab and release animations") {
        f.players[0].figure = PlayerFigure::load(f.device, root, actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
    }
    std::array<PlayInput, 4> inputs;
    inputs[3].move = {{0, 1}, 1};
    test::MotionScript events{};
    test::ScriptedMotion motionLevel{events};
    events.perform = [](usize, PartyMotion::Action) {};
    events.select = [](usize, const SelectorInput&, s32) {};
    events.advanceTurbo = [](usize, s32, f32) {};
    events.deathContact = [&](usize index, f32 startYaw) {
        return f.attacks.deathContact(index, startYaw, f.players, f.targets);
    };
    events.grabDeath = [&](usize index, s32 elapsed, bool allowed, f32 startYaw) {
        return f.attacks.grabDeath(index, elapsed, allowed, startYaw, f.players, f.targets);
    };
    events.resolveMovement = [&](usize, const Vec3& from, const Vec3& to, bool walled) {
        return f.opponents.resolveMovement(actor, from, to, {.walled = walled});
    };
    // The seed is what the member's own step met, as the scene's targets hand it on.
    f.targets.players = f.players;
    const f32 full = enemies.healthOf(*death);
    f32 nearestContact = 1000;
    f32 stride = 0; // the longest step up to the catch: a run's, with the figure
    std::optional<Vec3> caughtAt;
    for (s32 elapsed = 0; elapsed < 120; elapsed += ticks) {
        const f32 before = enemies.healthOf(*death);
        const Vec3 from = actor.position();
        PartyMotion::step(f.players, inputs, false, 0, ticks, seconds, floor, motionLevel);
        if (!caughtAt) {
            stride = std::max(stride, glm::distance(actor.position(), from));
        }
        if (f.players[0].deathHeld == *death && !caughtAt) {
            caughtAt = enemies.positionOf(*death);
        }
        nearestContact =
            std::min(nearestContact, glm::distance(actor.position(), enemies.positionOf(*death)));
        CHECK(before - enemies.healthOf(*death) <= 1);
        enemies.update(ticks, seconds, LevelOpponents::enemyViews(f.players));
        if (caughtAt) {
            CHECK(enemies.positionOf(*death) == *caughtAt);
        }
    }
    REQUIRE(caughtAt);
    CAPTURE(tier, ticks, nearestContact, actor.position().y, hold, stride, f.players[0].deathHeld,
            f.players[0].deathDrainTicks);
    // The step that would first come within that width catches him; without Auto Attack the
    // point he puts it out to lies inside that width, so the wearer is held where it began.
    REQUIRE(stride > 0);
    CHECK(nearestContact >= hold - 1e-4f);
    CHECK(nearestContact < hold + stride);
    CHECK(enemies.healthOf(*death) < full);
    CHECK(full - enemies.healthOf(*death) <= 60); // at most thirty points per second
    const auto returns = enemies.takeDeathEvents();
    CHECK(std::ranges::count_if(returns, [](const DeathEvent& event) {
              return event.kind == DeathEvent::Kind::Return;
          }) == static_cast<s32>(full - enemies.healthOf(*death)));
    // Unequipping releases the enemy and the player's grab in the same update.
    inputs[3].move = {};
    for (auto& powerup : actor.save().progress().inventory.powerups) {
        powerup.on = false;
    }
    for (s32 elapsed = 0; elapsed < 30; elapsed += ticks) {
        PartyMotion::step(f.players, inputs, false, 0, ticks, seconds, floor, motionLevel);
        CHECK(f.players[0].deathHeld == -1);
        enemies.update(ticks, seconds, LevelOpponents::enemyViews(f.players));
    }
    // The unprotected wearer may now be drained normally, which also spends
    // Death's health. Only Anti-Death's return transfers must stop immediately.
    const auto released = enemies.takeDeathEvents();
    CHECK(std::ranges::none_of(
        released, [](const DeathEvent& event) { return event.kind == DeathEvent::Kind::Return; }));
    CHECK(f.players[0].deathHeld == -1);
    f.opponents.close();
}

TEST_CASE("a halo wearer stopped dead short of Death by Auto Attack still drains him",
          "[game][player-attacks][party-motion][death][death-pursuit][auto-attack-stop][assets]") {
    // Auto Attack zeroes a step that would end within the wearer's whole width and his radius
    // (PlayerCollideItems, 0x80082820-0x8008283C), and the hold takes him as what that step met
    // (PlayerGetTarget's seed, pmotion.c 3655), so the wearer drains him from where it stopped.
    const s32 tier = GENERATE(1, 2);
    const s32 ticks = GENERATE(1, 2);
    const f32 seconds = static_cast<f32>(ticks) / 60;
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    WorldCollision floor;
    CollisionTriangle first;
    first.vertices = {Vec3{-500, 0, -500}, Vec3{500, 0, -500}, Vec3{500, 0, 500}};
    first.normal = Vec3{0, 1, 0};
    first.object = 0;
    CollisionTriangle second = first;
    second.vertices = {Vec3{-500, 0, -500}, Vec3{500, 0, 500}, Vec3{-500, 0, 500}};
    floor.build({first, second});
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), &floor, 2, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death = enemies.spawn(
        {.kind = kDeathKind, .tier = tier, .position = {0, 0, 3}, .placed = true}, {});
    REQUIRE(death);
    auto& actor = f.players[0].actor;
    ClassStats stats;
    stats.speedMin = 1000;
    actor.spawn(3, {}, &stats, Vec3{0}, 0);
    actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0, 60);
    // A placed Death stands stunned at first; begin once he is on his way.
    for (s32 frame = 0; frame < 30; ++frame) {
        enemies.update(2, 1.0f / 30, LevelOpponents::enemyViews(f.players));
    }
    const f32 hold = actor.reach() + enemies.radiusOf(*death);
    actor.place(enemies.positionOf(*death) - Vec3{0, 0, hold + 0.75f});
    SECTION("movement without an animation model") {}
    SECTION("native player grab and release animations") {
        f.players[0].figure = PlayerFigure::load(f.device, root, actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
    }
    // The seed is what the member's own step met, as the scene's targets hand it on.
    f.targets.players = f.players;
    // Walking, as the grab paces its steps: a run's longer stride would catch him from further
    // out than the grab's next step reaches, and the hold would wait an update for the one after.
    constexpr f32 kWalk = 0.7f; // under PlayerAnimator::kRunMagnitude
    std::array<PlayInput, 4> inputs;
    inputs[3].move = {{0, 1}, kWalk};
    test::MotionScript events{};
    test::ScriptedMotion motionLevel{events};
    events.perform = [](usize, PartyMotion::Action) {};
    events.select = [](usize, const SelectorInput&, s32) {};
    events.advanceTurbo = [](usize, s32, f32) {};
    events.deathContact = [&](usize index, f32 startYaw) {
        return f.attacks.deathContact(index, startYaw, f.players, f.targets);
    };
    events.grabDeath = [&](usize index, s32 elapsed, bool allowed, f32 startYaw) {
        return f.attacks.grabDeath(index, elapsed, allowed, startYaw, f.players, f.targets);
    };
    events.resolveMovement = [&](usize, const Vec3& from, const Vec3& to, bool walled) {
        return f.opponents.resolveMovement(actor, from, to, {.autoAttack = true, .walled = walled});
    };
    const f32 full = enemies.healthOf(*death);
    f32 nearest = 1000;
    f32 stride = 0;
    std::optional<f32> caughtFrom;
    std::optional<Vec3> caughtAt;
    s32 heldTicks = 0;
    for (s32 elapsed = 0; elapsed < 120; elapsed += ticks) {
        // Measured against where he stood as the step was taken.
        const Vec3 at = enemies.positionOf(*death);
        const f32 before = enemies.healthOf(*death);
        const Vec3 from = actor.position();
        PartyMotion::step(f.players, inputs, false, 0, ticks, seconds, floor, motionLevel);
        stride = std::max(stride, glm::distance(actor.position(), from));
        const f32 gap = glm::length(Vec2{actor.position().x - at.x, actor.position().z - at.z});
        nearest = std::min(nearest, gap);
        if (f.players[0].deathHeld == *death && !caughtFrom) {
            caughtFrom = gap;
            caughtAt = at;
            CHECK(glm::distance(actor.position(), from) < 1e-4f); // the step that met him stopped
        }
        // Once caught he stays held: the wearer walks on into him as it holds him (DoPlayerAction
        // paces the grab as the stance), each step is stopped and meets him again.
        if (caughtAt) {
            CHECK(f.players[0].deathHeld == *death);
            heldTicks += ticks;
        }
        CHECK(before - enemies.healthOf(*death) <= 1);
        enemies.update(ticks, seconds, LevelOpponents::enemyViews(f.players));
        if (caughtAt) {
            CHECK(enemies.positionOf(*death) == *caughtAt);
        }
    }
    REQUIRE(caughtFrom);
    CAPTURE(tier, ticks, nearest, *caughtFrom, hold, stride, heldTicks);
    // Never nearer than the whole width, and caught by a step that would have ended inside it.
    CHECK(nearest >= hold - 1e-4f);
    CHECK(*caughtFrom >= hold - 1e-4f);
    CHECK(*caughtFrom < hold + stride);
    // A point each 30 Hz frame of the hold, the first at once.
    const s32 drains = (heldTicks + 1) / 2;
    CHECK(full - enemies.healthOf(*death) == static_cast<f32>(drains));
    const auto returns = enemies.takeDeathEvents();
    CHECK(std::ranges::count_if(returns, [](const DeathEvent& event) {
              return event.kind == DeathEvent::Kind::Return;
          }) == static_cast<s32>(full - enemies.healthOf(*death)));
    f.opponents.close();
}

TEST_CASE("pausing a halo hold silences its loops without advancing the drain",
          "[game][screens][player-attacks][death][pause]") {
    const auto root = test::scratchDirectory("halo-pause-audio");
    const std::array<test::NativeSoundSample, 1> samples{{{24000, std::vector<s16>(240, 4096)}}};
    test::writeNativeSoundBank(root / "audio/COMMON", R"({"sounds":[
        {"name":"S_DEATHDIE","duration":-1,"sequence":[{"sample":0,"loopStart":true,"loopBack":true}]},
        {"name":"S_DEATHSUCK","duration":-1,"sequence":[{"sample":0,"loopStart":true,"loopBack":true}]}
    ]})",
                               samples);
    AudioMixer mixer(24000);
    SoundPlayer sounds(mixer);
    Fixture f;
    f.audio.open(root, &sounds, nullptr);
    auto& player = f.players[0];
    player.deathHeld = 1;
    player.deathDrainTicks = 1;
    player.deathHeldCry = f.audio.playNamed("S_DEATHDIE");
    player.deathHeldSuck = f.audio.playNamed("S_DEATHSUCK");
    const auto cry = player.deathHeldCry;
    const auto suck = player.deathHeldSuck;
    REQUIRE(sounds.isPlaying(cry));
    REQUIRE(sounds.isPlaying(suck));
    f.attacks.stopDeathSounds(f.players);
    CHECK_FALSE(sounds.isPlaying(cry));
    CHECK_FALSE(sounds.isPlaying(suck));
    CHECK(player.deathHeldCry == kNoSound);
    CHECK(player.deathHeldSuck == kNoSound);
    CHECK(player.deathHeld == 1);
    CHECK(player.deathDrainTicks == 1);
    f.audio.close();
}

TEST_CASE("recorded anti-Death audio follows corrected native holds without mixer admission",
          "[player-attacks][death][native-combat-audio][local-rewind]") {
    const bool output = GENERATE(false, true);
    const auto root = test::deathArchive();
    const std::array<test::NativeSoundSample, 1> samples{{{24000, std::vector<s16>(2400, 4096)}}};
    test::writeNativeSoundBank(root / "audio/COMMON", R"({"sounds":[
        {"name":"S_HALO","sequence":[{"sample":0}]},
        {"name":"S_DEATHDIE","sequence":[{"sample":0}]},
        {"name":"S_DEATHSUCK","sequence":[{"sample":0}]}
    ]})",
                               samples);
    AudioMixer mixer(24000);
    SoundPlayer sounds(mixer);
    Fixture f;
    f.audio.open(root, output ? &sounds : nullptr, nullptr);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 2, {.health = 20}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death =
        enemies.spawn({.kind = kDeathKind, .tier = 1, .position = {0, 0, 2}, .placed = true}, {});
    REQUIRE(death);
    auto& player = f.players[0];
    player.actor.save().progress().inventory.addPowerup(powerup::kArmor, DeathRules::kProtection, 0,
                                                        60);
    SceneSoundEvents audio;
    audio.open(71, output ? &sounds : nullptr);
    f.audio.recordTo(&audio);
    usize commands = 0;
    const SoundPlayer::Capture capture(&sounds, [&](const auto&) { ++commands; });
    const auto step = [&](u64 tick, bool held) {
        audio.beginTick(tick);
        CHECK(
            f.attacks.grabDeath(0, 1, held, player.actor.yaw(), f.players, f.targets).has_value() ==
            held);
        f.attacks.gatherLoops();
        return audio.endFrame();
    };
    const auto first = step(1, true);
    REQUIRE(first.finite.events.size() == 1);
    REQUIRE(first.loops.size() == 2);
    for (const auto& loop : first.loops) {
        CHECK(loop.key.emitter.seat == 3); // input seat, not compact party index 0
        CHECK(loop.key.emitter.entity == static_cast<u64>(*death));
        CHECK(loop.key.emitter.generation == enemies.observe(*death)->instance);
        CHECK(loop.payload.playback == SceneSoundPlayback::RepeatWhileDesired);
    }
    CHECK(commands == 0);
    const auto delivered = audio.reconcileFrames(1, std::span{&first, 1});
    REQUIRE(delivered);
    audio.dispatch(delivered);
    audio.servicePlayback();
    CHECK(commands == (output ? 3 : 0));
    const auto beforeCommands = commands;
    PlayerAttacks::LocalSnapshot attacks;
    Enemies::LocalSnapshot swarm;
    EffectTrees::LocalSnapshot effects;
    f.attacks.saveLocal(attacks);
    REQUIRE(enemies.saveLocal(swarm));
    f.effects.saveLocal(effects);
    const auto nativePlayer = player.simulation();
    const u32 arc = player.deathHeldEffect;
    const auto baseline = step(2, true);
    const auto health = enemies.healthOf(*death);
    const auto restore = [&] {
        REQUIRE(f.attacks.restoreLocal(attacks));
        REQUIRE(enemies.restoreLocal(swarm));
        REQUIRE(f.effects.restoreLocal(effects));
        player.simulation() = nativePlayer;
        player.deathHeldEffect = arc;
    };
    restore();
    const auto wrong = step(2, false);
    CHECK(wrong.loops.empty());
    restore();
    f.attacks.stopDeathSounds(f.players);
    CHECK(player.deathHeld == *death);
    CHECK(player.deathDrainTicks == nativePlayer.deathDrainTicks);
    const auto corrected = step(2, true);
    CHECK(corrected == baseline);
    CHECK(enemies.healthOf(*death) == health);
    CHECK(commands == beforeCommands); // replay and rewind issue no output commands
    const auto repeated = audio.reconcileFrames(2, std::span{&corrected, 1});
    REQUIRE(repeated);
    CHECK(repeated.actions.empty());
    audio.dispatch(repeated);
    CHECK(commands == beforeCommands);
    const auto released = step(3, false);
    const auto stop = audio.reconcileFrames(3, std::span{&released, 1});
    REQUIRE(stop);
    CHECK(stop.actions.size() == 2);
    audio.dispatch(stop);
    CHECK(audio.unsupportedCount() == 0);
    f.audio.recordTo(nullptr);
    audio.close();
    f.opponents.close();
    f.attacks.clear();
    f.audio.close();
}

TEST_CASE("native opponent sound lifetimes survive pause and corrected cancellation",
          "[opponents][death][native-combat-audio][local-rewind]") {
    const bool draining = GENERATE(false, true);
    const auto root = draining ? test::deathArchive() : test::bomberArchive();
    const std::array<test::NativeSoundSample, 1> samples{{{24000, std::vector<s16>(24000, 4096)}}};
    test::writeNativeSoundBank(root / "audio/COMMON", R"({"sounds":[
        {"name":"S_SUICIDE_YELL","sequence":[{"sample":0}]},
        {"name":"S_DEATHSUCK","sequence":[{"sample":0}]}
    ]})",
                               samples);
    AudioMixer mixer(24000);
    SoundPlayer sounds(mixer);
    Fixture f;
    f.audio.open(root, &sounds, nullptr);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 2, {.health = 20}, 1);
    const s32 kind = draining ? kDeathKind : kGruntKind;
    REQUIRE(enemies.loadKind(kind));
    // Death beside the player, or two bombers each with the player in sight and out of reach.
    const auto enemy = enemies.spawn({.kind = kind,
                                      .tier = 1,
                                      .algorithm = draining ? -1 : kSuicideWay,
                                      .position = {0, 0, draining ? 2.0f : 10.0f},
                                      .placed = true},
                                     {});
    REQUIRE(enemy);
    std::optional<s32> other;
    if (!draining) {
        other = enemies.spawn({.kind = kind,
                               .tier = 1,
                               .algorithm = kSuicideWay,
                               .position = {0, 0, 20},
                               .placed = true},
                              {});
        REQUIRE(other);
    }
    SceneSoundEvents audio;
    audio.open(81, &sounds);
    f.audio.recordTo(&audio);
    usize commands = 0;
    const SoundPlayer::Capture capture(&sounds, [&](const auto&) { ++commands; });
    test::OpponentScript events;
    test::ScriptedOpponents opponentHost{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    const auto step = [&](u64 tick, s32 ticks, f32 seconds) {
        audio.beginTick(tick);
        {
            auto scope = f.audio.soundScope({91, 0, 1}, 1);
            f.opponents.update(ticks, seconds, f.players, {}, opponentHost, opponentHost,
                               opponentHost);
            f.opponents.gatherLoops();
        }
        return audio.endFrame();
    };
    // The Death closes on the player and drains it, or both bombers burn their fuses and cry
    // out as their runs begin: the first native tick that is heard.
    u64 tick = 0;
    SceneSoundEvents::Frame first;
    while (first.loops.empty() && tick < 300) {
        ++tick;
        first = step(tick, 2, 1.0f / 30);
        const auto delivered = audio.reconcileFrames(tick, std::span{&first, 1});
        REQUIRE(delivered);
        audio.dispatch(delivered);
        audio.servicePlayback();
        if (first.loops.empty()) {
            REQUIRE(audio.confirm(tick)); // every seat has played the silent tick
        }
    }
    REQUIRE(first.loops.size() == (draining ? 1 : 2));
    CHECK(first.loops.front().payload.playback == SceneSoundPlayback::PlayOnceUntilCancelled);
    CHECK(first.loops.front().payload.start.event.tick == tick);
    if (!draining) {
        CHECK(first.loops.front().key.emitter.generation == enemies.observe(*enemy)->instance);
        CHECK(first.loops[1].key.emitter.generation == enemies.observe(*other)->instance);
        CHECK(first.loops[0].key.instance == 1);
        CHECK(first.loops[1].key.instance == 1); // unrelated emitters never renumber each other
    }
    const auto played = commands;
    REQUIRE(played > 0);
    auto saved = std::make_unique<LevelOpponents::LocalSnapshot>();
    REQUIRE(f.opponents.saveLocal(*saved));
    EffectTrees::LocalSnapshot effects;
    f.effects.saveLocal(effects);
    const auto expected = step(tick + 1, 0, 0);
    CHECK(expected.loops == first.loops); // no restart token merely because a frame elapsed
    REQUIRE(f.opponents.restoreLocal(*saved));
    REQUIRE(f.effects.restoreLocal(effects));
    if (draining) {
        enemies.finishDeath(*enemy, -1);
    } else {
        enemies.hurt(*enemy, EnemyHit{.damage = 100000, .player = -1, .where = std::nullopt});
    }
    const auto wrong = step(tick + 1, 0, 0);
    CHECK(wrong.loops.empty());
    REQUIRE(f.opponents.restoreLocal(*saved));
    REQUIRE(f.effects.restoreLocal(effects));
    f.opponents.stopDeathSound(); // pause must not clear the native contact/start latch
    const auto corrected = step(tick + 1, 0, 0);
    CHECK(corrected == expected);
    CHECK(commands == played);
    const auto delta = audio.reconcileFrames(tick + 1, std::span{&corrected, 1});
    REQUIRE(delta);
    CHECK(delta.actions.empty());
    audio.dispatch(delta);
    CHECK(commands == played);
    // Missing hardware completion does not retain a finite bomber cue forever;
    // Death's single contact lifetime instead survives until contact is released.
    const auto later = step(tick + 2, 0, 2);
    CHECK(later.loops.size() == (draining ? 1 : 0));
    CHECK(audio.unsupportedCount() == 0);
    f.audio.recordTo(nullptr);
    audio.close();
    f.opponents.close();
    f.attacks.clear();
    f.audio.close();
}

TEST_CASE("fire and lightning shields harm the creature their bearer stands against",
          "[game][screens][player-attacks][shield][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    for (const u32 shield : {armor::kFireArmor, armor::kElectricArmor}) {
        CAPTURE(shield);
        Fixture f;
        REQUIRE(f.world.load(f.device, root, *level));
        REQUIRE(f.weapons.load(root / "WEAPONS"));
        f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
        f.players[0].figure =
            PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
        auto& enemies = f.opponents.enemies();
        EnemyScales scales;
        scales.health = 100.0f;
        enemies.open(f.device, root, nullptr, 4, scales, 7);
        REQUIRE(enemies.loadKind(kGruntKind));
        const auto id = enemies.spawn(
            {.kind = kGruntKind, .tier = 3, .position = {0, 0, 2.5f}, .placed = true}, {});
        REQUIRE(id);
        const f32 full = enemies.healthOf(*id);
        // Unshielded, standing against it harms nothing.
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
        CHECK(enemies.healthOf(*id) == full);
        f.players[0].actor.save().progress().inventory.addPowerup(powerup::kArmor, shield, 0, 60);
        auto& player = f.players[0];
        const auto automatic =
            f.attacks.automaticMeleeDeed(player.actor, f.targets, player.actor.facing());
        CHECK(automatic == PlayerDeed::None);
        player.figure->animate(player.actor.speed(), 2, 1.0f / 30, automatic);
        CHECK_FALSE(player.figure->animator().meleeing());
        // A frame: the swarm's clock, which runs its waits down, then the armour phase. The
        // grunt stays where it stands.
        const auto frame = [&] {
            enemies.update(0, 1.0f / 30, {});
            f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
        };
        frame();
        const f32 once = enemies.healthOf(*id);
        CHECK(once < full);
        frame();
        if (shield == armor::kFireArmor) {
            CHECK(enemies.healthOf(*id) < once); // every frame, never waiting
            CHECK(f.effects.count() == 0);
        } else {
            CHECK(enemies.healthOf(*id) == once); // once a second
            CHECK(f.effects.count() == 1);        // the spark, from the shield to it
            for (s32 second = 0; second < 30; ++second) {
                frame();
            }
            CHECK(enemies.healthOf(*id) < once);
        }
        // Out of reach, it harms nothing.
        f.players[0].actor.place({0, 0, -20});
        const f32 away = enemies.healthOf(*id);
        for (s32 out = 0; out < 40; ++out) {
            frame();
        }
        CHECK(enemies.healthOf(*id) == away);
        // Its blows never pulse the hand; the kill does, once, as a melee kill would.
        f.players[0].actor.place({0, 0, 0});
        CHECK(f.meleeHits.empty());
        for (s32 kill = 0; kill < 4000 && enemies.alive(*id); ++kill) {
            frame();
        }
        CHECK_FALSE(enemies.alive(*id));
        CHECK(f.meleeHits == std::vector<s32>{f.players[0].actor.player()});
        f.attacks.clear();
        f.opponents.close();
    }
}

TEST_CASE("fire shield uses the retail one-unit contact band rather than its flame bounds",
          "[game][player-attacks][fire-shield][assets]") {
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    auto& player = f.players[0];
    player.actor.spawn(0, {}, f.classes.stats(0), {}, 0);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0, 60);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    EnemyScales scales;
    scales.health = 100;
    enemies.open(f.device, root, nullptr, 4, scales, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id =
        enemies.spawn({.kind = kGruntKind, .tier = 3, .position = {0, 0, 10}, .placed = true}, {});
    REQUIRE(id);
    const auto targets = enemies.targets();
    REQUIRE(targets.size() == 1);
    const auto& target = targets.front();
    // PlayerMotion (80081504): targetDistance < col_radius + 1.0, col_radius the class's whole
    // width (load_player), with the enemy radius already removed by PlayerGetTarget/closest_enemy.
    const f32 boundary = player.actor.reach() + target.radius + 1.0f;
    for (const f32 offset : {0.125f, 0.0f, -0.125f}) {
        CAPTURE(offset, boundary);
        player.actor.place(target.base - Vec3{0, 0, boundary + offset});
        const f32 health = enemies.healthOf(*id);
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
        CHECK((enemies.healthOf(*id) < health) == (offset < 0));
    }
}

TEST_CASE("a shield harms only what lies ahead of its bearer, or what it stands inside",
          "[game][player-attacks][shield]") {
    // The shields strike the frame's one PlayerGetTarget pick (pmotion.c 1641): what the step
    // met, when it lies ahead or the bearer stands inside it, else the nearest thing the search
    // finds ahead, which must be a creature. The bearer faces +z, and ahead is that way unless a
    // case has the frame's motion look elsewhere (meleeFacing, the heading of pmotion.c 1565).
    const u32 shield = GENERATE(armor::kFireArmor, armor::kElectricArmor);
    Vec3 grunt{0};
    std::string barrelAt = "[0,0,-30]"; // out of the way
    std::optional<Vec3> stepFrom;       // where this frame's step began, from where it ended
    std::optional<Vec3> heading;        // the way the frame's motion looks, when not the facing
    bool harmed = false;
    SECTION("a grunt behind it, though against it, is spared") {
        grunt = {0, 0, -2.5f};
    }
    SECTION("a grunt the way its motion looks is harmed, though beside the body") {
        grunt = {2.3f, 0, 0};
        heading = Vec3{1, 0, 0};
        harmed = true;
    }
    SECTION("and one ahead of the body is spared while the motion looks aside") {
        grunt = {0, 0, 2.3f};
        heading = Vec3{1, 0, 0};
    }
    SECTION("a grunt against it ahead and to one side is harmed") {
        grunt = {1.0f, 0, 2.3f};
        harmed = true;
    }
    SECTION("a barrel nearer ahead keeps it from a grunt beyond") {
        grunt = {0, 0, 3.5f};
        barrelAt = "[0,0,1.4]";
    }
    SECTION("with nothing nearer, that grunt is harmed") {
        grunt = {0, 0, 3.5f};
        harmed = true;
    }
    SECTION("a grunt it stands inside is harmed at any bearing") {
        grunt = {0, 0, -1.0f};
        harmed = true;
    }
    SECTION("but not once the step it kept this frame has left that grunt behind") {
        grunt = {0, 0, -1.0f};
        stepFrom = Vec3{0, 0, -0.5f};
    }
    CAPTURE(shield, grunt.x, grunt.z, barrelAt, stepFrom.has_value(), heading.has_value());
    Fixture f;
    const auto root = turboAssets();
    writeTextFile(root / "PLAYERS/WAR/YEL/world.json",
                  std::string(R"({"objects":[{"name":"BODY","position":[-100,0,0]}],"itemInfos":[
      {"type":10,"subtype":43,"name":"BARREL","radius":0.5,"height":3,
       "collisionOffset":[0,1.5,0],"armor":0}],"itemInstances":[{"info":0,"position":)") +
                      barrelAt + "}]}");
    LevelRef level;
    level.directory = "PLAYERS/WAR/YEL";
    REQUIRE(f.world.load(f.device, root, level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio});
    REQUIRE(f.fixtures.barrels().size() == 1);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.actor.save().progress().inventory.addPowerup(powerup::kArmor, shield, 0, 60);
    if (stepFrom) {
        player.attackStep = PlayerRuntime::AttackStep{player.actor.followPoint() + *stepFrom,
                                                      player.actor.followPoint()};
    }
    player.meleeFacing = heading;
    f.targets.players = f.players;
    auto& enemies = f.opponents.enemies();
    EnemyScales scales;
    scales.health = 100.0f;
    enemies.open(f.device, root, nullptr, 4, scales, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .position = grunt, .placed = true}, {});
    REQUIRE(id);
    // Each case's grunt is within the shields' unit past the whole width.
    REQUIRE(std::hypot(grunt.x, grunt.z) - enemies.radiusOf(*id) <
            player.actor.reach() + PlayerAttacks::kArmourReach);
    const f32 full = enemies.healthOf(*id);
    for (s32 frame = 0; frame < 30; ++frame) {
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
    }
    CHECK((enemies.healthOf(*id) < full) == harmed);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("a charge strikes the golem it is stopped against as the original's blow does",
          "[game][player-attacks][charge][critter-contact][assets]") {
    // The shove's 3 (0x80083020), 6 grown, goes through CritterDamage as any blow does: a
    // golem's armour of 3 takes all of the 3 (ModifyDamage), and a blow that leaves nothing
    // throws nothing down, so only a grown charger harms and throws it.
    const bool grown = GENERATE(false, true);
    CAPTURE(grown);
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/LEVELG/ANIM.PS2");
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, 'G');
    const auto golem = critters.spawn(CombatantKind::Golem, {}, 0);
    REQUIRE(golem);
    REQUIRE(critters.dataOf(*golem)->armor() == 3.0f);
    const auto twin = critters.spawn(CombatantKind::Golem, Vec3{60, 0, 0}, 0);
    REQUIRE(twin);
    auto& actor = f.players[0].actor;
    if (grown) {
        actor.save().progress().inventory.addPowerup(powerup::kSpecial, powerup::kGrowth, 0, 60);
    }
    actor.place({0, 0, 30});
    actor.turnTo(std::numbers::pi_v<f32>);
    const auto stop = test::walkedInto(f.opponents, actor);
    REQUIRE(stop);
    actor.place(*stop);
    const f32 whole = critters.healthOf(*golem);
    REQUIRE(critters.healthOf(*twin) == whole);
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    // What a blow of the original's 3, or 6, knocking down, costs it.
    f.opponents.strikeCritter(*twin, grown ? 6.0f : 3.0f, EnemyHit::kKnockDown, actor.facing(),
                              actor.player(), critters.positionOf(*twin), true, f.players);
    CHECK(critters.healthOf(*golem) == critters.healthOf(*twin));
    CHECK((critters.healthOf(*golem) < whole) == grown);
    // It waits for the charger a second whatever the blow dealt (fn_80037ED0 after
    // CritterDamage, 0x80086C54), so a second blow at once is refused.
    CHECK(critters.hitWaiting(*golem, actor.player() + 1));
    const f32 once = critters.healthOf(*golem);
    PlayerAttacksTestPeer::charge(f.attacks, 0, f.players, f.targets);
    CHECK(critters.healthOf(*golem) == once);
    f.opponents.close();
}

TEST_CASE("held and automatic melee reach a great one from the original's stand-off",
          "[game][player-attacks][critter-contact][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    const auto one = GENERATE(
        test::StandingGreatOne{CombatantKind::Golem, 'G', "MONSTERS/GOLEM/LEVELG/ANIM.PS2"},
        test::StandingGreatOne{CombatantKind::Golem, 'F', "MONSTERS/GOLEM/LEVELF/ANIM.PS2"},
        test::StandingGreatOne{CombatantKind::Gargoyle, 'B', "MONSTERS/GAR_EAGL/ANIM.PS2"},
        test::StandingGreatOne{CombatantKind::General, 'G', "MONSTERS/GENERAL/LEVELG/ANIM.PS2"});
    test::assetOrSkip(one.archive);
    CAPTURE(static_cast<s32>(one.kind), one.realm);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, one.realm);
    const auto id = critters.spawn(one.kind, {}, 0);
    REQUIRE(id);
    auto& player = f.players[0];
    player.actor.spawn(3, {}, f.classes.stats(0), {0, 0, 30}, std::numbers::pi_v<f32>);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.targets.players = f.players;
    const auto stop = test::walkedInto(f.opponents, player.actor);
    REQUIRE(stop);
    player.actor.place(*stop);
    CAPTURE(stop->z);
    // The part that holds the player off lies within a swing, held or not (AnimAction's bands
    // of col_radius + 1 and + 2), so the blow lands there as the original's does.
    CHECK(f.attacks.meleeSense(player.actor, false, f.targets).range == MeleeRange::Swing);
    CHECK(f.attacks.meleeSense(player.actor, true, f.targets).range == MeleeRange::Swing);
    CHECK(f.attacks.automaticMeleeDeed(player.actor, f.targets, player.actor.facing()) !=
          PlayerDeed::None);
    const f32 before = critters.healthOf(*id);
    f.attacks.melee(0, f.players, f.targets);
    CHECK(critters.healthOf(*id) < before);
    f.opponents.close();
}

TEST_CASE("a fire shield burns a standing gargoyle every frame from the original's stand-off",
          "[game][player-attacks][fire-shield][critter-contact][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GAR_LION.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GAR_LION/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, 'B');
    const auto id = critters.spawnGargoyle({}, 0, "GAR_LION");
    REQUIRE(id);
    for (s32 frame = 0; frame < 300 && critters.moveOf(*id) != "READY"; ++frame) {
        critters.update(2, 1.0f / 30, {});
    }
    REQUIRE(critters.moveOf(*id) == "READY");
    auto& player = f.players[0];
    player.actor.spawn(3, {}, f.classes.stats(0), {0, 0, 30}, std::numbers::pi_v<f32>);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    const auto stop = test::walkedInto(f.opponents, player.actor);
    REQUIRE(stop);
    player.actor.place(*stop);
    auto& inventory = player.actor.save().progress().inventory;
    inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0, 60);
    // Grown, the burn gets a point a frame past the lion's armour and fire resistance, too
    // little for it to roar off its stance (fifty taken) within the frames watched.
    inventory.addPowerup(powerup::kSpecial, powerup::kGrowth, 0, 60);
    // Its stance sways the parts that hold the player off; the shield's band of col_radius
    // + 1 (PlayerMotion, 0x80081504) keeps them through more than a whole cycle of it.
    constexpr s32 kFrames = 45;
    for (s32 frame = 0; frame < kFrames; ++frame) {
        CAPTURE(frame);
        critters.update(2, 1.0f / 30, {});
        REQUIRE(critters.moveOf(*id) == "READY");
        const f32 health = critters.healthOf(*id);
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
        CHECK(critters.healthOf(*id) < health);
    }
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("melee acquires ahead of the requested heading, within a swing or a step",
          "[game][screens][player-attacks][melee][alpha-auto-melee][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = {0, 0, 2.5f};
    REQUIRE(enemies.spawn(spawn, {}));
    PlayerActor& actor = f.players[0].actor;
    // An unrequested target behind the character does not turn a throw into melee.
    actor.place({0, 0, 5});
    actor.turnTo(0.0f);
    CHECK(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Beyond);
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Attack);
    CHECK(f.attacks.attackDeed(actor, true, f.targets) == PlayerDeed::StrongAttack);
    // Desired movement can acquire behind the body's current yaw, preserving
    // the 180-degree combo's melee_yaw while the attack restricts body turning.
    const Vec3 requested{0, 0, -1};
    const MeleeSense behind = f.attacks.meleeSense(actor, true, f.targets, requested);
    CHECK(behind.range == MeleeRange::Swing);
    CHECK(std::abs(behind.yaw) == Approx(std::numbers::pi_v<f32>).margin(0.01f));
    const PlayerDeed close = f.attacks.attackDeed(actor, false, f.targets, false, 0, requested);
    CHECK((close == PlayerDeed::Melee || close == PlayerDeed::MeleeLow));
    // Backing off: a step away, it is stepped to only while the stick moves.
    bool stepped = false;
    for (f32 z = 5.0f; z < 12.0f && !stepped; z += 0.1f) {
        actor.place({0, 0, z});
        const MeleeSense sense = f.attacks.meleeSense(actor, true, f.targets, requested);
        if (sense.range != MeleeRange::Step) {
            continue;
        }
        stepped = true;
        CHECK(f.attacks.attackDeed(actor, false, f.targets, false, 0, requested) ==
              PlayerDeed::Attack);
        CHECK(f.attacks.attackDeed(actor, false, f.targets, true, 0, requested) ==
              (sense.low ? PlayerDeed::Attack : PlayerDeed::Melee));
        CHECK(f.attacks.attackDeed(actor, true, f.targets, true, 0, requested) ==
              (sense.low ? PlayerDeed::StrongAttack : PlayerDeed::MeleeSlow));
        // Let go of, the attack reaches a unit less.
        CHECK(f.attacks.meleeSense(actor, false, f.targets, requested).range != MeleeRange::Swing);
    }
    CHECK(stepped);
    actor.place({0, 0, 20});
    CHECK(f.attacks.meleeSense(actor, true, f.targets, requested).range == MeleeRange::Beyond);
    enemies.close();
}

TEST_CASE("automatic melee requires a forward creature inside the unheld swing band",
          "[game][player-attacks][melee][alpha-auto-melee]") {
    const auto root = turboAssets();
    Fixture f;
    auto& actor = f.players[0].actor;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 3;
    spawn.placed = true;
    REQUIRE(enemies.spawn(spawn, {}));
    const auto bodies = enemies.targets();
    REQUIRE(bodies.size() == 1);
    const auto& target = bodies.front();
    const f32 boundary = actor.reach() + PlayerAttacks::kSwingReach;
    for (const f32 gap : {boundary - 0.25f, boundary, boundary + 0.25f}) {
        CAPTURE(gap, boundary);
        actor.place(target.base - Vec3{0, 0, target.radius + gap});
        CHECK(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Swing);
        CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
              (gap < boundary ? PlayerDeed::AutoMelee : PlayerDeed::None));
    }
    actor.place(target.base - Vec3{0, 0, target.radius + boundary - 0.25f});
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, {0, 0, -1}) == PlayerDeed::None);
    const PlayerAttacks unbound;
    CHECK(unbound.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    auto& inventory = actor.save().progress().inventory;
    inventory.addPowerup(powerup::kWeapon, damage::kSuperShot, 3, 1);
    const Inventory before = inventory;
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::SuperShot);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
    CHECK(inventory == before);
    CHECK(f.arsenal.missiles().count() == 0);
    enemies.close();
}

TEST_CASE("Pojo maps heavy input to its light attack at both close and ranged distances",
          "[game][player-attacks][pojo-input][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const s32 mode = GENERATE(0, 1, 2, 3);
    const s32 chain = GENERATE(0, 1, 2, 3);
    CAPTURE(mode, chain);
    Fixture f;
    auto& actor = f.players[0].actor;
    auto& inventory = actor.save().progress().inventory;
    if (mode == 1 || mode == 3) {
        inventory.addPowerup(powerup::kSpecial, powerup::kPojo, 0, 60, mode == 1);
    } else if (mode == 2) {
        inventory.permanentPojo = true;
    }
    const Inventory before = inventory;
    const bool pojo = mode == 1 || mode == 2;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .tier = 3, .position = {}, .placed = true}, {}));
    actor.place({0, 0, -2.5f});
    REQUIRE(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Swing);
    const auto light = f.attacks.attackDeed(actor, false, f.targets, true, chain);
    CHECK((light == PlayerDeed::Melee || light == PlayerDeed::MeleeLow));
    CHECK(f.attacks.attackDeed(actor, true, f.targets, true, chain) ==
          (pojo                            ? light
           : light == PlayerDeed::MeleeLow ? PlayerDeed::MeleeSlowLow
                                           : PlayerDeed::MeleeSlow));
    actor.place({0, 0, -50});
    REQUIRE(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Beyond);
    CHECK(f.attacks.attackDeed(actor, false, f.targets, true, chain) == PlayerDeed::Attack);
    CHECK(f.attacks.attackDeed(actor, true, f.targets, true, chain) ==
          (pojo ? PlayerDeed::Attack : PlayerDeed::StrongAttack));
    CHECK(inventory == before);
    enemies.close();
}

TEST_CASE("Pojo keeps attacking while approaching a golem with held mouse attack",
          "[game][player-attacks][pojo-melee][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    const s32 character = GENERATE(0, 1, 2, 3, 4, 5, 6, 7);
    CAPTURE(character);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    ItemArchive powerups;
    REQUIRE(powerups.load(root / "POWERUPS"));
    auto& player = f.players[0];
    CharacterSave save;
    save.character = character;
    save.progress().inventory.permanentPojo = true;
    player.actor.spawn(3, save, f.classes.stats(character), {0, 0, -20}, 0);
    player.figure = PlayerFigure::load(f.device, root, save, Entrance::Skip);
    REQUIRE(player.figure);
    player.figure->setCompanionPowerups(f.device, powerups, save.progress().inventory, &f.weapons);
    REQUIRE(player.figure->pojoActive());
    f.targets.players = f.players;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, 'G');
    REQUIRE(critters.spawn(CombatantKind::Golem, {}, 0));
    WorldCollision floor;
    CollisionTriangle first;
    first.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{100, 0, 100}};
    first.normal = {0, 1, 0};
    first.object = 0;
    CollisionTriangle second = first;
    second.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, 100}, Vec3{-100, 0, 100}};
    floor.build({first, second});
    std::array<PlayInput, 4> inputs;
    inputs[3].attack = true;
    inputs[3].move = {{0, 1}, 1};
    inputs[3].aimDirection = Vec3{0, 0, 1};
    s32 melee = 0;
    s32 throws = 0;
    test::MotionScript events;
    test::ScriptedMotion motionLevel{events};
    events.perform = [&](usize, PartyMotion::Action action) {
        melee += action == PartyMotion::Action::Melee ? 1 : 0;
        throws += action == PartyMotion::Action::ThrowWeapon ? 1 : 0;
    };
    events.select = [](usize, const SelectorInput&, s32) {};
    events.advanceTurbo = [](usize, s32, f32) {};
    events.attackDeed = [&](usize, bool strong, bool moved, const Vec3& facing) {
        return f.attacks.attackDeed(player.actor, strong, f.targets, moved,
                                    player.figure->animator().meleeChain(), facing);
    };
    events.meleeSense = [&](usize, bool held, const Vec3& facing) {
        return f.attacks.meleeSense(player.actor, held, f.targets, facing);
    };
    events.resolveMovement = [&](usize, const Vec3& from, const Vec3& to, bool walled) {
        return f.opponents.resolveMovement(player.actor, from, to, {.walled = walled});
    };
    events.chainHeldMelee = true;
    s32 initial = 0;
    for (s32 tick = 0; tick < 360; ++tick) {
        PartyMotion::step(f.players, inputs, false, 0, 2, 1.0f / 30, floor, motionLevel);
        if (tick == 180) {
            initial = melee + throws;
        }
    }
    CAPTURE(player.figure->animator().action(), player.actor.position().z, melee, throws);
    CHECK(melee + throws > initial + 2);
    CHECK(melee > 0);
    inputs[3].attack = false;
    inputs[3].aimDirection.reset();
    inputs[3].move = {{0, -1}, 1};
    const f32 before = player.actor.position().z;
    for (s32 tick = 0; tick < 90; ++tick) {
        PartyMotion::step(f.players, inputs, false, 0, 2, 1.0f / 30, floor, motionLevel);
    }
    CHECK(player.actor.position().z < before - 5);
    f.opponents.close();
}

TEST_CASE("a strafe is held at a golem by Auto Attack's stop or without it by the original's trim, "
          "and a charge by the stop",
          "[game][player-attacks][auto-attack-stop][auto-attack-off][assets]") {
    // PlayerCollideItems meets a great one's solid parts and body, and Auto Attack zeroes the step,
    // a charge's as well (pmotion.c 1385-1417, 0x80082820-0x8008283C). Without it the step is
    // trimmed toward a point about the golem's c.pos, which lies within it (pmotion.c 4195-4232),
    // so a strafe is held where it began all the same; a charge's longer stride can carry it to
    // that point, within the golem's parts. A grown charge still throws down the great one it is
    // held short of, again each second it is held there.
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/LEVELG/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    test::assetOrSkip("PLAYERS/JES/ANIM/ANIM.PS2");
    const bool stop = GENERATE(false, true);
    CAPTURE(stop);
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    // Health for every charge's blow.
    critters.open(f.device, root, nullptr, {.health = 100}, 'G');
    const auto golem = critters.spawn(CombatantKind::Golem, {}, 0);
    REQUIRE(golem);
    // It stands as it is, its clock running, so that its wait for the charger runs out.
    critters.freeze(*golem, std::numeric_limits<s32>::max());
    WorldCollision floor;
    CollisionTriangle first;
    first.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{100, 0, 100}};
    first.normal = {0, 1, 0};
    first.object = 0;
    CollisionTriangle second = first;
    second.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, 100}, Vec3{-100, 0, 100}};
    floor.build({first, second});
    auto& player = f.players[0];
    test::MotionScript events;
    test::ScriptedMotion level{events};
    events.perform = [&](usize index, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Ram) {
            f.attacks.ramBarrels(index, f.players, f.targets);
        }
    };
    events.resolveMovement = [&](usize, const Vec3& from, const Vec3& to, bool walled) {
        return f.opponents.resolveMovement(player.actor, from, to,
                                           {.autoAttack = stop,
                                            .charging = player.figure->animator().shoving(),
                                            .walled = walled});
    };
    std::array<PlayInput, 4> inputs;
    // The scene's order: the party's motion, the great ones, then the armour phase, where a
    // charge's blow lands.
    const auto update = [&] {
        PartyMotion::step(f.players, inputs, false, 0, 2, 1.0f / 30, floor, level);
        critters.update(2, 1.0f / 30, {});
        f.attacks.strikeFrameTargets(1.0f / 30, f.players, f.targets);
    };
    const auto across = [](const Vec3& a, const Vec3& b) {
        return glm::length(Vec2{a.x - b.x, a.z - b.z});
    };
    // Whether the collision centre stands inside a solid part's or the body's whole-width reach,
    // measured as the original's contact test measures it, by fqdist (combat.c 549-555).
    const auto inside = [&] {
        const Vec3 centre = player.actor.followPoint();
        return std::ranges::any_of(critters.targets(true), [&](const MissileTarget& volume) {
            const auto cylinder = BodyCollision::critterContact(volume, player.actor.reach());
            return std::abs(centre.y - cylinder.centre.y) <= cylinder.halfHeight &&
                   approximateFlatLength(centre - cylinder.centre) < cylinder.radius - 1e-4f;
        });
    };
    SECTION("a strafe") {
        player.actor.spawn(3, {}, f.classes.stats(0), {1.5f, 0, -20}, 0);
        player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        f.targets.players = f.players;
        inputs[3].strafe = true;
        inputs[3].move = {{0, 1}, 1};
        f32 stride = 0;
        std::optional<Vec3> cut; // where the first step left short of the stick's ended
        for (s32 tick = 0; tick < 240; ++tick) {
            const Vec3 before = player.actor.position();
            update();
            const Vec3 now = player.actor.position();
            const f32 moved = across(now, before);
            CHECK_FALSE(inside());
            if (cut) {
                CHECK(across(now, *cut) < 1e-4f);
            } else if (moved < 0.5f * stride) {
                cut = now;
            }
            stride = std::max(stride, moved);
        }
        CAPTURE(stride, player.actor.position().x, player.actor.position().z);
        REQUIRE(cut);
        CHECK(cut->z < critters.positionOf(*golem).z);
        // Turning back frees the body either way.
        const Vec3 turned = player.actor.position();
        inputs[3].move = {{0, -1}, 1};
        for (s32 tick = 0; tick < 30; ++tick) {
            update();
        }
        CHECK(across(player.actor.position(), turned) > 2);
    }
    SECTION("a charge") {
        // A top-speed class: a jester of level 99 charges 0.62 a 30 Hz step, over twice
        // kRamReach, so where it is held short varies over that whole step with where it starts.
        constexpr s32 kJester = 7;
        CharacterSave save;
        save.character = kJester;
        save.progress().experience = levelExperience(99);
        // Grown, for its blow to get past the golem's armour of 3, as the original's 6 does and
        // its 3 does not (ModifyDamage).
        save.progress().inventory.addPowerup(powerup::kSpecial, powerup::kGrowth, 0, 60);
        player.actor.spawn(3, save, f.classes.stats(kJester), {0, 0, -30}, 0);
        player.figure = PlayerFigure::load(f.device, root, save, Entrance::Skip);
        REQUIRE(player.figure);
        f.targets.players = f.players;
        const f32 stride = player.actor.speed() * PlayerAnimator::kChargePace / 30;
        REQUIRE(stride > 0.6f);
        // Where a walk up z from the south in quarter steps is first held by the golem: the step
        // from there would have touched it.
        constexpr f32 kWalkStep = 0.25f;
        const auto contact = test::walkedInto(f.opponents, player.actor, {0, 0, kWalkStep});
        REQUIRE(contact);
        REQUIRE(contact->z < 0);
        constexpr s32 kStarts = 8;
        for (s32 start = 0; start < kStarts; ++start) {
            CAPTURE(start);
            player.actor.place(*contact -
                               Vec3{0, 0, 2 + stride * static_cast<f32>(start) / kStarts});
            player.actor.turnTo(0);
            player.turbo.add(100);
            inputs[3] = {};
            inputs[3].chargePressed = true;
            update();
            inputs[3].chargePressed = false;
            REQUIRE(player.figure->animator().shoving());
            std::vector<s32> blows; // the updates they landed in
            std::optional<Vec3> held;
            for (s32 tick = 0; tick < 60 && player.figure->animator().shoving(); ++tick) {
                const f32 health = critters.healthOf(*golem);
                const Vec3 before = player.actor.position();
                update();
                if (critters.healthOf(*golem) < health) {
                    blows.push_back(tick);
                }
                if (!stop) {
                    continue;
                }
                CHECK_FALSE(inside());
                if (held) {
                    CHECK(across(player.actor.position(), *held) < 1e-4f);
                } else if (across(player.actor.position(), before) < 1e-4f) {
                    held = player.actor.position();
                }
            }
            // Once it is against the golem, and again only once its wait for the charger has run
            // out (a second, PlayerMotion_DamageTarget's priority).
            CAPTURE(blows);
            REQUIRE_FALSE(blows.empty());
            for (usize blow = 1; blow < blows.size(); ++blow) {
                CHECK(blows[blow] - blows[blow - 1] >= 30);
            }
            if (stop) {
                REQUIRE(held);
                CAPTURE(across(*held, *contact));
                CHECK(held->z < contact->z + kWalkStep);
            }
            for (s32 tick = 0; tick < 60 && player.figure->animator().shoving(); ++tick) {
                update();
            }
            REQUIRE_FALSE(player.figure->animator().shoving());
            // A second's rest, so that the next charge finds the golem waiting for nobody.
            for (s32 tick = 0; tick < 31; ++tick) {
                update();
            }
        }
    }
    f.opponents.close();
}

TEST_CASE("temporary Pojo can exchange real golem blows then retreat and reapproach",
          "[game][player-attacks][pojo-duel][assets]") {
    constexpr s32 kJester = 7;
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    const bool automatic = GENERATE(false, true);
    CAPTURE(automatic);
    const auto stage = test::sampleLevel("pojo-golem-duel");
    writeTextFile(stage / "world.json",
                  R"({"objects":[{"name":"FLOOR","position":[0,0,0],"flags":4}]})");
    writeTextFile(stage / "collision.json", R"({"objects":[{"object":0,
      "normals":[0,1,0],"vertices":[-500,0,-500,500,0,-500,0,0,1500]}]})");
    Fixture f;
    LevelRef level;
    level.name = "G2";
    REQUIRE(f.world.load(f.device, stage, level));
    REQUIRE(f.classes.load(root / "PDATA"));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    ItemArchive powerups;
    REQUIRE(powerups.load(root / "POWERUPS"));
    CharacterSave save;
    save.character = kJester;
    save.color = 2;
    save.progress().experience = levelExperience(8);
    // Extend the duel without changing native armor, stagger, attack or movement tuning.
    save.progress().health = 9999;
    save.progress().inventory.addPowerup(powerup::kSpecial, powerup::kPojo, 0, 60);
    auto& player = f.players[0];
    player.actor.spawn(0, save, f.classes.stats(kJester), {0, 0, -20}, 0);
    player.figure = PlayerFigure::load(f.device, root, save, Entrance::Skip);
    REQUIRE(player.figure);
    player.figure->setCompanionPowerups(f.device, powerups, save.progress().inventory, &f.weapons);
    REQUIRE(player.figure->pojoActive());
    f.targets.players = f.players;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, &f.world.collision(), {.health = 100}, 'G');
    const auto golem = critters.spawn(CombatantKind::Golem, {}, std::numbers::pi_v<f32>);
    REQUIRE(golem);
    const f32 initialGolemHealth = critters.healthOf(*golem);
    PlayerHealth health;
    PlayerHealth::Events healthEvents{.block = [](f32, f32) {},
                                      .sound = [](std::string_view) {},
                                      .cry = [](std::string_view) {},
                                      .named = [](std::string_view, f32) {},
                                      .learnBlock = [] {},
                                      .vibrate = [](s32) {}};
    s32 hurt = 0;
    s32 stagger = 0;
    test::OpponentScript opponents;
    test::ScriptedOpponents opponentHost{opponents};
    opponents.hurt = [&](usize index, f32 damage, HurtKind kind, bool directed,
                         const PlayerImpact& impact) {
        ++hurt;
        health.hurt(f.players[index], damage, kind,
                    directed ? HurtSource::Directed : HurtSource::Undirected, {}, healthEvents,
                    impact, f.classes.stats(kJester));
        stagger += f.players[index].reaction != PlayerDeed::None ? 1 : 0;
    };
    opponents.settleBlasts = [] {};
    opponents.advanceLegend = [](f32) {};
    opponents.advanceVictory = [](s32, f32) {};
    opponents.levels = [] {};
    opponents.award = [](s32, s32, bool) {};
    opponents.help = [](s32, usize) { return true; };
    s32 melee = 0;
    s32 throws = 0;
    test::MotionScript motion;
    test::ScriptedMotion motionLevel{motion};
    motion.perform = [&](usize index, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Melee) {
            ++melee;
            f.attacks.melee(index, f.players, f.targets);
        } else if (action == PartyMotion::Action::ThrowWeapon) {
            ++throws;
            f.arsenal.launchWeapon(
                player.actor, player.figure.get(), player.actor.facing(), 1, true,
                f.attacks.aim(player.actor, player.actor.facing(), f.targets, true), std::nullopt,
                true);
        }
    };
    motion.select = [](usize, const SelectorInput&, s32) {};
    motion.advanceTurbo = [](usize, s32, f32) {};
    motion.attackDeed = [&](usize, bool strong, bool moved, const Vec3& facing) {
        return f.attacks.attackDeed(player.actor, strong, f.targets, moved,
                                    player.figure->animator().meleeChain(), facing);
    };
    motion.automaticMeleeDeed = [&](usize, const Vec3& facing) {
        return automatic ? f.attacks.automaticMeleeDeed(player.actor, f.targets, facing)
                         : PlayerDeed::None;
    };
    motion.meleeSense = [&](usize, bool held, const Vec3& facing) {
        return f.attacks.meleeSense(player.actor, held, f.targets, facing);
    };
    motion.resolveMovement = [&](usize, const Vec3& from, const Vec3& to, bool walled) {
        return f.opponents.resolveMovement(player.actor, from, to, {.walled = walled});
    };
    motion.chainHeldMelee = automatic;
    std::array<PlayInput, 1> inputs;
    const auto step = [&](bool attacking, f32 movement) {
        const Vec3 delta = critters.positionOf(*golem) - player.actor.position();
        const f32 distance = glm::length(Vec2{delta.x, delta.z});
        const Vec3 facing = distance > 0 ? Vec3{delta.x, 0, delta.z} / distance : Vec3{0, 0, 1};
        inputs[0].attack = attacking;
        inputs[0].aimDirection = facing;
        inputs[0].move = {{0, movement}, std::abs(movement)};
        PartyMotion::step(f.players, inputs, false, 0, 2, 1.0f / 30, f.world.collision(),
                          motionLevel);
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        f.opponents.update(2, 1.0f / 30, f.players, {}, opponentHost, opponentHost, opponentHost);
        f.effects.update(1.0f / 30);
        player.actor.save().progress().inventory.advance(1.0f / 30);
    };
    for (s32 tick = 0; tick < 600; ++tick) {
        step(true, tick < 30 ? 0.0f : 1.0f);
    }
    CAPTURE(melee, throws, hurt, stagger, critters.moveOf(*golem), player.actor.position().z);
    REQUIRE(critters.alive(*golem));
    CHECK(melee > 2);
    CHECK(throws > 0);
    CHECK(hurt > 0);
    CHECK(stagger > 0);
    CHECK(critters.healthOf(*golem) < initialGolemHealth);
    CHECK(player.actor.save().health() < save.health());
    const f32 beforeRetreat = glm::distance(player.actor.position(), critters.positionOf(*golem));
    // Five seconds: the duel ends under the golem's stomp, which floors the jester for one.
    for (s32 tick = 0; tick < 150; ++tick) {
        step(false, -1);
    }
    CHECK(glm::distance(player.actor.position(), critters.positionOf(*golem)) > beforeRetreat + 5);
    const s32 previousMelee = melee;
    const f32 previousHealth = critters.healthOf(*golem);
    for (s32 tick = 0; tick < 300; ++tick) {
        step(true, 1);
    }
    CHECK(melee > previousMelee + 2);
    CHECK(critters.healthOf(*golem) < previousHealth);
    CHECK(player.life == PlayerLife::Standing);
    CHECK(player.figure->pojoActive());
    f.opponents.close();
}

TEST_CASE("ordinary ranged prediction excludes diagonal melee between cardinal aim probes",
          "[game][player-attacks][rollback][ranged-eligibility]") {
    Fixture f;
    auto& actor = f.players[0].actor;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    REQUIRE(enemies.spawn({.kind = kGruntKind, .tier = 3, .placed = true}, {}));
    const auto bodies = enemies.targets();
    REQUIRE(bodies.size() == 1);
    const auto& target = bodies.front();
    const f32 gap = actor.reach() + PlayerAttacks::kSwingReach + PlayerAttacks::kHeldReach + 0.25f;
    constexpr std::array kCardinals{Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}};
    for (const f32 x : {-1.0f, 1.0f}) {
        for (const f32 z : {-1.0f, 1.0f}) {
            const Vec3 diagonal = glm::normalize(Vec3{x, 0, z});
            actor.place(target.base - diagonal * (target.radius + gap));
            // Every former cardinal probe approves ranged attacks, but an actual
            // mouse-facing diagonal selects the native stepping melee instead.
            for (const auto& heading : kCardinals) {
                CHECK(f.attacks.attackDeed(actor, false, f.targets, true, 0, heading) ==
                      PlayerDeed::Attack);
                CHECK(f.attacks.attackDeed(actor, true, f.targets, true, 0, heading) ==
                      PlayerDeed::StrongAttack);
            }
            REQUIRE(f.attacks.attackDeed(actor, false, f.targets, true, 0, diagonal) ==
                    PlayerDeed::Melee);
            REQUIRE(f.attacks.attackDeed(actor, true, f.targets, true, 0, diagonal) ==
                    PlayerDeed::MeleeSlow);
            CHECK_FALSE(f.attacks.rangedOnly(actor, f.targets));
        }
    }
    const f32 reach = actor.reach() + PlayerAttacks::kStepReach + PlayerAttacks::kHeldReach;
    for (const f32 offset : {-0.125f, 0.125f}) {
        actor.place(target.base - Vec3{0, 0, target.radius + reach + offset});
        CHECK(f.attacks.rangedOnly(actor, f.targets) == (offset > 0));
    }
    actor.place(target.base + Vec3{0, 100, 0});
    CHECK(f.attacks.rangedOnly(actor, f.targets));
}

TEST_CASE("ranged prediction respects all native item attack substitutions without spending items",
          "[game][player-attacks][rollback][ranged-eligibility]") {
    Fixture f;
    auto& actor = f.players[0].actor;
    auto& inventory = actor.save().progress().inventory;
    const u32 mask =
        GENERATE(damage::kSuperShot, damage::kHammer, powerup::kFireBreath, powerup::kAcidBreath,
                 powerup::kLightningBreath, powerup::kSkorneHorns, powerup::kSkorneMask,
                 powerup::kLeftGauntlet, powerup::kRightGauntlet);
    const auto kind = mask == damage::kSuperShot || mask == damage::kHammer ? powerup::kWeapon
                                                                            : powerup::kSpecial;
    inventory.addPowerup(kind, mask, 3, 60);
    REQUIRE(inventory.powerup(kind, mask));
    REQUIRE(ItemAttack::select(PowerupEffects::of(inventory)));
    const auto before = inventory;
    CHECK_FALSE(f.attacks.rangedOnly(actor, f.targets));
    CHECK(inventory == before);
    inventory.powerups[0].on = false;
    CHECK(f.attacks.rangedOnly(actor, f.targets));
}

TEST_CASE("automatic melee options and contact shields never authorize nearby predicted throws",
          "[game][player-attacks][rollback][ranged-eligibility][auto-melee]") {
    Fixture f;
    auto& actor = f.players[0].actor;
    const bool autoAttack = GENERATE(false, true);
    actor.save().autoAttack = autoAttack;
    const u32 shield = GENERATE(0U, armor::kFireArmor, armor::kElectricArmor);
    if (shield != 0) {
        actor.save().progress().inventory.addPowerup(powerup::kArmor, shield, 0, 60);
    }
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(
        enemies.spawn({.kind = kGruntKind, .tier = 3, .position = {0, 0, 2}, .placed = true}, {}));
    // The Game Options gate suppresses only unpressed attacks, as does either
    // shield. A held attack still chooses melee and needs host resolution.
    const bool autoMelee = GENERATE(false, true);
    const auto unpressed = autoMelee && autoAttack
                               ? f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing())
                               : PlayerDeed::None;
    CHECK(unpressed ==
          (autoMelee && autoAttack && shield == 0 ? PlayerDeed::AutoMelee : PlayerDeed::None));
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
    CHECK(f.attacks.attackDeed(actor, true, f.targets) == PlayerDeed::MeleeSlow);
    CHECK_FALSE(f.attacks.rangedOnly(actor, f.targets));
}

TEST_CASE("ranged prediction includes only live Hurt-mode party melee fallback",
          "[game][player-attacks][rollback][ranged-eligibility]") {
    Fixture f;
    std::array<PlayerRuntime, 1> others;
    others[0].actor.spawn(0, {}, nullptr, Vec3{2, 0, 2}, 0);
    f.targets.players = others;
    const auto& actor = f.players[0].actor;
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    f.targets.multiplayer = MultiplayerMode::Hurt;
    CHECK_FALSE(f.attacks.rangedOnly(actor, f.targets));
    others[0].departed = true;
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    others[0].departed = false;
    others[0].life = PlayerLife::Dying;
    CHECK(f.attacks.rangedOnly(actor, f.targets));
    others[0].life = PlayerLife::Standing;
    others[0].actor.place({2, 100, 2});
    CHECK(f.attacks.rangedOnly(actor, f.targets));
}

TEST_CASE("automatic melee swings at either form of Death in contact, halo or none",
          "[game][player-attacks][combat-settings][auto-melee][death]") {
    // The forced swing asks nothing of the enemy's type (0x80083078-0x800830C4), so a Death
    // that PlayerCollideItems met seeds it as any of the swarm does (pmotion.c 3655). Nor does
    // it ask about the halo: a wearer's hold comes first only by running first (pmotion.c
    // 1621-1639), so a wearer whose hold is refused swings at him.
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const s32 tier = GENERATE(1, 2);
    const bool halo = GENERATE(false, true);
    CAPTURE(tier, halo);
    if (halo) {
        f.players[0].actor.save().progress().inventory.addPowerup(powerup::kArmor,
                                                                  DeathRules::kProtection, 0, 60);
    }
    const auto death = enemies.spawn(
        {.kind = kDeathKind, .tier = tier, .position = {0, 0, 2}, .placed = true}, {});
    REQUIRE(death);
    const auto& actor = f.players[0].actor;
    REQUIRE(enemies.playerContact(actor.followPoint(), actor.followPoint(), actor.reach(),
                                  actor.height() * 0.5f) == death);
    REQUIRE(f.attacks.aim(actor, actor.facing(), f.targets));
    REQUIRE(f.attacks.meleeSense(actor, false, f.targets).range == MeleeRange::Swing);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
}

TEST_CASE("automatic melee leaves a Death it is not in contact with alone, though a swing reaches "
          "him",
          "[game][player-attacks][combat-settings][auto-melee][death]") {
    // PlayerGetTarget's own search admits Death only with flags 0x80000 (enemy.c 947-949), which
    // its call never passes (0x80086ED0-0x80086EF8), so only the step's contact gives him to the
    // forced swing. A pressed swing still finds him.
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const s32 tier = GENERATE(1, 2);
    REQUIRE(enemies.spawn(
        {.kind = kDeathKind, .tier = tier, .position = {0, 0, 3.5f}, .placed = true}, {}));
    const auto& actor = f.players[0].actor;
    REQUIRE_FALSE(enemies.playerContact(actor.followPoint(), actor.followPoint(), actor.reach(),
                                        actor.height() * 0.5f));
    REQUIRE(f.attacks.meleeSense(actor, false, f.targets).range == MeleeRange::Swing);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
}

TEST_CASE("an active elemental shield takes priority over automatic melee even during its cooldown",
          "[game][player-attacks][combat-settings][auto-melee]") {
    Fixture f;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, turboAssets(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(
        enemies.spawn({.kind = kGruntKind, .tier = 3, .position = {0, 0, 2}, .placed = true}, {}));
    auto& actor = f.players[0].actor;
    auto& inventory = actor.save().progress().inventory;
    const u32 shield = GENERATE(armor::kFireArmor, armor::kElectricArmor);
    REQUIRE(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
            PlayerDeed::AutoMelee);
    inventory.addPowerup(powerup::kArmor, shield, 0, 60);
    for (const f32 gap : {0.0f, 0.5f}) {
        // The grunt waits on the bearer's shock, or not (fxhittime[seat + 1]).
        enemies.holdHits(0, static_cast<usize>(actor.player()) + 1, gap);
        CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
        CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
    }
    inventory.powerups[0].on = false;
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
}

TEST_CASE("automatic melee selects live generators but never player fallback targets",
          "[game][player-attacks][melee][alpha-auto-melee]") {
    const auto root = turboAssets();
    Fixture f;
    auto& actor = f.players[0].actor;
    auto& enemies = f.opponents.enemies();
    auto& generators = f.opponents.generators();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    ItemInfo generator;
    generator.type = ItemInfo::kGenerator;
    generator.name = "BOSSGEN";
    generator.hitPoints = 500;
    generator.height = 6;
    generator.xSize = 2;
    generator.zSize = 2;
    const bool invulnerable = GENERATE(false, true);
    generator.armor = invulnerable ? -1 : 0;
    REQUIRE(generators.placeBoss(f.device, generator, f.weapons, enemies, kGruntKind, Mat4{1},
                                 nullptr));
    const auto& box = generators.boxOf(0);
    actor.place(generators.positionOf(0) - Vec3{0, 0, std::max(box.halfAcross, box.halfAlong) + 1});
    REQUIRE(generators.standing(0));
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
          (invulnerable ? PlayerDeed::None : PlayerDeed::AutoMelee));
    CHECK(f.attacks.aim(actor, actor.facing(), f.targets).has_value() == !invulnerable);
    if (invulnerable) {
        CHECK_FALSE(generators.strike(0, 10000, 0));
        const auto body = generators.target(0, 2000);
        CHECK(body.touches(body.base + Vec3{0, 1, 0}, 0));
        CHECK(generators.standing(0));
        const MissileSpec spec;
        MissileLaunch launch;
        launch.spec = &spec;
        launch.owner = actor.player();
        launch.position = actor.followPoint();
        launch.velocity = {0, 0, 30};
        launch.damage = 10000;
        REQUIRE(f.arsenal.missiles().launch(launch));
        f.attacks.updateProjectiles(0.3f, f.players, f.targets);
        CHECK(f.arsenal.missiles().count() == 0);
        CHECK(generators.healthOf(0) == 500);
        generators.clear();
        enemies.close();
        return;
    }
    REQUIRE(generators.strike(0, 10000, 0));
    REQUIRE_FALSE(generators.standing(0));
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    std::array<PlayerRuntime, 1> other;
    other[0].actor.spawn(1, {}, nullptr, actor.position() + Vec3{0, 0, 2}, 0);
    f.targets.players = other;
    f.targets.multiplayer = MultiplayerMode::Hurt;
    REQUIRE(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Swing);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    generators.clear();
    enemies.close();
}

TEST_CASE("automatic melee respects native target weights rather than physical barrel proximity",
          "[game][player-attacks][melee][alpha-auto-melee][assets]") {
    const f32 enemyGap = GENERATE(1.5f, 2.0f);
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    std::optional<usize> barrel;
    for (usize i = 0; i < f.fixtures.barrels().size(); ++i) {
        if (f.fixtures.barrels().barrel(i).instance == 319) {
            barrel = i;
        }
    }
    REQUIRE(barrel);
    REQUIRE(f.fixtures.barrels().standing(*barrel));
    const auto& cask = f.fixtures.barrels().barrel(*barrel);
    REQUIRE(cask.radius == 1);
    REQUIRE(cask.height == 3);
    REQUIRE(cask.collisionOffset == Vec3{0});
    auto& actor = f.players[0].actor;
    actor.place(cask.figure.position() - Vec3{0, 0, cask.radius + 0.5f});
    REQUIRE(f.attacks.meleeSense(actor, true, f.targets).low);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::None);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    const EnemyKind& grunt = enemyKind(kGruntKind);
    spawn.position = actor.position() + Vec3{0, 0, grunt.radius + enemyGap};
    REQUIRE(enemies.spawn(spawn, {}));
    // fn_8005B274 weights a barrel's 3D collision-anchor distance by 1.2 before
    // subtracting its radius. closest_enemy has no such penalty. At the original
    // 1.5-unit enemy gap its score is 1.541381, narrowly beating the barrel's
    // 1.545584 despite the barrel being physically only half a unit away.
    const f32 barrelScore =
        std::hypot(cask.radius + 0.5f, actor.height() * 0.5f - 1) * 1.2f - cask.radius;
    const f32 enemyScore =
        std::hypot(grunt.radius + enemyGap, grunt.collisionHeight - actor.height() * 0.5f) -
        grunt.radius;
    const bool barrelWins = enemyGap == 2.0f;
    CAPTURE(enemyGap, barrelScore, enemyScore);
    CHECK(0.5f < enemyGap);
    REQUIRE((barrelScore < enemyScore) == barrelWins);
    CHECK(f.attacks.meleeSense(actor, true, f.targets).low == barrelWins);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
          (barrelWins ? PlayerDeed::None : PlayerDeed::AutoMelee));
    f.fixtures.clear();
    REQUIRE_FALSE(f.attacks.meleeSense(actor, true, f.targets).low);
    CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) == PlayerDeed::AutoMelee);
    enemies.close();
}

TEST_CASE("automatic melee only permits the native DRIDER and LICH boss exceptions",
          "[game][player-attacks][melee][alpha-auto-melee][assets]") {
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("CRITTER/DRIDER.WAD");
    test::assetOrSkip("CRITTER/DRAGON.WAD");
    Fixture f;
    auto& bosses = f.opponents.bosses();
    auto& actor = f.players[0].actor;
    for (const s32 kind : {34, 37, 41}) {
        CAPTURE(kind);
        bosses.open(f.device, root, nullptr, {}, 'G');
        REQUIRE(bosses.spawn(kind, {}, 0));
        bosses.wake();
        const auto bodies = bosses.targets();
        REQUIRE_FALSE(bodies.empty());
        bool checked = false;
        for (const auto& target : bodies) {
            actor.place(target.base - Vec3{0, 0, target.radius + 0.5f});
            if (f.attacks.meleeSense(actor, false, f.targets).range != MeleeRange::Swing) {
                continue;
            }
            checked = true;
            CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
                  (kind == 34 ? PlayerDeed::None : PlayerDeed::AutoMelee));
        }
        CHECK(checked);
        bosses.close();
    }
}

TEST_CASE("a forward melee contact cannot be stolen by a nearer barrel behind the player",
          "[game][player-attacks][melee][alpha-auto-melee][assets][melee-rumble]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    std::optional<usize> barrel;
    for (usize i = 0; i < f.fixtures.barrels().size(); ++i) {
        if (f.fixtures.barrels().barrel(i).instance == 319) {
            barrel = i;
        }
    }
    REQUIRE(barrel);
    REQUIRE(f.fixtures.barrels().standing(*barrel));
    const auto& cask = f.fixtures.barrels().barrel(*barrel);
    const s32 barrelHealth = cask.health;
    auto& player = f.players[0];
    player.actor.place(cask.figure.position() + Vec3{0, 0, cask.radius + 0.5f});
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = player.actor.position() + Vec3{0, 0, enemyKind(kGruntKind).radius + 1.5f};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    const f32 enemyHealth = enemies.healthOf(*enemy);
    REQUIRE(f.attacks.automaticMeleeDeed(player.actor, f.targets, {0, 0, 1}) ==
            PlayerDeed::AutoMelee);
    player.figure->setMelee(f.attacks.meleeSense(player.actor, true, f.targets));
    for (s32 frame = 0; frame < 90 && !player.figure->animator().meleeStruck(); ++frame) {
        player.figure->animate(0, 2, 1.0f / 30, frame == 0 ? PlayerDeed::Melee : PlayerDeed::None);
    }
    REQUIRE(player.figure->animator().meleeStruck());
    player.meleeFacing = Vec3{0, 0, 1};
    f.attacks.melee(0, f.players, f.targets);
    CHECK(enemies.healthOf(*enemy) < enemyHealth);
    CHECK(cask.health == barrelHealth);
    CHECK(f.meleeHits == std::vector<s32>{3});
    // The body has not turned, but a requested backward combo uses its own
    // heading at contact rather than being hard-wired to the body's facing.
    player.meleeFacing = Vec3{0, 0, -1};
    f.attacks.melee(0, f.players, f.targets);
    CHECK(cask.health < barrelHealth);
    CHECK(f.meleeHits.size() == 1); // Breaking scenery is not another enemy hit.
    f.opponents.close();
}

TEST_CASE("melee misses and Death's unmoved response do not report successful hit feedback",
          "[game][player-attacks][melee-rumble][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    Fixture f;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, test::deathArchive(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death =
        enemies.spawn({.kind = kDeathKind, .position = {0, 0, 3}, .placed = true}, {});
    REQUIRE(death);
    const f32 health = enemies.healthOf(*death);
    REQUIRE(f.attacks.meleeSense(player.actor, true, f.targets).range == MeleeRange::Swing);
    f.attacks.melee(0, f.players, f.targets);
    // Ordinary blows age Death's remaining lifetime by one, not the attack's damage.
    CHECK(enemies.healthOf(*death) == health - 1);
    const auto responses = enemies.takeDeathEvents();
    REQUIRE(responses.size() == 1);
    CHECK(responses.front().kind == DeathEvent::Kind::Unmoved);
    CHECK(f.meleeHits.empty());
    player.actor.place({0, 0, -100});
    f.attacks.melee(0, f.players, f.targets);
    CHECK(f.meleeHits.empty());
    f.attacks.melee(4, f.players, f.targets);
    player.figure.reset();
    f.attacks.melee(0, f.players, f.targets);
    CHECK(f.meleeHits.empty());
}

TEST_CASE("golem gargoyle general and boss melee contacts report the attacker",
          "[game][player-attacks][melee-rumble][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GENERAL.WAD").parent_path().parent_path();
    test::assetOrSkip("CRITTER/LICH.WAD");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    const s32 kind = GENERATE(3, 7, 8, 37);
    const bool boss = kind == 37;
    CAPTURE(kind);
    Fixture f;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    auto& bosses = f.opponents.bosses();
    s32 general = -1;
    if (boss) {
        bosses.open(f.device, root, nullptr, {}, 'G');
        REQUIRE(bosses.spawn(37, {}, 0)); // Lich
    } else {
        critters.open(f.device, root, nullptr, {}, 'G');
        const auto spawned = critters.spawn(static_cast<CombatantKind>(kind), {}, 0);
        REQUIRE(spawned);
        general = *spawned;
    }
    const auto bodies = boss ? bosses.targets() : critters.targets();
    REQUIRE_FALSE(bodies.empty());
    bool inReach = false;
    for (const auto& body : bodies) {
        player.actor.place(body.base - Vec3{0, 0, body.radius + 0.5f});
        if (f.attacks.meleeSense(player.actor, true, f.targets).range == MeleeRange::Swing) {
            inReach = true;
            break;
        }
    }
    REQUIRE(inReach);
    if (boss) {
        f.attacks.melee(0, f.players, f.targets);
        REQUIRE(f.meleeHits.empty());
        bosses.wake();
    }
    const f32 health = boss ? bosses.view().health : critters.healthOf(general);
    f.attacks.melee(0, f.players, f.targets);
    CHECK((boss ? bosses.view().health : critters.healthOf(general)) < health);
    CHECK(f.meleeHits == std::vector<s32>{3});
}

TEST_CASE("native gargoyles recoil from strong throws and melee along the attack direction",
          "[game][player-attacks][gargoyle][gargoyle-knockback][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GAR_EAGL.WAD").parent_path().parent_path();
    const auto* form = GENERATE("GAR_EAGL", "GAR_LION", "GAR_SERP");
    Fixture f;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, 'B');
    const auto id = critters.spawnGargoyle({}, 0, form);
    REQUIRE(id);
    critters.hold(*id, true);
    constexpr f32 kStep = 1.0f / 30;
    for (s32 frame = 0; frame < 180; ++frame) {
        critters.update(2, kStep, {});
    }
    REQUIRE(critters.moveOf(*id) == "READY");
    const auto bodies = critters.targets();
    REQUIRE_FALSE(bodies.empty());
    const auto& body = bodies.front();
    const Vec3 before = critters.positionOf(*id);
    const f32 health = critters.healthOf(*id);
    f32 expectedPush = 5;
    f32 expectedRise = 0;
    SECTION("strong missile retains knockback after its owner moves past the target") {
        for (s32 tick = 0; tick < 180 && !player.figure->animator().strongReleased(); ++tick) {
            player.figure->animate(0, 2, kStep, PlayerDeed::StrongAttack);
        }
        REQUIRE(player.figure->animator().strongReleased());
        const auto prepared =
            f.arsenal.prepareWeapon(player.actor, *player.figure, {0, 0, 1}, 2, true);
        REQUIRE(prepared);
        REQUIRE(prepared->missiles.size() == 1);
        CHECK(prepared->missiles.front().flags == 0x02000010U);
        auto shot = prepared->missiles.front();
        shot.position = body.base + Vec3{0, body.height * 0.5f, 0};
        shot.velocity = Vec3{0, 0, 20};
        const f32 substeps = std::ceil(20 * kStep / (shot.spec->radius * 0.5f));
        const Vec3 impactDirection =
            glm::normalize(Vec3{0, -shot.spec->weight * kStep / substeps, 20});
        expectedPush *= impactDirection.z;
        expectedRise = 5 * impactDirection.y;
        // The owner is no longer behind the shot: impact direction must come
        // from flight velocity, not a new vector from the owner's current feet.
        player.actor.place(shot.position + Vec3{10, 0, 10});
        REQUIRE(f.arsenal.missiles().launch(shot));
        f.attacks.updateProjectiles(kStep, f.players, f.targets);
    }
    SECTION("ordinary missile does not gain a strong attack shove") {
        const auto prepared =
            f.arsenal.prepareWeapon(player.actor, *player.figure, {0, 0, 1}, 1, true);
        REQUIRE(prepared);
        auto shot = prepared->missiles.front();
        REQUIRE(shot.flags == 0);
        shot.position = body.base + Vec3{0, body.height * 0.5f, 0};
        shot.velocity = Vec3{0, 0, 20};
        REQUIRE(f.arsenal.missiles().launch(shot));
        f.attacks.updateProjectiles(kStep, f.players, f.targets);
        expectedPush = 0;
    }
    SECTION("heavy melee pushes along player facing rather than the offset hit node") {
        player.actor.place(body.base - Vec3{1, 0, body.radius + 0.5f});
        REQUIRE(f.attacks.meleeSense(player.actor, true, f.targets).range == MeleeRange::Swing);
        player.figure->animate(0, 2, kStep, PlayerDeed::MeleeSlow);
        for (s32 frame = 0; frame < 180 && !player.figure->animator().meleeStruck(); ++frame) {
            player.figure->animate(0, 2, kStep);
        }
        REQUIRE(player.figure->animator().meleeBlow() == MeleeBlow::Heavy);
        expectedRise = std::min(0.05f * 2 * f.attacks.meleeDamageOf(0, f.players), 2.0f) * 5;
        f.attacks.melee(0, f.players, f.targets);
    }
    REQUIRE(critters.healthOf(*id) < health);
    critters.update(2, kStep, {});
    CHECK(critters.positionOf(*id).x == Approx(before.x).margin(0.0001f));
    CHECK(critters.positionOf(*id).z == Approx(before.z + expectedPush * kStep).margin(0.0001f));
    CHECK(critters.positionOf(*id).y == Approx(before.y + expectedRise * kStep).margin(0.001f));
    f.attacks.clear();
    f.arsenal.clear();
    f.opponents.close();
}

TEST_CASE("native player width governs melee bands and the anklebiter low threshold",
          "[game][player-attacks][melee][alpha-melee-flow][alpha-auto-melee][assets]") {
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/MAG/ANIM.PS2");
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    auto& enemies = f.opponents.enemies();
    for (const s32 kind : {12, 13}) {
        enemies.open(f.device, root, nullptr, 4, {}, 7);
        REQUIRE(enemies.loadKind(kind));
        EnemySpawn spawn;
        spawn.kind = kind;
        spawn.tier = 3;
        spawn.placed = true;
        REQUIRE(enemies.spawn(spawn, {}));
        const auto bodies = enemies.targets();
        REQUIRE(bodies.size() == 1);
        const auto& target = bodies.front();
        for (s32 character = 0; character < kStartingClassCount; ++character) {
            const auto* stats = f.classes.stats(character);
            REQUIRE(stats);
            CharacterSave save;
            save.character = character;
            auto& actor = f.players[0].actor;
            actor.spawn(0, save, stats, {}, 0);
            CAPTURE(kind, character, stats->width, target.radius);
            REQUIRE(actor.reach() == Approx(stats->width));
            actor.place(target.base - Vec3{0, 0, target.radius + stats->width + 0.75f});
            CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
                  (kind == 12 ? PlayerDeed::AutoMeleeLow : PlayerDeed::AutoMelee));
            // PlayerMotion reads col_radius (+0x850), the full PDAT width;
            // distance already excludes the target's own radius. The held
            // swing boundary is width+1+1 and the low boundary is width+2.
            const f32 boundary = stats->width + 2;
            actor.place(target.base - Vec3{0, 0, target.radius + boundary - 0.1f});
            const auto swing = f.attacks.meleeSense(actor, true, f.targets);
            CHECK(swing.range == MeleeRange::Swing);
            CHECK(swing.low == (kind == 12));
            CHECK(f.attacks.attackDeed(actor, false, f.targets, true) ==
                  (kind == 12 ? PlayerDeed::MeleeLow : PlayerDeed::Melee));
            CHECK(f.attacks.attackDeed(actor, true, f.targets, true) ==
                  (kind == 12 ? PlayerDeed::MeleeSlowLow : PlayerDeed::MeleeSlow));
            CHECK(f.attacks.meleeSense(actor, false, f.targets).range == MeleeRange::Step);
            CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
                  PlayerDeed::None);

            actor.place(target.base - Vec3{0, 0, target.radius + boundary + 0.1f});
            const auto step = f.attacks.meleeSense(actor, true, f.targets);
            CHECK(step.range == MeleeRange::Step);
            CHECK_FALSE(step.low); // low classification has no held-button extension
            CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Attack);
            CHECK(f.attacks.attackDeed(actor, false, f.targets, true) == PlayerDeed::Melee);

            actor.place(target.base - Vec3{0, 0, target.radius + boundary + 1.1f});
            CHECK(f.attacks.meleeSense(actor, true, f.targets).range == MeleeRange::Beyond);
            CHECK(f.attacks.attackDeed(actor, true, f.targets, true) == PlayerDeed::StrongAttack);
        }
    }
    enemies.close();
}

TEST_CASE("a completed low melee contact reaches the full native player width",
          "[game][player-attacks][melee][alpha-melee-flow][assets]") {
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/MAG/ANIM.PS2");
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    Fixture f;
    REQUIRE(f.classes.load(root / "PDATA"));
    const auto* stats = f.classes.stats(0);
    REQUIRE(stats);
    auto& player = f.players[0];
    player.actor.spawn(0, {}, stats, {}, 0);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.figure->setMelee({MeleeRange::Swing, true, 0});
    player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::MeleeLow);
    for (s32 frame = 0; frame < 120 && !player.figure->animator().meleeStruck(); ++frame) {
        player.figure->animate(0, 2, 1.0f / 30);
    }
    REQUIRE(player.figure->animator().meleeBlow() == MeleeBlow::Kick);
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(12));
    EnemySpawn spawn;
    spawn.kind = 12;
    spawn.tier = 3;
    spawn.placed = true;
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    const auto bodies = enemies.targets();
    REQUIRE(bodies.size() == 1);
    const auto& target = bodies.front();
    const f32 boundary = stats->width + 2;
    const f32 health = enemies.healthOf(*enemy);
    player.actor.place(target.base - Vec3{0, 0, target.radius + boundary + 0.1f});
    f.attacks.melee(0, f.players, f.targets);
    CHECK(enemies.healthOf(*enemy) == health);
    player.actor.place(target.base - Vec3{0, 0, target.radius + boundary - 0.1f});
    f.attacks.melee(0, f.players, f.targets);
    CHECK(enemies.healthOf(*enemy) < health);
    const auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback.front().close);
    CHECK((feedback.front().flags & EnemyHit::kKnockDown) != 0);
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("generals never select low melee from their small collision parts",
          "[game][player-attacks][alpha-combat][alpha-general-melee][alpha-auto-melee][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GENERAL.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GENERAL/LEVELG/ANIM.PS2");
    Fixture f;
    auto& critters = f.opponents.critters();
    critters.open(f.device, root, nullptr, {}, 'G');
    const auto id = critters.spawnGeneral({0, 0, 5}, 0);
    REQUIRE(id);
    for (const f32 scale : {1.0f, 0.3f}) {
        CAPTURE(scale);
        critters.resize(*id, scale);
        const auto targets = critters.targets();
        REQUIRE_FALSE(targets.empty());
        bool checked = false;
        for (const auto& target : targets) {
            if (target.height > PlayerAttacks::kLowEnemy) {
                continue;
            }
            checked = true;
            auto& actor = f.players[0].actor;
            actor.place(target.base - Vec3{0, 0, target.radius + actor.radius() + 0.5f});
            const auto sense = f.attacks.meleeSense(actor, true, f.targets);
            REQUIRE(sense.range == MeleeRange::Swing);
            // PlayerMotion's critter branch sets creature bit0x10, never low bit2.
            CHECK_FALSE(sense.low);
            CHECK(f.attacks.attackDeed(actor, false, f.targets) == PlayerDeed::Melee);
            CHECK(f.attacks.automaticMeleeDeed(actor, f.targets, actor.facing()) ==
                  PlayerDeed::AutoMelee);
        }
        CHECK(checked);
    }
    critters.close();
}

TEST_CASE("a melee contact routes damage sound and impact once through level opponents",
          "[game][screens][player-attacks][melee][enemy-feedback][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("audio/TOWN.vbk");
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    REQUIRE(f.world.load(f.device, root, *level));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const LevelAudioInfo info{.bank = "TOWN", .stream = {}};
    f.audio.open(root, &sounds, &info);
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    // The original's reading of the run: a swing that only hurts counts one.
    auto& enemies = f.opponents.enemies();
    // Keep the real level's sound roster, but place this melee fixture's actors
    // without a floor constraint so its geometry does not steer the contact.
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(13));
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = {0, 0, 2.5f};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    const f32 health = enemies.healthOf(*id);
    auto& figure = *f.players[0].figure;
    s32 contacts = 0;
    for (s32 frame = 0; frame < 30 && contacts == 0; ++frame) {
        figure.animate(0, 2, 1.0f / 30, f.attacks.attackDeed(f.players[0].actor, false, f.targets));
        if (figure.animator().meleeStruck()) {
            f.attacks.melee(0, f.players, f.targets);
            ++contacts;
        }
    }
    REQUIRE(contacts == 1);
    CHECK(enemies.healthOf(*id) < health);
    // The blow counts one towards the narrator's praise, when the body is not a short one.
    const auto bodies = enemies.targets();
    const auto body =
        std::ranges::find_if(bodies, [&](const MissileTarget& target) { return target.id == *id; });
    REQUIRE(body != bodies.end());
    CHECK(f.players[0].streak.count() == (body->height > PlayerAttacks::kLowEnemy ? 1 : 0));
    const f32 afterHit = enemies.healthOf(*id);
    f.players[0].actor.place({0, 0, -20});
    f.attacks.melee(0, f.players, f.targets);
    CHECK(enemies.healthOf(*id) == afterHit); // contact rechecks reach, not the wind-up's target
    f.players[0].actor.place({0, 0, 0});
    s32 awards = 0;
    test::OpponentScript events;
    test::ScriptedOpponents opponentHost{events};
    events.levels = [] {};
    events.award = [&](s32 player, s32, bool) {
        CHECK(player == 3);
        ++awards;
    };
    f.opponents.settleRewards(f.players, opponentHost, opponentHost);
    CHECK(awards == 1);
    CHECK(sounds.voiceCount() == 1);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.effects.effect(0).name == "BLOODFX1");
    CHECK(f.effects.effect(0).tint.a == 96);
    f.opponents.settleRewards(f.players, opponentHost, opponentHost);
    CHECK(awards == 1);
    CHECK(sounds.voiceCount() == 1);
    f.opponents.strikeEnemy(*id, 1000, 0, {0, 0, 1}, 3, f.players, true);
    f.opponents.settleRewards(f.players, opponentHost, opponentHost);
    CHECK(awards == 2);
    CHECK(sounds.voiceCount() == 2);
    REQUIRE(f.effects.count() == 2);
    CHECK(f.effects.effect(1).name == "BLOODFX2");
    f.opponents.close();
    CHECK(f.effects.count() == 0);
    f.audio.close();
}
TEST_CASE("potion shields harm enemies behind the bearer and stop at expiration",
          "[game][items][player-attacks][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    EnemyScales scales;
    scales.health = 10;
    enemies.open(f.device, root, nullptr, 4, scales, 7);
    REQUIRE(enemies.loadKind(13));
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = {0, 0, -2};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    f.players[0].actor.save().progress().inventory.addPotions(1, 1);
    const auto before = enemies.healthOf(*id);
    f.attacks.shieldPotion(0, f.players);
    f.attacks.updateShields(0.01f, f.players, f.targets);
    CHECK(enemies.healthOf(*id) < before);
    const auto after = enemies.healthOf(*id);
    f.attacks.updateShields(0.9f, f.players, f.targets);
    CHECK(enemies.healthOf(*id) == after); // not again within a second
    f.attacks.updateShields(0.2f, f.players, f.targets);
    CHECK(enemies.healthOf(*id) < after); // then it is, while still within the ring
    const auto twice = enemies.healthOf(*id);
    f.attacks.updateShields(4, f.players, f.targets);
    CHECK(enemies.healthOf(*id) == twice);
    f.attacks.clear();
    f.opponents.close();
}
TEST_CASE("weapon item flags survive the flight and produce elemental enemy feedback",
          "[game][items][player-attacks][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(13));
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = {0, 0, 2};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const auto before = enemies.healthOf(*id);
    MissileLaunch launch;
    launch.owner = 3;
    launch.position = {0, 1, 0};
    launch.velocity = Vec3{0, 0, 30};
    launch.spec = &MissileSpec::of(0);
    launch.damage = 10;
    launch.flags = 1 | EnemyHit::kKnockDown;
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.1f, f.players, f.targets);
    CHECK(enemies.healthOf(*id) == Approx(before - (10 - enemyKind(13).armor) * 1.5f));
    const auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback[0].flags == launch.flags);
    f.attacks.clear();
    f.opponents.close();
}
TEST_CASE("player projectiles sever the contacted Chimera head through encounter hit routing",
          "[game][screens][player-attacks][chimera][assets]") {
    const auto root = test::assetOrSkip("CRITTER/CHIMERA.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    Fixture f;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    auto& bosses = f.opponents.bosses();
    bosses.open(f.device, root, nullptr, {}, 'A');
    REQUIRE(bosses.spawn(35, Vec3{0}, 0));
    bosses.wake(); // asleep, it would take nothing
    const auto targets = bosses.targets();
    const auto lion = std::ranges::find(targets, 2, &MissileTarget::id);
    REQUIRE(lion != targets.end());
    const Vec3 centre = lion->base + Vec3{0, lion->height * 0.5f, 0};
    const f32 health = bosses.view().health;
    MissileLaunch launch;
    launch.owner = 3;
    launch.position = centre + Vec3{0, 0, 10};
    launch.velocity = Vec3{0, 0, -60};
    launch.spec = &MissileSpec::of(0);
    launch.damage = 2000;
    REQUIRE(f.arsenal.missiles().launch(launch));
    for (s32 step = 0; step < 20 && f.arsenal.missiles().count() > 0; ++step) {
        f.attacks.updateProjectiles(1.0f / 60.0f, f.players, f.targets);
    }
    REQUIRE(f.arsenal.missiles().count() == 0);
    const auto surviving = bosses.targets();
    REQUIRE(std::ranges::none_of(surviving, [](const auto& target) { return target.id == 2; }));
    REQUIRE(std::ranges::any_of(surviving, [](const auto& target) { return target.id == 1; }));
    REQUIRE(bosses.view().health == health);
    f.attacks.clear();
    f.opponents.close();
}
TEST_CASE("explosions shatter world potions into ownerless magic without consuming inventory",
          "[game][screens][player-attacks][shattered-potion][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 10;
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(13));
    const Vec3 origin{10000, 0, 10000};
    const usize bottle = f.world.placedItems().size();
    REQUIRE(f.world.placeItem(f.device, "POT_BLU", origin));
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = origin + Vec3{0, 0, 2};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    spawn.position = origin + Vec3{0, 0, 40};
    const auto farEnemy = enemies.spawn(spawn, {});
    REQUIRE(farEnemy);
    const f32 before = enemies.healthOf(*enemy);
    const f32 farBefore = enemies.healthOf(*farEnemy);
    auto& inventory = f.players[0].actor.save().progress().inventory;
    inventory.addPotions(1, 1);
    usize releases = 0;
    f.fixtureEvents.opponents = [](const Vec3&, f32, f32, std::vector<s32>&, u32) {};
    f.fixtureEvents.help = [](s32, usize) -> bool { FAIL("A bottle is not destroyed food"); };
    // No floor lies in reach out there, so the bottle stands a tenth over its spot (AddItemSub).
    CHECK(f.world.placedItems().item(bottle).position ==
          origin + Vec3{0, PlacedItems::kFloorLift, 0});
    f.fixtureEvents.shatterPotion = [&](s32 kind, const Vec3& position) {
        CHECK(kind == 2);
        CHECK(position == f.world.placedItems().item(bottle).position);
        ++releases;
        f.attacks.shatterPotion(kind, position);
    };
    f.fixtures.blast(origin, 12, 1, f.players, f.fixtureHost);
    REQUIRE(releases == 1);
    REQUIRE(f.world.placedItems().item(bottle).taken);
    REQUIRE(f.effects.count() == 1);
    CHECK(f.effects.effect(0).name == "MP_ELEC");
    CHECK(f.effects.effect(0).scale == Approx(0.5f)); // radius power 16 / 32
    CHECK_FALSE(inventory.potions.empty());
    f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    const f32 after = enemies.healthOf(*enemy);
    REQUIRE(after < before);
    // The wave's first pass is at the whole of its phase, on the update it goes off. Magic
    // bypasses armor; an unshielded enemy takes the retail 1.5 elemental multiplier.
    CHECK(before - after == Approx(32 * 1.5f * (1.0f - 0.33f) * 1.5f));
    CHECK(enemies.takeLosses().empty()); // No player gets experience for ownerless magic.
    for (s32 frame = 0; frame < 120; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        f.effects.update(1.0f / 30);
        f.effects.draw(f.device, Mat4{1}, f.world.fullLighting());
    }
    CHECK(enemies.healthOf(*enemy) == after); // no repeated damage/stunlock
    CHECK(enemies.healthOf(*farEnemy) == farBefore);
    REQUIRE_FALSE(f.device.draws.empty());
    f.fixtures.blast(origin, 12, 50, f.players, f.fixtureHost);
    CHECK(releases == 1);
    f.attacks.clear();
    f.fixtures.clear();
    f.opponents.close();
}

TEST_CASE("world bottles detonate on weapon shots but ignore companion shots",
          "[game][screens][player-attacks][shot-potion][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    const Vec3 origin{10000, 0, 10000};
    const usize bottle = f.world.placedItems().size();
    REQUIRE(f.world.placeItem(f.device, "POT_BLU", origin));
    const std::vector<usize> lying = f.world.placedItems().shootablePotions();
    REQUIRE(std::ranges::find(lying, bottle) != lying.end());
    std::vector<s32> helps;
    f.fixtureEvents.help = [&](s32 id, usize player) {
        CHECK(player == 0);
        helps.push_back(id);
        return true;
    };
    MissileSpec spec;
    spec.weight = 0;
    spec.radius = 0.25f;
    MissileLaunch launch;
    launch.owner = f.players[0].actor.player();
    launch.position = origin + Vec3{0, 0.5f, -6};
    launch.velocity = Vec3{0, 0, 20};
    launch.spec = &spec;
    launch.damage = 10;
    SECTION("player weapon detonates both the bottle and the owner's magic") {}
    SECTION("companion projectile passes through without consuming the bottle") {
        launch.breaksPotions = false;
    }
    REQUIRE(f.arsenal.missiles().launch(launch));
    f.attacks.updateProjectiles(0.5f, f.players, f.targets);
    CHECK(f.world.placedItems().item(bottle).taken == launch.breaksPotions);
    // The bottle's own blue magic and the thrower's, the thrower told shooting does less.
    usize bursts = 0;
    for (usize i = 0; i < f.effects.count(); ++i) {
        bursts += f.effects.effect(i).name == "MP_ELEC" ? 1 : 0;
    }
    if (launch.breaksPotions) {
        CHECK(bursts == 2);
        CHECK(helps == std::vector<s32>{HelpMessages::kShotMagic});
        CHECK(f.world.placedItems().shootablePotions().empty());
    } else {
        CHECK(bursts == 0);
        CHECK(helps.empty());
        const auto remaining = f.world.placedItems().shootablePotions();
        CHECK(std::ranges::find(remaining, bottle) != remaining.end());
        REQUIRE(f.arsenal.missiles().count() == 1);
        CHECK(f.arsenal.missiles().missile(0).position.z > origin.z);
    }
    f.attacks.clear();
    f.fixtures.clear();
}

TEST_CASE("potion magic leaves the plain, exploding and gas barrels alone but breaks one that "
          "holds something",
          "[game][screens][player-attacks][magic-immunity][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    f.fixtures.setPlayerCount(1);
    f.fixtureEvents.help = [](s32, usize) { return true; };
    f.fixtureEvents.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    f.fixtureEvents.opponents = [](const Vec3&, f32, f32, std::vector<s32>&, u32) {};
    const Breakables& barrels = f.fixtures.barrels();
    for (const auto kind : {BreakableStrike::Kind::Plain, BreakableStrike::Kind::Exploding,
                            BreakableStrike::Kind::Poison, BreakableStrike::Kind::Holding}) {
        std::optional<usize> cask;
        for (usize i = 0; i < barrels.size() && !cask; ++i) {
            if (barrels.standing(i) && barrels.barrel(i).kind == kind) {
                cask = i;
            }
        }
        if (!cask.has_value()) {
            continue;
        }
        CAPTURE(kind);
        f.attacks.shatterPotion(1, barrels.barrel(*cask).figure.position());
        for (s32 frame = 0; frame < 60; ++frame) { // the wave is spent well within this
            f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
        }
        CHECK(barrels.standing(*cask) == (kind != BreakableStrike::Kind::Holding));
    }
    f.attacks.clear();
    f.fixtures.clear();
}

/** A level loaded for the class perks, with a caster of `code` at `level` whose potions go
 * off where they stand. */
struct PerkLevel : Fixture {
    std::vector<s32> helps;

    PerkLevel(const std::filesystem::path& root, std::string_view name, std::string_view code,
              s32 level, s32 party = 1) {
        LevelCatalog catalog;
        REQUIRE(catalog.load(root));
        REQUIRE(world.load(device, root, *catalog.byName(name)));
        REQUIRE(weapons.load(root / "WEAPONS"));
        fixtures.bind({device, world, weapons, effects, audio, 1});
        fixtures.setPlayerCount(party);
        auto& save = players[0].actor.save();
        save.character = *classIndexOf(code);
        save.progress().experience = levelExperience(level);
        fixtureEvents.help = [this](s32 id, usize player) {
            CHECK(player == 0);
            helps.push_back(id);
            return true;
        };
        fixtureEvents.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
        fixtureEvents.opponents = [](const Vec3&, f32, f32, std::vector<s32>&, u32) {};
    }
    PerkLevel(const PerkLevel&) = delete;
    PerkLevel& operator=(const PerkLevel&) = delete;
    PerkLevel(PerkLevel&&) = delete;
    PerkLevel& operator=(PerkLevel&&) = delete;
    ~PerkLevel() {
        attacks.clear();
        fixtures.clear();
    }

    /** Drinks a potion standing beside `where` and lets its wave run out. */
    void castBeside(const Vec3& where) {
        players[0].actor.place(where + Vec3{0, 0, 1});
        players[0].actor.save().progress().inventory.addPotions(1, 1);
        attacks.usePotion(0, players);
        for (s32 frame = 0; frame < 60; ++frame) {
            attacks.updateProjectiles(1.0f / 30, players, targets);
        }
    }
    bool taught(MagicPerkDeed deed) const {
        return std::ranges::find(helps, HelpMessages::kFirstMagicPerk + static_cast<s32>(deed)) !=
               helps.end();
    }
    std::string_view recordName(s32 record) const {
        return record >= 0
                   ? std::string_view{world.layout().itemInfos()[static_cast<usize>(record)].name}
                   : std::string_view{};
    }
};

usize firstShownTrap(const PerkLevel& f) {
    const Traps& traps = f.fixtures.traps();
    usize trap = 0;
    while (trap < traps.size() && !traps.trap(trap).shown) {
        ++trap;
    }
    REQUIRE(trap < traps.size());
    return trap;
}

std::filesystem::path perkRoot() {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    return root;
}

TEST_CASE("the warriors' magic turns the junk in a gold chest into silver, and from 50 gold",
          "[game][screens][player-attacks][magic-perks][assets]") {
    const auto root = perkRoot();
    for (const auto& [level, treasure, deed] :
         {std::tuple{30, "TREAS_SILVER", MagicPerkDeed::JunkToSilver},
          std::tuple{50, "TREAS_GOLD", MagicPerkDeed::JunkToGold}}) {
        CAPTURE(level);
        PerkLevel f(root, "G1", "WAR", level, 4);
        const Chests& chests = f.fixtures.chests();
        std::optional<usize> gold;
        for (usize i = 0; i < chests.size() && !gold; ++i) {
            if (chests.chest(i).shown && chests.chest(i).subtype == Chests::kGoldChest &&
                f.recordName(chests.chest(i).contents) == "TREAS_JUNK") {
                gold = i;
            }
        }
        REQUIRE(gold.has_value());
        // Junk lying in the open turns as well, to the same treasure.
        const Vec3 beside = chests.chest(*gold).figure.position();
        REQUIRE(f.world.placeItem(f.device, "TREAS_JUNK", beside + Vec3{0, 0, 2}));
        const usize junk = f.world.placedItems().size() - 1;
        f.castBeside(beside);
        CHECK(f.world.placedItems().item(junk).name == treasure);
        CHECK(f.recordName(chests.chest(*gold).contents) == treasure);
        CHECK(f.taught(deed));
        CHECK(chests.chest(*gold).figure.hasFigure());
    }
}

TEST_CASE("the wizards' magic cleanses spoiled fruit, and from 50 spoiled meat, in barrels",
          "[game][screens][player-attacks][magic-perks][assets]") {
    const auto root = perkRoot();
    for (const s32 level : {30, 50}) {
        CAPTURE(level);
        // G1's barrel of fruit shows to one player alone, its barrel of meat to three.
        for (const auto& [spoiled, cleansed, deed, party] :
             {std::tuple{"GAPPLE", "APPLE", MagicPerkDeed::CleanseFruit, 1},
              std::tuple{"BADMEAT", "CHICKEN", MagicPerkDeed::CleanseMeat, 4}}) {
            CAPTURE(spoiled);
            PerkLevel f(root, "G1", "WIZ", level, party);
            const Breakables& barrels = f.fixtures.barrels();
            std::optional<usize> cask;
            for (usize i = 0; i < barrels.size() && !cask; ++i) {
                if (barrels.standing(i) && f.recordName(barrels.barrel(i).contents) == spoiled) {
                    cask = i;
                }
            }
            REQUIRE(cask.has_value());
            f.castBeside(barrels.barrel(*cask).figure.position());
            const bool cleanses = level >= 50 || deed == MagicPerkDeed::CleanseFruit;
            CHECK((f.recordName(barrels.barrel(*cask).contents) == cleansed) == cleanses);
            CHECK(f.taught(deed) == cleanses);
        }
    }
    // Nobody else's magic touches food.
    PerkLevel f(root, "G1", "WAR", 50);
    const Breakables& barrels = f.fixtures.barrels();
    for (usize i = 0; i < barrels.size(); ++i) {
        if (barrels.standing(i) && f.recordName(barrels.barrel(i).contents) == "GAPPLE") {
            f.castBeside(barrels.barrel(i).figure.position());
            CHECK(f.recordName(barrels.barrel(i).contents) == "GAPPLE");
            break;
        }
    }
}

TEST_CASE("the valkyries' magic stops traps, and from 50 leaves them disarmed",
          "[game][screens][player-attacks][magic-perks][assets]") {
    const auto root = perkRoot();
    {
        PerkLevel f(root, "G1", "VAL", 30);
        const usize trap = firstShownTrap(f);
        f.castBeside(f.fixtures.traps().trap(trap).figure.position());
        CHECK(f.taught(MagicPerkDeed::StopTrap));
        CHECK_FALSE(f.fixtures.traps().armed(trap));
        CHECK_FALSE(f.fixtures.traps().trap(trap).disarmed);
    }
    PerkLevel f(root, "G1", "VAL", 50);
    const usize trap = firstShownTrap(f);
    f.castBeside(f.fixtures.traps().trap(trap).figure.position());
    CHECK(f.taught(MagicPerkDeed::DestroyTrap));
    CHECK(f.fixtures.traps().trap(trap).disarmed);
    CHECK_FALSE(f.fixtures.traps().trap(trap).gone); // LEVELG has its _D figure
    CHECK(f.fixtures.traps().trap(trap).figure.hasFigure());
}

TEST_CASE("the archers' magic shows up secret walls, and from 50 brings them down",
          "[game][screens][player-attacks][magic-perks][walls][assets]") {
    const auto root = perkRoot();
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    {
        PerkLevel f(root, "E1", "ARC", 30);
        const auto& walls = f.world.walls();
        REQUIRE(walls.size() > 0);
        f.castBeside(Vec3{55, walls.target(0, 0).base.y, -8});
        CHECK(f.taught(MagicPerkDeed::RevealWall));
        CHECK(walls.standing(0));
        CHECK(walls.wall(0).blinks == DestructibleWalls::kRevealBlinks);
    }
    PerkLevel f(root, "E1", "ARC", 60);
    const auto& walls = f.world.walls();
    f.castBeside(Vec3{55, walls.target(0, 0).base.y, -8});
    CHECK(f.taught(MagicPerkDeed::DestroyWall));
    CHECK_FALSE(walls.standing(0));
}

TEST_CASE("a potion shield carries the perk too, and spares the plain barrels",
          "[game][screens][player-attacks][magic-perks][assets]") {
    const auto root = perkRoot();
    PerkLevel f(root, "G1", "VAL", 30);
    const usize trap = firstShownTrap(f);
    f.players[0].actor.place(f.fixtures.traps().trap(trap).figure.position() + Vec3{0, 0, 1});
    f.players[0].actor.save().progress().inventory.addPotions(1, 1);
    f.attacks.shieldPotion(0, f.players);
    REQUIRE(f.attacks.shieldCount() == 1);
    for (s32 frame = 0; frame < 30; ++frame) {
        f.attacks.updateShields(1.0f / 30, f.players, f.targets);
    }
    CHECK(f.taught(MagicPerkDeed::StopTrap));
    CHECK_FALSE(f.fixtures.traps().armed(trap));

    const Breakables& barrels = f.fixtures.barrels();
    std::optional<usize> plain;
    for (usize i = 0; i < barrels.size() && !plain; ++i) {
        if (barrels.standing(i) && barrels.barrel(i).kind == BreakableStrike::Kind::Plain) {
            plain = i;
        }
    }
    REQUIRE(plain.has_value());
    const s32 before = barrels.barrel(*plain).health;
    f.players[0].actor.place(barrels.barrel(*plain).figure.position() + Vec3{0, 0, 1});
    for (s32 frame = 0; frame < 60; ++frame) {
        f.attacks.updateShields(1.0f / 30, f.players, f.targets);
    }
    CHECK(barrels.standing(*plain));
    CHECK(barrels.barrel(*plain).health == before);
}

TEST_CASE("magic under level 25 carries no perk",
          "[game][screens][player-attacks][magic-perks][assets]") {
    const auto root = perkRoot();
    PerkLevel f(root, "G1", "VAL", 24);
    const usize trap = firstShownTrap(f);
    f.castBeside(f.fixtures.traps().trap(trap).figure.position());
    CHECK(f.helps.empty());
    CHECK_FALSE(f.fixtures.traps().trap(trap).disarmed);
}

TEST_CASE("a wave of potion magic reaches a shut chest and makes an apple of Death in it",
          "[game][screens][player-attacks][death-chest][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    f.fixtures.setPlayerCount(4);
    const auto& infos = f.world.layout().itemInfos();
    const Chests& chests = f.fixtures.chests();
    std::optional<usize> death;
    for (usize i = 0; i < chests.size() && !death; ++i) {
        const s32 inside = chests.chest(i).contents;
        if (inside >= 0 && infos[static_cast<usize>(inside)].name == "DEATH") {
            death = i;
        }
    }
    REQUIRE(death.has_value());
    f.attacks.shatterPotion(1, chests.chest(*death).figure.position() + Vec3{0, 0, 2});
    for (s32 frame = 0; frame < 60; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    }
    CHECK(infos[static_cast<usize>(chests.chest(*death).contents)].name == "APPLE");
    CHECK(chests.chest(*death).state == Chests::kShut); // magic opens nothing
    f.attacks.clear();
    f.fixtures.clear();
}

TEST_CASE("ownerless potions retain their element and cycle only unspecified colors",
          "[game][screens][player-attacks][shattered-potion][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    test::assetOrSkip("audio/COMMON.vbk");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f;
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    f.audio.open(root, &sounds, f.world.audio());
    for (const s32 kind : {0, 4, 0, 0, 0, 0}) {
        f.attacks.shatterPotion(kind, Vec3{0});
    }
    constexpr std::array kNames{"MP_FIRE", "MP_ACID", "MP_ELEC", "MP_LIGHT", "MP_ACID", "MP_FIRE"};
    REQUIRE(f.effects.count() == kNames.size());
    for (usize i = 0; i < kNames.size(); ++i) {
        CHECK(f.effects.effect(i).name == kNames[i]);
        CHECK(f.effects.effect(i).scale == Approx(0.5f));
    }
    CHECK(sounds.voiceCount() == 0);
    f.arsenal.burstPotion(1, Vec3{0}, 16); // A player's ordinary cast still sounds.
    CHECK(sounds.voiceCount() == 1);
    f.attacks.clear();
}

TEST_CASE("carried shields and shattered bottles share the party's unspecified potion cycle",
          "[game][screens][player-attacks][cheats][multiplayer][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    Fixture f;
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    auto& actor = f.players[0].actor;
    auto& inventory = actor.save().progress().inventory;
    f.attacks.shieldPotion(0, f.players);
    CHECK(f.attacks.shieldCount() == 0);
    inventory.addPotions(0, 1);
    f.attacks.shieldPotion(0, f.players);
    CHECK(f.attacks.shieldCount() == 1);
    CHECK(inventory.potions.empty());
    const usize before = f.effects.count();
    f.attacks.shatterPotion(0, Vec3{0});
    REQUIRE(f.effects.count() == before + 1);
    CHECK(f.effects.effect(before).name == "MP_ELEC");
    inventory.addPotions(0, 1);
    const auto cast = f.arsenal.usePotion(actor);
    REQUIRE(cast);
    CHECK(cast->potion == 3);
    inventory.addPotions(0, 1);
    f.arsenal.throwPotion(actor);
    REQUIRE(f.arsenal.missiles().count() == 1);
    CHECK(f.arsenal.missiles().missile(0).potion == 4);
    f.attacks.shatterPotion(0, Vec3{0});
    CHECK(f.effects.effect(f.effects.count() - 1).name == "MP_FIRE");
    f.attacks.clear();
}

} // namespace

TEST_CASE("a weapon leaving the hand four units up still breaks a lying bottle",
          "[game][screens][player-attacks][shot-potion][assets]") {
    // The archer's arrow leaves 1.5 above the body's centre, four units off the floor,
    // and flies level: a bottle only two units tall must still take the hit.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    Fixture f;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(f.world.load(f.device, root, *catalog.byName("G1")));
    REQUIRE(f.weapons.load(root / "WEAPONS"));
    REQUIRE(f.classes.load(root / "PDATA"));
    f.fixtures.bind({f.device, f.world, f.weapons, f.effects, f.audio, 1});
    auto& player = f.players[0];
    CharacterSave save;
    save.character = 3;
    const Vec3 origin{10000, 0, 10000};
    player.actor.spawn(0, save, f.classes.stats(3), origin, 0);
    player.figure = PlayerFigure::load(f.device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    const usize bottle = f.world.placedItems().size();
    REQUIRE(f.world.placeItem(f.device, "POT_BLU", origin + player.actor.facing() * 6.0f));
    f.arsenal.launchWeapon(player.actor, player.figure.get(), player.actor.facing(), 1, false);
    REQUIRE(f.arsenal.missiles().count() == 1);
    CHECK(f.arsenal.missiles().missile(0).position.y >= 3.5f);
    for (int tick = 0; tick < 90 && !f.world.placedItems().item(bottle).taken; ++tick) {
        f.attacks.updateProjectiles(1.0f / 60, f.players, f.targets);
    }
    CHECK(f.world.placedItems().item(bottle).taken);
    CHECK(f.world.placedItems().shootablePotions().empty());
    f.attacks.clear();
    f.fixtures.clear();
}

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("a shot tells the rules what it did to the swarm, and they may count it",
          "[game][screens][player-attacks][streak][mechanics][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    Fixture f;
    test::FakeMechanic rules;
    rules.answers.runEffect = RunEffect::Count;
    f.targets.blows = &rules;
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    bool kills = false;
    SECTION("a hit on a body that stands") {
        scales.health = 100;
    }
    SECTION("a kill") {
        scales.health = 0.3f;
        kills = true;
    }
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 6};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    const f32 whole = enemies.healthOf(*enemy);
    f.players[0].streak.record(false); // a run under way
    MissileLaunch shot;
    shot.owner = 3;
    shot.position = Vec3{0, 1, 0};
    shot.velocity = Vec3{0, 0, 50};
    shot.spec = &MissileSpec::of(0);
    shot.damage = 20;
    REQUIRE(f.arsenal.missiles().launch(shot));
    for (s32 frame = 0; frame < 30 && enemies.healthOf(*enemy) == whole; ++frame) {
        f.attacks.updateProjectiles(1.0f / 30, f.players, f.targets);
    }
    REQUIRE(enemies.healthOf(*enemy) < whole);
    CHECK(enemies.alive(*enemy) != kills);
    // Only a blow on something taller than the short is told at all (hht > 2).
    const bool tall = enemies.heightOf(*enemy) > PlayerAttacks::kLowEnemy;
    REQUIRE(rules.blowsAsked.size() == (tall ? 1U : 0U));
    if (tall) {
        const BlowReport& blow = rules.blowsAsked.front();
        CHECK(blow.source == BlowSource::Shot);
        CHECK(blow.target == BlowTarget::Enemy);
        CHECK(blow.outcome == (kills ? BlowOutcome::Killed : BlowOutcome::Hurt));
        CHECK_FALSE(blow.timeStopped);
        CHECK_FALSE(blow.invulnerable);
        CHECK_FALSE(blow.invisible);
    }
    CHECK(f.players[0].streak.count() == (tall ? 2 : 1));
    f.attacks.clear();
    f.opponents.close();
}

TEST_CASE("a turbo strike tells the rules of the body it fells",
          "[game][screens][player-attacks][streak][mechanics][assets]") {
    const auto root = turboAssets();
    writeTextFile(root / "pdata/WAR.json", R"({"height":6,"width":2,
      "fight":[200,600],"speed":[200,600],"armor":[200,600],"magic":[200,600],
      "moves":{"turboC1":0},"moveEffects":[{"tree":"BURST"}],"moveStrikes":[
      {"type":2,"startFrame":1,"hitRadius":1,"arc":-1,"offset":[0,2,2],
       "speedMin":30,"speedMax":30,"maxTime":6,"amount":70,"flags":64,
       "effect":0,"hitEffect":0,"damageType":0}]})");
    Fixture f;
    test::FakeMechanic rules;
    rules.answers.runEffect = RunEffect::Count;
    f.targets.blows = &rules;
    REQUIRE(f.classes.load(root / "pdata"));
    f.opponents.open({f.device, f.world, f.weapons, f.effects, f.audio, root, 1}, f.players);
    EnemyScales scales;
    scales.health = 0.3f; // a body the strike fells
    auto& enemies = f.opponents.enemies();
    enemies.open(f.device, root, nullptr, 8, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 8};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    const f32 whole = enemies.healthOf(*enemy);
    f.players[0].figure =
        PlayerFigure::load(f.device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    f.players[0].turbo.add(100);
    for (s32 frame = 0; frame < 30 && enemies.healthOf(*enemy) == whole; ++frame) {
        f.players[0].figure->animate(0, 2, 1.0f / 30,
                                     frame == 0 ? PlayerDeed::TurboFull : PlayerDeed::None);
        f.attacks.updateTurbo(0, 2, 1.0f / 30, f.players, [](s32, usize) {});
        f.attacks.updateStrikes(1.0f / 30, f.players, f.targets);
        f.effects.update(1.0f / 30);
    }
    REQUIRE(enemies.healthOf(*enemy) < whole);
    CHECK_FALSE(enemies.alive(*enemy));
    const bool tall = enemies.heightOf(*enemy) > PlayerAttacks::kLowEnemy;
    REQUIRE(rules.blowsAsked.size() == (tall ? 1U : 0U));
    if (tall) {
        CHECK(rules.blowsAsked.front().source == BlowSource::Turbo);
        CHECK(rules.blowsAsked.front().outcome == BlowOutcome::Killed);
    }
    CHECK(f.players[0].streak.count() == (tall ? 1 : 0));
    f.attacks.clear();
    f.opponents.close();
}

} // namespace
