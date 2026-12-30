#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/RecordingKindProxy.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/FolderCheckFacade.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/ToldFindingAdapter.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::HostileFolderBuilder;
using test::ManifestTables;
using test::ToldFindingAdapter;

namespace {

using Lines = std::vector<std::string>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"walks","version":[1,0,0],"api":1,"draft":1,"title":"Walks","uses":[],)";
constexpr std::string_view kEarly =
    R"({"kind":"stage-list","name":"early","list":"shared/a.json"})";
constexpr std::string_view kLate = R"({"kind":"stage-list","name":"late","list":"shared/b.json"})";
constexpr std::string_view kWalker = R"({"name":"walker","kind":"enemy","ref":"base:enemies#GRU"})";
constexpr std::string_view kBadWalker =
    R"({"name":"walker","kind":"enemy","ref":"base:enemies#gru"})";
constexpr std::string_view kSoundDefinition =
    R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"walker","point":[0,0,0]}]}})";
constexpr std::string_view kUnknownName =
    R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"ghost","point":[0,0,0]}]}})";
constexpr std::string_view kGhostLine = ":1:51 definition.palette name=ghost";

std::string manifestWith(std::string_view entries, std::string_view palette = kWalker,
                         std::string_view head = kHead) {
    return std::format(R"({}"provides":[{}],"palette":[{}]}})", head, entries, palette);
}

std::string both() {
    return std::format("{},{}", kLate, kEarly);
}

std::string replaced(std::string_view text, std::string_view part, std::string_view with) {
    std::string result(text);
    return result.replace(result.find(part), part.size(), with);
}

FolderPackResult checked(const HostileFolderBuilder& folder,
                         const ManifestTables& tables = GameTablesFactory::create(),
                         u64 mostFileBytes = PackageLimits::kMostImportedBytes) {
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    return FolderCheckFacade::check({.folder = folder.path(),
                                     .folderPath = FileNameTextAdapter::fromBytes("walk"),
                                     .mostFileBytes = mostFileBytes,
                                     .tables = BuiltManifestFacade::intakeTables(tables, kinds)});
}

Lines refusedFor(const FolderPackResult& result) {
    CHECK(result.accepted == nullptr);
    CHECK(result.image.empty());
    return ToldFindingAdapter::told(result.findings);
}

std::string columnOf(std::string_view text, std::string_view part) {
    return std::to_string(text.find(part) + 1);
}

std::string inManifest(std::string_view text, std::string_view part, std::string_view told) {
    return std::format("walk/addon.json:1:{} {}", columnOf(text, part), told);
}

} // namespace

TEST_CASE("a sound folder gives the package that packing gives, and its notes",
          "[addons][packing]") {
    const std::string manifest = manifestWith(both());
    HostileFolderBuilder folder("check-sound");
    folder.file("addon.json", manifest)
        .file("shared/a.json", kSoundDefinition)
        .file("shared/b.json", kSoundDefinition)
        .file("shared/b.txt")
        .file("README.md", "mine");
    const FolderPackResult result = checked(folder);
    CHECK(ToldFindingAdapter::told(result.findings) ==
          Lines{"walk/README.md:0:0 pack.left-out path=README.md",
                "walk/shared/b.txt:0:0 pack.left-out path=shared/b.txt"});
    REQUIRE(result.accepted != nullptr);
    CHECK(result.accepted->parts.parts.size() == 3);
    CHECK(result.image == test::HostilePackageBuilder()
                              .part("addon.json", manifest)
                              .part("shared/a.json", kSoundDefinition)
                              .part("shared/b.json", kSoundDefinition)
                              .build()
                              .bytes);
}

TEST_CASE("every error of a folder is told in one order, whatever the order of the author",
          "[addons][packing]") {
    const std::string manifest =
        std::format(R"({{"palette":[{}],"provides":[{},{},{}],"title":"","id":"Walks",)"
                    R"("format":1,"version":[1,0,0],"api":1,"draft":1,"uses":[]}})",
                    replaced(kWalker, "enemies#GRU", "enemy#GRU"), kLate,
                    R"({"list":"shared/c.json","name":"gone","kind":"stage-list"})", kEarly);
    const HostileFolderBuilder outside("check-outside");
    HostileFolderBuilder folder("check-all");
    folder.file("addon.json", manifest)
        .file("notes.txt", "mine")
        .file("shared/a.json", replaced(kSoundDefinition, R"("a")", R"("A")"))
        .file("shared/b.json", replaced(kSoundDefinition, R"("format":1)", R"("format":2)"))
        .file("shared/forgotten.json", "{");
    REQUIRE(folder.linkedFolder("shared/more", outside.path()));
    CHECK(refusedFor(checked(folder)) ==
          Lines{"walk/shared/more:0:0 pack.link path=shared/more",
                inManifest(manifest, R"("Walks")", "manifest.id reason=alphabet"),
                inManifest(manifest, R"("","id")", "manifest.text key=title reason=empty"),
                inManifest(manifest, R"("shared/c.json")",
                           "manifest.part-missing in=gone name=shared/c.json"),
                inManifest(manifest, "\"base:", "palette.ref name=walker at=5"),
                "walk/shared/forgotten.json:0:0 pack.unnamed-file path=shared/forgotten.json",
                "walk/shared/a.json:1:40 definition.field offset=39 key=id reason=name",
                "walk/shared/b.json:1:11 definition.format found=2 needs=1",
                "walk/notes.txt:0:0 pack.left-out path=notes.txt"});
}

TEST_CASE("a missing part is told before a bad entry of the palette, as in a package",
          "[addons][packing]") {
    const std::string manifest = manifestWith(kLate, kBadWalker);
    const auto refusal =
        BuiltManifestFacade::intakeOf(
            test::HostilePackageBuilder().part("addon.json", manifest).build().bytes,
            GameTablesFactory::create())
            .refusal;
    REQUIRE(refusal.has_value());
    CHECK(refusal->code == AddonCode::ManifestPartMissing);

    HostileFolderBuilder folder("check-missing");
    folder.file("addon.json", manifest);
    const Lines expected{inManifest(manifest, R"("shared/b.json")",
                                    "manifest.part-missing in=late name=shared/b.json"),
                         inManifest(manifest, R"("base:)", "palette.ref name=walker at=13")};
    CHECK(refusedFor(checked(folder)) == expected);

    const std::string paletteFirst =
        std::format(R"({}"palette":[{}],"provides":[{}]}})", kHead, kBadWalker, kLate);
    folder.file("addon.json", paletteFirst);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(paletteFirst, R"("shared/b.json")",
                           "manifest.part-missing in=late name=shared/b.json"),
                inManifest(paletteFirst, R"("base:)", "palette.ref name=walker at=13")});
}

TEST_CASE("what the folder says about a part stands at the place of its entry",
          "[addons][packing]") {
    const std::string manifest = manifestWith(std::format(
        "{},{},{},{}", replaced(kEarly, "a.json", "con.json"), replaced(kEarly, "early", "9th"),
        kLate, R"({"kind":"stage-list","name":"odd","list":"shared/../c.json"})"));
    HostileFolderBuilder folder("check-places");
    folder.file("addon.json", manifest)
        .file("shared/a.json", kSoundDefinition)
        .file("shared/B.json", kSoundDefinition);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(manifest, R"("shared/con.json")",
                           "pack.unportable-name path=shared/con.json reason=device"),
                inManifest(manifest, R"("9th")", "manifest.name key=provides entry=1"),
                "walk/shared/B.json:0:0 pack.name-case path=shared/B.json",
                inManifest(manifest, "../c.json", "name.segment at=7")});
}

TEST_CASE("a field that the reader refused gets no second finding from the folder",
          "[addons][packing]") {
    const std::string manifest = manifestWith(
        std::format("{},{}", replaced(kEarly, "shared/a.json", "local/con.json"), kLate));
    HostileFolderBuilder folder("check-one");
    folder.file("addon.json", manifest).file("shared/b.json", kSoundDefinition);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(manifest, R"("local/con.json")",
                           "manifest.part-folder part=local/con.json needs=shared")});
}

TEST_CASE("a file that a refused entry names is not told as forgotten", "[addons][packing]") {
    const std::string manifest = manifestWith(replaced(kEarly, "stage-list", "stage-lits"));
    HostileFolderBuilder folder("check-named");
    folder.file("addon.json", manifest).file("shared/a.json", "{").file("shared/b.json", "{");
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(manifest, R"("stage-lits")",
                           "kind.unknown kind=stage-lits nearest=stage-list"),
                "walk/shared/b.json:0:0 pack.unnamed-file path=shared/b.json"});
}

TEST_CASE("a manifest that cannot be read to its end ends the check of what it names",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-ended");
    folder.file("README.md", "mine")
        .file("shared/a.json", "{")
        .file("addon.json", manifestWith(kEarly) + "x");
    const Lines trailing = refusedFor(checked(folder));
    REQUIRE(trailing.size() == 2);
    CHECK(trailing.front().contains(" json.trailing"));
    CHECK(trailing.back() == "walk/README.md:0:0 pack.left-out path=README.md");

    const std::string otherLevel =
        manifestWith(kEarly, kWalker, replaced(kHead, R"("api":1)", R"("api":7)"));
    folder.file("addon.json", otherLevel);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(otherLevel, R"(7,"draft")", "api.newer declared=7 highest=1"),
                "walk/README.md:0:0 pack.left-out path=README.md"});
}

TEST_CASE("a folder without a manifest or with too many entries is not looked into",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-none");
    folder.file("shared/a.json", "{").file("Addon.json", "{");
    CHECK(refusedFor(checked(folder)) ==
          Lines{"walk:0:0 pack.no-manifest", "walk/Addon.json:0:0 pack.left-out path=Addon.json"});

    HostileFolderBuilder crowded("check-crowded");
    crowded.file("addon.json", "{").emptyFiles(PackageLimits::kMostFolderEntries);
    CHECK(refusedFor(checked(crowded)) == Lines{"walk:0:0 pack.too-many-files found=4097"});
}

TEST_CASE("a name that the palette lacks is told only when the palette is beyond doubt",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-doubt");
    folder.file("shared/a.json", kUnknownName);
    const std::string ghostLine = "walk/shared/a.json" + std::string(kGhostLine);

    const std::string otherFault = manifestWith(kEarly, kWalker, replaced(kHead, "walks", "Walks"));
    folder.file("addon.json", otherFault);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(otherFault, R"("Walks")", "manifest.id reason=alphabet"), ghostLine});

    const std::string badEntry = manifestWith(kEarly, kBadWalker);
    folder.file("addon.json", badEntry);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(badEntry, R"("base:)", "palette.ref name=walker at=13")});

    const std::string misspelt = replaced(manifestWith(kEarly), "palette", "pallete");
    folder.file("addon.json", misspelt);
    CHECK(refusedFor(checked(folder)) ==
          Lines{inManifest(misspelt, R"("pallete")",
                           "manifest.unknown-key key=pallete in=manifest nearest=palette")});
}

TEST_CASE("the names that the palette lacks follow the other faults of all definitions",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-names");
    folder.file("addon.json", manifestWith(both()))
        .file("shared/a.json", kUnknownName)
        .file("shared/b.json", "\xEF\xBB\xBF{}");
    CHECK(refusedFor(checked(folder)) ==
          Lines{"walk/shared/b.json:1:1 pack.text path=shared/b.json offset=0 reason=mark",
                "walk/shared/a.json" + std::string(kGhostLine)});
}

TEST_CASE("a source above its bound is told and the rest of the folder is still checked",
          "[addons][packing]") {
    std::string tooLong(kSoundDefinition);
    tooLong.resize(PackageLimits::kMostDefinitionSourceBytes + 1, ' ');
    HostileFolderBuilder folder("check-bounds");
    folder.file("addon.json", manifestWith(both()))
        .file("shared/a.json", tooLong)
        .file("shared/b.json", kUnknownName);
    CHECK(refusedFor(checked(folder)) ==
          Lines{"walk/shared/a.json:0:0 pack.source-size path=shared/a.json size=4194305 "
                "limit=4194304",
                "walk/shared/b.json" + std::string(kGhostLine)});
}

TEST_CASE("a manifest that is too large as a package is told before every other fault",
          "[addons][packing]") {
    std::string palette(kWalker);
    for (usize index = 1; index < PackageLimits::kMostPaletteEntries; ++index) {
        palette += std::format(R"(,{{"name":"{}{}","kind":"enemy","ref":"base:enemies#{}",)"
                               R"("lender":"base:{}"}})",
                               std::string(28, 'n'), 1'000 + index, std::string(32, 'O'),
                               std::string(16, 'L'));
    }
    std::string settings;
    for (usize index = 0; index < PackageLimits::kMostSettings; ++index) {
        std::string choices;
        for (usize choice = 0; choice < PackageLimits::kMostChoices; ++choice) {
            choices += std::format(R"({}"{}{}")", choice == 0 ? "" : ",", std::string(28, 'c'),
                                   1'000 + choice);
        }
        settings += std::format(R"({}{{"name":"{}{}","scope":"{}","type":"choice","label":"{}",)"
                                R"("choices":[{}],"default":"{}1000"}})",
                                index == 0 ? "" : ",", std::string(28, 's'), 1'000 + index,
                                index < PackageLimits::kMostRoomSettings ? "room" : "player",
                                std::string(48, 'l'), choices, std::string(28, 'c'));
    }
    std::string entries = both();
    for (usize index = 2; index < PackageLimits::kMostProvidedEntries; ++index) {
        entries += std::format(R"(,{{"kind":"room-preset","name":"{}{}","difficulty":"normal",)"
                               R"("camera":"shared","friendly-fire":"normal","auto-melee":false,)"
                               R"("auto-activate":false,"expanded-shop":false,"auto-aim":false}})",
                               std::string(28, 'p'), 1'000 + index);
    }
    const std::string manifest = std::format(
        R"({}"provides":[{}],"palette":[{}],"settings":[{}]}})", kHead, entries, palette, settings);
    REQUIRE(manifest.size() > PackageLimits::kMostManifestBytes);
    HostileFolderBuilder folder("check-large");
    folder.file("addon.json", manifest)
        .file("shared/a.json", kUnknownName)
        .file("shared/c.json", kSoundDefinition);
    CHECK(refusedFor(checked(folder)) ==
          Lines{std::format("walk/addon.json:0:0 manifest.too-large size={}", manifest.size()),
                inManifest(manifest, R"("shared/b.json")",
                           "manifest.part-missing in=late name=shared/b.json"),
                "walk/shared/c.json:0:0 pack.unnamed-file path=shared/c.json",
                "walk/shared/a.json" + std::string(kGhostLine)});
}

TEST_CASE("the size of a definition is told at its entry, before a forgotten file",
          "[addons][packing]") {
    static constexpr std::array kSmallRoles{
        PartRoleRow{.role = PartRole::Definition, .suffix = ".json", .firstLevel = 1, .cap = 60}};
    ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels()};
    const PackageKindCatalog specimen = test::SpecimenCatalogFactory::catalog();
    PackageKindCatalog kinds(specimen.highestLevel(), kSmallRoles, specimen.paletteKinds());
    for (const PackageKind& kind : specimen.all()) {
        REQUIRE(kinds.add(kind));
    }
    tables.kinds = kinds;
    const std::string manifest =
        R"({"format":1,"id":"tables","version":[1,0,0],"api":1,"draft":1,"title":"T","uses":[],)"
        R"("provides":[{"kind":"specimen-table","name":"long","table":"shared/a.json"},)"
        R"({"kind":"specimen-table","name":"Bad","table":"shared/b.json"}]})";
    const std::string table =
        R"({"format":1,"rows":[{"id":"first","amount":1},{"id":"second","amount":2}]})";
    HostileFolderBuilder folder("check-size");
    folder.file("addon.json", manifest)
        .file("shared/a.json", table)
        .file("shared/b.json", table)
        .file("shared/c.json", table);
    CHECK(refusedFor(checked(folder, tables)) ==
          Lines{inManifest(manifest, R"("shared/a.json")",
                           std::format("manifest.part-size part=shared/a.json size={} limit=60",
                                       table.size())),
                inManifest(manifest, R"("Bad")", "manifest.name key=provides entry=1"),
                "walk/shared/c.json:0:0 pack.unnamed-file path=shared/c.json"});
}

TEST_CASE("a fault of the derived class is told with the line and column of the author",
          "[addons][packing]") {
    const ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                .kinds = test::SpecimenCatalogFactory::catalog()};
    HostileFolderBuilder folder("check-class");
    folder
        .file("addon.json",
              "{\"format\":1,\"id\":\"look\",\"version\":[1,0,0],\"api\":2,\"title\":\"Look\",\n"
              "\"palette\":[{\"name\":\"wolf\",\"kind\":\"specimen-beast\","
              "\"ref\":\"base:beasts#WOLF\"}],\n"
              "\"provides\":[{\"kind\":\"specimen-look\",\"name\":\"look\","
              "\"look\":\"local/look.json\"}],\"uses\":[]}")
        .file("local/look.json", R"({"format":1,"shade":"grey"})");
    CHECK(refusedFor(checked(folder, tables)) ==
          Lines{"walk/addon.json:2:20 class.shared-entry key=palette name=wolf",
                "walk/local/look.json:1:21 definition.field offset=20 key=shade reason=word"});
}

TEST_CASE("what only packing finds is told before the notes", "[addons][packing]") {
    const std::string manifest = manifestWith(kEarly);
    HostileFolderBuilder folder("check-limit");
    folder.file("addon.json", manifest)
        .file("shared/a.json", kSoundDefinition)
        .file("README.md", "mine");
    const usize bytes = checked(folder).image.size();
    REQUIRE(bytes > 0);
    CHECK(refusedFor(checked(folder, GameTablesFactory::create(), bytes - 1)) ==
          Lines{std::format("walk:0:0 file.too-large size={} limit={}", bytes, bytes - 1),
                "walk/README.md:0:0 pack.left-out path=README.md"});
}

TEST_CASE("a fault of the reader ends the check of what it was reading and stands beside the rest",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-fault");
    folder.file("addon.json", manifestWith(both()))
        .file("shared/a.json", kSoundDefinition)
        .file("shared/b.json", kUnknownName)
        .file("shared/c.json", "{");
    game::AddonKindCheckComposite subject;
    test::RecordingKindProxy checks(subject);
    checks.beforeEachEntry([] { throw 7; });
    CHECK(refusedFor(checked(folder, GameTablesFactory::create(checks))) ==
          Lines{"walk:0:0 intake.internal stage=S3"});

    const HostileFolderBuilder outside("check-fault-outside");
    REQUIRE(folder.linkedFolder("local", outside.path()));
    CHECK(refusedFor(checked(folder, GameTablesFactory::create(checks))) ==
          Lines{"walk/local:0:0 pack.link path=local", "walk:0:0 intake.internal stage=S3"});
}

TEST_CASE("the checks of the kinds hear of a new package before its definitions are checked",
          "[addons][packing]") {
    HostileFolderBuilder folder("check-begin");
    folder.file("addon.json", manifestWith(both()))
        .file("shared/a.json", kUnknownName)
        .file("shared/b.json", kSoundDefinition);
    game::AddonKindCheckComposite subject;
    test::RecordingKindProxy checks(subject);
    Lines calls;
    checks.beforeEachPackage([&] { calls.emplace_back("package"); }).beforeEachDefinition([&] {
        calls.push_back(std::format("entry {}", checks.definitions().back().entry));
    });
    CHECK(checked(folder, GameTablesFactory::create(checks)).findings.size() == 1);
    CHECK(calls == Lines{"package", "entry 1", "entry 0"});
}
