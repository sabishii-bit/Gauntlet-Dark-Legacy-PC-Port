#include <algorithm>
#include <array>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Json = nlohmann::ordered_json;

constexpr VersionNumbers kGame{1, 4, 2};
constexpr u32 kToday = 20'600;

std::string idOf(char digit) {
    std::string digits(64, '0');
    digits.back() = digit;
    return digits;
}

Json entryNamed(char digit, std::string_view addon) {
    return {{"id", idOf(digit)},
            {"addon", addon},
            {"version", {0, 3, 7}},
            {"api", 5},
            {"draft", 2},
            {"gameMin", {1, 2, 0}},
            {"intake", 1},
            {"class", "shared"},
            {"kinds", {"room-preset", "stage-list"}},
            {"size", 1'482'240},
            {"title", "The \"Last\" Stand"},
            {"author", "A. Author"},
            {"summary", "Hold the hall."},
            {"license", "CC0-1.0"},
            {"save", "play"},
            {"state", "received"},
            {"enabled", false},
            {"adopted", false},
            {"removing", false},
            {"added", 20'515},
            {"used", 20'530},
            {"settings", {{"pace", -25}, {"banner", true}, {"mood", "dark"}}},
            {"problem", "package.corrupt"},
            {"lastRun", "package.changed"},
            {"preset", {{"difficulty", "hard"}, {"auto-aim", false}}}};
}

Json indexOf(const std::vector<Json>& entries) {
    Json index = {{"schema", 1}, {"minGame", {1, 1, 3}}, {"packages", Json::array()}};
    for (const Json& entry : entries) {
        index.at("packages").push_back(entry);
    }
    return index;
}

Json changed(Json object, std::string_view key, const Json& value) {
    object[key] = value;
    return object;
}

IndexReading readingOf(std::string_view text) {
    return StoreIndexReadBuilder::build(text, kGame, kToday);
}

IndexReading readingOfList(const Json& index) {
    return readingOf(index.dump(2));
}

Json writtenAgain(const StoreIndexMemento& index) {
    const std::optional<std::string> text = StoreIndexTextBuilder::build(index);
    REQUIRE(text.has_value());
    return Json::parse(text.value());
}

std::string lastDigitsOf(const IndexReading& reading) {
    std::string digits;
    for (const StoreEntry& entry : reading.index.entries) {
        digits.push_back(static_cast<char>('0' + entry.id.bytes.back()));
    }
    return digits;
}

std::string marksOf(const IndexReading& reading) {
    std::string marks;
    for (const StoreEntry& entry : reading.index.entries) {
        marks.push_back(entry.enabled ? '+' : '-');
    }
    return marks;
}

std::string identitiesOf(const IndexReading& reading) {
    std::string identities;
    for (const StoreEntryIdentity& identity : reading.droppedIdentities) {
        identities.push_back(static_cast<char>('0' + identity.id.bytes.back()));
        identities += identity.addon.text() + ' ';
    }
    return identities;
}

void checkDamage(std::string_view text, IndexDamage damage) {
    const IndexReading reading = readingOf(text);
    CHECK(reading.verdict == IndexVerdict::Damaged);
    CHECK(reading.damage == damage);
    CHECK(reading.dropped == 0);
    CHECK(reading.index == StoreIndexMemento{});
}

void checkDamageOfList(const Json& index, IndexDamage damage) {
    CAPTURE(index.dump().substr(0, 200));
    checkDamage(index.dump(2), damage);
}

void checkNewer(const Json& index, const std::optional<VersionNumbers>& neededGame) {
    CAPTURE(index.dump());
    const IndexReading reading = readingOfList(index);
    CHECK(reading.verdict == IndexVerdict::Newer);
    CHECK(reading.neededGame == neededGame);
    CHECK(reading.dropped == 0);
    CHECK(reading.index == StoreIndexMemento{});
}

Json namesOf(usize count) {
    Json names = Json::array();
    for (usize number = 0; number < count; ++number) {
        names.push_back("n" + std::to_string(100 + number));
    }
    return names;
}

Json membersOf(usize count) {
    Json members = Json::object();
    for (const Json& name : namesOf(count)) {
        members[name.get<std::string>()] = true;
    }
    return members;
}

struct FieldValues {
    std::string_view key;
    std::vector<Json> sound;
    std::vector<Json> broken;
};

std::vector<Json> brokenVersions() {
    return {{0, 0},
            {0, 0, 0, 0},
            {0, 0, 65'536},
            {-1, 0, 0},
            {0, 1.0, 0},
            "0.0.0",
            {{"a", 0}, {"b", 0}, {"c", 0}},
            nullptr};
}

FieldValues textField(std::string_view key, usize longest) {
    return {.key = key,
            .sound = {"x", std::string(longest, '~'), " a \\ \" b "},
            .broken = {std::string(longest + 1, 'x'), "a\tb", "\x7F", "caf\xC3\xA9", 1, nullptr}};
}

FieldValues codeField(std::string_view key) {
    return {.key = key,
            .sound = {"", std::string(64, 'c'), "store.of-a-later-game.7"},
            .broken = {std::string(65, 'c'), "Store", "a_b", "a b", 0, false}};
}

FieldValues dayField(std::string_view key) {
    return {
        .key = key, .sound = {0, 1, kToday}, .broken = {-1, 1'000'000, 20'515.0, "20515", nullptr}};
}

FieldValues markField(std::string_view key) {
    return {.key = key, .sound = {true, false}, .broken = {0, 1, "true", nullptr}};
}

std::vector<FieldValues> valuesOfEveryField() {
    std::vector<FieldValues> fields{
        {.key = "id",
         .sound = {std::string(64, 'f'), idOf('5')},
         .broken = {std::string(63, 'f'), std::string(65, 'f'), std::string(64, 'F'),
                    std::string(64, 'g'), "", 5}},
        {.key = "addon",
         .sound = {"abc", std::string(32, 'a'), "end", "a-9"},
         .broken = {"ab", std::string(33, 'a'), "Abc", "9ab", "a_b", "", 5}},
        {.key = "version",
         .sound = {{0, 0, 0}, {65'535, 65'535, 65'535}},
         .broken = brokenVersions()},
        {.key = "api", .sound = {1, 65'535}, .broken = {0, 65'536, -1, 1.0, true, "1", nullptr}},
        {.key = "draft", .sound = {0, 65'535}, .broken = {65'536, -1, false}},
        {.key = "gameMin",
         .sound = {{0, 0, 0}, {65'535, 65'535, 65'535}},
         .broken = brokenVersions()},
        {.key = "intake", .sound = {0, 65'535}, .broken = {65'536, -1, false}},
        {.key = "class", .sound = {"local", "shared"}, .broken = {"Local", "both", "", 0}},
        {.key = "kinds",
         .sound = {Json::array(), namesOf(64), Json::array({"kind-of-a-later_game"}),
                   Json::array({std::string(32, 'k')})},
         .broken = {namesOf(65), Json::array({"b", "a"}), Json::array({"a", "a"}),
                    Json::array({"Stage"}), Json::array({std::string(33, 'k')}), Json::array({""}),
                    Json::array({1}), Json::object(), "stage-list", nullptr}},
        {.key = "size",
         .sound = {1, 268'435'456},
         .broken = {0, 268'435'457, -1, 18'446'744'073'709'551'615U, 1.0, "1"}},
        textField("title", 48),
        textField("author", 48),
        textField("summary", 160),
        textField("license", 32),
        {.key = "save", .sound = {"none", "play", "more"}, .broken = {"all", "", 0, nullptr}},
        {.key = "state", .sound = {"installed", "received"}, .broken = {"kept", "", 1, nullptr}},
        markField("enabled"),
        markField("adopted"),
        markField("removing"),
        dayField("added"),
        dayField("used"),
        {.key = "settings",
         .sound = {Json::object(),
                   membersOf(32),
                   {{"low", -2'147'483'648LL}, {"high", 2'147'483'647}, {"no", false}},
                   {{"later-word", std::string(32, 'w')}}},
         .broken = {membersOf(33),
                    {{"high", 2'147'483'648LL}},
                    {{"low", -2'147'483'649LL}},
                    {{"part", 1.5}},
                    {{"none", nullptr}},
                    {{"list", Json::array()}},
                    {{"word", "Dark"}},
                    {{"word", ""}},
                    {{"word", std::string(33, 'w')}},
                    {{"Name", true}},
                    {{"", true}},
                    Json::array(),
                    nullptr}},
        codeField("problem"),
        codeField("lastRun"),
        {.key = "preset",
         .sound = {Json::object(), membersOf(12), {{"field-of-a-later-game", "word-of-it"}}},
         .broken = {membersOf(13),
                    {{"number", 1}},
                    {{"word", "Hard"}},
                    {{std::string(33, 'n'), true}},
                    {{"none", nullptr}},
                    Json::array(),
                    nullptr}}};
    const auto mayBeEmpty = [&](std::string_view key) {
        std::ranges::find(fields, key, &FieldValues::key)->sound.emplace_back("");
    };
    std::ranges::find(fields, std::string_view("title"), &FieldValues::key)
        ->broken.emplace_back("");
    mayBeEmpty("author");
    mayBeEmpty("summary");
    mayBeEmpty("license");
    return fields;
}

std::string nestedArrays(usize depth) {
    return std::string(depth, '[') + std::string(depth, ']');
}

} // namespace

TEST_CASE("an empty list of add-ons is read", "[addons][store]") {
    const IndexReading reading = readingOfList(indexOf({}));
    CHECK(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.damage == IndexDamage::None);
    CHECK(reading.dropped == 0);
    CHECK_FALSE(reading.neededGame.has_value());
    CHECK(reading.index == StoreIndexMemento{});
}

TEST_CASE("every fact of an entry is read", "[addons][store]") {
    const IndexReading reading = readingOfList(indexOf({entryNamed('1', "last-stand")}));
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.index.entries.size() == 1);
    const StoreEntry& entry = reading.index.entries.front();
    CHECK(entry.id.bytes.back() == 1);
    CHECK(entry.addon.text() == "last-stand");
    CHECK(entry.labels == StoredLabels{.version = {0, 3, 7},
                                       .api = 5,
                                       .draft = 2,
                                       .lowestGame = {1, 2, 0},
                                       .packageClass = PackageClass::Shared,
                                       .kinds = {"room-preset", "stage-list"},
                                       .title = "The \"Last\" Stand",
                                       .author = "A. Author",
                                       .summary = "Hold the hall.",
                                       .license = "CC0-1.0",
                                       .saveEffect = SaveEffect::Play,
                                       .preset = {{.name = "difficulty", .value = "hard"},
                                                  {.name = "auto-aim", .value = false}}});
    CHECK(entry.intakeRevision == 1);
    CHECK(entry.fileBytes == 1'482'240);
    CHECK(entry.state == StoredState::Received);
    CHECK_FALSE(entry.enabled);
    CHECK_FALSE(entry.adopted);
    CHECK_FALSE(entry.removing);
    CHECK(entry.addedDay == 20'515);
    CHECK(entry.usedDay == 20'530);
    CHECK(entry.settings == std::vector<StoredSetting>{{.name = "pace", .value = -25},
                                                       {.name = "banner", .value = true},
                                                       {.name = "mood", .value = "dark"}});
    CHECK(entry.problem == "package.corrupt");
    CHECK(entry.lastRun == "package.changed");
    CHECK(entry.carried.empty());
}

TEST_CASE("a list that was written is read back whole and written the same again",
          "[addons][store]") {
    Json first = changed(entryNamed('1', "walk"), "of-later", {{"b", 1.5}, {"a", nullptr}});
    first["state"] = "installed";
    first["enabled"] = true;
    Json index = indexOf({first, changed(entryNamed('2', "run"), "adopted", true),
                          changed(entryNamed('3', "walk"), "removing", true)});
    index["minGame"] = {1, 4, 2};
    index["agreed"] = Json::array({"x y", {{"deep", {1, -2, 0.25}}}});
    const std::string text = index.dump(2);
    const IndexReading reading = readingOf(text);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.dropped == 0);
    CHECK(reading.index.minGame == VersionNumbers{1, 4, 2});
    CHECK(writtenAgain(reading.index) == index);
    const std::string written = StoreIndexTextBuilder::build(reading.index).value();
    const IndexReading again = readingOf(written);
    CHECK(again.verdict == IndexVerdict::Sound);
    CHECK(again.dropped == 0);
    CHECK(again.index == reading.index);
    CHECK(StoreIndexTextBuilder::build(again.index).value() == written);
}

TEST_CASE("each field of an entry is read up to its bounds, and past them the entry drops alone",
          "[addons][store]") {
    const std::vector<FieldValues> fields = valuesOfEveryField();
    std::vector<std::string_view> keys;
    keys.reserve(fields.size());
    for (const FieldValues& field : fields) {
        keys.push_back(field.key);
    }
    REQUIRE(std::ranges::equal(keys, StoreEntryKeys::kInOrder));

    const Json before = entryNamed('1', "before");
    const Json after = entryNamed('3', "after");
    for (const FieldValues& field : fields) {
        for (const Json& value : field.sound) {
            const Json entry = changed(entryNamed('2', "last-stand"), field.key, value);
            CAPTURE(field.key, value.dump());
            const IndexReading reading = readingOfList(indexOf({before, entry, after}));
            CHECK(reading.verdict == IndexVerdict::Sound);
            CHECK(reading.dropped == 0);
            CHECK(writtenAgain(reading.index) == indexOf({before, entry, after}));
        }
        std::vector<Json> broken;
        broken.reserve(field.broken.size() + 1);
        for (const Json& value : field.broken) {
            broken.push_back(changed(entryNamed('2', "last-stand"), field.key, value));
        }
        broken.push_back(entryNamed('2', "last-stand"));
        broken.back().erase(std::string(field.key));
        const bool isNamed =
            field.key != StoreEntryKeys::kId && field.key != StoreEntryKeys::kAddon;
        for (const Json& entry : broken) {
            CAPTURE(field.key, entry.dump());
            const IndexReading reading = readingOfList(indexOf({before, entry, after}));
            CHECK(reading.verdict == IndexVerdict::Sound);
            CHECK(reading.dropped == 1);
            CHECK(identitiesOf(reading) == (isNamed ? "2last-stand " : ""));
            CHECK(writtenAgain(reading.index) == indexOf({before, after}));
        }
    }
}

TEST_CASE("marks that do not go together drop the entry", "[addons][store]") {
    const auto droppedWith = [](const std::function<void(Json&)>& change) {
        Json entry = entryNamed('1', "walk");
        change(entry);
        const IndexReading reading = readingOfList(indexOf({entry}));
        CHECK(reading.verdict == IndexVerdict::Sound);
        return reading.dropped;
    };
    CHECK(droppedWith([](Json& entry) { entry["enabled"] = entry["removing"] = true; }) == 1);
    CHECK(droppedWith([](Json& entry) {
              entry["adopted"] = true;
              entry["state"] = "installed";
          }) == 1);
    CHECK(droppedWith([](Json& entry) { entry["enabled"] = entry["adopted"] = true; }) == 0);
}

TEST_CASE("an element that is no entry at all drops alone", "[addons][store]") {
    for (const Json& element : {Json(nullptr), Json(1), Json("walk"), Json(true), Json::array(),
                                Json::object(), Json::array({entryNamed('2', "walk")})}) {
        CAPTURE(element.dump());
        const IndexReading reading =
            readingOfList(indexOf({entryNamed('1', "run"), element, entryNamed('3', "jump")}));
        CHECK(reading.verdict == IndexVerdict::Sound);
        CHECK(reading.dropped == 1);
        CHECK(lastDigitsOf(reading) == "13");
    }
}

TEST_CASE("of two entries with one package id the second is dropped", "[addons][store]") {
    const IndexReading reading =
        readingOfList(indexOf({entryNamed('1', "first"), entryNamed('2', "other"),
                               entryNamed('1', "second"), entryNamed('1', "third")}));
    CHECK(reading.dropped == 2);
    CHECK(lastDigitsOf(reading) == "12");
    CHECK(reading.index.entries.front().addon.text() == "first");
}

TEST_CASE("a broken entry does not take a sound one with the same package id along",
          "[addons][store]") {
    const IndexReading reading = readingOfList(
        indexOf({changed(entryNamed('1', "broken"), "api", 0), entryNamed('1', "sound")}));
    CHECK(reading.dropped == 1);
    REQUIRE(reading.index.entries.size() == 1);
    CHECK(reading.index.entries.front().addon.text() == "sound");
}

TEST_CASE("a dropped entry is named by its two ids when both can be read", "[addons][store]") {
    std::string repeated = entryNamed('3', "climb").dump();
    repeated.back() = ',';
    repeated += R"("later":1,"later":1})";
    std::string text = R"({"schema":1,"minGame":[1,1,3],"packages":[)";
    text += changed(entryNamed('1', "walk"), "api", 0).dump() + ",";
    text += entryNamed('2', "run").dump() + ",";
    text += repeated + ",";
    text += changed(entryNamed('4', "swim"), "id", "4").dump() + ",";
    text += changed(entryNamed('5', "jump"), "addon", "J").dump() + ",null]}";
    const IndexReading reading = readingOf(text);
    CHECK(reading.verdict == IndexVerdict::Sound);
    CHECK(lastDigitsOf(reading) == "2");
    CHECK(reading.dropped == 5);
    CHECK(identitiesOf(reading) == "1walk 3climb ");
}

TEST_CASE("a dropped entry is not named when its package id is in the list", "[addons][store]") {
    const Json sound = entryNamed('1', "walk");
    const Json broken = changed(sound, "api", 0);
    for (const std::vector<Json>& entries :
         {std::vector<Json>{sound, sound}, std::vector<Json>{sound, broken},
          std::vector<Json>{broken, sound}}) {
        const IndexReading reading = readingOfList(indexOf(entries));
        CHECK(lastDigitsOf(reading) == "1");
        CHECK(reading.dropped == 1);
        CHECK(reading.droppedIdentities.empty());
    }
}

TEST_CASE("of the versions of one add-on that are switched on the first keeps its mark",
          "[addons][store]") {
    const auto entry = [](char digit, std::string_view addon, bool enabled) {
        return changed(entryNamed(digit, addon), "enabled", enabled);
    };
    const IndexReading reading = readingOfList(
        indexOf({entry('1', "walk", false), entry('2', "walk", true), entry('3', "run", true),
                 entry('4', "walk", true), entry('5', "walk", true), entry('6', "run", false)}));
    CHECK(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.dropped == 0);
    CHECK(lastDigitsOf(reading) == "123456");
    CHECK(marksOf(reading) == "-++---");

    const IndexReading withoutTheFirst = readingOfList(
        indexOf({changed(entry('1', "walk", true), "size", 0), entry('2', "walk", true)}));
    CHECK(withoutTheFirst.dropped == 1);
    CHECK(marksOf(withoutTheFirst) == "+");
}

TEST_CASE("a day later than today is read as today", "[addons][store]") {
    Json entry = entryNamed('1', "walk");
    entry["added"] = kToday + 1;
    entry["used"] = 999'999;
    const IndexReading reading = readingOfList(indexOf({entry}));
    CHECK(reading.dropped == 0);
    REQUIRE(reading.index.entries.size() == 1);
    CHECK(reading.index.entries.front().addedDay == kToday);
    CHECK(reading.index.entries.front().usedDay == kToday);
}

TEST_CASE("what a later game wrote is carried in the order read", "[addons][store]") {
    Json entry = entryNamed('1', "walk");
    entry["zeta"] = {{"b", {1, 2.5, nullptr}}, {"a", "x y"}};
    entry["alpha"] = true;
    Json index = indexOf({entry});
    index["later"] = "caf\xC3\xA9 \"\\\" \n";
    index["agreed"] = Json::array();
    index[""] = -7;
    const IndexReading reading = readingOfList(index);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.dropped == 0);
    REQUIRE(reading.index.entries.size() == 1);
    CHECK(reading.index.entries.front().carried ==
          std::vector<CarriedMember>{{.key = "zeta", .json = R"({"b":[1,2.5,null],"a":"x y"})"},
                                     {.key = "alpha", .json = "true"}});
    CHECK(reading.index.carried ==
          std::vector<CarriedMember>{{.key = "later", .json = "\"caf\xC3\xA9 \\\"\\\\\\\" \\n\""},
                                     {.key = "agreed", .json = "[]"},
                                     {.key = "", .json = "-7"}});
    CHECK(writtenAgain(reading.index) == index);
}

TEST_CASE("carried keys that stand between the known ones are carried too", "[addons][store]") {
    const IndexReading reading =
        readingOf(R"({"later":1,"packages":[],"agreed":2,"minGame":[1,1,3],"schema":1})");
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.index.carried == std::vector<CarriedMember>{{.key = "later", .json = "1"},
                                                              {.key = "agreed", .json = "2"}});
}

TEST_CASE("a list needs one byte and has two megabytes at most", "[addons][store]") {
    checkDamage("", IndexDamage::Length);
    std::string text = indexOf({entryNamed('1', "walk")}).dump(2);
    text.resize(StoreLimits::kMostIndexBytes, ' ');
    CHECK(readingOf(text).verdict == IndexVerdict::Sound);
    text.push_back(' ');
    checkDamage(text, IndexDamage::Length);
}

TEST_CASE("a text that is no JSON object is damage", "[addons][store]") {
    using namespace std::string_view_literals;
    const std::string sound = indexOf({entryNamed('1', "walk")}).dump(2);
    CHECK(readingOf(sound).verdict == IndexVerdict::Sound);
    checkDamage(std::string_view(sound).substr(0, sound.size() - 1), IndexDamage::Json);
    checkDamage(sound + "}", IndexDamage::Json);
    checkDamage(sound + std::string(1, '\0'), IndexDamage::Json);
    checkDamage(std::string(4'096, '\0'), IndexDamage::Json);
    checkDamage("// a list\n" + sound, IndexDamage::Json);
    checkDamage(" \r\n", IndexDamage::Json);
    for (const std::string_view text : {"[]"sv, "null"sv, "1"sv, R"("schema")"sv, "[{}]"sv}) {
        CAPTURE(text);
        checkDamage(text, IndexDamage::NoObject);
    }
}

TEST_CASE("a mark of byte order and line ends of an editor are accepted", "[addons][store]") {
    const Json index = indexOf({entryNamed('1', "walk")});
    std::string text = "\xEF\xBB\xBF";
    for (const char character : index.dump(2)) {
        text += character == '\n' ? "\r\n" : std::string(1, character);
    }
    const IndexReading reading = readingOf(text);
    CHECK(reading.verdict == IndexVerdict::Sound);
    CHECK(writtenAgain(reading.index) == index);
}

TEST_CASE("a schema that is missing or malformed is damage", "[addons][store]") {
    for (const Json& schema :
         {Json(0), Json(-1), Json("1"), Json(1.0), Json(nullptr), Json(true), Json::array({1})}) {
        checkDamageOfList(changed(indexOf({}), "schema", schema), IndexDamage::Schema);
    }
    Json without = indexOf({entryNamed('1', "walk")});
    without.erase("schema");
    checkDamageOfList(without, IndexDamage::Schema);
}

TEST_CASE("a lowest game that is missing or malformed is damage", "[addons][store]") {
    for (const Json& minGame : brokenVersions()) {
        checkDamageOfList(changed(indexOf({}), "minGame", minGame), IndexDamage::MinGame);
    }
    Json without = indexOf({entryNamed('1', "walk")});
    without.erase("minGame");
    checkDamageOfList(without, IndexDamage::MinGame);
}

TEST_CASE("a list of entries that is missing, no array or too long is damage", "[addons][store]") {
    for (const Json& packages : {Json(nullptr), Json::object(), Json("walk"), Json(0)}) {
        checkDamageOfList(changed(indexOf({}), "packages", packages), IndexDamage::Packages);
    }
    Json without = indexOf({});
    without.erase("packages");
    checkDamageOfList(without, IndexDamage::Packages);

    std::vector<Json> entries;
    for (usize number = 0; number < StoreLimits::kMostEntries; ++number) {
        Json entry = entryNamed('0', "walk");
        entry["id"] = std::string(61, 'a') + std::to_string(100 + number);
        entries.push_back(std::move(entry));
    }
    const IndexReading reading = readingOfList(indexOf(entries));
    CHECK(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.dropped == 0);
    CHECK(reading.index.entries.size() == StoreLimits::kMostEntries);
    entries.emplace_back(nullptr);
    checkDamageOfList(indexOf(entries), IndexDamage::Packages);
}

TEST_CASE("a list that a later game wrote is newer whatever else it holds", "[addons][store]") {
    const Json sound = indexOf({entryNamed('1', "walk")});
    checkNewer(changed(sound, "schema", 2), std::nullopt);
    checkNewer(changed(sound, "schema", 18'446'744'073'709'551'615U), std::nullopt);
    checkNewer({{"schema", 2}}, std::nullopt);
    checkNewer({{"schema", 2}, {"minGame", {9, 0, 0}}, {"packages", nullptr}}, std::nullopt);
    checkNewer(changed(sound, "minGame", {1, 4, 3}), VersionNumbers{1, 4, 3});
    checkNewer(changed(sound, "minGame", {1, 5, 0}), VersionNumbers{1, 5, 0});
    checkNewer(changed(sound, "minGame", {2, 0, 0}), VersionNumbers{2, 0, 0});
    checkNewer({{"minGame", {2, 0, 0}}, {"packages", 1}}, VersionNumbers{2, 0, 0});
    CHECK(readingOf(R"({"schema":2,"later":1,"later":2})").verdict == IndexVerdict::Newer);
}

TEST_CASE("a list for this game or an earlier one is not newer", "[addons][store]") {
    for (const VersionNumbers& minGame :
         {VersionNumbers{0, 0, 0}, VersionNumbers{1, 1, 3}, VersionNumbers{1, 3, 65'535}, kGame}) {
        const IndexReading reading = readingOfList(changed(indexOf({}), "minGame", minGame));
        CHECK(reading.verdict == IndexVerdict::Sound);
        CHECK(reading.index.minGame == minGame);
        CHECK_FALSE(reading.neededGame.has_value());
    }
}

TEST_CASE("a key that stands twice damages the list outside the entries and an entry inside",
          "[addons][store]") {
    checkDamage(R"({"schema":1,"schema":1,"minGame":[1,1,3],"packages":[]})",
                IndexDamage::RepeatedKey);
    checkDamage(R"({"schema":1,"minGame":[1,1,3],"packages":[],"packages":[]})",
                IndexDamage::RepeatedKey);
    checkDamage(R"({"schema":1,"minGame":[1,1,3],"packages":[],"later":{"a":1,"a":2}})",
                IndexDamage::RepeatedKey);

    const std::string sound = entryNamed('1', "walk").dump();
    const std::string members = sound.substr(0, sound.size() - 1);
    for (const std::string_view addition :
         {R"(,"api":5})", R"(,"later":1,"later":1})", R"(,"later":{"a":1,"a":1}})",
          R"(,"later":[[{"a":1,"a":1}]]})"}) {
        CAPTURE(addition);
        std::string text = R"({"schema":1,"minGame":[1,1,3],"packages":[)";
        text += entryNamed('2', "run").dump() + "," + members;
        text += addition;
        text += "," + entryNamed('3', "jump").dump() + R"(],"later":1})";
        const IndexReading reading = readingOf(text);
        CHECK(reading.verdict == IndexVerdict::Sound);
        CHECK(reading.dropped == 1);
        CHECK(lastDigitsOf(reading) == "23");
    }
}

TEST_CASE("a value nested too deep or with too many members damages the list wherever it stands",
          "[addons][store]") {
    const auto withLater = [](Json object, usize depth) {
        object["later"] = Json::parse(nestedArrays(depth));
        return object;
    };
    CHECK(readingOfList(withLater(indexOf({}), 15)).verdict == IndexVerdict::Sound);
    checkDamageOfList(withLater(indexOf({}), 16), IndexDamage::Depth);
    const Json entry = entryNamed('1', "walk");
    const IndexReading deepest = readingOfList(indexOf({withLater(entry, 13)}));
    CHECK(deepest.verdict == IndexVerdict::Sound);
    CHECK(deepest.dropped == 0);
    CHECK(writtenAgain(deepest.index) == indexOf({withLater(entry, 13)}));
    checkDamageOfList(indexOf({withLater(entry, 14)}), IndexDamage::Depth);

    const auto filledTo = [](Json object, usize count) {
        for (usize number = 0; object.size() < count; ++number) {
            object["later-" + std::to_string(number)] = number;
        }
        return object;
    };
    for (const Json& index : {filledTo(indexOf({}), 1'024), indexOf({filledTo(entry, 1'024)})}) {
        const IndexReading reading = readingOfList(index);
        CHECK(reading.verdict == IndexVerdict::Sound);
        CHECK(reading.dropped == 0);
        CHECK(writtenAgain(reading.index) == index);
    }
    checkDamageOfList(filledTo(indexOf({}), 1'025), IndexDamage::Members);
    checkDamageOfList(indexOf({filledTo(entry, 1'025)}), IndexDamage::Members);
}

TEST_CASE("two megabytes of opening brackets are damage and nothing worse", "[addons][store]") {
    checkDamage(std::string(StoreLimits::kMostIndexBytes, '['), IndexDamage::Depth);
    std::string text = R"({"schema":1,"minGame":[1,1,3],"packages":[],"later":)";
    text.resize(StoreLimits::kMostIndexBytes, '[');
    checkDamage(text, IndexDamage::Depth);
}

TEST_CASE("a list full of what a later game wrote can lose an entry and be written again",
          "[addons][store]") {
    constexpr usize kCarriedBytes = 1'900'000;
    std::string numbers = "[0";
    while (numbers.size() < kCarriedBytes) {
        numbers += ",0";
    }
    numbers += "]";
    std::string text = indexOf({entryNamed('1', "walk"), entryNamed('2', "run")}).dump(2);
    text.back() = ',';
    text += R"("later": )" + numbers + "}";
    IndexReading reading = readingOf(text);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.index.entries.size() == 2);
    reading.index.entries.erase(reading.index.entries.begin());
    const std::optional<std::string> written = StoreIndexTextBuilder::build(reading.index);
    REQUIRE(written.has_value());
    CHECK(written->size() < StoreLimits::kMostIndexBytes);
    CHECK(written->contains(numbers));
    CHECK(readingOf(*written).index == reading.index);
}

TEST_CASE("whatever byte of a list is changed, what is read of it can be written and read again",
          "[addons][store]") {
    Json index = indexOf({changed(entryNamed('1', "walk"), "later", {{"a", {1, 0.5}}})});
    index["agreed"] = {{"x", true}};
    const std::string sound = index.dump();
    std::vector<std::string> notTheSame;
    usize stillSound = 0;
    for (const char replacement : std::string_view("\"\\{}[],:0-e \xFF")) {
        for (usize place = 0; place < sound.size(); ++place) {
            std::string text = sound;
            text.at(place) = replacement;
            const IndexReading reading = readingOf(text);
            if (reading.verdict != IndexVerdict::Sound) {
                continue;
            }
            ++stillSound;
            const std::optional<std::string> written = StoreIndexTextBuilder::build(reading.index);
            const IndexReading again = readingOf(written.value_or(""));
            if (again.verdict != IndexVerdict::Sound || again.dropped != 0 ||
                again.index != reading.index) {
                notTheSame.push_back(text);
            }
        }
    }
    CHECK(stillSound > sound.size());
    CHECK(notTheSame.empty());
}

TEST_CASE("memory that runs out is no damage", "[addons][store]") {
    const IndexReading reading =
        StoreIndexReadBuilder::readWithinMemory([]() -> IndexReading { throw std::bad_alloc(); });
    CHECK(reading.verdict == IndexVerdict::Unreadable);
    CHECK(reading.damage == IndexDamage::None);
    CHECK(reading.index == StoreIndexMemento{});
}
