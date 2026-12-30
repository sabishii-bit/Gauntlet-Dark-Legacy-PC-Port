#pragma once

#include <filesystem>
#include <format>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/critters/CombatantKind.h"

namespace gdl::test {

inline void writeGreatOneArchive(const std::filesystem::path& archive) {
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[{"name":"BODY","file":"body.obj"}]})");
    writeFile(archive / "skin.png", kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"name":"SKIN","file":"skin.png","width":2,"height":2},
      {"name":"GLOW","file":"skin.png","width":2,"height":2}]})");
    convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({
      "textureAnimations":[{"name":"SKIN","texture":0,"source":0,"frames":2,"rate":3}],
      "trees":[{"name":"BODY",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":30}]}]})");
}

inline void writeGreatOneData(const std::filesystem::path& root, std::string_view file,
                              std::string_view name, game::CombatantKind kind) {
    writeTextFile(root / "critter" / std::format("{}.json", file),
                  std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"{}","type":{}}}],
      "types":[{{"moveCount":1,"maxHealth":100,"radius":1}}],
      "moves":[{{"name":"READY","anim":"READY","type":32}}]}})",
                              name, static_cast<s32>(kind)));
}

inline void writeGreatOneArchives(const std::filesystem::path& root) {
    std::filesystem::create_directories(root / "critter");
    writeGreatOneData(root, "GOLEM", "GOLEM", game::CombatantKind::Golem);
    writeGreatOneData(root, "GOLEMI", "GOLEM", game::CombatantKind::Golem);
    writeGreatOneData(root, "GENERAL", "GENERAL", game::CombatantKind::General);
    writeGreatOneData(root, "GAR_EAGL", "GAR_EAGL", game::CombatantKind::Gargoyle);
    writeGreatOneData(root, "GAR_LION", "GAR_LION", game::CombatantKind::Gargoyle);
    for (const std::string_view archive : {"GOLEM/LEVELG", "GOLEM/LEVELI", "GENERAL/LEVELG",
                                           "GENERAL/LEVELI", "GAR_EAGL", "GAR_LION"}) {
        writeGreatOneArchive(root / "MONSTERS" / archive);
    }
}

} // namespace gdl::test
