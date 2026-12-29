#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/PaletteKindRow.h"

namespace gdl::game {

class StageEntryName {
public:
    StageEntryName() = default;
    explicit StageEntryName(std::string_view name);

    std::string_view text() const noexcept;

    bool operator==(const StageEntryName& other) const = default;

private:
    std::array<char, PackageLimits::kLongestName> m_characters{};
    u8 m_length = 0;
};

struct PlayerRange {
    u8 least = 1;
    u8 most = 4;

    bool operator==(const PlayerRange& other) const = default;
};

struct StageListEntry {
    StageEntryName id;
    s32 after = 0;
    std::optional<s32> every = std::nullopt;
    u16 limit = 1;
    PlayerRange players;
    u8 paletteEntry = 0;
    u8 tier = 1;
    u8 count = 1;
    std::array<s32, 3> point{};
    s32 yaw = 0;

    bool operator==(const StageListEntry& other) const = default;
};

static_assert(sizeof(StageListEntry) <= 72);

struct ListedStage {
    std::string source;
    std::string level;
    std::vector<StageListEntry> entries;

    bool operator==(const ListedStage& other) const = default;
};

struct StageList {
    usize providedEntry = 0;
    std::vector<ListedStage> stages;

    bool operator==(const StageList& other) const = default;
};

class StageListBuilder final : public DefinitionBuilder {
public:
    StageListBuilder(usize providedEntry, const PackageManifest& manifest);

    static std::span<const KindField> fields() noexcept;

    std::optional<DefinitionFault> open(DefinitionForm form,
                                        const DefinitionMember& member) override;
    std::optional<DefinitionFault> openLevel(const DefinitionLevel& level) override;
    std::optional<DefinitionFault> takeNumber(const DefinitionMember& member, s64 number) override;
    std::optional<DefinitionFault> takePosition(const DefinitionMember& member,
                                                const DefinitionPosition& position) override;
    std::optional<DefinitionFault> takeWord(const DefinitionMember& member, usize word) override;
    std::optional<DefinitionFault> takeName(const DefinitionMember& member,
                                            std::string_view name) override;
    std::optional<DefinitionFault> close(DefinitionForm form,
                                         const DefinitionMember& member) override;

    SaveEffect saveEffect() const override;

    const StageList& list() const noexcept;

private:
    struct PlaceableThing {
        std::string name;
        GamePaletteKind kind = GamePaletteKind::Enemy;
        bool isDeath = false;
    };

    struct OpenEntry {
        StageListEntry entry;
        std::optional<usize> thing = std::nullopt;
        bool hasLimit = false;
        bool hasTier = false;
        bool hasCount = false;
    };

    std::vector<StageListEntry>& entries();
    void takePlayers(usize field, u8 number);
    void resolve(std::string_view name);
    std::optional<DefinitionFault> closeEntry();
    std::optional<DefinitionFault> faultOfTheThing() const;

    std::vector<PlaceableThing> m_palette;
    StageList m_list;
    OpenEntry m_open;
    bool m_isInPlayers = false;
};

} // namespace gdl::game
