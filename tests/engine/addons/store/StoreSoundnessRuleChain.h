#pragma once

#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/core/Types.h"

namespace gdl::test {

enum class StoreQuestion : u8 {
    IndexIsOldOrNew,
    ForeignNamesAreUntouched,
    EachNewPackageIsNamed,
    OpensAsWriter,
    NothingIsPending,
    EntriesMeetTheirFiles,
    ListIsTheExpectedOne,
    NothingIsPromotedOrLost,
    NothingIsSwitchedOn,
    NextOpeningChangesNothing,
    ActAgainEndsAsPlanned,
    CallsAreAsPlanned,
    RefusalIsTold,
    RefusalEndsTheAct,
    MemoryMeetsTheDisk,
    ShortRefusalIsOutlasted,
    NothingIsThrown
};

struct StoreComplaint {
    StoreQuestion question = StoreQuestion::IndexIsOldOrNew;
    std::string about;

    bool operator==(const StoreComplaint&) const = default;
};

std::ostream& operator<<(std::ostream& out, const StoreComplaint& complaint);

struct ListedAddon {
    std::string id;
    std::string addon;
    std::string state;
    bool enabled = false;
    bool removing = false;
    std::string problem;
    std::string text;

    std::string fileName() const;

    bool operator==(const ListedAddon&) const = default;
};

using ListedAddons = std::vector<ListedAddon>;

struct StorePicture {
    FolderSnapshot folder;
    std::optional<std::string> index;
    std::optional<ListedAddons> list;
    std::optional<ListedAddons> earlierList;

    static StorePicture of(const std::filesystem::path& root);
};

struct PlayersWish {
    std::vector<std::string> installed;
    std::vector<std::string> removed;
    std::vector<std::string> switchedOn;
    bool deletionIsStillRefused = false;
};

class StoreSoundnessRuleChain {
public:
    static std::vector<StoreComplaint> afterStop(const StorePicture& before,
                                                 std::span<const std::string> publishedIndexes,
                                                 const StorePicture& now);
    static std::vector<StoreComplaint> afterOpening(const StorePicture& before,
                                                    const PlayersWish& wish, bool opensAsWriter,
                                                    const StorePicture& now);
    static std::vector<StoreComplaint> ofTheList(const std::optional<ListedAddons>& expected,
                                                 const StorePicture& now);
    static std::vector<StoreComplaint> afterNextOpening(const StorePicture& first,
                                                        const StorePicture& second);
    static std::vector<StoreComplaint> afterActAgain(bool succeeds, const ListedAddons& planned,
                                                     const StorePicture& now);

    static bool isPackageName(std::string_view fileName);
    static bool isArrivalName(std::string_view fileName);
};

} // namespace gdl::test
