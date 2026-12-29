#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <share.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RecordingKindProxy.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::HostileFolderBuilder;
using test::ManifestTables;

namespace {

using Lines = std::vector<std::string>;

constexpr std::string_view kWalkManifest =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";
constexpr std::string_view kWalkId =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr std::string_view kShuffledManifest =
    "{\n"
    "  \"settings\": [\n"
    "    { \"default\": 2, \"max\": 4, \"min\": 1, \"label\": \"Crowd\",\n"
    "      \"type\": \"integer\", \"scope\": \"room\", \"name\": \"crowd\" }\n"
    "  ],\n"
    "  \"palette\": [ { \"ref\": \"base:enemies#GRU\", \"kind\": \"enemy\", \"name\": \"walker\" } "
    "],\n"
    "  \"provides\": [\n"
    "    { \"list\": \"shared/stages.json\", \"name\": \"walkers\", \"kind\": \"stage-list\" }\n"
    "  ],\n"
    "  \"expansions\": [],\n"
    "  \"uses\": [],\n"
    "  \"license\": \"CC0-1.0\", \"summary\": \"A few walkers after two minutes.\",\n"
    "  \"author\": \"Sample Author\", \"title\": \"Evening Walk\",\n"
    "  \"draft\": 1, \"api\": 1, \"version\": [1, 0, 0], \"id\": \"evening-walk\",\n"
    "  \"format\": 1\n"
    "}\n";
constexpr std::string_view kShuffledWalk =
    "{\n"
    "  \"levels\": { \"base:G1\": [\n"
    "    { \"point\": [10.0, 0, -4.50], \"count\": 3, \"what\": \"walker\",\n"
    "      \"after\": 120.000, \"id\": \"first\" }\n"
    "  ] },\n"
    "  \"format\": 1\n"
    "}\n";
constexpr std::string_view kTwoLists =
    R"({"format":1,"id":"two","version":[1,0,0],"api":1,"draft":1,"title":"Two","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"late","list":"shared/b.json"},)"
    R"({"kind":"stage-list","name":"early","list":"shared/a.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"death","kind":"enemy","ref":"base:enemies#DEATH"}]})";

std::string presetManifest(std::string_view id, std::string_view title, bool autoAim) {
    return std::format(R"({{"format":1,"id":"{}","version":[1,0,0],"api":1,"draft":1,)"
                       R"("title":"{}","uses":[],"provides":[{{"kind":"room-preset",)"
                       R"("name":"rules","auto-aim":{}}}]}})",
                       id, title, autoAim);
}

std::string replaced(std::string_view text, std::string_view part, std::string_view with) {
    std::string result(text);
    for (usize at = result.find(part); at != std::string::npos;
         at = result.find(part, at + with.size())) {
        result.replace(at, part.size(), with);
    }
    return result;
}

std::string padded(std::string_view text, usize bytes) {
    std::string result(text);
    result.resize(bytes, ' ');
    return result;
}

FolderPackResult packed(const HostileFolderBuilder& folder, const ManifestTables& tables,
                        u64 mostFileBytes = PackageLimits::kMostImportedBytes) {
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    return FolderPackFacade::pack({.folder = folder.path(),
                                   .folderPath = "walk",
                                   .mostFileBytes = mostFileBytes,
                                   .tables = BuiltManifestFacade::intakeTables(tables, kinds)});
}

FolderPackResult packed(const HostileFolderBuilder& folder,
                        u64 mostFileBytes = PackageLimits::kMostImportedBytes) {
    return packed(folder, GameTablesFactory::create(), mostFileBytes);
}

std::string idOf(const FolderPackResult& result) {
    std::string text;
    if (result.accepted) {
        for (const u8 byte : result.accepted->identity.id.bytes) {
            text += std::format("{:02x}", byte);
        }
    }
    return text;
}

std::string shown(const RefusalValue& value) {
    switch (value.form) {
    case RefusalValueForm::Integer: return std::to_string(value.integer);
    case RefusalValueForm::Word: return std::string(AddonCodeFlyweight::spelling(value.word));
    default: return value.text;
    }
}

std::string told(const Finding& finding) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    std::string line = finding.path + (finding.part.empty() ? "" : "!" + finding.part);
    line += std::format(":{}:{} {}", finding.place.line, finding.place.column, row.spelling);
    for (usize index = 0; index < row.valueCount; ++index) {
        const RefusalValue& value = finding.values.at(index);
        if (value.form != RefusalValueForm::Absent) {
            line += std::format(" {}={}", row.valueSlots.at(index).name, shown(value));
        }
    }
    return line;
}

Lines refusedFor(const FolderPackResult& result) {
    CHECK(result.accepted == nullptr);
    CHECK(result.image.empty());
    Lines lines;
    for (const Finding& finding : result.findings) {
        lines.push_back(told(finding));
    }
    return lines;
}

void writeWalk(HostileFolderBuilder& folder) {
    folder.file("addon.json", kWalkManifest).file("shared/stages.json", test::kWalkDefinition);
}

std::string columnOf(std::string_view text, std::string_view part) {
    return std::to_string(text.find(part) + 1);
}

std::string definitionWith(std::string_view what) {
    return std::format(R"({{"format":1,"levels":{{"base:G1":[{{"id":"a",{},"point":[0,0,0]}}]}}}})",
                       what);
}

std::string longName(usize index) {
    return std::format("{}{}", std::string(28, 'n'), 1'000 + index);
}

std::string presetEntry(std::string_view name) {
    return std::format(R"({{"kind":"room-preset","name":"{}","difficulty":"normal",)"
                       R"("camera":"shared","friendly-fire":"normal","auto-melee":false,)"
                       R"("auto-activate":false,"expanded-shop":false,"auto-aim":false}})",
                       name);
}

std::string largeManifest(std::string_view lastEntry, usize paletteEntries = 64,
                          std::string_view summary = "A") {
    const std::string quotes = replaced(std::string(48, 'q'), "q", R"(\")");
    std::string provides;
    std::string palette;
    for (usize index = 0; index < 64; ++index) {
        provides += index < 63 ? presetEntry(longName(index)) + "," : std::string(lastEntry);
    }
    for (usize index = 0; index < paletteEntries; ++index) {
        palette += std::format(R"({}{{"name":"{}","kind":"enemy","ref":"base:enemies#{}",)"
                               R"("lender":"base:{}"}})",
                               index == 0 ? "" : ",", longName(index), std::string(32, 'O'),
                               std::string(16, 'L'));
    }
    std::string choices;
    for (usize index = 0; index < 16; ++index) {
        choices += std::format(R"({}"{}")", index == 0 ? "" : ",", longName(index));
    }
    std::string settings;
    for (usize index = 0; index < 16; ++index) {
        settings += std::format(R"({}{{"name":"{}","scope":"{}","type":"choice","label":"{}",)"
                                R"("choices":[{}],"default":"{}"}})",
                                index == 0 ? "" : ",", longName(index),
                                index < 8 ? "room" : "player", quotes, choices, longName(0));
    }
    return std::format(
        R"({{"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A",)"
        R"("summary":"{}","uses":[],"provides":[{}],"palette":[{}],"settings":[{}]}})",
        summary, provides, palette, settings);
}

class ClosedFile {
public:
    explicit ClosedFile(const std::filesystem::path& path) : m_path(path) {
#ifdef _WIN32
        m_file.reset(_wfsopen(path.c_str(), L"rb", _SH_DENYRW));
        REQUIRE(m_file != nullptr);
#else
        std::filesystem::permissions(m_path, std::filesystem::perms::none);
#endif
    }
    ~ClosedFile() {
        std::error_code ignored;
        std::filesystem::permissions(m_path, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(ClosedFile);

private:
    struct FileCloser {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };

    std::filesystem::path m_path;
    std::unique_ptr<std::FILE, FileCloser> m_file;
};

PackageKindCatalog gameKindsWithCap(u32 mostDefinitionBytes) {
    static std::array<PartRoleRow, 1> roles;
    roles = {PartRoleRow{.role = PartRole::Definition,
                         .suffix = ".json",
                         .firstLevel = 1,
                         .cap = mostDefinitionBytes}};
    const PackageKindCatalog game = game::AddonKindCatalogFactory::create();
    PackageKindCatalog kinds(game.highestLevel(), roles, game.paletteKinds());
    for (const PackageKind& kind : game.all()) {
        REQUIRE(kinds.add(kind));
    }
    return kinds;
}

} // namespace

TEST_CASE("the four sample folders pack to their pinned sizes and ids", "[addons][packing]") {
    struct Sample {
        std::string manifest;
        bool hasStages = false;
        usize bytes = 0;
        std::string_view id;
    };
    const std::vector<Sample> samples{
        {std::string(kWalkManifest), true, 609, kWalkId},
        {replaced(kWalkManifest, "[1,0,0]", "[1,1,0]"), true, 609,
         "55664237cfefb2ca440745aa390757a2b8ad2b39619469a14074b49189dd2aa2"},
        {presetManifest("lantern-room", "Lantern Room", true), false, 199,
         "8276b6fb3ffed2658ee5f919564c9727531058c83cdee494ff5ae734a15c260d"},
        {presetManifest("quiet-room", "Quiet Room", false), false, 196,
         "b9df2a471702c08085f2dac7ca661f9103aecfa8791dbf90a40bab264040951c"},
    };
    STATIC_CHECK(FolderPackFacade::kPackRevision == 1);
    for (const Sample& sample : samples) {
        HostileFolderBuilder folder("pack-sample");
        folder.file("addon.json", sample.manifest);
        if (sample.hasStages) {
            folder.file("shared/stages.json", test::kWalkDefinition);
        }
        const FolderPackResult result = packed(folder);
        CHECK(result.findings.empty());
        CHECK(result.image.size() == sample.bytes);
        CHECK(idOf(result) == sample.id);
    }
}

TEST_CASE("a folder packs to the same bytes whatever its order, its layout and its line ends",
          "[addons][packing]") {
    HostileFolderBuilder plain("pack-plain");
    writeWalk(plain);
    const std::vector<u8> image = packed(plain).image;
    REQUIRE(image == test::HostilePackageBuilder()
                         .part("addon.json", kWalkManifest)
                         .part("shared/stages.json", test::kWalkDefinition)
                         .build()
                         .bytes);
    CHECK(packed(plain).image == image);

    HostileFolderBuilder otherOrder("pack-other-order");
    otherOrder.file("shared/stages.json", test::kWalkDefinition).file("addon.json", kWalkManifest);
    CHECK(packed(otherOrder).image == image);

    HostileFolderBuilder shuffled("pack-shuffled");
    shuffled.file("addon.json", kShuffledManifest).file("shared/stages.json", kShuffledWalk);
    CHECK(packed(shuffled).image == image);

    HostileFolderBuilder otherLineEnds("pack-line-ends");
    otherLineEnds.file("addon.json", replaced(kShuffledManifest, "\n", "\r\n"))
        .file("shared/stages.json", replaced(kShuffledWalk, "\n", "\r\n"));
    CHECK(packed(otherLineEnds).image == image);

    HostileFolderBuilder withNotes("pack-notes");
    writeWalk(withNotes);
    withNotes.file("README.md", "mine").file(".gdl/state.json", "{");
    CHECK(packed(withNotes).image == image);
}

TEST_CASE("the parts of a package are packed in the order of their names", "[addons][packing]") {
    const std::string early = definitionWith(R"("what":"walker")");
    const std::string late = definitionWith(R"("what":"death")");
    HostileFolderBuilder folder("pack-two");
    folder.file("addon.json", kTwoLists).file("shared/a.json", early).file("shared/b.json", late);
    game::AddonKindCheckComposite checks;
    const FolderPackResult result = packed(folder, GameTablesFactory::create(checks));
    CHECK(result.findings.empty());
    CHECK(result.image == test::HostilePackageBuilder()
                              .part("addon.json", kTwoLists)
                              .part("shared/a.json", early)
                              .part("shared/b.json", late)
                              .build()
                              .bytes);
    REQUIRE(result.accepted != nullptr);
    CHECK(result.accepted->definitions.size() == 2);
}

TEST_CASE("the checks of the kinds hear of a new package before its definitions",
          "[addons][packing]") {
    HostileFolderBuilder folder("pack-begin");
    folder.file("addon.json", kTwoLists)
        .file("shared/a.json", definitionWith(R"("what":"walker")"))
        .file("shared/b.json", definitionWith(R"("what":"walker")"));
    game::AddonKindCheckComposite subject;
    test::RecordingKindProxy checks(subject);
    Lines calls;
    checks.beforeEachPackage([&] { calls.emplace_back("package"); }).beforeEachDefinition([&] {
        calls.push_back(std::format("entry {}", checks.definitions().back().entry));
    });
    CHECK(packed(folder, GameTablesFactory::create(checks)).accepted != nullptr);
    CHECK(calls == Lines{"package", "entry 1", "entry 0", "package", "entry 1", "entry 0"});
}

TEST_CASE("a folder whose listing has a finding is not read", "[addons][packing]") {
    const HostileFolderBuilder empty("pack-empty");
    CHECK(refusedFor(packed(empty)) == Lines{"walk:0:0 pack.no-manifest"});

    const HostileFolderBuilder outside("pack-outside");
    HostileFolderBuilder linked("pack-linked");
    linked.file("addon.json", "{");
    REQUIRE(linked.linkedFolder("shared", outside.path()));
    CHECK(refusedFor(packed(linked)) == Lines{"walk/shared:0:0 pack.link path=shared"});
}

TEST_CASE("each error of a manifest is told with its line and column", "[addons][packing]") {
    HostileFolderBuilder folder("pack-manifest");
    folder
        .file("addon.json", replaced(replaced(kShuffledManifest, "[1, 0, 0]", "[1, 0]"),
                                     "base:enemies#GRU", "base:enemy#GRU"))
        .file("shared/stages.json", "{");
    CHECK(refusedFor(packed(folder)) == Lines{"walk/addon.json:14:36 manifest.version key=version",
                                              "walk/addon.json:6:25 palette.ref name=walker at=5"});

    folder.file("addon.json", "\xEF\xBB\xBF{}");
    CHECK(refusedFor(packed(folder)) ==
          Lines{"walk/addon.json:1:1 pack.text path=addon.json offset=0 reason=mark"});
}

TEST_CASE("a source is compared with its bound before it is read", "[addons][packing]") {
    HostileFolderBuilder folder("pack-bounds");
    writeWalk(folder);
    folder.file("addon.json", padded(kWalkManifest, PackageLimits::kMostManifestSourceBytes));
    CHECK(idOf(packed(folder)) == kWalkId);
    folder.file("addon.json", padded(kWalkManifest, PackageLimits::kMostManifestSourceBytes + 1));
    CHECK(refusedFor(packed(folder)) ==
          Lines{"walk/addon.json:0:0 pack.source-size path=addon.json size=131073 limit=131072"});

    writeWalk(folder);
    folder.file("shared/stages.json",
                padded(test::kWalkDefinition, PackageLimits::kMostDefinitionSourceBytes));
    CHECK(idOf(packed(folder)) == kWalkId);
    folder.file("shared/stages.json",
                padded(test::kWalkDefinition, PackageLimits::kMostDefinitionSourceBytes + 1));
    const ManifestTables tables = GameTablesFactory::create();
    test::AllocationLedgerObserver ledger;
    const FolderPackResult tooLarge = packed(folder, tables);
    const test::AllocationAccount account = ledger.finish();
    CHECK(refusedFor(tooLarge) == Lines{"walk/shared/stages.json:0:0 pack.source-size "
                                        "path=shared/stages.json size=4194305 limit=4194304"});
    CHECK(account.largestRequest < PackageLimits::kMostDefinitionSourceBytes);
}

TEST_CASE("a source that cannot be opened is told with the number of the system",
          "[addons][packing]") {
    constexpr s64 kNoPermission = 13;
    HostileFolderBuilder folder("pack-closed");
    writeWalk(folder);
    for (const std::string_view name : {"addon.json", "shared/stages.json"}) {
        const ClosedFile closed(folder.path() / name);
        CHECK(refusedFor(packed(folder)) ==
              Lines{std::format("walk/{}:0:0 file.unreadable os={}", name, kNoPermission)});
    }
    CHECK(idOf(packed(folder)) == kWalkId);
}

TEST_CASE("each part of the manifest is matched before a definition is read", "[addons][packing]") {
    HostileFolderBuilder folder("pack-parts");
    folder.file("addon.json", kTwoLists)
        .file("shared/A.json", "{")
        .file("shared/forgotten.json", "{")
        .file("notes.txt", "mine");
    CHECK(refusedFor(packed(folder)) ==
          Lines{"walk/addon.json:1:" + columnOf(kTwoLists, R"("shared/b.json")") +
                    " manifest.part-missing in=late name=shared/b.json",
                "walk/shared/A.json:0:0 pack.name-case path=shared/A.json",
                "walk/shared/forgotten.json:0:0 pack.unnamed-file path=shared/forgotten.json"});
}

TEST_CASE("every error of every definition is told in the order of the package",
          "[addons][packing]") {
    const std::string early = definitionWith(R"("what":"death","tier":2,"count":21)");
    const std::string late = definitionWith(R"("what":"ghost","count":0)");
    HostileFolderBuilder folder("pack-definitions");
    folder.file("addon.json", kTwoLists).file("shared/a.json", early).file("shared/b.json", late);
    const auto fieldLine = [](std::string_view file, std::string_view text, std::string_view value,
                              std::string_view key, std::string_view reason) {
        const usize at = text.find(value);
        return std::format("walk/shared/{}:1:{} definition.field offset={} key={} reason={}", file,
                           at + 1, at, key, reason);
    };
    CHECK(refusedFor(packed(folder)) ==
          Lines{fieldLine("a.json", early, R"(2,"count")", "tier", "death-tier"),
                fieldLine("a.json", early, "21", "count", "range"),
                fieldLine("b.json", late, R"(0,"point")", "count", "range"),
                std::format("walk/shared/b.json:1:{} definition.palette name=ghost",
                            columnOf(late, R"("ghost")"))});
}

TEST_CASE("the size of a definition is judged on its canonical text", "[addons][packing]") {
    HostileFolderBuilder folder("pack-size");
    folder.file("addon.json", kWalkManifest).file("shared/stages.json", kShuffledWalk);
    const u32 bytes = static_cast<u32>(test::kWalkDefinition.size());
    REQUIRE(kShuffledWalk.size() > bytes);
    ManifestTables tables = GameTablesFactory::create();
    tables.kinds = gameKindsWithCap(bytes);
    CHECK(idOf(packed(folder, tables)) == kWalkId);
    tables.kinds = gameKindsWithCap(bytes - 1);
    CHECK(refusedFor(packed(folder, tables)) ==
          Lines{std::format("walk/addon.json:1:{} manifest.part-size part=shared/stages.json "
                            "size={} limit={}",
                            columnOf(kWalkManifest, R"("shared/stages.json")"), bytes, bytes - 1)});
}

TEST_CASE("packing ends as soon as the package grows above its limit", "[addons][packing]") {
    HostileFolderBuilder walk("pack-limit");
    writeWalk(walk);
    CHECK(idOf(packed(walk, 609)) == kWalkId);
    CHECK(refusedFor(packed(walk, 608)) == Lines{"walk:0:0 file.too-large size=609 limit=608"});

    const std::string early = definitionWith(R"("what":"walker")");
    HostileFolderBuilder two("pack-limit-two");
    two.file("addon.json", kTwoLists).file("shared/a.json", early).file("shared/b.json", "{");
    const usize bytes = kTwoLists.size() + early.size();
    CHECK(refusedFor(packed(two, bytes - 1)) ==
          Lines{std::format("walk:0:0 file.too-large size={} limit={}", bytes, bytes - 1)});
    CHECK(refusedFor(packed(two, bytes)) == Lines{"walk/shared/b.json:1:2 json.truncated"});
}

TEST_CASE("a manifest is too large by its canonical text", "[addons][packing]") {
    const std::string manifest = largeManifest(presetEntry(longName(63)));
    REQUIRE(manifest.size() > PackageLimits::kMostManifestBytes);
    HostileFolderBuilder folder("pack-large-manifest");
    folder.file("addon.json", manifest + "\n");
    CHECK(refusedFor(packed(folder)) ==
          Lines{std::format("walk/addon.json:0:0 manifest.too-large size={}", manifest.size())});
}

TEST_CASE("a manifest of exactly its bound is packed", "[addons][packing]") {
    constexpr usize kPaletteEntries = 43;
    const std::string preset = presetEntry(longName(63));
    const usize shortest = largeManifest(preset, kPaletteEntries, "").size();
    REQUIRE(shortest < PackageLimits::kMostManifestBytes);
    const std::string filler(PackageLimits::kMostManifestBytes - shortest, 's');
    HostileFolderBuilder folder("pack-manifest-bound");
    folder.file("addon.json", largeManifest(preset, kPaletteEntries, filler));
    CHECK(packed(folder).findings.empty());
    folder.file("addon.json", largeManifest(preset, kPaletteEntries, filler + "s"));
    CHECK(refusedFor(packed(folder)) == Lines{"walk/addon.json:0:0 manifest.too-large size=32769"});
}

TEST_CASE("a manifest that is too large is told before the errors of the definitions",
          "[addons][packing]") {
    const std::string manifest =
        largeManifest(R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})");
    REQUIRE(manifest.size() > PackageLimits::kMostManifestBytes);
    const std::string stages = definitionWith(std::format(R"("what":"{}","count":0)", longName(0)));
    const usize count = stages.find(R"(0,"point")");
    HostileFolderBuilder folder("pack-large-manifest-definition");
    folder.file("addon.json", manifest).file("shared/stages.json", stages);
    CHECK(refusedFor(packed(folder)) ==
          Lines{std::format("walk/addon.json:0:0 manifest.too-large size={}", manifest.size()),
                std::format("walk/shared/stages.json:1:{} definition.field offset={} key=count "
                            "reason=range",
                            count + 1, count)});
}

TEST_CASE("what only the intake of the whole package can see is told with the package's place",
          "[addons][packing]") {
    constexpr std::string_view kLookWithPalette =
        R"({"format":1,"id":"look","version":[1,0,0],"api":2,"title":"Look","uses":[],)"
        R"("provides":[{"kind":"specimen-look","name":"look","look":"local/look.json"}],)"
        R"("palette":[{"name":"wolf","kind":"specimen-beast","ref":"base:beasts#WOLF"}]})";
    HostileFolderBuilder folder("pack-intake");
    folder.file("addon.json", kLookWithPalette).file("local/look.json", R"({"format":1})");
    CHECK(refusedFor(packed(folder, {.levels = test::SpecimenCatalogFactory::levels(),
                                     .kinds = test::SpecimenCatalogFactory::catalog()})) ==
          Lines{std::format("walk!addon.json:1:{} class.shared-entry key=palette name=wolf",
                            columnOf(kLookWithPalette, R"("wolf")"))});
}

TEST_CASE("a fault of the reader itself ends the packing with its own code", "[addons][packing]") {
    HostileFolderBuilder folder("pack-fault");
    writeWalk(folder);
    game::AddonKindCheckComposite subject;
    test::RecordingKindProxy checks(subject);
    checks.beforeEachEntry([] { throw 7; });
    CHECK(refusedFor(packed(folder, GameTablesFactory::create(checks))) ==
          Lines{"walk:0:0 intake.internal stage=S3"});
}
