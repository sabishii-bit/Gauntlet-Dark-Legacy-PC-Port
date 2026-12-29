#include "game/addons/catalog/StageListBuilder.h"

#include <algorithm>
#include <type_traits>

#include "engine/addons/package/AddonCode.h"

#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::game {

namespace {

constexpr s64 kUnit = PackageLimits::kDecimalScale;
constexpr s64 kLatestSecond = 7'200;
constexpr s64 kLongestPause = 3'600;
constexpr s64 kMostTurns = 256;
constexpr s64 kMostPlayers = 4;
constexpr s64 kMostTier = 3;
constexpr s64 kMostBodies = 20;
constexpr s64 kFarthestCoordinate = 65'536;
constexpr s64 kFullCircle = 360;
constexpr s64 kMostEntriesOfAStage = 256;
constexpr s64 kMostStages = 64;
constexpr u8 kBlackDeathTier = 2;

enum class PlayersField : u8 { Least, Most };

enum class EntryField : u8 { Id, After, Every, Limit, Players, What, Tier, Count, Point, Yaw };

constexpr std::array kPlayersFields{
    KindField{.key = "min",
              .form = KindFieldForm::Integer,
              .required = true,
              .firstLevel = 1,
              .low = 1,
              .high = kMostPlayers,
              .boundsReason = AddonWord::PlayersRange},
    KindField{.key = "max",
              .form = KindFieldForm::Integer,
              .required = true,
              .firstLevel = 1,
              .low = 1,
              .high = kMostPlayers,
              .boundsReason = AddonWord::PlayersRange},
};
constexpr KindFieldList kPlayers{kPlayersFields};

constexpr std::array kEntryFields{
    KindField{.key = "id", .form = KindFieldForm::Name, .required = true, .firstLevel = 1},
    KindField{.key = "after",
              .form = KindFieldForm::Decimal,
              .firstLevel = 1,
              .high = kLatestSecond * kUnit,
              .boundsReason = AddonWord::TimeRange},
    KindField{.key = "every",
              .form = KindFieldForm::Decimal,
              .firstLevel = 1,
              .low = kUnit,
              .high = kLongestPause * kUnit,
              .boundsReason = AddonWord::TimeRange},
    KindField{.key = "limit",
              .form = KindFieldForm::Integer,
              .firstLevel = 1,
              .low = 1,
              .high = kMostTurns},
    KindField{.key = "players", .form = KindFieldForm::Record, .firstLevel = 1, .nested = kPlayers},
    KindField{.key = "what", .form = KindFieldForm::PaletteName, .required = true, .firstLevel = 1},
    KindField{.key = "tier",
              .form = KindFieldForm::Integer,
              .firstLevel = 1,
              .low = 1,
              .high = kMostTier},
    KindField{.key = "count",
              .form = KindFieldForm::Integer,
              .firstLevel = 1,
              .low = 1,
              .high = kMostBodies},
    KindField{.key = "point",
              .form = KindFieldForm::Position,
              .required = true,
              .firstLevel = 1,
              .low = -kFarthestCoordinate * kUnit,
              .high = kFarthestCoordinate * kUnit,
              .boundsReason = AddonWord::PointRange},
    KindField{.key = "yaw",
              .form = KindFieldForm::Decimal,
              .firstLevel = 1,
              .high = kFullCircle * kUnit - 1,
              .boundsReason = AddonWord::YawRange},
};
constexpr KindFieldList kEntry{kEntryFields};

constexpr std::array kStageFields{KindField{.key = "",
                                            .form = KindFieldForm::RecordList,
                                            .required = true,
                                            .firstLevel = 1,
                                            .low = 1,
                                            .high = kMostEntriesOfAStage,
                                            .nested = kEntry}};
constexpr KindFieldList kStage{kStageFields};

constexpr std::array kListFields{KindField{.key = "levels",
                                           .form = KindFieldForm::LevelMap,
                                           .required = true,
                                           .firstLevel = 1,
                                           .low = 1,
                                           .high = kMostStages,
                                           .nested = kStage}};
constexpr KindFieldList kList{kListFields};

constexpr std::array kFields{KindField{.key = "list",
                                       .form = KindFieldForm::Part,
                                       .required = true,
                                       .firstLevel = 1,
                                       .role = PartRole::Definition,
                                       .nested = kList}};

constexpr bool isKeyOf(EntryField field, std::string_view key) {
    return kEntryFields.at(static_cast<usize>(field)).key == key;
}

static_assert(isKeyOf(EntryField::Id, "id") && isKeyOf(EntryField::After, "after") &&
              isKeyOf(EntryField::Every, "every") && isKeyOf(EntryField::Limit, "limit") &&
              isKeyOf(EntryField::Players, "players") && isKeyOf(EntryField::What, "what") &&
              isKeyOf(EntryField::Tier, "tier") && isKeyOf(EntryField::Count, "count") &&
              isKeyOf(EntryField::Point, "point") && isKeyOf(EntryField::Yaw, "yaw"));

DefinitionFault faultAt(EntryField field, AddonWord reason) {
    return DefinitionFault{.reason = reason, .field = static_cast<usize>(field)};
}

} // namespace

static_assert(std::is_nothrow_move_constructible_v<StageListBuilder>);

StageEntryName::StageEntryName(std::string_view name)
    : m_length(static_cast<u8>(std::min(name.size(), m_characters.size()))) {
    std::ranges::copy(name.substr(0, m_length), m_characters.begin());
}

std::string_view StageEntryName::text() const noexcept {
    return {m_characters.data(), m_length};
}

StageListBuilder::StageListBuilder(usize providedEntry, const PackageManifest& manifest)
    : m_list{.providedEntry = providedEntry, .stages = {}} {
    for (const PaletteEntry& entry : std::span(manifest.palette).first(manifest.paletteCount)) {
        m_palette.push_back(
            PlaceableThing{.name = manifest.bytes.characters(entry.name),
                           .kind = static_cast<GamePaletteKind>(entry.kind),
                           .isDeath = manifest.bytes.characters(entry.reference.object) ==
                                      KnownWordFlyweight::kDeathObject});
    }
}

std::span<const KindField> StageListBuilder::fields() noexcept {
    return kFields;
}

std::optional<DefinitionFault> StageListBuilder::open(DefinitionForm form,
                                                      const DefinitionMember& /*member*/) {
    if (form == DefinitionForm::Entry) {
        m_open = OpenEntry{};
    }
    m_isInPlayers = form == DefinitionForm::Record;
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::openLevel(const DefinitionLevel& level) {
    m_list.stages.push_back(ListedStage{
        .source = std::string(level.source), .level = std::string(level.name), .entries = {}});
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::takeNumber(const DefinitionMember& member,
                                                            s64 number) {
    if (m_isInPlayers) {
        takePlayers(member.index, static_cast<u8>(number));
        return std::nullopt;
    }
    StageListEntry& entry = m_open.entry;
    switch (static_cast<EntryField>(member.index)) {
    case EntryField::After: entry.after = static_cast<s32>(number); break;
    case EntryField::Every: entry.every = static_cast<s32>(number); break;
    case EntryField::Limit:
        entry.limit = static_cast<u16>(number);
        m_open.hasLimit = true;
        break;
    case EntryField::Tier:
        entry.tier = static_cast<u8>(number);
        m_open.hasTier = true;
        break;
    case EntryField::Count:
        entry.count = static_cast<u8>(number);
        m_open.hasCount = true;
        break;
    case EntryField::Yaw: entry.yaw = static_cast<s32>(number); break;
    default: break;
    }
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::takePosition(const DefinitionMember& /*member*/,
                                                              const DefinitionPosition& position) {
    std::ranges::transform(position, m_open.entry.point.begin(),
                           [](s64 coordinate) { return static_cast<s32>(coordinate); });
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::takeWord(const DefinitionMember& /*member*/,
                                                          usize /*word*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::takeName(const DefinitionMember& member,
                                                          std::string_view name) {
    if (static_cast<EntryField>(member.index) == EntryField::What) {
        resolve(name);
        return std::nullopt;
    }
    m_open.entry.id = StageEntryName(name);
    if (std::ranges::contains(entries(), m_open.entry.id, &StageListEntry::id)) {
        return DefinitionFault{.reason = AddonWord::DuplicateId};
    }
    return std::nullopt;
}

std::optional<DefinitionFault> StageListBuilder::close(DefinitionForm form,
                                                       const DefinitionMember& /*member*/) {
    switch (form) {
    case DefinitionForm::Record:
        m_isInPlayers = false;
        if (m_open.entry.players.least > m_open.entry.players.most) {
            return DefinitionFault{.reason = AddonWord::PlayersRange};
        }
        return std::nullopt;
    case DefinitionForm::Entry: return closeEntry();
    case DefinitionForm::List: entries().shrink_to_fit(); return std::nullopt;
    default: return std::nullopt;
    }
}

SaveEffect StageListBuilder::saveEffect() const {
    return SaveEffect::Play;
}

const StageList& StageListBuilder::list() const noexcept {
    return m_list;
}

std::vector<StageListEntry>& StageListBuilder::entries() {
    return m_list.stages.back().entries;
}

void StageListBuilder::takePlayers(usize field, u8 number) {
    PlayerRange& players = m_open.entry.players;
    (static_cast<PlayersField>(field) == PlayersField::Least ? players.least : players.most) =
        number;
}

void StageListBuilder::resolve(std::string_view name) {
    const auto found = std::ranges::find(m_palette, name, &PlaceableThing::name);
    if (found != m_palette.end()) {
        m_open.thing = static_cast<usize>(found - m_palette.begin());
        m_open.entry.paletteEntry = static_cast<u8>(*m_open.thing);
    }
}

std::optional<DefinitionFault> StageListBuilder::closeEntry() {
    entries().push_back(m_open.entry);
    if (m_open.entry.every.has_value() && !m_open.hasLimit) {
        return faultAt(EntryField::Every, AddonWord::EveryWithoutLimit);
    }
    return faultOfTheThing();
}

std::optional<DefinitionFault> StageListBuilder::faultOfTheThing() const {
    if (!m_open.thing.has_value()) {
        return std::nullopt;
    }
    const PlaceableThing& thing = m_palette.at(*m_open.thing);
    const bool isEnemy = thing.kind == GamePaletteKind::Enemy;
    const bool hasTiers = isEnemy || thing.kind == GamePaletteKind::Generator;
    if (m_open.hasTier && !hasTiers) {
        return faultAt(EntryField::Tier, AddonWord::TierForKind);
    }
    if (thing.isDeath && m_open.entry.tier == kBlackDeathTier) {
        return faultAt(EntryField::Tier, AddonWord::DeathTier);
    }
    if (m_open.hasCount && !isEnemy) {
        return faultAt(EntryField::Count, AddonWord::CountForKind);
    }
    return std::nullopt;
}

} // namespace gdl::game
