#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <memory>

#include <windows.h> // IWYU pragma: keep
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/File.h"
#include "engine/platform/FolderAncestryVisitor.h"

#include "ReadDenied.h"

namespace {

using namespace gdl;

FolderAncestry told(const std::filesystem::path& folder, const std::filesystem::path& path) {
    return FolderAncestryVisitor(folder).visit(path);
}

TEST_CASE("a folder holds itself and what lies below it, and nothing else",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-plain");
    scratch.file("home/addons/packages/a.bin").file("home/addons-old/a.bin").file("home/a.bin");
    const std::filesystem::path addons = scratch.path() / "home" / "addons";

    for (const std::string_view inside : {"", ".", "packages", "packages/", "packages/a.bin",
                                          "packages/..", "../addons-old/../addons/packages"}) {
        CAPTURE(inside);
        CHECK(told(addons, addons / inside) == FolderAncestry::Inside);
        CHECK(told(addons / "", addons / inside) == FolderAncestry::Inside);
    }
    for (const std::string_view outside :
         {"..", "../..", "../a.bin", "../addons-old", "../addons-old/a.bin", "packages/../.."}) {
        CAPTURE(outside);
        CHECK(told(addons, addons / outside) == FolderAncestry::Outside);
    }
    CHECK(told(addons / "packages", addons) == FolderAncestry::Outside);
    CHECK(told(scratch.path().root_path(), addons / "packages") == FolderAncestry::Inside);
}

TEST_CASE("a path that is not there yet is told by the nearest folder that is",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-not-yet");
    scratch.folder("addons/packages").file("plain.bin", "x");
    const std::filesystem::path addons = scratch.path() / "addons";

    for (const std::string_view inside :
         {"new.bin", "new/", "new/deeper/new.bin", "packages/new.bin", "new/../new.bin"}) {
        CAPTURE(inside);
        CHECK(told(addons, addons / inside) == FolderAncestry::Inside);
    }
    for (const std::string_view outside : {"new.bin", "new/addons/new.bin", "addons-new/new.bin",
                                           "plain.bin/new.bin", "addons/new/../../new.bin"}) {
        CAPTURE(outside);
        CHECK(told(addons, scratch.path() / outside) == FolderAncestry::Outside);
    }
}

TEST_CASE("a second path to a folder leads to the same answer", "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-linked");
    scratch.file("home/addons/packages/a.bin").folder("elsewhere");
    REQUIRE(scratch.linkedFolder("way", scratch.path() / "home" / "addons"));
    REQUIRE(scratch.linkedFolder("deep", scratch.path() / "home" / "addons" / "packages"));
    REQUIRE(scratch.linkedFolder("home/addons/out", scratch.path() / "elsewhere"));
    const std::filesystem::path addons = scratch.path() / "home" / "addons";
    const std::filesystem::path way = scratch.path() / "way";
    const std::filesystem::path deep = scratch.path() / "deep";

    for (const std::string_view inside : {"", "packages/a.bin", "new.bin", "new/new.bin"}) {
        CAPTURE(inside);
        CHECK(told(addons, way / inside) == FolderAncestry::Inside);
        CHECK(told(way, addons / inside) == FolderAncestry::Inside);
        CHECK(told(way, way / inside) == FolderAncestry::Inside);
        CHECK(told(addons, deep / inside) == FolderAncestry::Inside);
    }
    CHECK(told(way, scratch.path() / "home") == FolderAncestry::Outside);
    CHECK(told(way, scratch.path() / "new.bin") == FolderAncestry::Outside);
    CHECK(told(addons, addons / "out" / "new.bin") == FolderAncestry::Outside);
    CHECK(told(way, way / "out") == FolderAncestry::Outside);
    CHECK(told(scratch.path() / "elsewhere", addons / "out" / "new.bin") == FolderAncestry::Inside);
}

TEST_CASE("a path that comes back from a folder that is not there is followed through a link",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-back");
    scratch.folder("addons/packages");
    REQUIRE(scratch.linkedFolder("deep", scratch.path() / "addons" / "packages"));

    CHECK(told(scratch.path() / "addons", scratch.path() / "missing" / ".." / "deep" / "new" /
                                              "new.bin") == FolderAncestry::Inside);
}

TEST_CASE("a way back out of a link leads where the system itself goes",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-out-of-link");
    scratch.folder("addons/packages");
    REQUIRE(scratch.linkedFolder("deep", scratch.path() / "addons" / "packages"));
    const std::filesystem::path back = scratch.path() / "deep" / "..";
    writeTextFile(back / "marker.bin", "marker");
    const bool isInside = std::filesystem::exists(scratch.path() / "addons" / "marker.bin");
    REQUIRE(isInside != std::filesystem::exists(scratch.path() / "marker.bin"));

    const FolderAncestry expected = isInside ? FolderAncestry::Inside : FolderAncestry::Outside;
    CHECK(told(scratch.path() / "addons", back / "marker.bin") == expected);
    CHECK(told(scratch.path() / "addons", back / "new.bin") == expected);
    CHECK(told(scratch.path() / "addons", back / "new" / "new.bin") == expected);
}

TEST_CASE("a name in another case is the same folder only where the system says so",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-case");
    scratch.folder("Home/Addons");
    const std::filesystem::path addons = scratch.path() / "Home" / "Addons";
    const std::filesystem::path other = scratch.path() / "hOME" / "aDDONS";
    const bool isSame = std::filesystem::exists(other);

    CHECK(told(addons, other / "new.bin") ==
          (isSame ? FolderAncestry::Inside : FolderAncestry::Outside));
    CHECK(told(other, addons / "new.bin") ==
          (isSame ? FolderAncestry::Inside : FolderAncestry::CannotTell));
#ifdef _WIN32
    CHECK(isSame);
#endif
}

TEST_CASE("a relative path is told from the folder the program works in",
          "[platform][folder-ancestry]") {
    const std::filesystem::path here = std::filesystem::current_path();
    CHECK(told(here, ".") == FolderAncestry::Inside);
    CHECK(told(".", here / "a-name-that-is-not-there") == FolderAncestry::Inside);
    CHECK(told(".", "a-name-that-is-not-there") == FolderAncestry::Inside);
    CHECK(told(here, "..") == FolderAncestry::Outside);
}

TEST_CASE("nothing can be told about a folder that is not there or is a file",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-no-folder");
    scratch.file("plain.bin", "x");

    for (const std::string_view folder : {"addons", "plain.bin"}) {
        CAPTURE(folder);
        CHECK(told(scratch.path() / folder, scratch.path() / folder) == FolderAncestry::CannotTell);
        CHECK(told(scratch.path() / folder, scratch.path() / folder / "a.bin") ==
              FolderAncestry::CannotTell);
        CHECK(told(scratch.path() / folder, scratch.path()) == FolderAncestry::CannotTell);
    }
    CHECK(told("", scratch.path()) == FolderAncestry::CannotTell);
    CHECK(told(scratch.path(), "") == FolderAncestry::CannotTell);
}

TEST_CASE("nothing can be told through a link that leads nowhere or to itself",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-lost-link");
    scratch.folder("addons");
    REQUIRE(scratch.linkedFolder("lost", scratch.path() / "addons" / "nowhere"));
    REQUIRE(scratch.linkedFolder("circle", scratch.path() / "circle"));

    for (const std::string_view link : {"lost", "lost/", "lost/new.bin", "circle/new.bin"}) {
        CAPTURE(link);
        CHECK(told(scratch.path() / "addons", scratch.path() / link) == FolderAncestry::CannotTell);
        CHECK(told(scratch.path() / link, scratch.path() / "addons") == FolderAncestry::CannotTell);
    }
}

TEST_CASE("a file that nobody may read is told by its folders", "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-held");
    scratch.file("addons/held.bin", "held").folder("elsewhere");
    const std::filesystem::path held = scratch.path() / "addons" / "held.bin";
    const test::ReadDenied denied(held);

    CHECK(told(scratch.path() / "addons", held) == FolderAncestry::Inside);
    CHECK(told(scratch.path() / "elsewhere", held) == FolderAncestry::Outside);
}

#ifdef _WIN32
struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

class BackupRightLaidDown {
public:
    BackupRightLaidDown() {
        HANDLE token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token) ==
            FALSE) {
            return;
        }
        m_token.reset(token);
        TOKEN_PRIVILEGES without{};
        without.PrivilegeCount = 1;
        LookupPrivilegeValueW(nullptr, L"SeBackupPrivilege", &without.Privileges[0].Luid);
        DWORD length = sizeof(m_before);
        AdjustTokenPrivileges(token, FALSE, &without, sizeof(m_before), &m_before, &length);
    }
    ~BackupRightLaidDown() {
        AdjustTokenPrivileges(m_token.get(), FALSE, &m_before, 0, nullptr, nullptr);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(BackupRightLaidDown);

private:
    std::unique_ptr<void, HandleCloser> m_token;
    TOKEN_PRIVILEGES m_before{};
};

bool setRights(const std::filesystem::path& folder, ACL* rights) {
    SECURITY_DESCRIPTOR descriptor{};
    return InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) != FALSE &&
           SetSecurityDescriptorDacl(&descriptor, TRUE, rights, FALSE) != FALSE &&
           SetFileSecurityW(folder.c_str(), DACL_SECURITY_INFORMATION, &descriptor) != FALSE;
}

class FolderClosed {
public:
    explicit FolderClosed(std::filesystem::path folder) : m_folder(std::move(folder)) {
        ACL nobody{};
        InitializeAcl(&nobody, sizeof(nobody), ACL_REVISION);
        setRights(m_folder, &nobody);
    }
    ~FolderClosed() { setRights(m_folder, nullptr); }
    GDL_NON_COPYABLE_NON_MOVABLE(FolderClosed);

private:
    std::filesystem::path m_folder;
    BackupRightLaidDown m_withoutBackup;
};
#else
class FolderClosed {
public:
    explicit FolderClosed(std::filesystem::path folder) : m_folder(std::move(folder)) {
        std::filesystem::permissions(m_folder, std::filesystem::perms::none);
    }
    ~FolderClosed() {
        std::error_code ignored;
        std::filesystem::permissions(m_folder, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FolderClosed);

private:
    std::filesystem::path m_folder;
};
#endif

bool isListed(const std::filesystem::path& folder) {
    std::error_code refused;
    const std::filesystem::directory_iterator names(folder, refused);
    return !refused;
}

TEST_CASE("a folder that cannot be read is never told as outside", "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-closed");
    scratch.file("closed/inner/deep/a.bin").folder("elsewhere");
    const std::filesystem::path closed = scratch.path() / "closed";
    const FolderClosed innerDenied(closed / "inner");
    const FolderClosed denied(closed);
    if (isListed(closed)) {
        SKIP("this user reads folders without permission");
    }

    CHECK(told(scratch.path() / "elsewhere", closed / "inner" / "deep" / "a.bin") ==
          FolderAncestry::CannotTell);
    CHECK(told(closed / "inner", scratch.path() / "elsewhere") == FolderAncestry::CannotTell);
    CHECK(told(closed, closed) == FolderAncestry::Inside);
    CHECK(told(scratch.path() / "elsewhere", closed) == FolderAncestry::Outside);
}

#ifdef _WIN32
constexpr usize kLongestPath = 259;

TEST_CASE("nothing can be told about a path that a link makes too long for the system",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-too-deep");
    const std::string longName(120, 'n');
    scratch.folder(longName).folder("elsewhere");
    REQUIRE(scratch.linkedFolder("way", scratch.path() / longName));
    scratch.file("way/" + longName + "/addons/index.json", "{}");
    const std::filesystem::path addons = scratch.path() / "way" / longName / "addons";
    CHECK(addons.native().size() <= kLongestPath);
    CHECK(std::filesystem::canonical(addons).native().size() > kLongestPath);

    for (const std::string_view name : {"", "index.json", "new.bin", "new/new.bin"}) {
        CAPTURE(name);
        CHECK(told(addons, addons / name) == FolderAncestry::CannotTell);
        CHECK(told(scratch.path() / "elsewhere", addons / name) == FolderAncestry::CannotTell);
    }
    CHECK(told(addons, scratch.path() / "elsewhere") == FolderAncestry::Outside);

    std::error_code refused;
    std::filesystem::remove_all(scratch.path() / "way" / longName, refused);
    CHECK_FALSE(refused);
}

TEST_CASE("the longest path that the system takes is told, and one letter more is not",
          "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-longest");
    scratch.folder("addons");
    const std::filesystem::path addons = std::filesystem::canonical(scratch.path() / "addons");
    const std::string longest(kLongestPath - (addons / "").native().size(), 'n');

    CHECK(told(addons, addons / longest) == FolderAncestry::Inside);
    writeTextFile(addons / longest, "x");
    CHECK(told(addons, addons / longest) == FolderAncestry::Inside);
    CHECK(told(addons, addons / (longest + "n")) == FolderAncestry::CannotTell);
}

TEST_CASE("a path on a network share is told up to the share", "[platform][folder-ancestry]") {
    test::HostileFolderBuilder scratch("ancestry-share");
    scratch.file("addons/a.bin").folder("elsewhere");
    std::filesystem::path shared = L"\\\\localhost\\";
    shared += scratch.path().native().substr(0, 1) + L"$";
    shared += scratch.path().native().substr(2);
    std::error_code refused;
    if (!std::filesystem::is_directory(shared, refused)) {
        SKIP("this machine does not share its drives with itself");
    }

    CHECK(told(shared / "addons", shared / "addons" / "new.bin") == FolderAncestry::Inside);
    CHECK(told(shared / "addons", shared / "elsewhere" / "new.bin") == FolderAncestry::Outside);
    CHECK(told(scratch.path() / "addons", shared / "elsewhere") == FolderAncestry::Outside);
    CHECK(told(shared.root_path(), shared) == FolderAncestry::CannotTell);
}

TEST_CASE("nothing can be told about a device or a drive that is not there",
          "[platform][folder-ancestry]") {
    const test::HostileFolderBuilder scratch("ancestry-device");
    CHECK(told(scratch.path(), "NUL") == FolderAncestry::CannotTell);
    for (const wchar_t* drive : {L"A:\\", L"B:\\", L"Q:\\"}) {
        if (GetDriveTypeW(drive) == DRIVE_NO_ROOT_DIR) {
            CHECK(told(scratch.path(), std::filesystem::path(drive) / "a" / "b.bin") ==
                  FolderAncestry::CannotTell);
        }
    }
}
#endif

} // namespace
