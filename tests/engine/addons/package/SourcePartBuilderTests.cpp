#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using test::ToldRefusalAdapter;
using Lines = std::vector<std::string>;

class ListedNames {
public:
    explicit ListedNames(std::string_view text)
        : m_bytes(text.begin(), text.end()),
          m_shape(JsonShapeDecorator::overSourceText(CheckedBytesProxy(m_bytes))),
          m_parts(CheckedBytesProxy(m_bytes)) {
        m_shape.beginRecord(JsonRecordShape{.rows = kRows});
        m_shape.nextMember();
        m_shape.beginList();
        const usize list = m_shape.depth();
        while (m_shape.nextElement()) {
            if (const std::optional<JsonText> name = m_shape.readString()) {
                indexes.push_back(m_parts.take(m_shape, *name, *name));
            }
            m_shape.passOver(list);
        }
        m_parts.noteNamesOfTheText();
        findings = m_shape.takeFindings();
        table = m_parts.table();
        m_parts.give(manifest);
    }

    std::vector<std::optional<usize>> indexes;
    SourceFindings findings;
    PackagePartTable table;
    SourceManifest manifest;

private:
    static constexpr std::array kRows{JsonKeyRow{.key = "l"}};

    std::vector<u8> m_bytes;
    JsonShapeDecorator m_shape;
    SourcePartBuilder m_parts;
};

} // namespace

TEST_CASE("the parts of a folder are numbered as its manifest names them, after the manifest",
          "[addons][package]") {
    const ListedNames names(R"({"l":["shared/b.json","local/a.png","shared/b.json"]})");
    CHECK(names.indexes == std::vector<std::optional<usize>>{1, 2, 1});
    REQUIRE(names.table.parts.size() == 3);
    CHECK(names.table.parts.at(0).name == kManifestPartName);
    CHECK(names.table.parts.at(1).folder == PartFolder::Shared);
    CHECK(names.table.parts.at(2).folder == PartFolder::Local);
    REQUIRE(names.manifest.parts.size() == 3);
    CHECK(names.manifest.parts.at(0) == SourcePart{.name = std::string(kManifestPartName)});
    CHECK(names.manifest.parts.at(2).name == "local/a.png");
    CHECK(names.manifest.parts.at(2).entry == "local/a.png");
    CHECK(names.manifest.parts.at(2).place == 22);
    CHECK(names.manifest.parts.at(2).position.rank == SourceRank{1, 2});
}

TEST_CASE("a name that no part can have is refused, and the strings beside it are noted",
          "[addons][package]") {
    const ListedNames names(
        R"({"l":["a.json",["shared/x.json",{"k":"local/y.png"},"z","A/b.c"]]})");
    CHECK(names.indexes == std::vector<std::optional<usize>>{std::nullopt});
    CHECK(ToldRefusalAdapter::told(names.findings.refusals) ==
          Lines{"name.root@7", "json.type@15 'l' string"});
    CHECK(names.manifest.alsoNamed == Lines{"shared/x.json", "local/y.png"});
    CHECK(names.manifest.parts.size() == 1);
}

TEST_CASE("no more names are noted than a folder can hold files", "[addons][package]") {
    std::string text = R"({"l":[1)";
    for (usize index = 0; index <= PackageLimits::kMostFolderEntries; ++index) {
        text += R"(,"local/)" + std::to_string(index) + R"(.png")";
    }
    const ListedNames names(text + "]}");
    REQUIRE(names.manifest.alsoNamed.size() == PackageLimits::kMostFolderEntries);
    CHECK(names.manifest.alsoNamed.front() == "local/0.png");
    CHECK(names.manifest.alsoNamed.back() == "local/4095.png");
}

TEST_CASE("a manifest of an author promises that each level names one of its parts",
          "[addons][package]") {
    const std::string text =
        R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
        R"("uses":[],"provides":[{"kind":"specimen-map","name":"m","levels":)"
        R"({"base:G1":"shared/a.json"}}]})";
    SourceManifest manifest =
        test::BuiltManifestFacade::readSource(
            text, test::ManifestTables{.levels = test::SpecimenCatalogFactory::levels(),
                                       .kinds = test::SpecimenCatalogFactory::catalog()})
            .source;
    CHECK(manifest.keepsItsLimits());
    manifest.parts.resize(1);
    CHECK_FALSE(manifest.keepsItsLimits());
    manifest.parts.resize(PackageLimits::kMostParts + 1);
    CHECK_FALSE(manifest.keepsItsLimits());
    manifest.parts.resize(PackageLimits::kMostParts);
    CHECK(manifest.keepsItsLimits());
    manifest.manifest.providedCount = 0;
    CHECK_FALSE(manifest.keepsItsLimits());
}
