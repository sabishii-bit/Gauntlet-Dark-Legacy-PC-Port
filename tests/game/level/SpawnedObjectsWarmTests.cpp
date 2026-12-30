#include <filesystem>
#include <limits>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/world/SampleLevel.h"
#include "engine/world/WorldLighting.h"

#include "FakeRenderDevice.h"
#include "NativeStateSupport.h"
#include "game/level/LevelCatalog.h"
#include "game/level/SpawnedObjects.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using WarmOutcome = SpawnedObjects::WarmOutcome;

Mat4 place() {
    return glm::translate(Mat4{1}, Vec3{1, 2, 3});
}

LevelRef sampleRef() {
    LevelRef level;
    level.name = "TEST";
    return level;
}

struct Stage {
    std::filesystem::path root = test::sampleLevel("spawned-objects-warm");
    LevelRef level = sampleRef();
    test::FakeRenderDevice device;
    SpawnedObjects objects;

    WarmOutcome warm(std::string_view name) { return objects.warm(device, root, level, name); }
    bool stand(std::string_view name) { return objects.spawn(device, root, level, name, place()); }
    usize drawn() {
        device.draws.clear();
        objects.draw(device, Mat4{1}, WorldLighting{});
        return device.draws.size();
    }
};

TEST_CASE("an object loaded ahead stands as one that was not, and binds nothing more",
          "[level][spawned-objects][spawned-objects-warm]") {
    Stage warmed;
    Stage plain;
    const auto untouched = test::liveDigest(plain.objects);
    SpawnedObjects::LocalSnapshot before;
    warmed.objects.saveLocal(before);
    REQUIRE(warmed.warm("WALL") == WarmOutcome::Ready);
    const auto textures = warmed.device.texturesCreated;
    CHECK(textures > 0);
    REQUIRE(warmed.warm("wall") == WarmOutcome::Ready);
    CHECK(warmed.device.texturesCreated == textures);
    CHECK(warmed.objects.sourceCount() == 1);
    CHECK(warmed.objects.bindingCount() == 1);
    CHECK(warmed.objects.count() == 0);
    CHECK(warmed.drawn() == 0);
    CHECK(test::liveDigest(warmed.objects) == untouched);

    REQUIRE(warmed.stand("WALL"));
    REQUIRE(plain.stand("WALL"));
    CHECK(warmed.device.texturesCreated == textures);
    CHECK(plain.device.texturesCreated == textures);
    CHECK(warmed.objects.bindingCount() == 1);
    CHECK(plain.objects.bindingCount() == 1);
    CHECK(test::liveDigest(warmed.objects) == test::liveDigest(plain.objects));
    CHECK(test::liveDigest(warmed.objects) != untouched);
    const usize drawn = warmed.drawn();
    CHECK(drawn > 0);
    CHECK(drawn == plain.drawn());

    REQUIRE(warmed.objects.restoreLocal(before));
    CHECK(test::liveDigest(warmed.objects) == untouched);
}

TEST_CASE("loading ahead beside a standing object changes neither the roster nor what was saved",
          "[level][spawned-objects][spawned-objects-warm][local-rewind]") {
    Stage stage;
    REQUIRE(stage.stand("WALL"));
    const auto standing = test::liveDigest(stage.objects);
    SpawnedObjects::LocalSnapshot saved;
    stage.objects.saveLocal(saved);
    REQUIRE(stage.warm("WINDOW") == WarmOutcome::Ready);
    REQUIRE(stage.warm("WALL") == WarmOutcome::Ready);
    CHECK(stage.objects.count() == 1);
    CHECK(stage.objects.bindingCount() == 2);
    CHECK(test::liveDigest(stage.objects) == standing);
    CHECK(test::savedDigest(stage.objects, saved) == standing);
    CHECK(stage.objects.canRestoreLocal(saved));
}

TEST_CASE("a name that the level lacks is told apart from art that does not load",
          "[level][spawned-objects][spawned-objects-warm]") {
    Stage stage;
    const auto untouched = test::liveDigest(stage.objects);
    CHECK(stage.warm("NOTHING_OF_THE_KIND") == WarmOutcome::NoName);
    CHECK_FALSE(stage.stand("NOTHING_OF_THE_KIND"));
    CHECK(stage.warm("NOTHING") == WarmOutcome::LoadFailed);
    CHECK_FALSE(stage.stand("NOTHING"));
    CHECK(stage.objects.sourceCount() == 1);

    stage.level.name = "GONE";
    stage.level.directory = "GONE";
    CHECK(stage.warm("WALL") == WarmOutcome::LoadFailed);
    CHECK_FALSE(stage.stand("WALL"));
    CHECK(stage.objects.sourceCount() == 1);
    CHECK(stage.objects.bindingCount() == 0);
    CHECK(test::liveDigest(stage.objects) == untouched);
}

struct Damage {
    std::string_view file;
    bool removed = false;
};

TEST_CASE("a level with a missing or a cut file lends no object until it is whole",
          "[level][spawned-objects][spawned-objects-warm]") {
    const auto damage = GENERATE(Damage{"world.json", true}, Damage{"world.json", false},
                                 Damage{"objects.ngc", true}, Damage{"objects.ngc", false});
    CAPTURE(damage.file, damage.removed);
    Stage stage;
    const auto file = stage.root / damage.file;
    const auto whole = readFile(file);
    if (damage.removed) {
        std::filesystem::remove(file);
    } else {
        std::filesystem::resize_file(file, whole.size() / 2);
    }
    const auto untouched = test::liveDigest(stage.objects);
    CHECK(stage.warm("WALL") == WarmOutcome::LoadFailed);
    CHECK_FALSE(stage.stand("WALL"));
    CHECK(stage.objects.sourceCount() == 0);
    CHECK(test::liveDigest(stage.objects) == untouched);

    writeFile(file, whole);
    CHECK(stage.warm("WALL") == WarmOutcome::Ready);
    CHECK(stage.stand("WALL"));
}

TEST_CASE("an object whose level has its pictures cut short is refused and is not placed",
          "[level][spawned-objects][spawned-objects-warm]") {
    Stage stage;
    const auto untouched = test::liveDigest(stage.objects);
    std::filesystem::resize_file(stage.root / "textures.ngc", 1);
    CHECK(stage.warm("WALL") == WarmOutcome::LoadFailed);
    CHECK_FALSE(stage.stand("WALL"));
    CHECK(stage.objects.bindingCount() == 0);
    CHECK(test::liveDigest(stage.objects) == untouched);
}

TEST_CASE("a placement that is refused loads nothing, and a full stage can still load ahead",
          "[level][spawned-objects][spawned-objects-warm]") {
    Stage stage;
    Mat4 endless = place();
    endless[3].x = std::numeric_limits<f32>::infinity();
    CHECK_FALSE(stage.objects.spawn(stage.device, stage.root, stage.level, "WALL", endless));
    CHECK(stage.objects.sourceCount() == 0);
    while (stage.objects.count() < SpawnedObjects::kMaxObjects) {
        REQUIRE(stage.stand("WALL"));
    }
    CHECK_FALSE(stage.stand("WINDOW"));
    CHECK(stage.objects.bindingCount() == 1);
    CHECK(stage.warm("WINDOW") == WarmOutcome::Ready);
    CHECK(stage.objects.bindingCount() == 2);
    CHECK(stage.objects.count() == SpawnedObjects::kMaxObjects);
}

} // namespace
