#include <cmath>

#include "LegendsGameplayFixture.h"
#include "expansions/n64/critters/LegendsCritters.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

TEST_CASE("Native N64 Tower runs inside PlayScene with native camera scenery and GDL combat",
          "[legends][gameplay][tower][assets]") {
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = nativeMap(directory);
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    REQUIRE(adapter);
    REQUIRE(adapter->cameraConfig());
    const auto partyMember = member(0);
    ClassDataSet classes;
    REQUIRE(classes.load(fixture.root / "pdata"));
    LegendsTraversal probe;
    probe.open(map, partyMember.player, partyMember.save,
               classes.stats(partyMember.save.character));
    REQUIRE(probe.authoredStart());
    auto imported = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter),
                                                   directory, fixture.root);
    const std::array party{partyMember};
    fixture.open(imported, probe.collision(), probe.start(), probe.actor().yaw(), party,
                 map.minBounds, map.maxBounds);
    auto& scene = fixture.scene;
    REQUIRE(scene.world() == &fixture.world);
    REQUIRE(scene.roster().size() == 1);
    REQUIRE(scene.animator(0));
    REQUIRE(imported->camera());
    CHECK(scene.cameras().simulationCamera() == *imported->camera());
    CHECK(scene.cameras().simulationCamera().pitch == Approx(.05f));
    CHECK(scene.actor(0)->position().x == Approx(-4.5f));
    CHECK(scene.actor(0)->position().z == Approx(-15.5f));
    CHECK_FALSE(scene.status(1).active);
    CHECK_FALSE(scene.status(2).active);
    CHECK_FALSE(scene.status(3).active);
    fixture.fullHud();
    const auto worldDraws = std::ranges::count_if(fixture.device.draws, [&](const auto& draw) {
        return draw.state.depthTest && draw.texture != &fixture.device.whiteTexture() &&
               !draw.vertices.empty();
    });
    CHECK(worldDraws > 10);

    PlayScene::Inputs attack;
    attack[0].attack = true;
    bool threw = false;
    for (s32 tick = 0; tick < 90 && !threw; ++tick) {
        fixture.step(attack);
        threw = scene.combat().missiles().count() != 0;
    }
    REQUIRE(threw);
    for (s32 tick = 0; tick < 90; ++tick) {
        fixture.step();
    }

    REQUIRE(scene.relocate({10, 0, -8}));
    for (s32 tick = 0; tick < 90; ++tick) {
        const f32 relative = -kPi / 2 - scene.cameras().simulationCamera().yaw;
        PlayScene::Inputs move;
        move[0].move = {{std::sin(relative), std::cos(relative)}, 1};
        fixture.step(move);
    }
    const auto position = scene.actor(0)->position();
    CHECK(position.x >= 6 + 1.5f + scene.actor(0)->radius() - .02f);
    CHECK(position.x < 10);
    CHECK(position.z == Approx(-8).margin(.05f));
    CHECK(scene.cameras().simulationCamera() == *imported->camera());
    CHECK_FALSE(scene.leaving());
    CHECK(scene.canPause(0));
    scene.close();
}

TEST_CASE("Tower completion portals survive real arrival and admit their actual destination",
          "[legends][gameplay][tower-special-gameplay][assets]") {
    const bool cathedral = GENERATE(false, true);
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = nativeMap(directory);
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    auto visitor = member(0);
    auto& progress = visitor.save.progress().legendsProgress(LegendsPlatform::N64);
    progress.runestones = 0x1fff;
    progress.shards = 0xf;
    visitor.save.progress().health = 9000;
    const std::array party{visitor};
    ClassDataSet classes;
    REQUIRE(classes.load(fixture.root / "pdata"));
    LegendsTraversal probe;
    probe.open(map, visitor.player, visitor.save, classes.stats(visitor.save.character));
    auto imported = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter),
                                                   directory, fixture.root);
    imported->initializeParty(party);

    const Vec3 centre = cathedral ? Vec3{0, 1, -30} : Vec3{1.5f, 0, 14};
    fixture.open(imported, probe.collision(), centre, 0, party, map.minBounds, map.maxBounds,
                 false);
    for (s32 tick = 0; tick < 600 && fixture.entering(); ++tick) {
        REQUIRE_FALSE(imported->destination());
        fixture.step();
    }
    REQUIRE_FALSE(fixture.entering());
    REQUIRE_FALSE(imported->destination());

    for (s32 tick = 0; tick < 90; ++tick) {
        fixture.step();
        REQUIRE_FALSE(imported->destination());
    }
    if (!cathedral) {
        std::vector<std::vector<u8>> fireImages;
        const auto bank = directory.parent_path().parent_path() / "bosseffect/skodeath";
        for (const auto& texture : formats::decodeLegendsN64Textures(
                 readFile(bank / "objects.wad"), readFile(bank / "texdyn.rom"))) {
            if (!texture.image.pixels.empty()) {
                fireImages.push_back(texture.image.pixels);
            }
        }
        fixture.device.draws.clear();
        fixture.scene.render(fixture.device, Mat4{1}, 640, 448);
        usize visible = 0;
        const auto project = [](const test::RecordedDraw& draw, usize index) {
            const Vec4 clip = draw.transform * Vec4{draw.vertices[index].position, 1};
            return clip.w > 0 ? Vec3{clip} / clip.w : Vec3{-100000};
        };
        const auto cross2 = [](Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; };
        const auto texelAlpha = [](const test::RecordedDraw& draw, Vec2 uv) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
            if (texture == nullptr || texture->pixels.empty()) {
                return 1.0f;
            }
            uv = uv * draw.state.uvScale + draw.state.uvOffset;
            uv -= glm::floor(uv);
            const auto x = std::min(static_cast<u32>(uv.x * static_cast<f32>(texture->width())),
                                    texture->width() - 1);
            const auto y = std::min(static_cast<u32>(uv.y * static_cast<f32>(texture->height())),
                                    texture->height() - 1);
            return static_cast<f32>(texture->pixels[(y * texture->width() + x) * 4 + 3]) / 255;
        };

        for (const auto& fire : fixture.device.draws) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(fire.texture);
            if (texture == nullptr ||
                std::ranges::find(fireImages, texture->pixels) == fireImages.end()) {
                continue;
            }
            REQUIRE_FALSE(fire.state.cullBack);
            for (usize at = 0; at + 2 < fire.vertices.size(); at += 3) {
                const auto a = project(fire, at);
                const auto b = project(fire, at + 1);
                const auto c = project(fire, at + 2);
                const Vec3 sample = (a + b + c) / 3.0f;
                if (sample.x < 0 || sample.x >= 640 || sample.y < 0 || sample.y >= 448 ||
                    sample.z <= 0 || sample.z >= 1) {
                    continue;
                }
                const Vec2 uv =
                    (fire.vertices[at].uv + fire.vertices[at + 1].uv + fire.vertices[at + 2].uv) /
                    3.0f;
                if (texelAlpha(fire, uv) <= fire.state.alphaTest ||
                    fire.vertices[at].color.a == 0 || fire.vertices[at + 1].color.a == 0 ||
                    fire.vertices[at + 2].color.a == 0) {
                    continue;
                }
                bool blocked = false;
                for (const auto& surface : fixture.device.draws) {
                    if (!surface.state.depthWrite || !surface.state.depthTest ||
                        &surface == &fire) {
                        continue;
                    }

                    if (surface.state.blend != BlendMode::Opaque) {
                        continue;
                    }
                    for (usize tri = 0; tri + 2 < surface.vertices.size(); tri += 3) {
                        const auto p = project(surface, tri);
                        const auto q = project(surface, tri + 1);
                        const auto r = project(surface, tri + 2);
                        const f32 determinant = cross2(Vec2{q - p}, Vec2{r - p});
                        if (std::abs(determinant) < .00001f) {
                            continue;
                        }
                        const f32 v = cross2(Vec2{sample - p}, Vec2{r - p}) / determinant;
                        const f32 w = cross2(Vec2{q - p}, Vec2{sample - p}) / determinant;
                        const f32 u = 1 - v - w;
                        if (u < 0 || v < 0 || w < 0 ||
                            p.z * u + q.z * v + r.z * w <= sample.z + .000001f) {
                            continue;
                        }
                        const Vec2 surfaceUv = surface.vertices[tri].uv * u +
                                               surface.vertices[tri + 1].uv * v +
                                               surface.vertices[tri + 2].uv * w;
                        blocked |= texelAlpha(surface, surfaceUv) > surface.state.alphaTest;
                    }
                }
                if (!blocked) {
                    ++visible;
                }
            }
        }
        CHECK(visible > 0);
    }
    PlayOutcome outcome = PlayOutcome::Running;
    s32 ticks = 0;
    for (; ticks < 600 && outcome == PlayOutcome::Running; ++ticks) {
        outcome = fixture.scene.update(1.0 / 60, {});
        if (const auto departure = imported->departure()) {
            CHECK(departure->yaw == 0);
            CHECK(departure->scale == 1);
            CHECK(departure->skin == nullptr);
            CHECK(departure->keepVisible);
            CHECK_FALSE(departure->transportSound);
            if (!departure->finished) {
                CHECK_FALSE(departure->covered(fixture.scene.travel().transition().covering()));
            }
        }
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(imported->destination());
    REQUIRE(*imported->destination() == (cathedral ? "boss1" : "hell1"));
    REQUIRE(imported->departure());
    REQUIRE(imported->departure()->covered(fixture.scene.travel().transition().covering()));
    if (cathedral) {

        CHECK_FALSE(fixture.scene.travel().transition().covering());
        CHECK(imported->departure()->whiteFade == 1);
    }
    CHECK(glm::distance(
              Vec2{fixture.scene.actor(0)->position().x, fixture.scene.actor(0)->position().z},
              Vec2{centre.x, centre.z}) < .1f);

    const auto destination = directory.parent_path() / *imported->destination();
    auto nextMap = nativeMap(destination);
    GameplayFixture arrived;
    auto nextAdapter =
        LegendsSceneAdapter::load(arrived.device, LegendsPlatform::N64, destination, nextMap);
    REQUIRE(nextAdapter);
    LegendsTraversal nextStart;
    nextStart.open(nextMap, visitor.player, visitor.save, classes.stats(visitor.save.character));
    auto next = std::make_shared<LegendsLevel>(arrived.device, nextMap, std::move(nextAdapter),
                                               destination, fixture.root);
    next->initializeParty(party);
    arrived.open(next, nextStart.collision(), nextStart.start(), nextStart.actor().yaw(), party,
                 nextMap.minBounds, nextMap.maxBounds, false);
    CHECK(arrived.scene.isOpen());
    CHECK(arrived.scene.spawning());
    CHECK_FALSE(next->destination());
}

TEST_CASE("Native opponents wait for the opening camera rather than render sampling",
          "[legends][gameplay][camera][legends-generators][assets]") {
    const auto root = test::assetOrSkip("PLAYERS").parent_path();
    for (const auto* stage : {"mount1", "tower2"}) {
        INFO(stage);
        const auto directory =
            test::dataDirectory().parent_path() / "assets/n64/extracted/levels" / stage;
        if (!std::filesystem::is_directory(directory)) {
            SKIP("Native N64 extraction is not installed");
        }
        test::FakeRenderDevice device;
        auto map = nativeMap(directory);
        auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
        REQUIRE(adapter->cameraConfig());
        LegendsTraversal probe;
        probe.open(map, 0, CharacterSave{});
        REQUIRE(probe.authoredStart());
        LegendsLevel imported{device, map, std::move(adapter), directory, root};
        CHECK_FALSE(imported.opponentsReady());
        const std::array subjects{CameraSubject{.feet = probe.start()}};
        imported.resetCamera(subjects);
        const bool tower = std::string_view{stage} == "tower2";
        CHECK(imported.opponentsReady() == tower);
        const auto initial = imported.camera();

        for (s32 frame = 0; frame < 240; ++frame) {
            (void)imported.camera(static_cast<f32>(frame % 11) / 10.0f);
            imported.capturePresentation();
            imported.update(1.0f / 60.0f, true);
        }
        CHECK(imported.camera() == initial);
        CHECK(imported.opponentsReady() == tower);
        for (s32 tick = 0; tick < 180; ++tick) {
            imported.followCamera(subjects, 1.0f / 60.0f);
        }
        REQUIRE(imported.opponentsReady());

        imported.resetCamera(subjects);
        CHECK(imported.opponentsReady());
    }
}

TEST_CASE("Native PlayScene holds placed enemies and generator broods through its opening pan",
          "[legends][gameplay][camera][legends-generators][intro-enemies][assets]") {
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/mount1";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Mountain extraction is not installed");
    }
    auto map = nativeMap(directory);
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    REQUIRE(adapter);
    REQUIRE(adapter->cameraConfig());
    REQUIRE_FALSE(adapter->actors().empty());
    REQUIRE_FALSE(adapter->generators().empty());
    const std::array party{member(0)};
    LegendsTraversal probe;
    probe.open(map, 0, party[0].save);
    REQUIRE(probe.authoredStart());

    const auto actor = std::ranges::min_element(adapter->actors(), {}, [&](const auto& value) {
        return glm::distance(value.spawn.position, probe.start());
    });
    REQUIRE(actor != adapter->actors().end());
    const auto nativeIndex = actor->nativeIndex;
    std::optional<Vec3> start;
    const f32 distance = std::min(8.0f, actor->activationRadius * .5f);
    for (const Vec3 direction :
         std::array{Vec3{1, 0, 0}, Vec3{0, 0, 1}, Vec3{-1, 0, 0}, Vec3{0, 0, -1}}) {
        Vec3 position = actor->spawn.position + direction * distance;
        const auto floor = probe.collision().floorAt(position, 4, 10);
        if (!floor) {
            continue;
        }
        position.y = floor->y;
        const auto clear = probe.collision().resolveWalls(
            position, probe.actor().radius(), position.y + PlayerActor::kFootClearance,
            position.y + probe.actor().height() - PlayerActor::kFootClearance);
        const std::array visitors{EnemyView{.player = 0, .position = position}};
        if (glm::distance(clear, position) < .001f && legendsActorReady(*actor, visitors, false)) {
            start = position;
            break;
        }
    }
    REQUIRE(start);
    auto imported = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter),
                                                   directory, fixture.root);
    fixture.open(imported, probe.collision(), *start, probe.actor().yaw(), party, map.minBounds,
                 map.maxBounds, false);
    auto& scene = fixture.scene;
    const auto& placed = scene.opponents().importedActors();
    REQUIRE(placed.count() > 0);
    usize placement = 0;
    while (placement < placed.count() && placed.descriptor(placement).nativeIndex != nativeIndex) {
        ++placement;
    }
    REQUIRE(placement < placed.count());
    REQUIRE(placed.pending(placement));
    REQUIRE(scene.generators().count() > 0);
    REQUIRE_FALSE(imported->opponentsReady());
    std::vector<s32> countdowns;
    for (s32 id = 0; id < static_cast<s32>(scene.generators().count()); ++id) {
        countdowns.push_back(scene.generators().countdownOf(id));
        REQUIRE(scene.generators().bredOf(id) == 0);
    }
    s32 ordinaryHeldFrames = 0;
    for (s32 tick = 0; tick < 600 && (!imported->opponentsReady() || fixture.entering()); ++tick) {
        CAPTURE(tick);
        ordinaryHeldFrames += scene.spawning() ? 0 : 1;
        const std::array visitors{EnemyView{.player = 0, .position = scene.actor(0)->position()}};
        REQUIRE(legendsActorReady(placed.descriptor(placement), visitors, false));
        fixture.step();
        CHECK(scene.enemies().count() == 0);
        CHECK(scene.critters().count() == 0);
        for (usize index = 0; index < placed.count(); ++index) {
            CHECK(placed.pending(index));
        }
        for (s32 id = 0; id < static_cast<s32>(countdowns.size()); ++id) {
            CHECK(scene.generators().countdownOf(id) == countdowns[static_cast<usize>(id)]);
            CHECK(scene.generators().bredOf(id) == 0);
            CHECK(scene.generators().livingOf(id) == 0);
        }
    }
    REQUIRE(imported->opponentsReady());
    REQUIRE_FALSE(fixture.entering());

    REQUIRE(ordinaryHeldFrames > 0);
    for (s32 tick = 0; tick < 60 && placed.pending(placement); ++tick) {
        fixture.step();
    }
    REQUIRE_FALSE(placed.pending(placement));
    CHECK(scene.enemies().count() + scene.critters().count() > 0);

    const auto roster = imported->importedGenerators();
    const auto generator = std::ranges::min_element(roster, {}, [&](const auto& value) {
        return glm::distance(value.position, probe.start());
    });
    REQUIRE(generator != roster.end());
    const auto states = scene.opponents().importedGeneratorStates();
    const auto selected =
        std::ranges::find(states, generator->nativeIndex, &ImportedGeneratorState::nativeIndex);
    REQUIRE(selected != states.end());
    REQUIRE(selected->pool >= 0);
    const s32 pool = selected->pool;
    std::optional<Vec3> nearby;
    for (const Vec3 direction :
         std::array{Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{0, 0, -1}, Vec3{-1, 0, 0}}) {
        Vec3 position = generator->position + direction * 10.0f;
        const auto floor = fixture.world.collision().floorAt(position, 4, 10);
        if (!floor) {
            continue;
        }
        position.y = floor->y;
        const auto clear = fixture.world.collision().resolveWalls(
            position, scene.actor(0)->radius(), position.y + PlayerActor::kFootClearance,
            position.y + scene.actor(0)->height() - PlayerActor::kFootClearance);
        if (glm::distance(clear, position) < .001f) {
            nearby = position;
            break;
        }
    }
    REQUIRE(nearby);
    REQUIRE(scene.relocate(*nearby));
    REQUIRE(imported->opponentsReady());
    for (s32 tick = 0; tick < 180 && scene.generators().bredOf(pool) == 0; ++tick) {
        fixture.step();
    }
    REQUIRE(scene.generators().bredOf(pool) > 0);
    CHECK(scene.generators().livingOf(pool) > 0);
    CHECK(scene.generators().countdownOf(pool) > countdowns[static_cast<usize>(pool)]);
    scene.close();
}

TEST_CASE("Native Tower exits wait for the party then spin and shrink with native silver artwork",
          "[legends][gameplay][portal][tower][assets]") {
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = nativeMap(directory);
    auto adapter =
        LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map, 2);
    REQUIRE(adapter);
    const auto found = std::ranges::find_if(
        adapter->portals(), [](const auto& portal) { return portal.map == "mount1"; });
    REQUIRE(found != adapter->portals().end());
    const auto& portal = *found;
    const std::array party{member(0), member(1)};
    LegendsTraversal probe;
    probe.open(map, 0, party[0].save);
    auto imported = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter),
                                                   directory, fixture.root);
    fixture.open(imported, probe.collision(), probe.start(), probe.actor().yaw(), party,
                 map.minBounds, map.maxBounds);
    auto& scene = fixture.scene;
    REQUIRE(scene.noclipMove(0, portal.position - scene.actor(0)->position(), std::nullopt));

    const auto* waitingActor = scene.actor(1);
    const Vec2 inward = glm::normalize(Vec2{-portal.position.x, -portal.position.z});
    Vec3 waiting = portal.position + Vec3{inward.x, 0, inward.y} * 12.0f;
    const auto floor = fixture.world.collision().floorAt(waiting, 4, 10);
    REQUIRE(floor);
    waiting.y = floor->y;
    const auto clear = fixture.world.collision().resolveWalls(
        waiting, waitingActor->radius(), waiting.y + PlayerActor::kFootClearance,
        waiting.y + waitingActor->height() - PlayerActor::kFootClearance);
    REQUIRE(glm::distance(waiting, clear) < .001f);
    REQUIRE_FALSE(touchesLegendsPortal(
        portal, {1, waiting, true, waitingActor->radius(), waitingActor->height()}));
    REQUIRE(scene.noclipMove(1, waiting - waitingActor->position(), std::nullopt));
    for (s32 tick = 0; tick < 180; ++tick) {
        fixture.step();
        CHECK_FALSE(scene.leaving());
        CHECK_FALSE(imported->travelRequested());
        CAPTURE(tick, waiting.x, waiting.y, waiting.z, scene.actor(1)->position().x,
                scene.actor(1)->position().y, scene.actor(1)->position().z);
        REQUIRE_FALSE(
            touchesLegendsPortal(portal, {1, scene.actor(1)->position(), true,
                                          scene.actor(1)->radius(), scene.actor(1)->height()}));
    }
    REQUIRE(touchesLegendsPortal(portal, {0, scene.actor(0)->position(), true,
                                          scene.actor(0)->radius(), scene.actor(0)->height()}));
    CHECK_FALSE(touchesLegendsPortal(portal, {1, scene.actor(1)->position(), true,
                                              scene.actor(1)->radius(), scene.actor(1)->height()}));

    REQUIRE(scene.noclipMove(1, portal.position + Vec3{2, 0, 0} - scene.actor(1)->position(),
                             std::nullopt));
    s32 waited = 0;
    for (; waited < 240 && !scene.leaving(); ++waited) {
        fixture.step();
    }
    REQUIRE(scene.leaving());
    REQUIRE(imported->destination());
    CHECK(*imported->destination() == "mount1");
    CHECK(waited >= 120);
    CHECK_FALSE(scene.travel().departure().started());
    REQUIRE(imported->departure());
    CHECK_FALSE(imported->departure()->finished);
    CHECK(imported->departure()->scale == 1);
    REQUIRE(imported->departure()->skin);
    const auto* skin = imported->departure()->skin;
    const auto sourceTextures = formats::decodeLegendsN64Textures(
        readFile(directory.parent_path().parent_path() / "static/objects.wad"));
    const auto nativeSkin = std::ranges::find(sourceTextures, std::string{"CHROMESILVER"},
                                              &formats::LegendsN64Texture::name);
    REQUIRE(nativeSkin != sourceTextures.end());
    const auto* recordedSkin = dynamic_cast<const test::FakeTexture*>(skin);
    REQUIRE(recordedSkin);
    CHECK(recordedSkin->pixels == nativeSkin->image.pixels);
    CHECK_FALSE(scene.canPause(0));
    CHECK_FALSE(scene.canPause(1));
    const auto feet0 = scene.actor(0)->position();
    const auto feet1 = scene.actor(1)->position();
    const auto departingView = imported->camera();
    REQUIRE(departingView);
    fixture.device.draws.clear();
    scene.render(fixture.device, Mat4{1}, 640, 448, false, 1);
    const auto firstBody = std::ranges::find_if(fixture.device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == skin && !draw.vertices.empty();
    });
    REQUIRE(firstBody != fixture.device.draws.end());

    const auto originalVertices = firstBody->vertices;
    REQUIRE(std::ranges::any_of(originalVertices, [&](const auto& vertex) {
        return glm::distance(vertex.position, feet0) > .1f;
    }));
    const auto texturesBeforeDeparture = fixture.device.texturesCreated;
    const auto* runtime = scene.runtime(0);
    REQUIRE(runtime);
    REQUIRE(runtime->figure);
    const auto beforeAnimation = runtime->figure->animator().player().checkpoint();
    const auto beforeAction = runtime->figure->animator().action();
    const auto beforeMissiles = scene.combat().missiles().count();
    PlayScene::Inputs held;
    held[0].attack = true;
    held[0].move = {{0, 1}, 1};
    held[1].move = {{1, 0}, 1};
    for (s32 tick = 0; tick < 12; ++tick) {
        fixture.step(held);
    }
    CHECK(scene.actor(0)->position() == feet0);
    CHECK(scene.actor(1)->position() == feet1);
    CHECK(scene.travel().departure().displacement().y == 0);
    const auto departure = imported->departure();
    REQUIRE(departure);
    CHECK(departure->yaw == Approx(9.3f * .2f));
    CHECK(departure->scale == Approx(.91f));
    CHECK_FALSE(departure->finished);
    CHECK(imported->camera(0)->position == departingView->position);
    CHECK(imported->camera(1)->position == departingView->position);
    CHECK(imported->camera(0)->yaw == departingView->yaw);
    CHECK(imported->camera(1)->pitch == departingView->pitch);
    const auto& animator = runtime->figure->animator();
    const auto afterAnimation = animator.player().checkpoint();
    CHECK(afterAnimation.sequence == beforeAnimation.sequence);
    CHECK((afterAnimation.time != beforeAnimation.time ||
           afterAnimation.generation != beforeAnimation.generation));
    CHECK(animator.action() == beforeAction);
    CHECK_FALSE(animator.released());
    CHECK_FALSE(animator.strongReleased());
    CHECK_FALSE(animator.superReleased());
    CHECK_FALSE(animator.meleeStruck());
    CHECK(animator.itemReleased() == PlayerDeed::None);
    CHECK_FALSE(runtime->figure->familiarReleased());
    CHECK(scene.combat().missiles().count() == beforeMissiles);
    fixture.device.draws.clear();
    scene.render(fixture.device, Mat4{1}, 640, 448, false, 1);
    const auto smallerBody = std::ranges::find_if(fixture.device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == skin && !draw.vertices.empty();
    });
    REQUIRE(smallerBody != fixture.device.draws.end());
    const auto smallerVertices = smallerBody->vertices;
    const f32 renderedScale = imported->departure(1)->scale;

    fixture.device.draws.clear();
    const auto worn = PowerupEffects::of(runtime->actor.save().progress().inventory);
    const auto body = PlayerFigure::bodyPlacement(PartyFigures::presentationBody(*runtime, 1),
                                                  runtime->actor.save(), worn);
    const auto camera = CameraFrame::of(*imported->camera(1));
    runtime->figure->setSkinTexture(skin);
    runtime->figure->draw(fixture.device, Mat4{1}, body, fixture.world.lighting(), 1, false,
                          &camera, 1);
    runtime->figure->setSkinTexture(nullptr);
    const auto unscaledBody = std::ranges::find_if(fixture.device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == skin && !draw.vertices.empty();
    });
    REQUIRE(unscaledBody != fixture.device.draws.end());
    REQUIRE(smallerVertices.size() == unscaledBody->vertices.size());
    for (usize vertex = 0; vertex < smallerVertices.size(); ++vertex) {
        const Vec3 original = unscaledBody->vertices[vertex].position - feet0;
        const Vec3 smaller = smallerVertices[vertex].position - feet0;
        CHECK(glm::length(smaller) == Approx(glm::length(original) * renderedScale).margin(.001f));
        CHECK(smaller.y == Approx(original.y * renderedScale).margin(.001f));
    }
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 tick = 0; tick < 240 && outcome == PlayOutcome::Running; ++tick) {
        outcome = scene.update(1.0 / 60, held);
    }
    CHECK(outcome == PlayOutcome::Travel);
    CHECK_FALSE(scene.travel().departure().started());
    REQUIRE(imported->departure());
    CHECK(imported->departure()->finished);
    CHECK(imported->departure()->scale == Approx(.1f));
    CHECK(fixture.device.texturesCreated == texturesBeforeDeparture);
    CHECK(scene.travel().transition().covering());
    CHECK(*imported->destination() == "mount1");

    CHECK(scene.destination().realmId == -1);
    scene.close();
}

TEST_CASE("Native scroll pickups open the shared scroll and hold ordinary gameplay",
          "[legends][gameplay][scrolls][assets]") {
    GameplayFixture fixture;
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/mount1";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Mountain extraction is not installed");
    }
    auto map = nativeMap(directory);
    auto adapter = LegendsSceneAdapter::load(fixture.device, LegendsPlatform::N64, directory, map);
    const auto pickup = std::ranges::find_if(adapter->pickups(), [](const auto& value) {
        return value.offer.kind == static_cast<s32>(ItemKind::Scroll) && !value.scrollPages.empty();
    });
    REQUIRE(pickup != adapter->pickups().end());
    const auto position = pickup->position;
    const auto pickupIndex = static_cast<usize>(pickup - adapter->pickups().begin());
    const std::array party{member(0)};
    LegendsTraversal probe;
    probe.open(map, 0, party[0].save);
    auto imported = std::make_shared<LegendsLevel>(fixture.device, map, std::move(adapter),
                                                   directory, fixture.root);
    fixture.open(imported, probe.collision(), probe.start(), probe.actor().yaw(), party,
                 map.minBounds, map.maxBounds);
    REQUIRE(
        fixture.scene.noclipMove(0, position - fixture.scene.actor(0)->position(), std::nullopt));
    fixture.step();
    REQUIRE(fixture.scene.scroll().active());
    REQUIRE(imported->adapter().pickups()[pickupIndex].collected);
    CHECK_FALSE(fixture.scene.dialogue().look());
    const auto heldPosition = fixture.scene.actor(0)->position();
    PlayScene::Inputs move;
    move[0].move = {{1, 0}, 1};
    for (s32 tick = 0; tick < 20; ++tick) {
        fixture.step(move);
    }
    CHECK(fixture.scene.actor(0)->position() == heldPosition);
    CHECK_FALSE(imported->travelRequested());
    fixture.scene.close();
}
