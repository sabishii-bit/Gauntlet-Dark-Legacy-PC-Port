#include <cmath>

#include "LegendsGameplayFixture.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/shop/ShopPurchase.h"

TEST_CASE("Imported shop transactions resume the same party camera and encounter",
          "[legends][gameplay][imported-shop][assets]") {
    GameplayFixture fixture;
    auto imported = std::make_shared<PlainImportedLevel>();
    const std::array party{member(0), member(2)};
    fixture.open(imported, plainFloor(), {10, 0, 20}, .75f, party);
    auto& scene = fixture.scene;
    const auto before = scene.party();
    auto after = before;
    const ShopItem key{.texture = {},
                       .description = {},
                       .scale = 1.0f,
                       .type = ShopItem::kKey,
                       .price = 10,
                       .amount = 1};
    REQUIRE(buyShopItem(after[0].save, ClassStats{}, key, 0) == ShopResult::Bought);
    const auto position = scene.actor(0)->position();
    const auto secondPosition = scene.actor(2)->position();
    const auto camera = scene.cameras().simulationCamera();
    const auto follows = imported->follows;
    const auto checkpoint = scene.participants()[0].resultsCheckpoint;
    bool accepted = true;
    SECTION("purchased inventory commits without another entry") {}
    SECTION("duplicate returned seats are atomic failures") {
        after[1].player = after[0].player;
        accepted = false;
    }
    SECTION("character changes cannot replace a parked actor") {
        ++after[1].save.character;
        accepted = false;
    }
    SECTION("save slots cannot be rebound by the shop result") {
        after[1].slot = 3;
        accepted = false;
    }
    SECTION("a changed live participant cannot lose newer rewards") {
        auto changed = *scene.liveSave(2);
        ++changed.gold;
        REQUIRE(scene.replaceSave(2, changed));
        accepted = false;
    }
    const auto liveBefore = scene.party();
    CHECK(commitImportedShop(scene, before, after) == accepted);
    CHECK(*scene.liveSave(0) == (accepted ? after[0].save : liveBefore[0].save));
    CHECK(*scene.liveSave(2) == (accepted ? after[1].save : liveBefore[1].save));
    CHECK(scene.actor(0)->position() == position);
    CHECK(scene.actor(2)->position() == secondPosition);
    CHECK(scene.cameras().simulationCamera() == camera);
    CHECK(imported->follows == follows);
    CHECK(scene.participants()[0].resultsCheckpoint == checkpoint);
    CHECK_FALSE(scene.spawning());
    CHECK(scene.world() == &fixture.world);
    fixture.fullHud();
}

TEST_CASE("Imported camera rendering retains the paused and disabled interpolation sentinel",
          "[legends][gameplay][camera][assets]") {
    GameplayFixture fixture;
    auto imported = std::make_shared<PlainImportedLevel>();
    const std::array party{member(0)};
    fixture.open(imported, plainFloor(), {0, 0, 0}, 0, party);
    imported->sampledView = imported->view;
    imported->sampledView->position.x += 10.0f;
    const auto follows = imported->follows;
    struct RenderCase {
        bool paused;
        f32 alpha;
        bool sampled;
    };
    constexpr std::array kCases{RenderCase{false, .25f, true}, RenderCase{false, 1.0f, true},
                                RenderCase{true, .25f, false}, RenderCase{false, -1.0f, false},
                                RenderCase{true, -1.0f, false}};
    for (const auto& render : kCases) {
        CAPTURE(render.paused, render.alpha);
        fixture.device.draws.clear();
        imported->cameraSamples.clear();
        imported->drawnCameras.clear();
        fixture.scene.render(fixture.device, Mat4{1}, 640, 448, render.paused, render.alpha);
        REQUIRE_FALSE(imported->drawnCameras.empty());
        const auto expected = render.sampled ? *imported->sampledView : imported->view;
        for (const auto& camera : imported->drawnCameras) {
            CHECK(camera == expected);
        }
        if (render.sampled) {
            CHECK(std::ranges::find(imported->cameraSamples, render.alpha) !=
                  imported->cameraSamples.end());
        } else {

            CHECK(
                std::ranges::all_of(imported->cameraSamples, [](f32 alpha) { return alpha < 0; }));
        }
        CHECK(imported->follows == follows);
        CHECK(fixture.scene.viewCamera() == imported->view);
    }
}

TEST_CASE("Imported maps use ordinary four-player controls inventory and localized HUD",
          "[legends][gameplay][imported-level][assets]") {
    GameplayFixture fixture;
    auto imported = std::make_shared<PlainImportedLevel>();
    std::array party{member(0), member(1), member(2), member(3)};
    auto& inventory = party[0].save.progress().inventory;
    inventory.potions = {1, 4};
    inventory.addPowerup(powerup::kWeapon, damage::kThreeWayShot, 0, -1, false);
    fixture.open(imported, plainFloor(), {0, 0, 0}, 0, party);

    fixture.step();
    auto& scene = fixture.scene;
    REQUIRE(scene.roster().size() == 4);
    REQUIRE(scene.participants().size() == 4);
    CHECK(scene.cameras().simulationCamera() == imported->view);
    CHECK(scene.viewCamera() == imported->view);
    CHECK(imported->partySize == 4);
    CHECK(imported->captures > 0);
    CHECK(imported->follows > 0);
    for (s32 player = 0; player < 4; ++player) {
        REQUIRE(scene.actor(player));
        REQUIRE(scene.animator(player));
        CHECK(scene.runtime(player)->slot == static_cast<usize>(player));
        CHECK(scene.status(player).active);
        CHECK(scene.status(player).name == party[static_cast<usize>(player)].save.name);
    }
    fixture.fullHud();

    PlayScene::Inputs attack;
    attack[0].attack = true;
    for (s32 tick = 0; tick < 90 && scene.combat().missiles().count() == 0; ++tick) {
        fixture.step(attack);
    }
    REQUIRE(scene.combat().missiles().count() == 1);
    CHECK(scene.combat().missiles().missile(0).potion == 0);
    for (s32 tick = 0; tick < 300 && scene.combat().missiles().count() != 0; ++tick) {
        fixture.step();
    }

    PlayScene::Inputs select;
    select[0].selector.up = true;
    fixture.step(select);
    for (s32 tick = 0; tick < 90 && !scene.overlay().hud().selector(0).showing(); ++tick) {
        fixture.step();
    }
    REQUIRE(scene.overlay().hud().selector(0).showing());
    fixture.step(select);
    CHECK(PowerupEffects::of(scene.actor(0)->save().progress().inventory).shots() == 3);
    for (s32 tick = 0; tick < 90 && scene.combat().missiles().count() == 0; ++tick) {
        fixture.step(attack);
    }
    REQUIRE(scene.combat().missiles().count() == 3);
    for (s32 tick = 0; tick < 180; ++tick) {
        fixture.step();
    }

    PlayScene::Inputs potion;
    potion[0].usePotion = true;
    for (s32 tick = 0; tick < 90 && scene.actor(0)->save().progress().inventory.potions.size() == 2;
         ++tick) {
        fixture.step(potion);
    }
    CHECK(scene.actor(0)->save().progress().inventory.potions == std::vector<s32>{1});
    CHECK(scene.actor(1)->save().progress().inventory.potions.empty());
    CHECK(scene.combat().effects().count() > 0);
    for (s32 tick = 0; tick < 60; ++tick) {
        fixture.step(potion);
    }
    CHECK(scene.actor(0)->save().progress().inventory.potions == std::vector<s32>{1});

    const auto before = scene.actor(3)->position();
    PlayScene::Inputs move;
    move[3].move = {{0, 1}, 1};
    for (s32 tick = 0; tick < 40; ++tick) {
        fixture.step(move);
    }
    const Vec3 delta = scene.actor(3)->position() - before;
    CHECK(delta.x > 1);
    CHECK(std::abs(delta.z) < .1f);
    CHECK(imported->partyUpdates > 0);
    CHECK_FALSE(scene.leaving());
    CHECK(scene.canPause(0));
    scene.close();
}

TEST_CASE("PlayScene routes native scenery selection and highlighting through its adapter",
          "[legends][gameplay][selection][assets]") {
    GameplayFixture fixture;
    auto imported = std::make_shared<PlainImportedLevel>();
    imported->picked = ImportedObjectHit{{.id = 99, .name = "ELEV1"}, .001f};
    const std::array party{member(0)};
    fixture.open(imported, plainFloor(), Vec3{0}, 0, party);
    CHECK(fixture.world.layout().objects().empty());
    CHECK_FALSE(fixture.scene.pick(Vec2{.5f}));
    fixture.scene.render(fixture.device, Mat4{1}, 640, 448);
    const auto picked = fixture.scene.pick(Vec2{.5f});
    REQUIRE(picked);
    CHECK(picked->kind == SceneSelection::Kind::Object);
    CHECK(picked->id == 99);
    CHECK(picked->name == "ELEV1");
    fixture.scene.select(picked);
    fixture.scene.render(fixture.device, Mat4{1}, 640, 448);
    CHECK(imported->highlighted == 99);
    CHECK_FALSE(fixture.scene.pick(Vec2{-1}));
}
