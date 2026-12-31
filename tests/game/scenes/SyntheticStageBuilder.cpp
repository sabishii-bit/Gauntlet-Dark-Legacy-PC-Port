#include "game/scenes/SyntheticStageBuilder.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>

#include "engine/io/File.h"

#include "TestSupport.h"
#include "fixtures/GruntArchive.h"
#include "fixtures/NativeModelFixture.h"
#include "game/level/LevelCatalog.h"

namespace gdl::test {
namespace {

constexpr std::string_view kRealm = "TEST";

void writePicture(const std::filesystem::path& directory, std::string_view name) {
    std::filesystem::create_directories(directory);
    writeFile(directory / "tiny.png", kTinyPng);
    writeTextFile(
        directory / "textures.json",
        std::format(R"({{"bitmaps":[{{"name":"{}","file":"tiny.png","width":2,"height":2}}]}})",
                    name));
}

void writeModel(const std::filesystem::path& directory, std::string_view name,
                std::string_view geometry) {
    writePicture(directory, "SKIN");
    writeTextFile(directory / "model.obj", geometry);
    writeTextFile(directory / "objects.json",
                  std::format(R"({{"objects":[{{"name":"{}","file":"model.obj"}}]}})", name));
    convertModelFixture(directory);
}

void writeItemArchive(const std::filesystem::path& directory) {
    writeModel(directory, "BODY",
               "v 0 0 1\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(directory / "animations.json", R"({"trees":[
      {"name":"BODY","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
       "sequences":[{"name":"READY","frames":4,"frameRate":30}]}]})");
}

} // namespace

SyntheticStageBuilder::SyntheticStageBuilder(std::string_view scratchName, std::string_view stage)
    : m_root(scratchDirectory(scratchName)), m_stage(levelRef(stage)) {}

SyntheticStageBuilder& SyntheticStageBuilder::level(bool floor) {
    const auto directory = m_root / m_stage.directory;
    writeModel(directory, "FLOOR",
               "v -400 0 -400\nv 400 0 -400\nv 400 0 400\nv -400 0 400\nvn 0 1 0\n"
               "usemtl tex0\nf 1//1 2//1 3//1\nf 1//1 3//1 4//1\n");
    writeTextFile(directory / "world.json", R"({
      "objects":[{"name":"FLOOR","position":[0,0,0],"next":-1,"flags":4}],
      "bounds":{"min":[-400,-10,-400],"max":[400,50,400]}})");
    writeTextFile(directory / "collision.json", floor ? R"({"objects":[
      {"object":0,"normals":[0,1,0,0,1,0],
       "vertices":[-400,0,-400,400,0,-400,400,0,400,-400,0,-400,400,0,400,-400,0,400]}]})"
                                                      : R"({"objects":[]})");
    return *this;
}

SyntheticStageBuilder& SyntheticStageBuilder::hudArt() {
    writePicture(m_root / "SELECT", "S4_WAR");
    writePicture(m_root / "STATIC", "INITIALS");
    std::filesystem::create_directories(m_root / "fonts");
    writeTextFile(m_root / "fonts/initials.json",
                  R"({"height":2,"glyphs":[{"code":65,"width":2,"x":0,"y":0}]})");
    return *this;
}

SyntheticStageBuilder& SyntheticStageBuilder::weapons() {
    writeItemArchive(m_root / "WEAPONS");
    return *this;
}

SyntheticStageBuilder& SyntheticStageBuilder::powerups() {
    writeItemArchive(m_root / "POWERUPS");
    return *this;
}

SyntheticStageBuilder& SyntheticStageBuilder::grunt() {
    writeGruntArchive(m_root);
    return *this;
}

SyntheticStageBuilder& SyntheticStageBuilder::everything() {
    return level().hudArt().weapons().powerups().grunt();
}

SyntheticStageBuilder& SyntheticStageBuilder::realm() {
    const auto file = m_root / m_stage.worldDataFile();
    std::filesystem::create_directories(file.parent_path());
    writeTextFile(file,
                  std::format(R"({{"realm":{},"prefix":"levelT","levels":[{{"name":"{}"}}]}})",
                              m_stage.realmId, m_stage.name));
    return *this;
}

game::LevelRef SyntheticStageBuilder::levelRef() {
    return levelRef(kStage);
}

game::LevelRef SyntheticStageBuilder::levelRef(std::string_view name) {
    game::LevelRef level;
    level.realm = kRealm;
    level.realmId = 0;
    level.name = name;
    level.directory = std::format("LEVELS/LEVEL{}", name);
    return level;
}

} // namespace gdl::test
