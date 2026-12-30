#include <algorithm>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <array>
#include <cerrno>
#include <system_error>
#include <utility>

#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"

#ifdef _WIN32
#include "ReadDenied.h"
#else
#include "engine/core/SpecialMembers.h"
#endif

namespace {

using namespace gdl;

constexpr FileChange kDone{.outcome = FileChangeOutcome::Done, .refusal = std::nullopt};
constexpr FileChange kNameTaken{.outcome = FileChangeOutcome::NameTaken, .refusal = std::nullopt};
constexpr FileChange kNothingThere{.outcome = FileChangeOutcome::NothingThere,
                                   .refusal = std::nullopt};

FileChange refused(u32 number) {
    return {.outcome = FileChangeOutcome::Refused, .refusal = SystemRefusal{.number = number}};
}

bool isRefusedAsGone(const FileChange& change) {
    return change.outcome == FileChangeOutcome::Refused && change.refusal.has_value() &&
           change.refusal->meaning() == RefusalMeaning::Gone;
}

std::string textOf(const std::filesystem::path& path) {
    const std::vector<u8> bytes = readFile(path);
    return {bytes.begin(), bytes.end()};
}

std::vector<std::string> namesIn(const std::filesystem::path& folder) {
    std::vector<std::string> names;
    std::ranges::transform(FilePresenceAdapter::list(folder).names, std::back_inserter(names),
                           [](const ListedName& entry) { return paths::utf8(entry.name); });
    return names;
}

FilePresence presenceAt(const std::filesystem::path& path) {
    return FilePresenceAdapter::look(path).presence;
}

void makeReadOnly(const std::filesystem::path& file) {
    std::filesystem::permissions(file, std::filesystem::perms::owner_read);
}

TEST_CASE("a file takes the place of another, or a name that is free", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-replace");
    scratch.file("index.new", "new").file("index", "old text");
    const std::filesystem::path index = scratch.path() / "index";

    CHECK(FileMoveAdapter::replace(scratch.path() / "index.new", index) == kDone);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"index"});
    CHECK(textOf(index) == "new");

    CHECK(FileMoveAdapter::replace(index, scratch.path() / "other") == kDone);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"other"});
}

TEST_CASE("a file that takes the place of a link leaves what is behind the link alone",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-replace-link");
    scratch.file("behind.bin", "behind").file("new.bin", "new");
    if (!scratch.symbolicLink("linked.bin", scratch.path() / "behind.bin")) {
        SKIP("this user may not make symbolic links");
    }

    CHECK(FileMoveAdapter::replace(scratch.path() / "new.bin", scratch.path() / "linked.bin") ==
          kDone);
    CHECK(presenceAt(scratch.path() / "linked.bin") == FilePresence::File);
    CHECK(textOf(scratch.path() / "linked.bin") == "new");
    CHECK(textOf(scratch.path() / "behind.bin") == "behind");
}

TEST_CASE("a file moves to a free name, also in another folder", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-free");
    scratch.file("incoming/a.part", "package").folder("packages");
    const std::filesystem::path target = scratch.path() / "packages" / "a.gwad";

    CHECK(FileMoveAdapter::moveToFreeName(scratch.path() / "incoming" / "a.part", target) == kDone);
    CHECK(textOf(target) == "package");
    CHECK(namesIn(scratch.path() / "incoming").empty());
}

TEST_CASE("a move to a name that is taken changes nothing", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-taken");
    scratch.file("a.bin", "a").file("file.bin", "kept").folder("folder");
    REQUIRE(scratch.linkedFolder("dangling", scratch.path() / "nowhere"));
    const std::vector<std::string> before = namesIn(scratch.path());

    for (const char* name : {"file.bin", "folder", "dangling"}) {
        CAPTURE(name);
        CHECK(FileMoveAdapter::moveToFreeName(scratch.path() / "a.bin", scratch.path() / name) ==
              kNameTaken);
    }
    CHECK(namesIn(scratch.path()) == before);
    CHECK(textOf(scratch.path() / "a.bin") == "a");
    CHECK(textOf(scratch.path() / "file.bin") == "kept");
}

TEST_CASE("a name that differs only in the case of its letters is taken where the system says so",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-letters");
    scratch.file("INDEX.JSON", "kept").file("a.bin", "a");

    const FileChange moved =
        FileMoveAdapter::moveToFreeName(scratch.path() / "a.bin", scratch.path() / "index.json");
#ifdef _WIN32
    CHECK(moved == kNameTaken);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"INDEX.JSON", "a.bin"});
#else
    CHECK(moved == kDone);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"INDEX.JSON", "index.json"});
    CHECK(textOf(scratch.path() / "index.json") == "a");
#endif
    CHECK(textOf(scratch.path() / "INDEX.JSON") == "kept");
}

TEST_CASE("a move of a file that is not there, or into a lost folder, is refused",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-gone");
    scratch.file("a.bin", "a");
    const std::filesystem::path missing = scratch.path() / "missing.bin";
    const std::filesystem::path lost = scratch.path() / "lost" / "a.bin";

    CHECK(isRefusedAsGone(FileMoveAdapter::replace(missing, scratch.path() / "b.bin")));
    CHECK(isRefusedAsGone(FileMoveAdapter::moveToFreeName(missing, scratch.path() / "b.bin")));
    CHECK(isRefusedAsGone(FileMoveAdapter::replace(scratch.path() / "a.bin", lost)));
    CHECK(isRefusedAsGone(FileMoveAdapter::moveToFreeName(scratch.path() / "a.bin", lost)));
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"a.bin"});
}

TEST_CASE("a file is removed, and a name with nothing at it is told apart",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-remove");
    scratch.file("a.bin", "a").file("b.bin", "b").file("locked.bin", "read only");
    makeReadOnly(scratch.path() / "locked.bin");

    CHECK(FileMoveAdapter::remove(scratch.path() / "a.bin") == kDone);
    CHECK(FileMoveAdapter::remove(scratch.path() / "locked.bin") == kDone);
    CHECK(FileMoveAdapter::remove(scratch.path() / "a.bin") == kNothingThere);
    CHECK(FileMoveAdapter::remove(scratch.path() / "lost" / "a.bin") == kNothingThere);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"b.bin"});
}

TEST_CASE("a folder is never removed, not even an empty one", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-remove-folder");
    scratch.folder("empty").file("full/a.bin", "a");

    for (const char* name : {"empty", "full"}) {
        CAPTURE(name);
        CHECK(FileMoveAdapter::remove(scratch.path() / name).outcome == FileChangeOutcome::Refused);
    }
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"empty", "full"});
    CHECK(textOf(scratch.path() / "full" / "a.bin") == "a");
}

TEST_CASE("a link is removed itself, and what is behind it stays", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-remove-link");
    scratch.file("real/marker.bin", "marker").folder("empty");
    REQUIRE(scratch.linkedFolder("to-folder", scratch.path() / "real"));
    REQUIRE(scratch.linkedFolder("to-empty", scratch.path() / "empty"));

    CHECK(FileMoveAdapter::remove(scratch.path() / "to-folder") == kDone);
    CHECK(FileMoveAdapter::remove(scratch.path() / "to-empty") == kDone);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"empty", "real"});
    CHECK(textOf(scratch.path() / "real" / "marker.bin") == "marker");

    if (!scratch.symbolicLink("to-file", scratch.path() / "real" / "marker.bin")) {
        SKIP("this user may not make symbolic links");
    }
    CHECK(FileMoveAdapter::remove(scratch.path() / "to-file") == kDone);
    CHECK(textOf(scratch.path() / "real" / "marker.bin") == "marker");
}

TEST_CASE("one folder is made, and none above it", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-folder");
    scratch.file("file.bin", "kept");

    CHECK(FileMoveAdapter::makeFolder(scratch.path() / "made") == kDone);
    CHECK(presenceAt(scratch.path() / "made") == FilePresence::Folder);
    CHECK(FileMoveAdapter::makeFolder(scratch.path() / "made") == kNameTaken);
    CHECK(FileMoveAdapter::makeFolder(scratch.path() / "file.bin") == kNameTaken);
    CHECK(isRefusedAsGone(FileMoveAdapter::makeFolder(scratch.path() / "lost" / "inside")));
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"file.bin", "made"});
}

TEST_CASE("a folder is flushed", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-flush");
    scratch.file("a.bin", "a");

    CHECK(FileMoveAdapter::flushFolder(scratch.path()) == kDone);
}

TEST_CASE("the free space of a volume is told, and a refused question has no number",
          "[platform][file-move]") {
    const test::HostileFolderBuilder scratch("move-space");

    CHECK(FileMoveAdapter::freeBytes(scratch.path()).value_or(0) > 0);
    CHECK_FALSE(FileMoveAdapter::freeBytes(scratch.path() / "lost" / "inside").has_value());
}

#ifdef _WIN32
TEST_CASE("only the two numbers for a name that exists tell a taken name",
          "[platform][file-move]") {
    CHECK(FileMoveAdapter::changeOfRefusal({.number = ERROR_FILE_EXISTS}) == kNameTaken);
    CHECK(FileMoveAdapter::changeOfRefusal({.number = ERROR_ALREADY_EXISTS}) == kNameTaken);
    for (const u32 number : {ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION, ERROR_NOT_SAME_DEVICE}) {
        CHECK(FileMoveAdapter::changeOfRefusal({.number = number}) == refused(number));
    }
}

TEST_CASE("a file that another program holds is neither moved, replaced nor removed",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-held");
    scratch.file("held.bin", "held").file("a.bin", "a");
    const std::filesystem::path held = scratch.path() / "held.bin";
    const std::filesystem::path other = scratch.path() / "a.bin";
    const std::filesystem::path free = scratch.path() / "free.bin";
    {
        const test::ReadDenied holder(held);
        CHECK(FileMoveAdapter::replace(held, other) == refused(ERROR_SHARING_VIOLATION));
        CHECK(FileMoveAdapter::replace(other, held) == refused(ERROR_ACCESS_DENIED));
        CHECK(FileMoveAdapter::moveToFreeName(held, free) == refused(ERROR_SHARING_VIOLATION));
        CHECK(FileMoveAdapter::moveToFreeName(other, held) == kNameTaken);
        CHECK(FileMoveAdapter::remove(held) == refused(ERROR_SHARING_VIOLATION));
    }
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"a.bin", "held.bin"});
    CHECK(textOf(held) == "held");
    CHECK(textOf(other) == "a");
}

TEST_CASE("a file that somebody made read-only is not replaced and keeps its mark",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-read-only");
    scratch.file("new.bin", "new").file("locked.bin", "old");
    const std::filesystem::path locked = scratch.path() / "locked.bin";
    makeReadOnly(locked);

    CHECK(FileMoveAdapter::replace(scratch.path() / "new.bin", locked) ==
          refused(ERROR_ACCESS_DENIED));
    CHECK((GetFileAttributesW(locked.c_str()) & FILE_ATTRIBUTE_READONLY) != 0);
    CHECK(textOf(locked) == "old");
    CHECK(textOf(scratch.path() / "new.bin") == "new");
}

TEST_CASE("a name that is a search pattern removes no other file", "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-pattern");
    scratch.file("a.bin", "a");

    for (const wchar_t* pattern : {L"*", L"?.bin", L"a<", L"a\"bin"}) {
        CHECK(FileMoveAdapter::remove(scratch.path() / pattern) == refused(ERROR_INVALID_NAME));
    }
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"a.bin"});
}
#else
class FolderClosed {
public:
    FolderClosed(std::filesystem::path folder, std::filesystem::perms left)
        : m_folder(std::move(folder)) {
        std::filesystem::permissions(m_folder, left);
    }
    ~FolderClosed() {
        std::error_code ignored;
        std::filesystem::permissions(m_folder, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FolderClosed);

private:
    std::filesystem::path m_folder;
};

constexpr std::filesystem::perms kNoNewNames =
    std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;

bool ignoresPermissions() {
    return geteuid() == 0;
}

std::optional<FileChange> unknownWay(const std::filesystem::path& /*from*/,
                                     const std::filesystem::path& /*to*/) {
    return std::nullopt;
}

constexpr std::array<FileMoveAdapter::MoveWay, 3> kAllWays{
    FileMoveAdapter::moveByFlag, FileMoveAdapter::moveByLink, FileMoveAdapter::moveAfterLook};

TEST_CASE("only the number for a name that exists tells a taken name", "[platform][file-move]") {
    CHECK(FileMoveAdapter::changeOfRefusal({.number = EEXIST}) == kNameTaken);
    for (const u32 number : {EACCES, ENOENT, EXDEV, ENOTEMPTY}) {
        CHECK(FileMoveAdapter::changeOfRefusal({.number = number}) == refused(number));
    }
}

TEST_CASE("a folder flush that the system does not know counts as done", "[platform][file-move]") {
    CHECK(FileMoveAdapter::changeOfFolderFlush({.number = EINVAL}) == kDone);
    CHECK(FileMoveAdapter::changeOfFolderFlush({.number = EBADF}) == kDone);
    CHECK(FileMoveAdapter::changeOfFolderFlush({.number = EIO}) == refused(EIO));
    CHECK(FileMoveAdapter::changeOfFolderFlush({.number = ENOSPC}) == refused(ENOSPC));
}

TEST_CASE("a flush of a folder that is not there, or of a file, is refused",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-flush-lost");
    scratch.file("a.bin", "a");

    CHECK(FileMoveAdapter::flushFolder(scratch.path() / "lost") == refused(ENOENT));
    CHECK(FileMoveAdapter::flushFolder(scratch.path() / "a.bin") == refused(ENOTDIR));
}

TEST_CASE("a file that another handle holds is moved, replaced and removed all the same",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-held");
    scratch.file("held.bin", "held").file("a.bin", "a");
    const std::filesystem::path held = scratch.path() / "held.bin";
    const std::filesystem::path moved = scratch.path() / "moved.bin";
    FileStream holder(held);

    CHECK(FileMoveAdapter::moveToFreeName(held, moved) == kDone);
    CHECK(FileMoveAdapter::replace(scratch.path() / "a.bin", moved) == kDone);
    CHECK(FileMoveAdapter::remove(moved) == kDone);
    CHECK(namesIn(scratch.path()).empty());
    CHECK(holder.readExact(4) == std::vector<u8>{'h', 'e', 'l', 'd'});
}

TEST_CASE("every way to a free name moves a file and stops at a taken one",
          "[platform][file-move]") {
    for (const FileMoveAdapter::MoveWay way : kAllWays) {
        test::HostileFolderBuilder scratch("move-ways");
        scratch.file("a.bin", "a").file("taken.bin", "kept").folder("folder");
        REQUIRE(scratch.symbolicLink("dangling.bin", scratch.path() / "nowhere.bin"));
        const std::filesystem::path source = scratch.path() / "a.bin";

        CHECK(way(source, scratch.path() / "taken.bin") == kNameTaken);
        CHECK(way(source, scratch.path() / "folder") == kNameTaken);
        CHECK(way(source, scratch.path() / "dangling.bin") == kNameTaken);
        CHECK(way(source, scratch.path() / "lost" / "a.bin") == refused(ENOENT));
        CHECK(way(source, scratch.path() / "free.bin") == kDone);
        CHECK(namesIn(scratch.path()) ==
              std::vector<std::string>{"dangling.bin", "folder", "free.bin", "taken.bin"});
        CHECK(textOf(scratch.path() / "free.bin") == "a");
        CHECK(textOf(scratch.path() / "taken.bin") == "kept");
    }
}

TEST_CASE("every way moves a link itself", "[platform][file-move]") {
    for (const FileMoveAdapter::MoveWay way : kAllWays) {
        test::HostileFolderBuilder scratch("move-ways-link");
        scratch.file("real.bin", "real");
        REQUIRE(scratch.symbolicLink("linked.bin", scratch.path() / "real.bin"));

        CHECK(way(scratch.path() / "linked.bin", scratch.path() / "moved.bin") == kDone);
        CHECK(presenceAt(scratch.path() / "moved.bin") == FilePresence::Link);
        CHECK(namesIn(scratch.path()) == std::vector<std::string>{"moved.bin", "real.bin"});
    }
}

TEST_CASE("a way that the system does not know gives no answer, and the next one is tried",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-unknown-way");
    scratch.file("a.bin", "a").file("folder/b.bin", "b").file("taken.bin", "kept");
    const std::filesystem::path source = scratch.path() / "a.bin";
    const std::filesystem::path folder = scratch.path() / "folder";

    CHECK_FALSE(FileMoveAdapter::moveByFlag(folder, folder / "inside").has_value());
    CHECK_FALSE(FileMoveAdapter::moveByLink(folder, scratch.path() / "other").has_value());
    CHECK(FileMoveAdapter::moveToFreeName(folder, folder / "inside") == refused(EINVAL));

    constexpr std::array<FileMoveAdapter::MoveWay, 3> kLinkSecond{
        unknownWay, FileMoveAdapter::moveByLink, unknownWay};
    CHECK(FileMoveAdapter::moveByFirstKnownWay(kLinkSecond, source, scratch.path() / "taken.bin") ==
          kNameTaken);
    CHECK(FileMoveAdapter::moveByFirstKnownWay(kLinkSecond, source, scratch.path() / "free.bin") ==
          kDone);

    constexpr std::array<FileMoveAdapter::MoveWay, 1> kNoWay{unknownWay};
    CHECK(FileMoveAdapter::moveByFirstKnownWay(kNoWay, scratch.path() / "free.bin", source) ==
          refused(ENOSYS));
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"folder", "free.bin", "taken.bin"});
}

TEST_CASE("a file whose first name is already gone after the link keeps its new name",
          "[platform][file-move]") {
    test::HostileFolderBuilder scratch("move-first-name-gone");
    scratch.file("new.bin", "only copy");

    CHECK(FileMoveAdapter::dropFirstNameAfterLink(scratch.path() / "old.bin",
                                                  scratch.path() / "new.bin") == kDone);
    CHECK(namesIn(scratch.path()) == std::vector<std::string>{"new.bin"});
    CHECK(textOf(scratch.path() / "new.bin") == "only copy");
}

TEST_CASE("a file that may not leave its folder has one name afterwards, the old one",
          "[platform][file-move]") {
    if (ignoresPermissions()) {
        SKIP("this user changes folders without permission");
    }
    test::HostileFolderBuilder scratch("move-closed-source");
    scratch.file("closed/a.bin", "a").folder("open");
    const std::filesystem::path source = scratch.path() / "closed" / "a.bin";
    const FolderClosed closed(scratch.path() / "closed", kNoNewNames);

    for (const FileMoveAdapter::MoveWay way : kAllWays) {
        CHECK(way(source, scratch.path() / "open" / "a.bin") == refused(EACCES));
        CHECK(namesIn(scratch.path() / "open").empty());
        CHECK(textOf(source) == "a");
    }
}

TEST_CASE("a name that cannot be looked at is not taken for a free one", "[platform][file-move]") {
    if (ignoresPermissions()) {
        SKIP("this user reads folders without permission");
    }
    test::HostileFolderBuilder scratch("move-closed-target");
    scratch.file("a.bin", "a").file("closed/b.bin", "b");
    const std::filesystem::path closed = scratch.path() / "closed";
    const FolderClosed denied(closed, std::filesystem::perms::none);

    CHECK(FileMoveAdapter::moveAfterLook(scratch.path() / "a.bin", closed / "b.bin") ==
          refused(EACCES));
    CHECK(FileMoveAdapter::remove(closed / "b.bin") == refused(EACCES));
    CHECK(textOf(scratch.path() / "a.bin") == "a");
}
#endif

} // namespace
