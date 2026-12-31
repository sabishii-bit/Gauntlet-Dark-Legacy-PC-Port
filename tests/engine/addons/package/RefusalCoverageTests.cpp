#include <algorithm>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalCoverageVisitor.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

using namespace gdl;
using test::CorpusVector;
using test::RefusalAnswer;
using test::RefusalCorpusFactory;
using test::RefusalCoverageVisitor;

namespace {

using Faults = std::vector<std::string>;

constexpr std::string_view kFileAdapterTests = "engine/addons/PackageFileAdapterTests.cpp";
constexpr std::string_view kFacadeTests = "engine/addons/package/PackageIntakeFacadeTests.cpp";
constexpr std::string_view kStoreRootTests = "engine/addons/store/StoreRootRuleChainTests.cpp";
constexpr std::string_view kIndexLoadTests = "engine/addons/store/IndexLoadChainTests.cpp";
constexpr std::string_view kIndexPublishTests = "engine/addons/store/IndexPublishCommandTests.cpp";
constexpr std::string_view kEntryWordTests = "engine/addons/store/StoreEntryWordAdapterTests.cpp";
constexpr std::string_view kProofTests = "engine/addons/store/StoredPackageRuleChainTests.cpp";
constexpr std::string_view kRecoveryTests = "engine/addons/store/StoreRecoveryBuilderTests.cpp";
constexpr std::string_view kVerbTests = "game/addons/AddonVerbFacadeTests.cpp";
constexpr std::string_view kRunTests = "game/addons/AddonRunCommandTests.cpp";
constexpr std::string_view kLockTests = "engine/addons/store/StoreLockProxyTests.cpp";
constexpr std::string_view kWarmTests = "game/addons/play/PaletteWarmCommandTests.cpp";
constexpr std::string_view kArrivalTests = "game/scenes/play/PlayArrivalMediatorTests.cpp";
constexpr std::string_view kLockAnswers =
    "each answer about the lock has its number of tries and its code";
constexpr std::string_view kFaultOfACheck =
    "a fault of a kind's check becomes a refusal and ends the read at once";
constexpr std::string_view kUnfitValue =
    "a value that does not fit its setting is refused with the reason";
constexpr std::string_view kNotJudged =
    "an input that could not be judged is a failure even beside a refusal";

struct NamedTest {
    RefusalAnswer answer;
    std::string_view file;
    std::string_view test;
};

std::vector<NamedTest> namedTests() {
    using enum AddonCode;
    return {
        {{FileUnreadable},
         kFileAdapterTests,
         "a file that is not there is unreadable with the system's number"},
        {{FileChanged},
         kFileAdapterTests,
         "a file that changes its length after it was opened is a changed file"},
        {{JsonDepth},
         "engine/addons/package/DefinitionDirectorTests.cpp",
         "a definition is read eight levels deep and no deeper, whatever its rows say"},
        {{ClassSharedPart},
         "engine/addons/package/PackageClassRuleChainTests.cpp",
         "a local package with a part for shared entries is refused at the first such part"},
        {{DefinitionClash},
         "game/addons/RoomPresetClashStrategyTests.cpp",
         "one field that two presets set differently is a clash that names it and both packages"},
        {{DefinitionSum},
         "game/addons/play/StageSetRuleChainTests.cpp",
         "256 placements for a stage are silent and one more is told"},
        {{IntakeBounds}, kFacadeTests, kFaultOfACheck},
        {{IntakeMemory}, kFacadeTests, kFaultOfACheck},
        {{IntakeInternal}, kFacadeTests, kFaultOfACheck},
        {{SettingUndeclared},
         kRunTests,
         "every faulty setting is told, in the order of the command line"},
        {{SettingValue, AddonWord::Type}, kRunTests, kUnfitValue},
        {{SettingValue, AddonWord::Bounds}, kRunTests, kUnfitValue},
        {{SettingValue, AddonWord::Choice}, kRunTests, kUnfitValue},
        {{PackLeftOut},
         "engine/addons/packing/PartSourceRuleChainTests.cpp",
         "a file for a part that no entry names is an error, and any other file is left out"},
        {{PackOutput},
         "game/addons/AddonPackCommandTests.cpp",
         "a package that cannot be written gives the system's number and leaves nothing behind"},
        {{PackageAdopted},
         kRecoveryTests,
         "a file without an entry is taken in as received and switched off"},
        {{PackageChanged},
         "engine/addons/store/PackagePartProxyTests.cpp",
         "after a change no further part is read, and it is told once"},
        {{PackageCorrupt},
         kProofTests,
         "one changed byte makes a package corrupt, wherever it lies"},
        {{PackageMissing},
         "engine/addons/store/FolderRuleChainTests.cpp",
         "an entry whose folder is lost stays in its place and is marked as missing"},
        {{PackageNotLocal},
         kProofTests,
         "a package that is not on this device is told so and never opened"},
        {{PackageNotRegular},
         kProofTests,
         "a folder or a link under the name of a package is no package and is never opened"},
        {{PackageUnreadable},
         kProofTests,
         "a package that another program holds is tried again and is then unreadable"},
        {{StoreAmbiguousId},
         kEntryWordTests,
         "an add-on id that several live entries have is ambiguous, whichever is switched on"},
        {{StoreBusy},
         kLockTests,
         "a lock that another process holds is asked for five times and is then busy"},
        {{StoreDamaged},
         "engine/addons/store/StoreConditionFacadeTests.cpp",
         "packages without a list are a damaged store, told after a second look"},
        {{StoreIncomplete},
         kRecoveryTests,
         "a rebuild that cannot judge every file writes nothing"},
        {{StoreIndexNotLocal},
         kIndexLoadTests,
         "a list that is not on this device is never opened"},
        {{StoreIndexUnreadable},
         kIndexLoadTests,
         "a list that the system refuses is tried for eight seconds and is then unreadable"},
        {{StoreLockMoved}, kLockTests, kLockAnswers},
        {{StoreNewer},
         kIndexLoadTests,
         "a list of a later game is told with the game it needs and left alone"},
        {{StoreNoLock}, kLockTests, kLockAnswers},
        {{StorePathTooLong},
         "engine/addons/store/StorePathRuleChainTests.cpp",
         "a root is as long as the longest path below it allows and no longer"},
        {{StoreFull},
         kIndexPublishTests,
         "a list longer than the most bytes is not written, and one of that length is"},
        {{StoreLeftover},
         "engine/addons/store/PackageRemovalCommandTests.cpp",
         "an add-on whose file stays for now is removed, and the next opening deletes the file"},
        {{StoreLink},
         kStoreRootTests,
         "a link in the place of the store or of one of its three folders is refused"},
        {{StoreNameTaken},
         "engine/addons/store/PackageInstallCommandTests.cpp",
         "whatever stands at the name of a new package stays and refuses the package"},
        {{StoreNoSpace},
         "engine/addons/store/ArrivalCapacityRuleChainTests.cpp",
         "a package needs its own length and 64 MiB of free space"},
        {{StoreNotAStore},
         kStoreRootTests,
         "a named folder with content and without the lock file is somebody else's"},
        {{StoreNowTrusted},
         "engine/addons/store/PackageInstallHeldTests.cpp",
         "a received package that the player installs becomes the player's own"},
        {{StorePublishDeferred},
         "engine/addons/store/AddonSessionMountTests.cpp",
         "what kept an add-on out waits when it cannot be saved, and goes out at the close"},
        {{StoreRebuilt},
         kRecoveryTests,
         "a lost or damaged list is built anew from the earlier list and from the files"},
        {{StoreRepaired},
         kRecoveryTests,
         "a broken entry comes back from the earlier list, and the rest of the list stays"},
        {{StoreRootRefused},
         kStoreRootTests,
         "no folder of the installation may be named as a store except its add-ons' folder"},
        {{StoreSourceInside},
         "engine/addons/store/StagedArrivalAdapterTests.cpp",
         "a file in the store is no source, whichever path leads to it"},
        {{StoreTargetExists},
         "engine/addons/store/PackageExportCommandTests.cpp",
         "whatever stands at the target stays and refuses the export"},
        {{StoreTargetInside},
         "game/addons/AddonPackCommandTests.cpp",
         "no package is packed into the add-ons' folder of the installation"},
        {{StoreUnknownPackage},
         kEntryWordTests,
         "a word that names no live entry is an unknown package"},
        {{StoreUnpublishable},
         kIndexPublishTests,
         "a list that would not be read back as it is meant is not written"},
        {{StoreUnwritable},
         kStoreRootTests,
         "a root that is no folder or cannot be looked at cannot be written"},
        {{StoreDone},
         kVerbTests,
         "a verb of the store that did its work ends with one line that belongs to no file"},
        {{OpenName},
         kWarmTests,
         "an entry whose name does not exist is dropped and told by the palette's own name"},
        {{OpenLoad},
         kWarmTests,
         "an entry whose art does not load is dropped and told, and the others stay"},
        {{RefusedLimit},
         kArrivalTests,
         "an arrival that the stage's ceiling has no room for is told and ends its entry"},
        {{RefusedPool},
         kArrivalTests,
         "an arrival that finds no free place is told and comes again two seconds later"},
        {{RefusedTravel}, kArrivalTests, "an arrival beside a typed journey is told and waits"},
        {{CheckAccepted},
         kVerbTests,
         "an accepted input gives its facts on the last line and in the report"},
        {{CheckRefused},
         kVerbTests,
         "an input with errors is refused with their number, whatever the verb claims"},
        {{CheckFailed, AddonWord::Io}, kVerbTests, kNotJudged},
        {{CheckFailed, AddonWord::Memory}, kVerbTests, kNotJudged},
        {{CheckFailed, AddonWord::Bounds}, kVerbTests, kNotJudged},
        {{CheckFailed, AddonWord::Internal}, kVerbTests, kNotJudged},
        {{CheckFailed, AddonWord::Report},
         kVerbTests,
         "a report that cannot be written makes a failure of any result"},
        {{CheckFailed, AddonWord::Store},
         kVerbTests,
         "a verb that the store stops has failed, and the store is the reason"},
        {{CheckUsage},
         kVerbTests,
         "a faulty command line names its word, escaped, and performs nothing"},
        {{CheckTruncated},
         "engine/addons/FindingListBuilderTests.cpp",
         "one hundred findings are listed whole and one more ends the list with a mark"},
    };
}

std::vector<RefusalAnswer> waitingAnswers() {
    return {};
}

std::filesystem::path testFile(std::string_view name) {
    return std::filesystem::path(GDL_TEST_SOURCE_DIR) / name;
}

std::vector<RefusalAnswer> answersOfTheCorpus() {
    std::vector<RefusalAnswer> answers;
    for (const CorpusVector& vector : RefusalCorpusFactory::create()) {
        answers.push_back({.code = vector.code, .word = vector.word});
    }
    return answers;
}

std::vector<RefusalAnswer> answersBesideTheCorpus() {
    std::vector<RefusalAnswer> answers;
    for (const NamedTest& named : namedTests()) {
        answers.push_back(named.answer);
    }
    return answers;
}

Faults none() {
    return {};
}

Faults faultsOf(const std::vector<AddonCode>& asked, std::vector<RefusalAnswer> ofVectors,
                std::vector<RefusalAnswer> ofNamedTests, std::vector<RefusalAnswer> waiting = {}) {
    std::vector<AddonCodeRow> rows;
    rows.reserve(asked.size());
    for (const AddonCode code : asked) {
        rows.push_back(AddonCodeFlyweight::row(code));
    }
    return RefusalCoverageVisitor(std::move(ofVectors), std::move(ofNamedTests), std::move(waiting))
        .visit(rows);
}

} // namespace

TEST_CASE("every code and every reason word has a vector or one named test, or it still waits",
          "[addons][package][corpus]") {
    const RefusalCoverageVisitor coverage(answersOfTheCorpus(), answersBesideTheCorpus(),
                                          waitingAnswers());
    CHECK(coverage.visit(AddonCodeFlyweight::rows()) == none());
}

TEST_CASE("each test that stands for a code is in the file that is named with it",
          "[addons][package][corpus]") {
    for (const NamedTest& named : namedTests()) {
        CAPTURE(named.file, named.test);
        REQUIRE(std::filesystem::exists(testFile(named.file)));
        CHECK(readTextFile(testFile(named.file))
                  .contains("TEST_CASE(\"" + std::string(named.test) + "\""));
    }
}

TEST_CASE("the corpus holds its number of vectors in each group, each under its own name",
          "[addons][package][corpus]") {
    std::map<std::string, usize> groups;
    std::vector<std::string> names;
    for (const CorpusVector& vector : RefusalCorpusFactory::create()) {
        ++groups[vector.name.substr(0, vector.name.find('/'))];
        names.push_back(vector.name);
    }
    CHECK(groups == std::map<std::string, usize>{{"container", 20},
                                                 {"definition", 23},
                                                 {"folder", 15},
                                                 {"identity", 5},
                                                 {"index", 11},
                                                 {"json", 27},
                                                 {"manifest", 58},
                                                 {"name", 17}});
    std::ranges::sort(names);
    CHECK(std::ranges::adjacent_find(names) == names.end());
}

TEST_CASE("a code without a reason asks for one answer and any other for one a word",
          "[addons][package][corpus]") {
    using enum AddonCode;
    const RefusalAnswer first{.code = IndexFirst};
    const RefusalAnswer mark{.code = PackText, .word = AddonWord::Mark};
    const RefusalAnswer cr{.code = PackText, .word = AddonWord::Cr};
    CHECK(faultsOf({IndexFirst, PackText}, {first, mark, first}, {cr}) == none());
    CHECK(faultsOf({IndexFirst, PackText}, {mark}, {}) ==
          Faults{"index.first has no vector and no named test",
                 "pack.text cr has no vector and no named test"});
}

TEST_CASE("a code with two kinds of answer or with two named tests is a fault",
          "[addons][package][corpus]") {
    using enum AddonCode;
    const RefusalAnswer mark{.code = PackText, .word = AddonWord::Mark};
    const RefusalAnswer cr{.code = PackText, .word = AddonWord::Cr};
    CHECK(faultsOf({PackText}, {mark, cr}, {mark}) ==
          Faults{"pack.text mark has a vector and a named test"});
    CHECK(faultsOf({PackText}, {mark}, {cr, cr}) ==
          Faults{"pack.text cr has more than one named test"});
}

TEST_CASE("an answer waits until a vector or a named test reaches it, and only once",
          "[addons][package][corpus]") {
    using enum AddonCode;
    const RefusalAnswer busy{.code = StoreBusy};
    const RefusalAnswer store{.code = CheckFailed, .word = AddonWord::Store};
    CHECK(faultsOf({StoreBusy}, {}, {}, {busy}) == none());
    CHECK(faultsOf({StoreBusy}, {}, {}, {}) ==
          Faults{"store.busy has no vector and no named test"});
    CHECK(faultsOf({StoreBusy}, {busy}, {}, {busy}) ==
          Faults{"store.busy is reached and still waits"});
    CHECK(faultsOf({StoreBusy}, {}, {busy}, {busy}) ==
          Faults{"store.busy is reached and still waits"});
    CHECK(faultsOf({StoreBusy}, {}, {}, {busy, busy}) == Faults{"store.busy waits twice"});
    CHECK(faultsOf({StoreBusy}, {}, {}, {busy, store}) ==
          Faults{"check.failed store is asked by no row"});
}

TEST_CASE("an answer that no row asks for is a fault", "[addons][package][corpus]") {
    using enum AddonCode;
    const RefusalAnswer first{.code = IndexFirst};
    const RefusalAnswer firstWithAReason{.code = IndexFirst, .word = AddonWord::Cr};
    const RefusalAnswer slack{.code = IndexSlack};
    CHECK(faultsOf({IndexFirst}, {first, slack}, {}) == Faults{"index.slack is asked by no row"});
    CHECK(faultsOf({IndexFirst}, {first}, {firstWithAReason}) ==
          Faults{"index.first cr is asked by no row"});
}
