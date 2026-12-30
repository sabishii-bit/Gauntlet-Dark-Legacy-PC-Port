#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Judgement = Expected<StoreRoot, StoreRootRefusal>;

constexpr SystemRefusal kRefusal{.number = 5};
constexpr FileLook kUnreadable{
    .presence = FilePresence::Unreadable, .length = 0, .refusal = kRefusal};

FileLook lookWith(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

StoreRootRefusal refusalOf(AddonCode code) {
    return {.code = code};
}

class JudgedFolders {
public:
    explicit JudgedFolders(std::string_view name)
        : m_scratch(name), m_disk(m_platform, m_scratch.path()),
          m_chain(m_disk, m_scratch.path() / "home") {
        m_scratch.file("home/gauntlet", "game").folder("home/data").folder("outside");
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    std::filesystem::path place(std::string_view name) const { return m_scratch.path() / name; }

    Judgement judgeDefault() const { return judged(std::nullopt); }
    Judgement judge(const std::filesystem::path& named) const { return judged(named); }

    std::optional<StoreRootRefusal> faultOf(std::string_view named) const {
        return faultIn(judge(place(named)));
    }
    std::optional<StoreRootRefusal> faultOfDefault() const { return faultIn(judgeDefault()); }

private:
    static std::optional<StoreRootRefusal> faultIn(const Judgement& judgement) {
        return judgement ? std::nullopt : std::optional(judgement.error());
    }

    Judgement judged(const std::optional<std::filesystem::path>& named) const {
        const test::FolderSnapshot before = test::FolderSnapshotBuilder::build(m_scratch.path());
        const usize callsBefore = m_disk.calls().size();
        const Judgement judgement = m_chain.judge(named);
        const std::vector<StoreCall> calls(m_disk.calls().begin() +
                                               static_cast<std::ptrdiff_t>(callsBefore),
                                           m_disk.calls().end());
        CHECK(std::ranges::all_of(calls, [](const StoreCall& call) {
            return call.kind == StoreCallKind::Look || call.kind == StoreCallKind::List;
        }));
        CHECK(test::FolderSnapshotBuilder::build(m_scratch.path()) == before);
        return judgement;
    }

    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreRootRuleChain m_chain;
};

} // namespace

TEST_CASE("without a named folder the store is the add-ons' folder beside the executable",
          "[addons][store]") {
    JudgedFolders folders("root-default");
    const std::filesystem::path addons = folders.place("home/addons");

    const Judgement absent = folders.judgeDefault();
    REQUIRE(absent.has_value());
    CHECK(*absent == StoreRoot{.folder = addons, .isDefault = true, .exists = false});

    folders.scratch().file("home/addons/a-stranger.txt", "x");
    const Judgement strange = folders.judgeDefault();
    REQUIRE(strange.has_value());
    CHECK(*strange == StoreRoot{.folder = addons, .isDefault = true, .exists = true});
}

TEST_CASE("a named folder may be absent, empty or hold the lock file", "[addons][store]") {
    JudgedFolders folders("root-named");
    folders.scratch().folder("empty").file("begun/lock").file("begun/a-stranger.txt", "x");

    for (const std::string_view name : {"absent", "absent/deeper", "empty", "begun"}) {
        CAPTURE(name);
        const Judgement judgement = folders.judge(folders.place(name) / "");
        REQUIRE(judgement.has_value());
        CHECK(*judgement == StoreRoot{.folder = folders.place(name),
                                      .isDefault = false,
                                      .exists = !name.starts_with("absent")});
    }
}

TEST_CASE("no folder of the installation may be named as a store except its add-ons' folder",
          "[addons][store]") {
    JudgedFolders folders("root-installation");
    folders.scratch().file("home/data/lock").file("home/lock").file("home/addons/packages/lock");
    REQUIRE(folders.scratch().linkedFolder("way", folders.place("home")));
    const bool hasState = GENERATE(false, true);
    CAPTURE(hasState);
    if (hasState) {
        folders.scratch().file("home/.gdl-launcher/lock").folder("home/.gdl-launcher/journal");
    }

    for (const std::string_view home : {"home", "way", "outside/../home"}) {
        for (const std::string_view inside :
             {"", "/data", "/data/new", "/new", "/new/addons", "/addons-old", "/addons/packages",
              "/addons/new", "/gauntlet", "/.gdl-launcher", "/.gdl-launcher/journal",
              "/.gdl-launcher/new"}) {
            const std::string name = std::string(home) + std::string(inside);
            CAPTURE(name);
            CHECK(folders.faultOf(name) == refusalOf(AddonCode::StoreRootRefused));
        }
    }
}

TEST_CASE("a link that leads into the installation does not hide it", "[addons][store]") {
    JudgedFolders folders("root-link-inside");
    folders.scratch().file("home/data/lock");
    REQUIRE(folders.scratch().linkedFolder("way", folders.place("home/data")));

    CHECK(folders.faultOf("way") == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOf("way/new") == refusalOf(AddonCode::StoreRootRefused));
}

TEST_CASE("a link in the place of the add-ons' folder does not open the folder behind it",
          "[addons][store]") {
    JudgedFolders folders("root-link-behind");
    const std::string_view target = GENERATE("home/data", "home");
    const bool hasLock = GENERATE(false, true);
    CAPTURE(target, hasLock);
    if (hasLock) {
        folders.scratch().file(std::string(target) + "/lock");
    }
    REQUIRE(folders.scratch().linkedFolder("home/addons", folders.place(target)));

    CHECK(folders.faultOf(target) == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOf("home/addons") == refusalOf(AddonCode::StoreLink));
    CHECK(folders.faultOfDefault() == refusalOf(AddonCode::StoreLink));
}

TEST_CASE("the launcher's state folder is refused where a link has put it", "[addons][store]") {
    JudgedFolders folders("root-linked-state");
    folders.scratch().file("state/lock").file("state/journal/lock").file("outside/lock");
    REQUIRE(folders.scratch().linkedFolder("home/.gdl-launcher", folders.place("state")));

    CHECK(folders.faultOf("state") == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOf("state/journal") == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOf("state/new") == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOf("outside") == std::nullopt);
}

TEST_CASE("a named folder is refused when nobody can tell whether the launcher's state holds it",
          "[addons][store]") {
    JudgedFolders folders("root-lost-state");
    folders.scratch().file("outside/lock");
    REQUIRE(folders.scratch().linkedFolder("home/.gdl-launcher", folders.place("nowhere")));

    CHECK(folders.faultOf("outside") == refusalOf(AddonCode::StoreRootRefused));
    CHECK(folders.faultOfDefault() == std::nullopt);
}

TEST_CASE("the installation's add-ons may be named by any path that leads to them",
          "[addons][store]") {
    JudgedFolders folders("root-own-addons");
    REQUIRE(folders.scratch().linkedFolder("way", folders.place("home")));
    const bool exists = GENERATE(false, true);
    CAPTURE(exists);
    if (exists) {
        folders.scratch().file("home/addons/lock");
    }

    for (const std::string_view name :
         {"home/addons", "home/addons/", "way/addons", "home/data/../addons"}) {
        CAPTURE(name);
        const Judgement judgement = folders.judge(folders.place(name));
        REQUIRE(judgement.has_value());
        CHECK(judgement->exists == exists);
        CHECK_FALSE(judgement->isDefault);
    }
}

TEST_CASE("the add-ons' folder that is not there yet is known in another case only on Windows",
          "[addons][store]") {
    const JudgedFolders folders("root-other-case");
#ifdef _WIN32
    CHECK(folders.faultOf("home/ADDONS") == std::nullopt);
#else
    CHECK(folders.faultOf("home/ADDONS") == refusalOf(AddonCode::StoreRootRefused));
#endif
}

TEST_CASE("a named folder with content and without the lock file is somebody else's",
          "[addons][store]") {
    JudgedFolders folders("root-foreign");
    folders.scratch()
        .file("letters/index.json", "{}")
        .folder("holder/lock")
        .file("shouting/LOCK")
        .file("home/addons/index.json", "{}")
        .folder("linked");
    REQUIRE(folders.scratch().linkedFolder("linked/lock", folders.place("outside")));
    REQUIRE(folders.scratch().linkedFolder("letters/packages", folders.place("outside")));

    for (const std::string_view name :
         {"letters", "holder", "shouting", "linked", "home/addons", "home"}) {
        CAPTURE(name);
        CHECK(folders.faultOf(name) ==
              refusalOf(name == "home" ? AddonCode::StoreRootRefused : AddonCode::StoreNotAStore));
    }
}

TEST_CASE("a lock file that is not on this device is still the store's lock file",
          "[addons][store]") {
    JudgedFolders folders("root-remote-lock");
    folders.scratch().file("begun/lock");
    folders.disk().answerLook("begun/lock", lookWith(FilePresence::NotLocal));

    CHECK(folders.faultOf("begun") == std::nullopt);
}

TEST_CASE("a link in the place of the store or of one of its three folders is refused",
          "[addons][store]") {
    JudgedFolders folders("root-links");
    folders.scratch().file("outside/lock").file("outside/marker.txt", "marker");

    SECTION("the root, beside the executable or named") {
        REQUIRE(folders.scratch().linkedFolder("home/addons", folders.place("outside")));
        CHECK(folders.faultOfDefault() == refusalOf(AddonCode::StoreLink));
        for (const std::string_view name :
             {"home/addons", "home/addons/", "home/addons/.", "home/addons/./."}) {
            CAPTURE(name);
            CHECK(folders.faultOf(name) == refusalOf(AddonCode::StoreLink));
        }
    }
    SECTION("a named root that leads to a store, to a stranger or nowhere") {
        folders.scratch().file("letters/a.txt", "a");
        REQUIRE(folders.scratch().linkedFolder("to-store", folders.place("outside")));
        REQUIRE(folders.scratch().linkedFolder("to-letters", folders.place("letters")));
        REQUIRE(folders.scratch().linkedFolder("to-nothing", folders.place("nowhere")));
        CHECK(folders.faultOf("to-store") == refusalOf(AddonCode::StoreLink));
        CHECK(folders.faultOf("to-letters") == refusalOf(AddonCode::StoreLink));
        CHECK(folders.faultOf("to-nothing") == refusalOf(AddonCode::StoreLink));
    }
    SECTION("a named root that leads to the installation's add-ons") {
        folders.scratch().file("home/addons/lock");
        REQUIRE(folders.scratch().linkedFolder("to-own", folders.place("home/addons")));
        CHECK(folders.faultOf("to-own") == refusalOf(AddonCode::StoreLink));
    }
    SECTION("one of the three folders") {
        const std::string inner = GENERATE("packages", "received", "incoming");
        CAPTURE(inner);
        folders.scratch().file("begun/lock").folder("home/addons");
        REQUIRE(folders.scratch().linkedFolder("begun/" + inner, folders.place("outside")));
        REQUIRE(folders.scratch().linkedFolder("home/addons/" + inner, folders.place("nowhere")));
        CHECK(folders.faultOf("begun") == refusalOf(AddonCode::StoreLink));
        CHECK(folders.faultOfDefault() == refusalOf(AddonCode::StoreLink));
    }
    SECTION("a link further up is followed") {
        folders.scratch().folder("outside/packages");
        REQUIRE(folders.scratch().linkedFolder("way", folders.place("outside")));
        CHECK(folders.faultOf("way/packages") == std::nullopt);
    }
}

TEST_CASE("a root that is no folder or cannot be looked at cannot be written", "[addons][store]") {
    JudgedFolders folders("root-unwritable");
    const StoreRootRefusal withNumber{.code = AddonCode::StoreUnwritable, .refusal = kRefusal};

    SECTION("a file") {
        folders.scratch().file("plain", "x").file("home/addons", "x");
        CHECK(folders.faultOf("plain") == refusalOf(AddonCode::StoreUnwritable));
        CHECK(folders.faultOf("home/addons") == refusalOf(AddonCode::StoreUnwritable));
        CHECK(folders.faultOfDefault() == refusalOf(AddonCode::StoreUnwritable));
    }
    SECTION("a file that is not on this device, or something else") {
        const FilePresence presence = GENERATE(FilePresence::NotLocal, FilePresence::Other);
        folders.disk().answerLook("home/addons", lookWith(presence));
        CHECK(folders.faultOfDefault() == refusalOf(AddonCode::StoreUnwritable));
    }
    SECTION("the root is refused by the system") {
        folders.disk().answerLook("home/addons", kUnreadable).answerLook("begun", kUnreadable);
        CHECK(folders.faultOfDefault() == withNumber);
        CHECK(folders.faultOf("begun") == withNumber);
    }
    SECTION("a named root whose names cannot be listed") {
        folders.scratch().file("begun/lock");
        folders.disk().refuse({.kind = StoreCallKind::List, .name = "begun"}, kRefusal);
        CHECK(folders.faultOf("begun") == withNumber);
        CHECK(folders.faultOf("begun") == std::nullopt);
    }
    SECTION("the lock file or one of the three folders is refused by the system") {
        const std::string inner = GENERATE("lock", "packages", "received", "incoming");
        CAPTURE(inner);
        folders.scratch().file("begun/lock");
        folders.disk().answerLook("begun/" + inner, kUnreadable);
        CHECK(folders.faultOf("begun") == withNumber);
    }
}

TEST_CASE("a root whose longest path does not fit is refused before anything is looked at",
          "[addons][store]") {
    JudgedFolders folders("root-long");
    const usize outer = (folders.place("outside") / "").u16string().size();
    REQUIRE(outer < 195);
    const std::filesystem::path longest = folders.place("outside") / std::string(195 - outer, 'a');
    const std::filesystem::path longer = folders.place("outside") / std::string(196 - outer, 'a');

    CHECK(folders.judge(longest).has_value());
    const usize callsBefore = folders.disk().calls().size();
    const Judgement judgement = folders.judge(longer);
#ifdef _WIN32
    REQUIRE_FALSE(judgement.has_value());
    CHECK(judgement.error() == refusalOf(AddonCode::StorePathTooLong));
    CHECK(folders.disk().calls().size() == callsBefore);
#else
    CHECK(judgement.has_value());
    CHECK(folders.disk().calls().size() > callsBefore);
#endif
}

TEST_CASE("no folder is a store when the installation or the named folder has no name",
          "[addons][store]") {
    const JudgedFolders folders("root-nameless");
    CHECK_FALSE(folders.judge("").has_value());

    PlatformStoreFileSystemAdapter disk;
    const StoreRootRuleChain chain(disk, "");
    for (const std::optional<std::filesystem::path>& named :
         {std::optional<std::filesystem::path>(), std::optional(folders.place("outside"))}) {
        const Judgement judgement = chain.judge(named);
        REQUIRE_FALSE(judgement.has_value());
        CHECK(judgement.error() == refusalOf(AddonCode::StoreRootRefused));
    }
}

TEST_CASE("a path lies in the launcher's state only when that folder is there and holds it",
          "[addons][store]") {
    JudgedFolders folders("root-launcher-state");
    const StoreRootRuleChain chain(folders.disk(), folders.place("home"));
    const std::filesystem::path inside = folders.place("home/.gdl-launcher/new.gwad");
    CHECK(chain.visitLauncherState(inside) == FolderAncestry::Outside);
    folders.scratch().folder("home/.gdl-launcher");
    CHECK(chain.visitLauncherState(inside) == FolderAncestry::Inside);
    CHECK(chain.visitLauncherState(folders.place("home/new.gwad")) == FolderAncestry::Outside);
}
