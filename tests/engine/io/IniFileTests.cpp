#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <cstdio>
#include <memory>

#include <share.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;

/** What a lookup that finds nothing shows as, which no shared value spells. */
constexpr std::string_view kNothing = "<nothing>";

/** The reading cases and names the launcher's own reader is held to as well. */
Json sharedVectors() {
    const auto path =
        test::dataDirectory().parent_path() / "tests/scripts/data/launcher/launch-ini-vectors.json";
    INFO("the shared cases were looked for at " << paths::utf8(path));
    REQUIRE(std::filesystem::is_regular_file(path));
    return Json::parse(readTextFile(path));
}

/** `text` with its ASCII letters upper-cased, or lower-cased, and every other byte as it is. */
std::string asciiCased(std::string_view text, bool upper) {
    std::string cased(text);
    for (char& c : cased) {
        if (upper && c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        } else if (!upper && c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return cased;
}

/** What a lookup found, or kNothing. */
std::string shown(std::optional<std::string_view> found) {
    return std::string(found.value_or(kNothing));
}

/** Every key `file` gives, by `section.key` in lower case, with its value: the last of a
 * repeated key's. */
std::map<std::string, std::string> keysOf(const IniFile& file) {
    std::map<std::string, std::string> keys;
    for (const IniFile::Entry& entry : file.entries()) {
        keys[asciiCased(entry.section + "." + entry.key, false)] = entry.value;
    }
    return keys;
}

/** Keeps this process from reading the file at a path while it lives: on Windows by holding it
 * open with no sharing, elsewhere by taking every permission from it. The owner's permissions
 * are given back as it goes. */
class ReadDenied {
public:
    explicit ReadDenied(std::filesystem::path path) : m_path(std::move(path)) {
#ifdef _WIN32
        m_holder.reset(_wfsopen(m_path.c_str(), L"rb", _SH_DENYRW));
#else
        std::filesystem::permissions(m_path, std::filesystem::perms::none);
#endif
    }
    ~ReadDenied() {
        std::error_code ignored; // the scratch folder goes at exit either way
        std::filesystem::permissions(m_path, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(ReadDenied);

private:
    std::filesystem::path m_path;
#ifdef _WIN32
    struct FileCloser {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };

    std::unique_ptr<std::FILE, FileCloser> m_holder;
#endif
};

TEST_CASE("the shared launch settings read as the launcher reads them", "[io][ini]") {
    const Json vectors = sharedVectors();
    const auto& names = vectors.at("names");
    const auto updates = names.at("updatesSection").get<std::string>();
    const auto automatic = names.at("automaticKey").get<std::string>();
    const auto& cases = vectors.at("cases");
    REQUIRE_FALSE(cases.empty());
    for (const auto& shared : cases) {
        INFO(shared.at("name").get<std::string>());
        const IniFile file = IniFile::parse(shared.at("text").get<std::string>());
        std::map<std::string, std::string> listed;
        for (const auto& item : shared.at("values").items()) {
            const std::string& name = item.key();
            const auto value = item.value().get<std::string>();
            INFO(name);
            const usize dot = name.find('.');
            REQUIRE(dot != std::string::npos);
            const std::string section = name.substr(0, dot);
            const std::string key = name.substr(dot + 1);
            CHECK(shown(file.value(section, key)) == value);
            CHECK(shown(file.value(asciiCased(section, true), asciiCased(key, true))) == value);
            listed[asciiCased(name, false)] = value;
        }
        CHECK(keysOf(file) == listed);
        CHECK(file.malformedLines() == shared.at("malformed").get<usize>());
        const auto given = file.value(updates, automatic);
        const bool on = given.has_value() && iniBool(*given).value_or(false);
        CHECK(on == shared.at("automatic").get<bool>());
    }
}

TEST_CASE("only true and false are booleans, in any ASCII case", "[io][ini]") {
    constexpr std::array<std::string_view, 4> kTrue{"true", "TRUE", "True", "tRuE"};
    constexpr std::array<std::string_view, 4> kFalse{"false", "FALSE", "False", "fAlSe"};
    constexpr std::array<std::string_view, 15> kNeither{
        "",    "yes",   "no",     "on",     "off",
        "1",   "0",     " true",  "true ",  "\"true\"",
        "tru", "truer", "true\r", "f alse", "\xEF\xBC\xB4rue"};
    for (const std::string_view text : kTrue) {
        INFO(text);
        CHECK(iniBool(text) == std::optional{true});
    }
    for (const std::string_view text : kFalse) {
        INFO(text);
        CHECK(iniBool(text) == std::optional{false});
    }
    for (const std::string_view text : kNeither) {
        INFO(text);
        CHECK_FALSE(iniBool(text).has_value());
    }
}

TEST_CASE("a settings file is read whole within its bound, and nothing else is read", "[io][ini]") {
    const auto dir = test::scratchDirectory("ini-read");
    const auto path = dir / "launch.ini";
    CHECK_FALSE(IniFile::read(path).has_value());
    CHECK_FALSE(IniFile::read(dir / "absent" / "launch.ini").has_value());

    writeTextFile(path, "\xEF\xBB\xBF[Updates]\r\nAutomatic = TRUE\r\n");
    const auto marked = IniFile::read(path);
    REQUIRE(marked.has_value());
    CHECK(shown(marked->value("updates", "automatic")) == "TRUE");
    CHECK(marked->malformedLines() == 0);

    std::string full = "[updates]\nautomatic = true\n;";
    full.append(IniFile::kMaxBytes - full.size(), 'x');
    REQUIRE(full.size() == IniFile::kMaxBytes);
    writeTextFile(path, full);
    const auto atBound = IniFile::read(path);
    REQUIRE(atBound.has_value());
    CHECK(shown(atBound->value("updates", "automatic")) == "true");
    CHECK(atBound->malformedLines() == 0);
    writeTextFile(path, full + "x");
    CHECK_FALSE(IniFile::read(path).has_value());

    std::filesystem::remove(path);
    std::filesystem::create_directory(path);
    CHECK_FALSE(IniFile::read(path).has_value());
}

TEST_CASE("the bound is the one the launcher holds its settings to", "[io][ini]") {
    const Json vectors = sharedVectors();
    CHECK(IniFile::kMaxBytes == vectors.at("limits").at("maxBytes").get<usize>());
}

TEST_CASE("names compare ignoring ASCII case alone", "[io][ini]") {
    CHECK(equalsIgnoringAsciiCase("GauntletDarkLegacy-Launcher.exe",
                                  "gauntletdarklegacy-launcher.EXE"));
    CHECK(equalsIgnoringAsciiCase("", ""));
    CHECK_FALSE(equalsIgnoringAsciiCase("launcher", "launcher "));
    CHECK_FALSE(equalsIgnoringAsciiCase("launcher", "launche"));
    CHECK_FALSE(equalsIgnoringAsciiCase("[", "{"));
    CHECK_FALSE(
        equalsIgnoringAsciiCase("\xC3\x84", "\xC3\xA4")); // a letter past ASCII keeps its case
}

TEST_CASE("a settings file this process may not read is no settings", "[io][ini]") {
    const auto dir = test::scratchDirectory("ini-unreadable");
    const auto path = dir / "launch.ini";
    writeTextFile(path, "[updates]\nautomatic = true\n");
    REQUIRE(IniFile::read(path).has_value());
    const ReadDenied denied(path);
    if (std::ifstream(path, std::ios::binary).is_open()) {
        SKIP("this system lets the test read the file anyway, as it lets an administrator");
    }
    CHECK_FALSE(IniFile::read(path).has_value());
}

TEST_CASE("a settings file reached through a link is not read", "[io][ini]") {
    const auto dir = test::scratchDirectory("ini-link");
    const auto target = dir / "target.ini";
    writeTextFile(target, "[updates]\nautomatic = true\n");
    const auto link = dir / "launch.ini";
    std::error_code refused;
    std::filesystem::create_symlink(target, link, refused);
    if (refused) {
        SKIP("this system does not let the test make a link: " << refused.message());
    }
    CHECK(IniFile::read(target).has_value());
    CHECK_FALSE(IniFile::read(link).has_value());
}

TEST_CASE("a settings file under a folder that is a link is not read", "[io][ini]") {
    // As the launcher refuses a link anywhere on an installation's path, the game reads its
    // settings there as absent, and plays.
    const auto dir = test::scratchDirectory("ini-linked-folder");
    const auto real = dir / "real";
    const auto settings = real / ".gdl-launcher" / "launch.ini";
    std::filesystem::create_directories(settings.parent_path());
    writeTextFile(settings, "[updates]\nautomatic = true\n");
    const auto linked = dir / "linked";
    std::error_code refused;
    std::filesystem::create_directory_symlink(real, linked, refused);
    if (refused) {
        SKIP("this system does not let the test make a link: " << refused.message());
    }
    CHECK(IniFile::read(settings).has_value());
    CHECK_FALSE(IniFile::read(linked / ".gdl-launcher" / "launch.ini").has_value());
    // A link to the state folder alone is refused as well.
    const auto game = dir / "game";
    std::filesystem::create_directory(game);
    std::filesystem::create_directory_symlink(settings.parent_path(), game / ".gdl-launcher");
    CHECK_FALSE(IniFile::read(game / ".gdl-launcher" / "launch.ini").has_value());
}

} // namespace
