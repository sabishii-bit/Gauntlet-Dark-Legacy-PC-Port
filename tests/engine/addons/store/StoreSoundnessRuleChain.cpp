#include "engine/addons/store/StoreSoundnessRuleChain.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"

namespace gdl::test {

namespace {

using Json = nlohmann::ordered_json;
using Complaints = std::vector<StoreComplaint>;

constexpr std::array<std::string_view, 17> kQuestionWords{
    "the index is neither the old one nor a published one",
    "a foreign name was touched",
    "a new package has no entry",
    "the store does not open as a writer",
    "something is still pending",
    "an entry and its file do not meet",
    "the list is not the expected one",
    "a package was promoted or lost",
    "an add-on is switched on that was off, or two versions are",
    "the next opening changes the folder",
    "the act done again does not end as planned",
    "the calls are not as planned",
    "a refusal is not told as planned",
    "the act goes on after a refusal",
    "the list in memory is not the one on disk",
    "a short refusal is not outlasted",
    "something was thrown"};

constexpr usize kDigitsOfAName = 16;
constexpr usize kShortestAddonId = 3;
constexpr usize kLongestAddonId = 32;
constexpr std::string_view kPackageEnd = ".gwad";
constexpr std::string_view kArrivalEnd = ".part";
constexpr std::string_view kPackages = "packages";
constexpr std::string_view kReceived = "received";
constexpr std::string_view kIncoming = "incoming";
constexpr std::array<std::string_view, 2> kPendingIndexes{"index.json.new",
                                                          "index.json.previous.new"};
constexpr std::array<std::string_view, 9> kNamesInTheRoot{"lock",
                                                          "index.json",
                                                          "index.json.previous",
                                                          "index.json.damaged",
                                                          kPendingIndexes[0],
                                                          kPendingIndexes[1],
                                                          kPackages,
                                                          kReceived,
                                                          kIncoming};

bool isLetter(char character) {
    return character >= 'a' && character <= 'z';
}

bool isDigit(char character) {
    return character >= '0' && character <= '9';
}

bool isHexadecimal(std::string_view text) {
    return text.size() == kDigitsOfAName && std::ranges::all_of(text, [](char character) {
               return isDigit(character) || (character >= 'a' && character <= 'f');
           });
}

bool isAddonId(std::string_view text) {
    return text.size() >= kShortestAddonId && text.size() <= kLongestAddonId &&
           isLetter(text.front()) && std::ranges::all_of(text, [](char character) {
               return isLetter(character) || isDigit(character) || character == '-';
           });
}

bool isPackageFolder(std::string_view folder) {
    return folder == kPackages || folder == kReceived;
}

struct StoreName {
    std::string folder;
    std::string file;
    std::string whole;

    explicit StoreName(const std::filesystem::path& name)
        : folder(paths::genericUtf8(name.parent_path())), file(paths::utf8(name.filename())),
          whole(paths::genericUtf8(name)) {}

    bool isPackage() const {
        return isPackageFolder(folder) && StoreSoundnessRuleChain::isPackageName(file);
    }
    bool isPending() const {
        return (folder == kIncoming && StoreSoundnessRuleChain::isArrivalName(file)) ||
               std::ranges::contains(kPendingIndexes, whole);
    }
    bool isForeign() const {
        return !isPackage() && !isPending() && !std::ranges::contains(kNamesInTheRoot, whole);
    }
};

std::vector<SnapshotEntry> foreignIn(const StorePicture& picture) {
    std::vector<SnapshotEntry> foreign;
    std::ranges::copy_if(
        picture.folder.entries, std::back_inserter(foreign),
        [](const SnapshotEntry& entry) { return StoreName(entry.name).isForeign(); });
    return foreign;
}

struct LyingPackage {
    std::string folder;
    std::string file;
    std::string digest;
};

std::vector<LyingPackage> packagesIn(const StorePicture& picture) {
    std::vector<LyingPackage> packages;
    for (const SnapshotEntry& entry : picture.folder.entries) {
        const StoreName name(entry.name);
        if (name.isPackage()) {
            packages.push_back({.folder = name.folder, .file = name.file, .digest = entry.digest});
        }
    }
    return packages;
}

bool liesIn(const std::vector<LyingPackage>& packages, std::string_view folder,
            std::string_view file) {
    return std::ranges::any_of(packages, [&](const LyingPackage& package) {
        return package.folder == folder && package.file == file;
    });
}

bool names(const std::optional<ListedAddons>& list, std::string_view file) {
    return list && std::ranges::contains(*list, file, &ListedAddon::fileName);
}

template <class Member> bool readMember(const Json& element, std::string_view key, Member& member) {
    const auto found = element.find(key);
    if (found == element.end()) {
        return false;
    }
    const auto* const value = found->get_ptr<const Member*>();
    if (value != nullptr) {
        member = *value;
    }
    return value != nullptr;
}

std::optional<ListedAddon> listedAddonIn(const Json& element) {
    ListedAddon listed;
    listed.text = element.dump();
    const bool isWhole = element.is_object() && readMember(element, "id", listed.id) &&
                         readMember(element, "addon", listed.addon) &&
                         readMember(element, "state", listed.state) &&
                         readMember(element, "enabled", listed.enabled) &&
                         readMember(element, "removing", listed.removing) &&
                         readMember(element, "problem", listed.problem);
    return isWhole ? std::optional(listed) : std::nullopt;
}

struct ReadList {
    ListedAddons entries;
    bool isWhole = false;
};

ReadList readListIn(std::string_view text) {
    const Json index = Json::parse(text, nullptr, false);
    const auto packages = index.find("packages");
    ReadList list;
    if (packages == index.end() || !packages->is_array()) {
        return list;
    }
    for (const Json& element : *packages) {
        const std::optional<ListedAddon> listed = listedAddonIn(element);
        if (listed) {
            list.entries.push_back(*listed);
        }
    }
    list.isWhole = list.entries.size() == packages->size();
    return list;
}

std::optional<ListedAddons> listIn(std::string_view text) {
    const ReadList list = readListIn(text);
    return list.isWhole ? std::optional(list.entries) : std::nullopt;
}

std::optional<std::string> fileText(const std::filesystem::path& path) {
    const FilePresence presence = FilePresenceAdapter::look(path).presence;
    return presence == FilePresence::File ? std::optional(readTextFile(path)) : std::nullopt;
}

std::optional<ListedAddons> listOf(const std::optional<std::string>& text) {
    return text ? listIn(*text) : ListedAddons{};
}

std::string textOf(const std::optional<ListedAddons>& list) {
    if (!list) {
        return "no list that can be read";
    }
    std::string text = std::format("{} entries", list->size());
    for (const ListedAddon& listed : *list) {
        text += "\n  " + listed.text;
    }
    return text;
}

std::optional<std::string> digestOf(const StorePicture& picture, std::string_view name) {
    const auto found = std::ranges::find(picture.folder.entries, std::filesystem::path(name),
                                         &SnapshotEntry::name);
    return found == picture.folder.entries.end() ? std::nullopt : std::optional(found->digest);
}

bool isSetAside(const StorePicture& before, const StorePicture& now) {
    return before.index && before.index->size() > StoreLimits::kMostIndexBytes && !now.index &&
           digestOf(before, "index.json") == digestOf(now, "index.json.damaged");
}

bool isStillEmpty(const StorePicture& before, const StorePicture& now) {
    return !before.index && packagesIn(before).empty() && now.list && now.list->empty();
}

bool hasOnlyRenewedTheEarlierList(const StorePicture& first, const StorePicture& second) {
    const auto withoutTheEarlierList = [](FolderSnapshot folder) {
        std::erase_if(folder.entries, [](const SnapshotEntry& entry) {
            return entry.name == std::filesystem::path("index.json.previous");
        });
        return folder;
    };
    return first.index &&
           digestOf(second, "index.json.previous") == digestOf(first, "index.json") &&
           withoutTheEarlierList(first.folder) == withoutTheEarlierList(second.folder);
}

void askForTheIndex(Complaints& complaints, const StorePicture& before,
                    std::span<const std::string> publishedIndexes, const StorePicture& now) {
    const bool isPublished = now.index && std::ranges::contains(publishedIndexes, *now.index);
    if (now.index != before.index && !isPublished && !isSetAside(before, now) &&
        !isStillEmpty(before, now)) {
        complaints.push_back(
            {.question = StoreQuestion::IndexIsOldOrNew, .about = now.index.value_or("no index")});
    }
}

void askForForeignNames(Complaints& complaints, const StorePicture& before,
                        const StorePicture& now) {
    const std::vector<SnapshotEntry> old = foreignIn(before);
    const std::vector<SnapshotEntry> found = foreignIn(now);
    std::set<std::string> touched;
    for (const SnapshotEntry& entry : old) {
        if (!std::ranges::contains(found, entry)) {
            touched.insert(paths::genericUtf8(entry.name));
        }
    }
    for (const SnapshotEntry& entry : found) {
        if (!std::ranges::contains(old, entry)) {
            touched.insert(paths::genericUtf8(entry.name));
        }
    }
    for (const std::string& name : touched) {
        complaints.push_back({.question = StoreQuestion::ForeignNamesAreUntouched, .about = name});
    }
}

void askForNewPackages(Complaints& complaints, const StorePicture& before,
                       const StorePicture& now) {
    const std::vector<LyingPackage> old = packagesIn(before);
    for (const LyingPackage& package : packagesIn(now)) {
        if (!liesIn(old, package.folder, package.file) && !names(now.list, package.file) &&
            !names(now.earlierList, package.file)) {
            complaints.push_back({.question = StoreQuestion::EachNewPackageIsNamed,
                                  .about = package.folder + "/" + package.file});
        }
    }
}

void askForPendingNames(Complaints& complaints, const StorePicture& now) {
    for (const SnapshotEntry& entry : now.folder.entries) {
        const StoreName name(entry.name);
        if (name.isPending()) {
            complaints.push_back(
                {.question = StoreQuestion::NothingIsPending, .about = name.whole});
        }
    }
}

bool meetsItsFile(const ListedAddon& listed, const std::vector<LyingPackage>& packages,
                  const PlayersWish& wish) {
    if (listed.removing) {
        return wish.deletionIsStillRefused;
    }
    const std::string_view folder = listed.state == "installed" ? kPackages : kReceived;
    return !listed.problem.empty() || liesIn(packages, folder, listed.fileName());
}

void askForFiles(Complaints& complaints, const PlayersWish& wish, const StorePicture& now) {
    const std::vector<LyingPackage> packages = packagesIn(now);
    for (const ListedAddon& listed : now.list.value_or(ListedAddons{})) {
        if (!meetsItsFile(listed, packages, wish)) {
            complaints.push_back(
                {.question = StoreQuestion::EntriesMeetTheirFiles, .about = listed.text});
        }
    }
    for (const LyingPackage& package : packages) {
        if (!names(now.list, package.file)) {
            complaints.push_back({.question = StoreQuestion::EntriesMeetTheirFiles,
                                  .about = package.folder + "/" + package.file});
        }
    }
}

std::set<std::string> receivedNamesIn(const StorePicture& picture) {
    std::set<std::string> names;
    for (const LyingPackage& package : packagesIn(picture)) {
        if (package.folder == kReceived) {
            names.insert(package.file);
        }
    }
    for (const ListedAddon& listed : picture.list.value_or(ListedAddons{})) {
        if (listed.state == kReceived) {
            names.insert(listed.fileName());
        }
    }
    return names;
}

void askForPromotions(Complaints& complaints, const StorePicture& before, const PlayersWish& wish,
                      const StorePicture& now) {
    const std::vector<LyingPackage> old = packagesIn(before);
    const std::vector<LyingPackage> packages = packagesIn(now);
    const ListedAddons list = now.list.value_or(ListedAddons{});
    const ListedAddons oldList = before.list.value_or(ListedAddons{});
    const auto isInstalledIn = [](const ListedAddons& entries, std::string_view file) {
        return std::ranges::any_of(entries, [&](const ListedAddon& listed) {
            return listed.state == "installed" && listed.fileName() == file;
        });
    };
    for (const std::string& file : receivedNamesIn(before)) {
        const bool isMoved = liesIn(packages, kPackages, file) && !liesIn(old, kPackages, file);
        const bool isTrusted = isInstalledIn(list, file) && !isInstalledIn(oldList, file);
        if ((isMoved || isTrusted) && !std::ranges::contains(wish.installed, file)) {
            complaints.push_back({.question = StoreQuestion::NothingIsPromotedOrLost,
                                  .about = file + " became installed"});
        }
    }
}

void askForLosses(Complaints& complaints, const StorePicture& before, const PlayersWish& wish,
                  const StorePicture& now) {
    const std::vector<LyingPackage> old = packagesIn(before);
    const std::vector<LyingPackage> packages = packagesIn(now);
    const auto liesWithOldBytes = [&](std::string_view file) {
        return std::ranges::any_of(packages, [&](const LyingPackage& package) {
            return package.file == file &&
                   std::ranges::any_of(old, [&](const LyingPackage& former) {
                       return former.file == file && former.digest == package.digest;
                   });
        });
    };
    for (const LyingPackage& package : old) {
        const bool isThePlayers = std::ranges::contains(wish.removed, package.file) ||
                                  std::ranges::contains(wish.installed, package.file);
        if (package.folder == kPackages && !isThePlayers && !liesWithOldBytes(package.file)) {
            complaints.push_back({.question = StoreQuestion::NothingIsPromotedOrLost,
                                  .about = package.file + " is gone or has other bytes"});
        }
    }
}

bool wasSwitchedOn(const StorePicture& before, std::string_view id) {
    const ReadList list = readListIn(before.index.value_or(std::string()));
    const auto former = std::ranges::find(list.entries, id, &ListedAddon::id);
    if (former != list.entries.end()) {
        return former->enabled;
    }
    return !list.isWhole && std::ranges::any_of(before.earlierList.value_or(ListedAddons{}),
                                                [&](const ListedAddon& earlier) {
                                                    return earlier.id == id && earlier.enabled &&
                                                           !earlier.removing;
                                                });
}

void askForSwitches(Complaints& complaints, const StorePicture& before, const PlayersWish& wish,
                    const StorePicture& now) {
    std::set<std::string> switchedOn;
    for (const ListedAddon& listed : now.list.value_or(ListedAddons{})) {
        if (!listed.enabled) {
            continue;
        }
        const bool isTheOnlyOne = switchedOn.insert(listed.addon).second;
        const bool isAllowed = wasSwitchedOn(before, listed.id) ||
                               std::ranges::contains(wish.switchedOn, listed.fileName());
        if (!isTheOnlyOne || !isAllowed) {
            complaints.push_back(
                {.question = StoreQuestion::NothingIsSwitchedOn, .about = listed.fileName()});
        }
    }
}

} // namespace

std::ostream& operator<<(std::ostream& out, const StoreComplaint& complaint) {
    return out << kQuestionWords.at(std::to_underlying(complaint.question)) << ": "
               << complaint.about;
}

std::string ListedAddon::fileName() const {
    return std::format("{}-{}{}", addon, id.substr(0, kDigitsOfAName), kPackageEnd);
}

StorePicture StorePicture::of(const std::filesystem::path& root) {
    StorePicture picture{.folder = FolderSnapshotBuilder::build(root),
                         .index = fileText(root / "index.json"),
                         .list = std::nullopt,
                         .earlierList = listOf(fileText(root / "index.json.previous"))};
    picture.list = listOf(picture.index);
    return picture;
}

bool StoreSoundnessRuleChain::isPackageName(std::string_view fileName) {
    const usize endBytes = 1 + kDigitsOfAName + kPackageEnd.size();
    if (fileName.size() <= endBytes || !fileName.ends_with(kPackageEnd)) {
        return false;
    }
    const std::string_view end = fileName.substr(fileName.size() - endBytes);
    return end.starts_with('-') && isHexadecimal(end.substr(1, kDigitsOfAName)) &&
           isAddonId(fileName.substr(0, fileName.size() - endBytes));
}

bool StoreSoundnessRuleChain::isArrivalName(std::string_view fileName) {
    return fileName.ends_with(kArrivalEnd) &&
           isHexadecimal(fileName.substr(0, fileName.size() - kArrivalEnd.size()));
}

Complaints StoreSoundnessRuleChain::afterStop(const StorePicture& before,
                                              std::span<const std::string> publishedIndexes,
                                              const StorePicture& now) {
    Complaints complaints;
    askForTheIndex(complaints, before, publishedIndexes, now);
    askForForeignNames(complaints, before, now);
    askForNewPackages(complaints, before, now);
    return complaints;
}

Complaints StoreSoundnessRuleChain::afterOpening(const StorePicture& before,
                                                 const PlayersWish& wish, bool opensAsWriter,
                                                 const StorePicture& now) {
    Complaints complaints;
    if (!opensAsWriter) {
        complaints.push_back({.question = StoreQuestion::OpensAsWriter, .about = "the opening"});
    }
    askForForeignNames(complaints, before, now);
    askForPendingNames(complaints, now);
    askForFiles(complaints, wish, now);
    askForPromotions(complaints, before, wish, now);
    askForLosses(complaints, before, wish, now);
    askForSwitches(complaints, before, wish, now);
    return complaints;
}

Complaints StoreSoundnessRuleChain::ofTheList(const std::optional<ListedAddons>& expected,
                                              const StorePicture& now) {
    if (now.list && now.list == expected) {
        return {};
    }
    return {{.question = StoreQuestion::ListIsTheExpectedOne,
             .about = std::format("{}\nand not {}", textOf(now.list), textOf(expected))}};
}

Complaints StoreSoundnessRuleChain::afterNextOpening(const StorePicture& first,
                                                     const StorePicture& second) {
    if (first.folder == second.folder || hasOnlyRenewedTheEarlierList(first, second)) {
        return {};
    }
    return {{.question = StoreQuestion::NextOpeningChangesNothing,
             .about = std::format("{} names before it, {} after it", first.folder.entries.size(),
                                  second.folder.entries.size())}};
}

Complaints StoreSoundnessRuleChain::afterActAgain(bool succeeds, const ListedAddons& planned,
                                                  const StorePicture& now) {
    if (succeeds && now.list == planned) {
        return {};
    }
    return {{.question = StoreQuestion::ActAgainEndsAsPlanned,
             .about = std::format("{}, with {}\nand not {}", succeeds ? "done" : "refused",
                                  textOf(now.list), textOf(planned))}};
}

} // namespace gdl::test
