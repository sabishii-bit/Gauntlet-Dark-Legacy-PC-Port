#pragma once

#include <filesystem>

#include "engine/io/File.h"

#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"

namespace gdl::test {

inline void writeGruntArchive(const std::filesystem::path& root) {
    const auto archive = root / "MONSTERS/GRU";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 1\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[{"name":"BODY","file":"body.obj"}]})");
    writeFile(archive / "skin.png", kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"name":"SKIN","file":"skin.png","width":2,"height":2},
      {"name":"GLOW","file":"skin.png","width":2,"height":2}]})");
    convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({
      "textureAnimations":[{"name":"SKIN","texture":0,"source":0,"frames":2,"rate":3}],
      "trees":[{"name":"GRU1","nodes":[
        {"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[
          {"name":"READY","frames":12,"frameRate":30},
          {"name":"WALK","frames":8,"frameRate":30,
            "tracks":[{"node":0,"flags":32,"frames":[0,7],"values":[0,1]}]},
          {"name":"ATTACK1","frames":3,"frameRate":30,"repeats":false},
          {"name":"ATTACK1R","frames":3,"frameRate":30,"repeats":false},
          {"name":"HIT1","frames":3,"frameRate":30,"repeats":false},
          {"name":"HIT2","frames":3,"frameRate":30,"repeats":false},
          {"name":"GETUP","frames":3,"frameRate":30,"repeats":false},
          {"name":"DEATH","frames":3,"frameRate":30,"repeats":false}]}]})");
}

} // namespace gdl::test
