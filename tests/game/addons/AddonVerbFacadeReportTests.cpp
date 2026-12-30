#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "RecordedVerbRun.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;
using Words = std::vector<std::string>;

constexpr std::string_view kPackageId =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr std::string_view kIndex = "the player's index";
constexpr PackageId kStored{.bytes = {0xA1, 0x07}};

class CountedCommand final : public AddonVerbCommand {
public:
    explicit CountedCommand(std::optional<AddonUsageFault> fault = std::nullopt)
        : m_fault(std::move(fault)) {}

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& /*request*/) const override {
        return m_fault;
    }
    std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& /*request*/,
                                            const EscapedText& /*judgedPath*/,
                                            FindingListBuilder& /*findings*/) override {
        ++m_calls;
        return StoreChange{.package = kStored, .changed = true};
    }

    usize calls() const { return m_calls; }

private:
    std::optional<AddonUsageFault> m_fault;
    usize m_calls = 0;
};

class TwoStores {
public:
    TwoStores() : m_home("addon-verb-two-stores") {
        m_home.file("game/addons/index.json", kIndex).file("own/index.json", kIndex);
        m_home.file("own/lock").folder("reports");
    }

    std::filesystem::path installation() const { return m_home.path() / "game"; }
    std::string place(std::string_view name) const {
        return paths::genericUtf8(m_home.path() / name);
    }
    test::HostileFolderBuilder& home() { return m_home; }

    test::RecordedVerbRun run(const Words& words, const std::vector<AddonVerbBinding>& commands,
                              ProgramStart start = ProgramStart::Sound) const {
        return test::recordVerbRun(words, commands, start, "1.2.0-beta",
                                   OutputPlaceRuleChain(installation()));
    }

    void checkUntouched() const {
        for (const std::string_view store : {"game/addons", "own"}) {
            CAPTURE(store);
            CHECK(readTextFile(m_home.path() / store / "index.json") == kIndex);
            const std::filesystem::directory_iterator names(m_home.path() / store);
            CHECK(std::distance(names, {}) == (store == "own" ? 2 : 1));
        }
    }

private:
    test::HostileFolderBuilder m_home;
};

std::string usageLine(std::string_view argument) {
    return "-:0:0 note check.usage argument=" + FileNameTextAdapter::fromBytes(argument).text() +
           "\n";
}

Words soundLine(const AddonVerbRow& verb) {
    Words words{std::string(verb.name)};
    for (const AddonWordKind kind : verb.arguments) {
        const bool isPlain = kind == AddonWordKind::Path || kind == AddonWordKind::SettingName ||
                             kind == AddonWordKind::SettingValue;
        words.emplace_back(isPlain ? "walk" + std::to_string(words.size())
                                   : std::string(kPackageId));
    }
    return words;
}

Words with(Words words, const Words& more) {
    words.insert(words.end(), more.begin(), more.end());
    return words;
}

} // namespace

TEST_CASE("a report in the installation's store is the fault of any line and is not written",
          "[game][addons][verbs]") {
    const TwoStores stores;
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        for (const std::string_view name : {"game/addons/index.json", "game/addons/new.json"}) {
            CAPTURE(row.name, name);
            CountedCommand command;
            const std::string report = stores.place(name);
            const auto recorded =
                stores.run(with(soundLine(row), {"--report", report}), {{row.verb, command}});
            REQUIRE(recorded.answer.has_value());
            CHECK(recorded.answer->exitCode == 2);
            CHECK(recorded.output == usageLine(report));
            CHECK(command.calls() == 0);
            stores.checkUntouched();
        }
    }
}

TEST_CASE("a report in the named store is the fault of the line and is not written",
          "[game][addons][verbs]") {
    const TwoStores stores;
    const std::string store = stores.place("own");
    const std::string report = stores.place("own/index.json");
    for (const Words& words : {Words{"--addon-list", "--addon-store", store, "--report", report},
                               Words{"--addon-list", "--report", report, "--addon-store", store},
                               Words{"--report", report, "--addon-store", store, "--addon-list"}}) {
        CAPTURE(words);
        CountedCommand list;
        const auto recorded = stores.run(words, {{AddonVerb::List, list}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 2);
        CHECK(recorded.output == usageLine(report));
        CHECK(list.calls() == 0);
        stores.checkUntouched();
    }
}

TEST_CASE("a line that is faulty for another reason writes no report into a store either",
          "[game][addons][verbs]") {
    const TwoStores stores;
    const Words faulty{"--addon-check", "walk", "again", "--addon-store", stores.place("own")};
    const Words foreign{"--addon-pack", "walk", "walk.gwad", "--addon-store", stores.place("own")};
    struct Line {
        Words words;
        std::string_view argument;
    };
    for (const Line& line : {Line{faulty, "again"}, Line{foreign, "--addon-store"}}) {
        for (const std::string_view name : {"game/addons/index.json", "own/index.json"}) {
            CAPTURE(line.words, name);
            const auto recorded =
                stores.run(with(line.words, {"--report", stores.place(name)}), {});
            REQUIRE(recorded.answer.has_value());
            CHECK(recorded.answer->exitCode == 2);
            CHECK(recorded.output == usageLine(line.argument));
            stores.checkUntouched();
        }
        const std::string beside = stores.place("reports/report.json");
        CHECK(stores.run(with(line.words, {"--report", beside}), {}).output ==
              usageLine(line.argument));
        CHECK(Json::parse(readTextFile(paths::fromUtf8(beside))).at("result") == "usage");
        std::filesystem::remove(paths::fromUtf8(beside));
    }
}

TEST_CASE("neither a verb's own fault nor a failed start writes a report into a store",
          "[game][addons][verbs]") {
    const TwoStores stores;
    CountedCommand check(AddonUsageFault{.argument = "--depth"});
    for (const std::string_view name : {"game/addons/index.json", "own/index.json"}) {
        CAPTURE(name);
        const std::string report = stores.place(name);
        const Words words{"--addon-check",     "walk",     "--addon-store",
                          stores.place("own"), "--report", report};
        const auto refused = stores.run(words, {{AddonVerb::Check, check}});
        REQUIRE(refused.answer.has_value());
        CHECK(refused.answer->exitCode == 2);
        CHECK(refused.output == usageLine(report));
        const auto failed = stores.run(words, {{AddonVerb::Check, check}}, ProgramStart::Failed);
        REQUIRE(failed.answer.has_value());
        CHECK(failed.answer->exitCode == 3);
        CHECK(failed.output == "-:0:0 note check.failed reason=internal\n");
        stores.checkUntouched();
    }
}

TEST_CASE("a report reaches no store through a link", "[game][addons][verbs]") {
    TwoStores stores;
    if (!stores.home().linkedFolder("links/game", stores.installation()) ||
        !stores.home().linkedFolder("links/own", stores.home().path() / "own")) {
        SKIP("this system makes no link to a folder");
    }
    for (const Words& line : {Words{"--addon-list"}, Words{"--addon-list", "again"}}) {
        for (const std::string_view name :
             {"links/game/addons/index.json", "links/own/index.json"}) {
            CAPTURE(line, name);
            CountedCommand list;
            const auto recorded = stores.run(
                with(line, {"--addon-store", stores.place("own"), "--report", stores.place(name)}),
                {{AddonVerb::List, list}});
            REQUIRE(recorded.answer.has_value());
            CHECK(recorded.answer->exitCode == 2);
            CHECK(list.calls() == 0);
            stores.checkUntouched();
        }
    }
}

TEST_CASE("a report beside a store that is not there yet does not take the store's name",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder game("addon-verb-no-store");
    const OutputPlaceRuleChain places(game.path());
    for (const std::string_view name : {"addons", "Addons", "addons/report.json"}) {
        CAPTURE(name);
        CountedCommand list;
        const std::string report = paths::genericUtf8(game.path() / name);
        const auto recorded =
            test::recordVerbRun({"--addon-list", "--report", report}, {{AddonVerb::List, list}},
                                ProgramStart::Sound, "1.2.0-beta", places);
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 2);
        CHECK(recorded.output == usageLine(report));
        CHECK(std::filesystem::is_empty(game.path()));
    }
}

TEST_CASE("the store that a line names reaches the verb and a report beside it is written",
          "[game][addons][verbs]") {
    const TwoStores stores;
    const std::string report = stores.place("reports/report.json");
    CountedCommand list;
    const auto recorded = stores.run({"--addon-remove", std::string(kPackageId), "--addon-store",
                                      stores.place("own"), "--report", report},
                                     {{AddonVerb::Remove, list}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 0);
    CHECK(list.calls() == 1);
    CHECK(Json::parse(readTextFile(paths::fromUtf8(report))).at("result") == "done");
    stores.checkUntouched();
}
