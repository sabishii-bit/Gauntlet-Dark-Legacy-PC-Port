#pragma once

#include <filesystem>

#include "engine/io/File.h"

#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"

namespace gdl::test {

/** An archive holding one flat shadow square's corner, SHADOW2L1, for a BlobShadow to bind. */
inline std::filesystem::path shadowArchive() {
    const auto root = scratchDirectory("blob-shadow");
    writeTextFile(root / "flat.obj", "v 0 0 0\nv 1 0 0\nv 0 0 1\nvt 0 1\nvt 1 1\nvt 0 0\nvn 0 1 0\n"
                                     "usemtl tex0\nf 1/1/1 2/2/1 3/3/1\n");
    writeFile(root / "skin.png", kTinyPng);
    writeTextFile(root / "objects.json", R"({"objects":[
        {"index":0,"name":"SHADOW2L1","file":"flat.obj","meshTriangles":1}]})");
    writeTextFile(root / "textures.json", R"({"defs":[],"bitmaps":[
        {"index":0,"name":"SHADOW","file":"skin.png","width":2,"height":2,"flags":0}]})");
    writeTextFile(root / "animations.json", R"({"trees":[{"name":"BODY",
        "nodes":[{"name":"BODY","object":"SHADOW2L1","position":[0,0,0]}],"sequences":[]}]})");
    convertModelFixture(root);
    return root;
}

} // namespace gdl::test
