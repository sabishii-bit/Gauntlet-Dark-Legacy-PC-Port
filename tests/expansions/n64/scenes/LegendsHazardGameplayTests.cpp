#include <cmath>
#include <tuple>

#include "LegendsGameplayFixture.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/party/TargetAssist.h"
#include "game/players/PlayerAnimator.h"
#include "game/scenes/play/PlayCombatFacade.h"

class NativeFixtureLevel final : public ImportedLevel {
public:
    explicit NativeFixtureLevel(std::shared_ptr<LegendsLevel> native) : level(std::move(native)) {}
    std::shared_ptr<LegendsLevel> level;
    std::vector<ImportedHazardHit> delivered;
    usize physicalHits = 0;
    usize worldHits = 0;
    s32 lastWorldAttempt = -1;
    s32 lastTargetAttempt = -1;
    struct WorldImpact {
        usize tick = 0;
        f32 power = 0;
        bool stillVisible = false;
    };
    std::vector<WorldImpact> worldImpacts;
    usize updates = 0;
    bool hazards = true;
    bool targetBodies = true;
    bool nativeCamera = false;
    void resetCamera(std::span<const CameraSubject> subjects) override {
        if (nativeCamera) {
            level->resetCamera(subjects);
        }
    }
    void followCamera(std::span<const CameraSubject> subjects, f32 seconds) override {
        if (nativeCamera) {
            level->followCamera(subjects, seconds);
        }
    }
    std::optional<WorldCamera> camera(f32 alpha = -1) const override {
        return nativeCamera ? level->camera(alpha) : std::nullopt;
    }
    std::optional<Vec3> cameraAttention() const override {
        return nativeCamera ? level->cameraAttention() : std::nullopt;
    }
    void capturePresentation() override { level->capturePresentation(); }
    void update(f32 seconds, bool stopped) override {
        ++updates;
        level->update(seconds, stopped);
    }
    void draw(RenderDevice& device, const Mat4& clip, const WorldCamera& camera,
              TreeModel::Pass pass, f32 alpha) const override {
        level->draw(device, clip, camera, pass, alpha);
    }
    void bindCollision(WorldCollision& collision) const override {
        level->bindCollision(collision);
    }
    void syncCollision(WorldCollision& collision) const override {
        level->syncCollision(collision);
    }
    void watch(const ViewVolume& view) override { level->watch(view); }
    void updateParty(std::span<PlayerActor*> players, f32 seconds, bool activate) override {
        level->updateParty(players, seconds, activate);
    }
    std::vector<ImportedHazardHit> takeHazardHits() override {
        auto hits = level->takeHazardHits();
        if (!hazards) {
            return {};
        }
        delivered.insert(delivered.end(), hits.begin(), hits.end());
        return hits;
    }
    std::vector<ImportedTarget> targets() const override {
        return targetBodies ? level->targets() : std::vector<ImportedTarget>{};
    }
    bool strike(s32 id, f32 power, u32 flags, s32 player) override {
        lastTargetAttempt = id;
        const bool accepted = level->strike(id, power, flags, player);
        physicalHits += accepted ? 1 : 0;
        return accepted;
    }
    bool strikeWorldObject(s32 object, f32 power, u32 flags, s32 player) override {
        lastWorldAttempt = object;
        const bool accepted = level->strikeWorldObject(object, power, flags, player);
        worldHits += accepted ? 1 : 0;
        if (accepted) {
            worldImpacts.push_back(
                {updates, power, level->adapter().worldObjectVisible(static_cast<usize>(object))});
        }
        return accepted;
    }
};

TEST_CASE("Native fire and Ice steam damage through PlayScene without bypassing immunity",
          "[legends][gameplay][native-traps][native-hazard-health][assets]") {
    GameplayFixture fixture;
    const auto* const mapName = GENERATE("mount1", "ice1", "ice2", "ice3", "ice4");
    CAPTURE(mapName);
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels" / mapName;
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 Mountain extraction is not installed");
    }
    auto map = nativeMap(directory);
    const auto definitions = formats::decodeLegendsN64Traps(
        readFile(directory / "ipr.rom"),
        readFile(directory.parent_path().parent_path() / "items/generic/ptrap.rom"));
    const auto trap =
        std::string_view{mapName} == "mount1"
            ? std::ranges::find(definitions.traps, 9U, &formats::LegendsN64Trap::nativeIndex)
            : definitions.traps.begin();
    REQUIRE(trap != definitions.traps.end());
    REQUIRE(trap->damage > 0);
    formats::LegendsN64Fixture placement;
    placement.position = trap->position;
    placement.groundProjected = trap->groundProjected;
    const Vec3 position = formats::legendsN64FixturePosition(placement, map.collision);
    auto player = member(0);
    player.save.progress().armorAdd = 999;
    bool immune = false;
    SECTION("max armor still receives damage") {}
    SECTION("silver invulnerability still refuses the contact") {
        player.save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
        immune = true;
    }
    SECTION("levitation still refuses low native trap contacts") {
        player.save.progress().inventory.addPowerup(powerup::kSpecial, powerup::kLevitation, 0, -1);
        immune = true;
    }
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    LegendsTraversal probe;
    probe.open(map, 0, player.save);
    auto native = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter), directory,
                                                 fixture.root);
    auto imported = std::make_shared<NativeFixtureLevel>(native);
    imported->hazards = false;
    const std::array party{player};
    fixture.open(imported, probe.collision(), probe.start(), 0, party, map.minBounds,
                 map.maxBounds);
    REQUIRE(
        fixture.scene.noclipMove(0, position - fixture.scene.actor(0)->position(), std::nullopt));
    imported->hazards = true;
    const auto before = fixture.scene.liveSave(0)->health();
    for (s32 tick = 0; tick < 1200 && imported->delivered.empty(); ++tick) {
        fixture.step();
    }
    REQUIRE(imported->delivered.size() == 1);
    CHECK(imported->delivered[0].damage > 0);
    if (std::string_view{mapName} == "mount1") {
        CHECK(imported->delivered[0].damage == 2);
    }
    CHECK(imported->delivered[0].armorAbsorbed);
    CHECK((imported->delivered[0].impact.flags & damage::kLow) != 0);
    CHECK(fixture.scene.liveSave(0)->health() ==
          before - (immune ? 0 : imported->delivered[0].damage));
    fixture.scene.close();
}

TEST_CASE("Every Ice4 steam vent reaches a grounded player with the native camera",
          "[legends][native-traps][ice4-vents][assets]") {
    GameplayFixture fixture;
    const auto directory = test::dataDirectory().parent_path() / "assets/n64/extracted/levels/ice4";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("N64 Ice4 extraction is not installed");
    }
    auto map = nativeMap(directory);
    const auto definitions = formats::decodeLegendsN64Traps(
        readFile(directory / "ipr.rom"),
        readFile(directory.parent_path().parent_path() / "items/generic/ptrap.rom"));
    REQUIRE(definitions.traps.size() == 23);
    auto player = member(0);
    player.save.progress().armorAdd = 999;
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    LegendsTraversal probe;
    probe.open(map, 0, player.save);
    auto native = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter), directory,
                                                 fixture.root);
    auto imported = std::make_shared<NativeFixtureLevel>(native);
    imported->nativeCamera = true;
    const std::array party{player};
    fixture.open(imported, probe.collision(), probe.start(), 0, party, map.minBounds,
                 map.maxBounds);
    for (const auto& trap : definitions.traps) {
        CAPTURE(trap.nativeIndex, trap.position.x, trap.position.y, trap.position.z);
        formats::LegendsN64Fixture placement;
        placement.kind = formats::LegendsN64FixtureKind::Trap;
        placement.position = trap.position;
        placement.groundProjected = trap.groundProjected;
        const Vec3 position = formats::legendsN64FixturePosition(placement, map.collision);
        REQUIRE(fixture.scene.noclipMove(0, position - fixture.scene.actor(0)->position(),
                                         std::nullopt));
        imported->delivered.clear();
        bool visibleSteam = false;
        for (s32 tick = 0; tick < 1200 && (imported->delivered.empty() || !visibleSteam); ++tick) {
            fixture.step();
            const auto camera = native->camera();
            REQUIRE(camera);
            fixture.device.draws.clear();
            native->draw(fixture.device, Mat4{1}, *camera, TreeModel::Pass::Blended, .5f);
            for (const auto& draw : fixture.device.draws) {

                Vec3 lo{1e6f};
                Vec3 hi{-1e6f};
                for (const auto& vertex : draw.vertices) {
                    const Vec3 point{draw.transform * Vec4{vertex.position, 1}};
                    lo = glm::min(lo, point);
                    hi = glm::max(hi, point);
                }
                const Vec3 centre = (lo + hi) * .5f;
                if (hi.y - lo.y < 4 || hi.y - lo.y > 6 ||
                    glm::distance(Vec2{centre.x, centre.z}, Vec2{position.x, position.z}) > .5f) {
                    continue;
                }
                const auto& texture = dynamic_cast<const test::FakeTexture&>(*draw.texture);
                for (usize pixel = 3; pixel < texture.pixels.size(); pixel += 4) {
                    visibleSteam |= texture.pixels[pixel] > 0;
                }
            }
        }
        const Vec3 settled = fixture.scene.actor(0)->position();
        CAPTURE(position.y, settled.x, settled.y, settled.z);
        CHECK_FALSE(imported->delivered.empty());
        CHECK(visibleSteam);
    }
    fixture.scene.close();
}

TEST_CASE("Native shootwalls receive ordinary physical melee and missile world impacts",
          "[legends][gameplay][native-scenery][native-scenery-combat][assets]") {
    GameplayFixture fixture;
    const auto [mapName, faceIndex, fullHealth] =
        GENERATE(std::tuple{"mount2", 100U, 30}, std::tuple{"boss1", 422U, 150});
    CAPTURE(mapName);
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels" / mapName;
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 Dagger Peak extraction is not installed");
    }
    auto map = nativeMap(directory);
    REQUIRE_FALSE(map.destructibles.empty());
    const auto wall = map.destructibles.front();
    const auto face = std::ranges::find(map.collision, faceIndex,
                                        &formats::LegendsMapCollisionTriangle::nativeIndex);
    REQUIRE(face != map.collision.end());
    REQUIRE(face->owner == static_cast<s32>(wall.object));
    REQUIRE(face->wall);
    const Vec3 centre = (face->vertices[0] + face->vertices[1] + face->vertices[2]) / 3.0f;
    auto player = member(0);
    player.save.progress().fightAdd = 999;
    LegendsTraversal probe;
    probe.open(map, 0, player.save);
    bool melee = false;
    SECTION("native collision face catches missiles before the supplemental body") {}
    SECTION("nearby authored surface accepts normal melee without firing") {
        melee = true;
    }
    const Vec3 outward = glm::normalize(Vec3{face->normal.x, 0, face->normal.z});
    const Vec3 start = centre + outward * (melee ? 2.0f : 10.0f) - Vec3{0, 2.5f, 0};
    const auto floor = probe.collision().floorAt(start, 4, 10);
    REQUIRE(floor);
    const Vec3 feet{start.x, floor->y, start.z};
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    auto native = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter), directory,
                                                 fixture.root);
    auto imported = std::make_shared<NativeFixtureLevel>(native);
    imported->hazards = false;

    imported->targetBodies = melee;
    const std::array party{player};
    const Vec3 forward = -outward;
    const f32 yaw = std::atan2(forward.x, forward.z);
    fixture.open(imported, probe.collision(), feet, yaw, party, map.minBounds, map.maxBounds);
    REQUIRE(native->adapter().worldObjectVisible(wall.object));
    const auto& visitor = *fixture.scene.actor(0);
    const Vec3 initialPosition = visitor.position();
    CAPTURE(feet.x, feet.y, feet.z, initialPosition.x, initialPosition.y, initialPosition.z,
            visitor.radius(), visitor.height(), visitor.reach(), visitor.yaw());
    if (melee) {
        const auto bodies = native->targets();
        const auto body = std::ranges::find_if(bodies, [&](const auto& target) {
            return std::ranges::any_of(target.surface, [&](const auto& triangle) {
                return triangle.object == static_cast<s32>(wall.object);
            });
        });
        REQUIRE(body != bodies.end());
        const MissileTarget surface{body->id, body->base, body->radius, body->height,
                                    body->surface};
        CAPTURE(body->base.y, body->height, body->radius,
                TargetAssist::distanceTo(visitor.position(), visitor.height(), surface));
        CHECK(TargetAssist::around(visitor.position(), visitor.height(), std::span{&surface, 1},
                                   visitor.reach() + 7, &fixture.world.collision()));
    }
    PlayScene::Inputs attack;
    attack[0].attack = true;
    attack[0].aimDirection = forward;
    bool fired = false;
    bool swung = false;
    for (s32 tick = 0; tick < 600 && native->adapter().worldObjectVisible(wall.object); ++tick) {
        fixture.step(attack);
        fired |= fixture.scene.combat().missiles().count() != 0;
        swung |= fixture.scene.runtime(0)->figure->animator().meleeing();
    }
    const Vec3 finalPosition = visitor.position();
    CAPTURE(finalPosition.x, finalPosition.y, finalPosition.z,
            static_cast<s32>(fixture.scene.runtime(0)->figure->animator().action()),
            static_cast<s32>(fixture.scene.runtime(0)->life), imported->worldHits);
    CHECK(fired == !melee);
    CHECK(swung == melee);
    if (melee) {
        CHECK(imported->physicalHits > 0);
        CHECK(imported->worldHits == 0);
    } else {

        const auto scale = formats::legendsN64TrapScale(
            readFile(directory.parent_path().parent_path() / "_program/game.bin"), mapName);
        REQUIRE(scale);
        REQUIRE(static_cast<s32>(*scale * 30) == fullHealth);
        const f32 damage = PlayerMissiles::damageFor(kMaxStat);
        REQUIRE(damage == Approx(19.985f));
        const auto hits = static_cast<usize>((fullHealth + 18) / 19);
        CHECK(imported->worldHits == hits);
        REQUIRE(imported->worldImpacts.size() == hits);
        for (usize i = 0; i < hits; ++i) {
            CHECK(imported->worldImpacts[i].power == Approx(damage));
            CHECK(imported->worldImpacts[i].stillVisible == (i + 1 != hits));
            if (i > 0) {
                CHECK(imported->worldImpacts[i].tick > imported->worldImpacts[i - 1].tick);
            }
        }
        CHECK(imported->physicalHits == 0);
    }
    CHECK_FALSE(native->adapter().worldObjectVisible(wall.object));
    CHECK_FALSE(fixture.world.collision().solid(static_cast<s32>(wall.object)));
    fixture.scene.close();
}
TEST_CASE("Native pews receive live aimed weapon releases with their full target roster",
          "[legends][gameplay][native-scenery][native-scenery-projectiles][assets]") {
    const auto [character, level] =
        GENERATE(std::tuple{0, 1}, std::tuple{2, 99}, std::tuple{6, 50});
    const f32 side = GENERATE(-3.0f, 0.0f, 3.0f);
    const u32 faceIndex = GENERATE(422U, 432U);
    CAPTURE(character, level, side, faceIndex);
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/boss1";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 Desecrated Temple extraction is not installed");
    }
    auto map = nativeMap(directory);
    REQUIRE_FALSE(map.destructibles.empty());
    const auto wall = map.destructibles.front();
    const auto face = std::ranges::find(map.collision, faceIndex,
                                        &formats::LegendsMapCollisionTriangle::nativeIndex);
    REQUIRE(face != map.collision.end());
    REQUIRE(face->owner == static_cast<s32>(wall.object));
    const Vec3 centre = (face->vertices[0] + face->vertices[1] + face->vertices[2]) / 3.0f;
    const Vec3 outward = glm::normalize(Vec3{face->normal.x, 0, face->normal.z});
    const Vec3 tangent{outward.z, 0, -outward.x};
    auto player = member(0);
    player.save.character = character;
    player.save.progress().experience = levelExperience(level);
    player.save.progress().fightAdd = 999;
    player.save.progress().magicAdd = 999;
    LegendsTraversal probe;
    probe.open(map, 0, player.save);
    const Vec3 start = centre + outward * 12.0f + tangent * side;
    const auto floor = probe.collision().floorAt(start, 4, 10);
    REQUIRE(floor);
    const Vec3 feet{start.x, floor->y, start.z};
    const Vec3 forward = glm::normalize(Vec3{centre.x - feet.x, 0, centre.z - feet.z});
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    auto native = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter), directory,
                                                 fixture.root);
    auto imported = std::make_shared<NativeFixtureLevel>(native);
    imported->hazards = false;

    REQUIRE(imported->targetBodies);
    const std::array party{player};
    fixture.open(imported, probe.collision(), feet, std::atan2(forward.x, forward.z), party,
                 map.minBounds, map.maxBounds);
    const auto& actor = *fixture.scene.actor(0);
    const Vec3 actualFeet = actor.position();
    CAPTURE(feet.x, feet.y, feet.z, actualFeet.x, actualFeet.y, actualFeet.z, actor.height());
    ClassDataSet classes;
    REQUIRE(classes.load(fixture.root / "PDATA"));
    const auto* stats = classes.stats(character);
    REQUIRE(stats);
    PlayerMissiles::WeaponThrow probeWeapon;
    probeWeapon.character = character;
    probeWeapon.center = actor.followPoint();
    probeWeapon.position = actor.position();
    probeWeapon.direction = forward;
    probeWeapon.hand = stats->weaponOffset;
    const auto muzzle = PlayerMissiles::weaponLaunches(probeWeapon).front().position;
    const f32 radius = MissileSpec::of(character).radius;
    std::vector<WallContact> muzzleContacts;
    const auto clearMuzzle = fixture.world.collision().resolveWalls(
        muzzle, radius, muzzle.y - radius * .5f, muzzle.y + radius * .5f, &muzzleContacts,
        std::nullopt, WorldCollision::WallPush::All, WorldCollision::kMissileQueryFlags);
    const s32 muzzleOwner = muzzleContacts.empty() ? -1 : muzzleContacts.front().object;
    CAPTURE(muzzle.x, muzzle.y, muzzle.z, muzzleOwner, glm::distance(clearMuzzle, muzzle));
    PlayScene::Inputs input;
    input[0].attack = true;
    input[0].aimDirection = forward;
    bool fired = false;
    bool swung = false;
    Vec3 firstPosition{0};
    Vec3 firstVelocity{0};
    u32 firstFlags = 0;
    for (s32 tick = 0; tick < 900 && native->adapter().worldObjectVisible(wall.object); ++tick) {
        fixture.step(input);
        const auto& missiles = fixture.scene.combat().missiles();
        if (!fired && missiles.count() != 0) {
            firstPosition = missiles.missile(0).position;
            firstVelocity = missiles.missile(0).velocity;
            firstFlags = missiles.missile(0).flags;
        }
        fired |= missiles.count() != 0;
        swung |= fixture.scene.runtime(0)->figure->animator().meleeing();
    }
    CAPTURE(firstPosition.x, firstPosition.y, firstPosition.z, firstVelocity.x, firstVelocity.y,
            firstVelocity.z, firstFlags, imported->physicalHits, imported->worldHits,
            imported->lastTargetAttempt, imported->lastWorldAttempt);
    CHECK_FALSE(swung);
    const bool occluded = faceIndex == 422 && side == 3 && character != 2;
    if (occluded) {

        REQUIRE(map.objects.size() > 85);
        REQUIRE(map.objects[85].name == "PEW__NC249_231");
        REQUIRE(std::ranges::none_of(map.destructibles,
                                     [](const auto& target) { return target.object == 85; }));
        const u32 obstructionIndex = character == 0 ? 87U : 85U;
        const std::array<Vec3, 3> authoredVertices =
            character == 0 ? std::array{Vec3{26.9375f, 10, 20}, Vec3{20.1875f, 0, 26.5625f},
                                        Vec3{20.1875f, 10, 26.5625f}}
                           : std::array{Vec3{20.1875f, 10, 26.5625f}, Vec3{22.4375f, 0, 28},
                                        Vec3{22.4375f, 10, 28}};
        const auto authored = std::ranges::find(map.collision, obstructionIndex,
                                                &formats::LegendsMapCollisionTriangle::nativeIndex);
        REQUIRE(authored != map.collision.end());
        REQUIRE(authored->owner == -1);
        REQUIRE(authored->flags == 0x20);
        REQUIRE(authored->wall);
        REQUIRE(authored->vertices == authoredVertices);

        const Vec3 normal = glm::normalize(glm::cross(authoredVertices[1] - authoredVertices[0],
                                                      authoredVertices[2] - authoredVertices[0]));
        WorldCollision oracle;
        oracle.build(
            {CollisionTriangle{normal, authoredVertices, -1, WorldCollision::kWallQueryFlags}});
        if (character == 0) {
            CHECK_FALSE(fired);
            REQUIRE_FALSE(muzzleContacts.empty());
            REQUIRE(muzzleOwner == -1);
            CHECK(glm::distance(clearMuzzle, muzzle) > .001f);
            std::vector<WallContact> expectedContacts;
            const auto expectedClear = oracle.resolveWalls(
                muzzle, radius, muzzle.y - radius * .5f, muzzle.y + radius * .5f, &expectedContacts,
                std::nullopt, WorldCollision::WallPush::All, WorldCollision::kMissileQueryFlags);
            REQUIRE_FALSE(expectedContacts.empty());
            CHECK(glm::distance(expectedClear, clearMuzzle) < .001f);
            CHECK(glm::distance(expectedContacts.front().point, muzzleContacts.front().point) <
                  .001f);
        } else {
            REQUIRE(fired);
            const auto obstruction = fixture.world.collision().sweepSphere(
                firstPosition, firstPosition + firstVelocity * .1f, radius,
                WorldCollision::kMissileQueryFlags);
            REQUIRE(obstruction);
            const auto expected =
                oracle.sweepSphere(firstPosition, firstPosition + firstVelocity * .1f, radius,
                                   WorldCollision::kMissileQueryFlags);
            REQUIRE(expected);
            CHECK(obstruction->object == -1);
            CHECK(glm::distance(obstruction->point, expected->point) < .001f);
            CHECK(obstruction->time == Approx(expected->time).margin(.0001f));
        }
        CHECK(imported->lastWorldAttempt == -1);
        CHECK(imported->physicalHits == 0);
        CHECK(imported->worldHits == 0);
        CHECK(native->adapter().worldObjectVisible(wall.object));
        CHECK(fixture.world.collision().solid(static_cast<s32>(wall.object)));
    } else {
        CHECK(fired);
        CHECK(imported->physicalHits + imported->worldHits >= 8);
        CHECK_FALSE(native->adapter().worldObjectVisible(wall.object));
        CHECK_FALSE(fixture.world.collision().solid(static_cast<s32>(wall.object)));
    }
    fixture.scene.close();
}
TEST_CASE("A native pew obstructing the release muzzle receives its physical weapon damage",
          "[legends][gameplay][native-scenery][native-muzzle-impact][assets]") {
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/boss1";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 Desecrated Temple extraction is not installed");
    }
    auto map = nativeMap(directory);
    REQUIRE_FALSE(map.destructibles.empty());
    const auto wall = map.destructibles.front();
    auto save = member(0).save;
    save.progress().fightAdd = 999;
    LegendsTraversal traversal;
    traversal.open(map, 0, save);
    auto collision = traversal.collision();
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    LegendsLevel level{fixture.device, map, std::move(adapter), directory, fixture.root};
    level.bindCollision(collision);
    ClassDataSet classes;
    REQUIRE(classes.load(fixture.root / "PDATA"));
    ItemArchive weapons;
    REQUIRE(weapons.load(fixture.root / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    PlayerArsenal arsenal;
    usize contacts = 0;
    arsenal.bind({fixture.device,
                  classes,
                  weapons,
                  collision,
                  effects,
                  audio,
                  nullptr,
                  {},
                  false,
                  false,
                  nullptr,
                  nullptr,
                  [&](s32 object, f32 power, u32 flags, s32 player) {
                      CHECK(object == static_cast<s32>(wall.object));
                      CHECK(power == Approx(19.985f));
                      CHECK(flags == 0);
                      CHECK(player == 0);
                      ++contacts;
                      return level.strikeWorldObject(object, power, flags, player);
                  }});
    PlayerActor actor;
    bool found = false;

    for (const auto& face : map.collision) {
        if (face.owner != static_cast<s32>(wall.object) || !face.wall) {
            continue;
        }
        const Vec3 centre = (face.vertices[0] + face.vertices[1] + face.vertices[2]) / 3.0f;
        const Vec3 outward = glm::normalize(Vec3{face.normal.x, 0, face.normal.z});
        for (const f32 distance : {1.5f, 2.0f, 2.5f, 3.0f, 4.0f}) {
            const Vec3 start = centre + outward * distance;
            const auto floor = collision.floorAt(start, 4, 10);
            if (!floor) {
                continue;
            }
            actor.spawn(0, save, classes.stats(0), {start.x, floor->y, start.z},
                        std::atan2(-outward.x, -outward.z));
            const auto weapon = arsenal.weaponThrow(actor, 0);
            REQUIRE(weapon);
            const auto launch = PlayerMissiles::weaponLaunches(*weapon).front();
            std::vector<WallContact> hits;
            const auto clear = collision.resolveWalls(
                launch.position, launch.spec->radius, launch.position.y - launch.spec->radius * .5f,
                launch.position.y + launch.spec->radius * .5f, &hits, std::nullopt,
                WorldCollision::WallPush::All, WorldCollision::kMissileQueryFlags);
            if (glm::distance(clear, launch.position) > .0001f && !hits.empty() &&
                hits.front().object == static_cast<s32>(wall.object)) {
                found = true;
                break;
            }
        }
        if (found) {
            break;
        }
    }
    REQUIRE(found);
    auto figure = PlayerFigure::load(fixture.device, fixture.root, save, Entrance::Skip);
    REQUIRE(figure);
    for (usize hit = 0; hit < 8; ++hit) {
        arsenal.launchWeapon(actor, figure.get(), actor.facing(), 1, false);
        CHECK(contacts == hit + 1);
        CHECK(arsenal.missiles().count() == 0);
        CHECK(level.adapter().worldObjectVisible(wall.object) == (hit != 7));
    }
    CHECK_FALSE(collision.solid(static_cast<s32>(wall.object)));
    arsenal.launchWeapon(actor, figure.get(), actor.facing(), 1, false);
    CHECK(contacts == 8);
    CHECK(arsenal.missiles().count() == 1);
    arsenal.clear();
    effects.clear();
}
