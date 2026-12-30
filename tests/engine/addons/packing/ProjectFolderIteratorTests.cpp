#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <system_error>

#include <sys/stat.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

using namespace gdl;

namespace {

EscapedText escaped(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

RefusalValue text(const char* value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = value};
}

ProjectFolderListing listed(const test::HostileFolderBuilder& folder) {
    return ProjectFolderIterator::list(folder.path(), escaped("walk"));
}

std::vector<std::string> names(const ProjectFolderListing& listing) {
    std::vector<std::string> result;
    result.reserve(listing.files.size());
    for (const ProjectFile& file : listing.files) {
        result.push_back(file.name);
    }
    return result;
}

} // namespace

TEST_CASE("a folder is listed by the bytes of its files' relative names",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder folder("listing-order");
    folder.file("shared/z.json")
        .file("shared/\xC3\xA9.json")
        .file("shared-notes.txt")
        .file("local/deep/b c.json", "deep")
        .file("Zebra.txt")
        .file("local/a!.json")
        .file("local/a c.json")
        .file("addon.json")
        .folder("empty");
    const ProjectFolderListing listing = listed(folder);
    CHECK(listing.complete);
    CHECK(listing.findings.empty());
    CHECK(listing.links.empty());
    CHECK(names(listing) == std::vector<std::string>{"Zebra.txt", "addon.json", "local/a c.json",
                                                     "local/a!.json", "local/deep/b c.json",
                                                     "shared-notes.txt", "shared/z.json",
                                                     "shared/\xC3\xA9.json"});
    REQUIRE(listing.files.size() == 8);
    CHECK(readTextFile(listing.files.at(4).path) == "deep");
}

TEST_CASE("an entry whose name begins with a dot is passed over with all that is under it",
          "[addons][packing][listing]") {
    const test::HostileFolderBuilder outside("listing-dots-outside");
    test::HostileFolderBuilder folder("listing-dots");
    folder.file("addon.json")
        .file(".luaurc")
        .file(".gdl/types.luau")
        .file("shared/.git/config")
        .file("shared/a.b.json");
    REQUIRE(folder.linkedFolder(".linked", outside.path()));
    const ProjectFolderListing listing = listed(folder);
    CHECK(listing.complete);
    CHECK(listing.findings.empty());
    CHECK(listing.links.empty());
    CHECK(names(listing) == std::vector<std::string>{"addon.json", "shared/a.b.json"});
}

TEST_CASE("a link to a folder is a finding and nothing behind it is listed",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder outside("listing-link-outside");
    outside.file("a.json").file("deeper/b.json");
    test::HostileFolderBuilder folder("listing-link");
    folder.file("addon.json");
    REQUIRE(folder.linkedFolder("shared/more here", outside.path()));
    REQUIRE(folder.linkedFolder("local/art", outside.path()));
    const ProjectFolderListing listing = listed(folder);
    CHECK(listing.complete);
    CHECK(names(listing) == std::vector<std::string>{"addon.json"});
    CHECK(listing.links == std::vector<std::string>{"local/art", "shared/more here"});
    CHECK(listing.findings ==
          std::vector<Finding>{Finding{.path = escaped("walk/local/art"),
                                       .code = AddonCode::PackLink,
                                       .values = {text("local/art")}},
                               Finding{.path = escaped("walk/shared/more here"),
                                       .code = AddonCode::PackLink,
                                       .values = {text("shared/more%20here")}}});
}

TEST_CASE("a link to a file is a finding, also where it stands for the manifest",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder outside("listing-file-link-outside");
    outside.file("addon.json");
    test::HostileFolderBuilder folder("listing-file-link");
    if (!folder.symbolicLink("addon.json", outside.path() / "addon.json")) {
        SKIP("this system does not let the test make a symbolic link");
    }
    const ProjectFolderListing listing = listed(folder);
    CHECK(listing.files.empty());
    CHECK(listing.findings == std::vector<Finding>{Finding{.path = escaped("walk/addon.json"),
                                                           .code = AddonCode::PackLink,
                                                           .values = {text("addon.json")}},
                                                   Finding{.path = escaped("walk"),
                                                           .code = AddonCode::PackNoManifest}});
}

#ifndef _WIN32
TEST_CASE("an entry that is neither file nor folder nor link is refused like a link",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder folder("listing-pipe");
    folder.file("addon.json");
    REQUIRE(mkfifo((folder.path() / "pipe").c_str(), S_IRUSR | S_IWUSR) == 0);
    const ProjectFolderListing listing = listed(folder);
    CHECK(names(listing) == std::vector<std::string>{"addon.json"});
    CHECK(listing.findings == std::vector<Finding>{Finding{.path = escaped("walk/pipe"),
                                                           .code = AddonCode::PackLink,
                                                           .values = {text("pipe")}}});
}
#endif

TEST_CASE("the folder that the author names may itself be reached through a link",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder real("listing-real");
    real.file("addon.json").file("shared/a.json");
    test::HostileFolderBuilder holder("listing-holder");
    REQUIRE(holder.linkedFolder("walk", real.path()));
    const ProjectFolderListing listing =
        ProjectFolderIterator::list(holder.path() / "walk", escaped("walk"));
    CHECK(listing.findings.empty());
    CHECK(names(listing) == std::vector<std::string>{"addon.json", "shared/a.json"});
}

TEST_CASE("a folder without the manifest's exact name at its top says so once",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder folder("listing-no-manifest");
    folder.file("Addon.json").file("shared/addon.json");
    const ProjectFolderListing listing =
        ProjectFolderIterator::list(folder.path(), escaped("walk/"));
    CHECK(listing.complete);
    CHECK(names(listing) == std::vector<std::string>{"Addon.json", "shared/addon.json"});
    CHECK(listing.findings == std::vector<Finding>{Finding{.path = escaped("walk/"),
                                                           .code = AddonCode::PackNoManifest}});
}

TEST_CASE("files, folders and hidden entries count together towards the bound of 4096",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder folder("listing-bound");
    folder.file("addon.json").file(".hidden").file("shared/a.json").emptyFiles(4'092);
    const ProjectFolderListing atTheBound = listed(folder);
    CHECK(atTheBound.complete);
    CHECK(atTheBound.findings.empty());
    CHECK(atTheBound.files.size() == 4'094);

    folder.file("one-more.txt");
    const ProjectFolderListing beyond = listed(folder);
    CHECK_FALSE(beyond.complete);
    CHECK(beyond.files.empty());
    CHECK(beyond.findings == std::vector<Finding>{Finding{.path = escaped("walk"),
                                                          .code = AddonCode::PackTooManyFiles,
                                                          .values = {integer(4'097)}}});
}

TEST_CASE("a folder that cannot be read ends without files and with the system's number",
          "[addons][packing][listing]") {
    const test::HostileFolderBuilder folder("listing-unreadable");
    const ProjectFolderListing listing =
        ProjectFolderIterator::list(folder.path() / "not-there", escaped("not-there"));
    CHECK_FALSE(listing.complete);
    CHECK(listing.files.empty());
    CHECK(listing.findings == std::vector<Finding>{Finding{.path = escaped("not-there"),
                                                           .code = AddonCode::FileUnreadable,
                                                           .values = {integer(2)}}});
}

#ifndef _WIN32
TEST_CASE("a folder inside that cannot be read is named and leaves no half listing",
          "[addons][packing][listing]") {
    test::HostileFolderBuilder folder("listing-closed");
    folder.file("addon.json").file("shared/a.json").file("local/b.json");
    std::filesystem::permissions(folder.path() / "shared", std::filesystem::perms::none);
    std::error_code readable;
    const std::filesystem::directory_iterator opened(folder.path() / "shared", readable);
    const ProjectFolderListing listing = listed(folder);
    std::filesystem::permissions(folder.path() / "shared", std::filesystem::perms::owner_all);
    if (!readable) {
        SKIP("this user reads folders without permission");
    }
    CHECK_FALSE(listing.complete);
    CHECK(listing.files.empty());
    CHECK(listing.findings == std::vector<Finding>{Finding{.path = escaped("walk/shared"),
                                                           .code = AddonCode::FileUnreadable,
                                                           .values = {integer(13)}}});
}
#endif
