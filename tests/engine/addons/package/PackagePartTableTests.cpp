#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

using namespace gdl;

TEST_CASE("a part is found by its whole name and no other", "[addons][package]") {
    using Index = std::optional<usize>;
    PackagePartTable table;
    CHECK(table.indexOfPart("addon.json") == Index());
    CHECK(table.indexOfPart("") == Index());

    table.parts = {{.name = "addon.json"}, {.name = "local/a.json"}, {.name = "shared/a.json"}};
    CHECK(table.indexOfPart("addon.json") == Index(0));
    CHECK(table.indexOfPart("local/a.json") == Index(1));
    CHECK(table.indexOfPart("shared/a.json") == Index(2));
    CHECK(table.indexOfPart("shared/a.jso") == Index());
    CHECK(table.indexOfPart("shared/a.jsonx") == Index());
    CHECK(table.indexOfPart("Shared/a.json") == Index());
    CHECK(table.indexOfPart("") == Index());
}

TEST_CASE("two parts are equal only when every member is", "[addons][package]") {
    const PackagePart part{
        .name = "shared/a.json", .place = 40, .bytes = 7, .folder = PartFolder::Shared};
    const auto differsWith = [&part](auto change) {
        PackagePart other = part;
        change(other);
        return other != part;
    };
    CHECK(PackagePart(part) == part);
    CHECK(differsWith([](PackagePart& other) { other.name = "shared/b.json"; }));
    CHECK(differsWith([](PackagePart& other) { other.place = 41; }));
    CHECK(differsWith([](PackagePart& other) { other.bytes = 8; }));
    CHECK(differsWith([](PackagePart& other) { other.folder = PartFolder::Local; }));
    CHECK(differsWith([](PackagePart& other) { other.folder = std::nullopt; }));
}
