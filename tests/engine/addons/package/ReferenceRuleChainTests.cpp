#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

constexpr std::string_view kBefore = R"({"ref":")";
constexpr std::array<std::string_view, 2> kExpansions{"dc", "n64"};
constexpr std::array<std::string_view, 1> kBaseAlone{"base"};
constexpr std::array<std::string_view, 2> kBaseAndN64{"base", "n64"};
constexpr std::array kScopes{PaletteScopeRow{.source = "base", .scope = "enemies"},
                             PaletteScopeRow{.source = "base", .scope = "a/b-c/2_d/e"},
                             PaletteScopeRow{.source = "n64", .scope = "enemies"}};

struct Declared {
    bool dc = false;
    bool n64 = false;
};

struct Judged {
    std::string parts;
    std::optional<ReferenceFault> fault;

    bool operator==(const Judged& other) const = default;
};

ReferenceSources sourcesWith(const Declared& declared) {
    return ReferenceSources{.expansions = kExpansions, .declared = {declared.dc, declared.n64}};
}

std::string documentWith(std::string_view text) {
    return std::string(kBefore) + std::string(text) + "\"}";
}

JsonText placeOf(std::string_view text) {
    return JsonText{.place = static_cast<u32>(kBefore.size()),
                    .length = static_cast<u32>(text.size()),
                    .characters = static_cast<u16>(text.size())};
}

Judged levelKey(std::string_view text, std::span<const std::string_view> allowed = kBaseAlone,
                const Declared& declared = {}) {
    const std::string document = documentWith(text);
    const std::vector<u8> bytes(document.begin(), document.end());
    const LevelKeyRuling ruling =
        judgeLevelKey(CheckedBytesProxy(bytes), placeOf(text), allowed, sourcesWith(declared));
    const ManifestBytes characters(bytes);
    return Judged{.parts = characters.characters(ruling.key.source) + " " +
                           characters.characters(ruling.key.level),
                  .fault = ruling.fault};
}

Judged reference(std::string_view text, const Declared& declared = {}) {
    const std::string document = documentWith(text);
    const std::vector<u8> bytes(document.begin(), document.end());
    const PaletteReferenceRuling ruling = judgePaletteReference(
        CheckedBytesProxy(bytes), placeOf(text), kScopes, sourcesWith(declared));
    const ManifestBytes characters(bytes);
    return Judged{.parts = characters.characters(ruling.reference.source) + " " +
                           characters.characters(ruling.reference.scope) + " " +
                           characters.characters(ruling.reference.object),
                  .fault = ruling.fault};
}

std::optional<ReferenceFault> misspelt(usize at) {
    return ReferenceFault{.rule = ReferenceRule::Spelling, .at = at};
}

struct Misspelling {
    std::string text;
    usize at = 0;
};

const std::vector<Misspelling>& misspeltSources() {
    static const std::vector<Misspelling> kTexts{
        {"", 0},           {"snes:G1", 0},    {":G1", 0},      {"Base:G1", 0},
        {"bas", 3},        {"base", 4},       {"bass:G1", 3},  {"basement:G1", 4},
        {"n64", 3},        {"n6:G1", 2},      {"dcx:G1", 2},   {"d", 1},
        {R"(\\base:)", 0}, {R"(ba\"se:)", 2}, {"base :G1", 4}, {"self:G1", 0},
    };
    return kTexts;
}

} // namespace

TEST_CASE("a level key gives its source and its level", "[addons][package]") {
    CHECK(levelKey("base:G1") == Judged{.parts = "base G1", .fault = std::nullopt});
    CHECK(levelKey("base:A") == Judged{.parts = "base A", .fault = std::nullopt});
    const std::string longest = "AZ_09" + std::string(11, 'A');
    CHECK(levelKey("base:" + longest) == Judged{.parts = "base " + longest, .fault = std::nullopt});
    CHECK(levelKey("base:" + longest + "A") == Judged{.parts = " ", .fault = misspelt(5 + 16)});
}

TEST_CASE("a misspelt level key is told by the first character that breaks it",
          "[addons][package]") {
    for (const Misspelling& misspelling : misspeltSources()) {
        CAPTURE(misspelling.text);
        CHECK(levelKey(misspelling.text).fault == misspelt(misspelling.at));
    }
    for (const Misspelling& misspelling : std::vector<Misspelling>{{"base:", 5},
                                                                   {"base:g1", 5},
                                                                   {"base:G1#", 7},
                                                                   {"base:G1:A", 7},
                                                                   {"base:G-1", 6},
                                                                   {"base:G 1", 6},
                                                                   {R"(base:G\")", 6}}) {
        CAPTURE(misspelling.text);
        CHECK(levelKey(misspelling.text).fault == misspelt(misspelling.at));
    }
}

TEST_CASE("a level key is judged by its spelling, then its source, then the declared expansions",
          "[addons][package]") {
    const std::optional<ReferenceFault> otherSource{{.rule = ReferenceRule::Source}};
    const std::optional<ReferenceFault> undeclared{{.rule = ReferenceRule::Expansion}};
    CHECK(levelKey("xx:G1", kBaseAndN64).fault == misspelt(0));
    CHECK(levelKey("dc:g1", kBaseAndN64).fault == misspelt(3));
    CHECK(levelKey("dc:G1", kBaseAndN64).fault == otherSource);
    CHECK(levelKey("dc:G1", kBaseAndN64, Declared{.dc = true}).fault == otherSource);
    CHECK(levelKey("n64:G1", kBaseAlone, Declared{.n64 = true}).fault == otherSource);
    CHECK(levelKey("n64:G1", kBaseAndN64) == Judged{.parts = "n64 G1", .fault = undeclared});
    CHECK(levelKey("n64:G1", kBaseAndN64, Declared{.dc = true}).fault == undeclared);
    CHECK(levelKey("n64:G1", kBaseAndN64, Declared{.n64 = true}) ==
          Judged{.parts = "n64 G1", .fault = std::nullopt});
    CHECK(levelKey("base:G1", kBaseAndN64).fault == std::nullopt);
}

TEST_CASE("a palette reference gives its source, its scope and its object", "[addons][package]") {
    CHECK(reference("base:enemies#GRU") ==
          Judged{.parts = "base enemies GRU", .fault = std::nullopt});
    CHECK(reference("base:a/b-c/2_d/e#A_9") ==
          Judged{.parts = "base a/b-c/2_d/e A_9", .fault = std::nullopt});
    const std::string longest(32, 'A');
    CHECK(reference("base:enemies#" + longest) ==
          Judged{.parts = "base enemies " + longest, .fault = std::nullopt});
    CHECK(reference("base:enemies#" + longest + "A").fault == misspelt(13 + 32));
}

TEST_CASE("a misspelt palette reference is told by the first character that breaks it",
          "[addons][package]") {
    for (const Misspelling& misspelling : misspeltSources()) {
        CAPTURE(misspelling.text);
        CHECK(reference(misspelling.text).fault == misspelt(misspelling.at));
    }
    for (const Misspelling& misspelling : std::vector<Misspelling>{{"base:", 5},
                                                                   {"base:#GRU", 5},
                                                                   {"base:enemies", 12},
                                                                   {"base:../x#Y", 5},
                                                                   {"base:a/../x#Y", 7},
                                                                   {"base:/a#Y", 5},
                                                                   {"base:a//b#Y", 7},
                                                                   {"base:a/#Y", 7},
                                                                   {"base:-a#Y", 5},
                                                                   {"base:_a#Y", 5},
                                                                   {"base:Enemies#Y", 5},
                                                                   {"base:ene mies#Y", 8},
                                                                   {R"(base:a\\b#Y)", 6},
                                                                   {"base:a/b/c/d/e#Y", 12},
                                                                   {"base:enemies#", 13},
                                                                   {"base:enemies#gru", 13},
                                                                   {"base:enemies#GRU#", 16},
                                                                   {"base:enemies#GR U", 15},
                                                                   {"base:enemies#GR-U", 15}}) {
        CAPTURE(misspelling.text);
        CHECK(reference(misspelling.text).fault == misspelt(misspelling.at));
    }
}

TEST_CASE("the scope of a palette reference has at most 48 characters", "[addons][package]") {
    const std::string scope(48, 'a');
    CHECK(reference("base:" + scope + "#Y").fault ==
          ReferenceFault{.rule = ReferenceRule::Source, .at = 5});
    CHECK(reference("base:" + scope + "a#Y").fault == misspelt(5 + 48));
    CHECK(reference("base:" + scope + "/#Y").fault == misspelt(5 + 48));
}

TEST_CASE("a palette reference names a source and a scope of its kind", "[addons][package]") {
    const auto otherSource = [](usize at) {
        return std::optional{ReferenceFault{.rule = ReferenceRule::Source, .at = at}};
    };
    CHECK(reference("dc:enemies#GRU").fault == otherSource(0));
    CHECK(reference("dc:enemies#GRU", Declared{.dc = true}).fault == otherSource(0));
    CHECK(reference("base:items#GRU").fault == otherSource(5));
    CHECK(reference("base:enemies/x#GRU").fault == otherSource(5));
    CHECK(reference("n64:items#GRU").fault == otherSource(4));
    CHECK(reference("n64:a/b-c/2_d/e#GRU", Declared{.n64 = true}).fault == otherSource(4));
}

TEST_CASE("a palette reference into an expansion asks for its declaration", "[addons][package]") {
    const std::optional<ReferenceFault> undeclared{{.rule = ReferenceRule::Expansion}};
    CHECK(reference("n64:enemies#GRU") == Judged{.parts = "n64 enemies GRU", .fault = undeclared});
    CHECK(reference("n64:enemies#GRU", Declared{.dc = true}).fault == undeclared);
    CHECK(reference("n64:enemies#GRU", Declared{.n64 = true}).fault == std::nullopt);
}
