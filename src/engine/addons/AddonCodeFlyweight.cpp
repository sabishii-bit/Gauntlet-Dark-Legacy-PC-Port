#include "engine/addons/AddonCodeFlyweight.h"

#include <initializer_list>
#include <optional>

namespace gdl {

namespace {

using enum AddonCode;

struct AddonWordRow {
    AddonWord word;
    std::string_view spelling;
};

constexpr std::array kWords{
    AddonWordRow{AddonWord::S0, "S0"},
    AddonWordRow{AddonWord::S1, "S1"},
    AddonWordRow{AddonWord::S2, "S2"},
    AddonWordRow{AddonWord::S3, "S3"},
    AddonWordRow{AddonWord::S4, "S4"},
    AddonWordRow{AddonWord::S5, "S5"},
    AddonWordRow{AddonWord::S6, "S6"},
    AddonWordRow{AddonWord::S7, "S7"},
    AddonWordRow{AddonWord::Object, "object"},
    AddonWordRow{AddonWord::Array, "array"},
    AddonWordRow{AddonWord::String, "string"},
    AddonWordRow{AddonWord::Integer, "integer"},
    AddonWordRow{AddonWord::Decimal, "decimal"},
    AddonWordRow{AddonWord::Boolean, "boolean"},
    AddonWordRow{AddonWord::Manifest, "manifest"},
    AddonWordRow{AddonWord::Game, "game"},
    AddonWordRow{AddonWord::Provides, "provides"},
    AddonWordRow{AddonWord::Palette, "palette"},
    AddonWordRow{AddonWord::Settings, "settings"},
    AddonWordRow{AddonWord::Definition, "definition"},
    AddonWordRow{AddonWord::Local, "local"},
    AddonWordRow{AddonWord::Shared, "shared"},
    AddonWordRow{AddonWord::None, "none"},
    AddonWordRow{AddonWord::Play, "play"},
    AddonWordRow{AddonWord::Plus, "plus"},
    AddonWordRow{AddonWord::LeadingZero, "leading-zero"},
    AddonWordRow{AddonWord::Digits, "digits"},
    AddonWordRow{AddonWord::EmptyFraction, "empty-fraction"},
    AddonWordRow{AddonWord::FractionDigits, "fraction-digits"},
    AddonWordRow{AddonWord::Exponent, "exponent"},
    AddonWordRow{AddonWord::NegativeZero, "negative-zero"},
    AddonWordRow{AddonWord::TrailingZero, "trailing-zero"},
    AddonWordRow{AddonWord::Length, "length"},
    AddonWordRow{AddonWord::Alphabet, "alphabet"},
    AddonWordRow{AddonWord::First, "first"},
    AddonWordRow{AddonWord::Reserved, "reserved"},
    AddonWordRow{AddonWord::Empty, "empty"},
    AddonWordRow{AddonWord::EdgeSpace, "edge-space"},
    AddonWordRow{AddonWord::NonePresent, "none-present"},
    AddonWordRow{AddonWord::Word, "word"},
    AddonWordRow{AddonWord::LevelKey, "level-key"},
    AddonWordRow{AddonWord::Source, "source"},
    AddonWordRow{AddonWord::SecondSet, "second-set"},
    AddonWordRow{AddonWord::Refused, "refused"},
    AddonWordRow{AddonWord::Missing, "missing"},
    AddonWordRow{AddonWord::Range, "range"},
    AddonWordRow{AddonWord::Order, "order"},
    AddonWordRow{AddonWord::Default, "default"},
    AddonWordRow{AddonWord::Count, "count"},
    AddonWordRow{AddonWord::Repeat, "repeat"},
    AddonWordRow{AddonWord::Type, "type"},
    AddonWordRow{AddonWord::Bounds, "bounds"},
    AddonWordRow{AddonWord::Choice, "choice"},
    AddonWordRow{AddonWord::UnknownKey, "unknown-key"},
    AddonWordRow{AddonWord::MissingKey, "missing-key"},
    AddonWordRow{AddonWord::Name, "name"},
    AddonWordRow{AddonWord::DuplicateId, "duplicate-id"},
    AddonWordRow{AddonWord::TimeRange, "time-range"},
    AddonWordRow{AddonWord::EveryWithoutLimit, "every-without-limit"},
    AddonWordRow{AddonWord::PlayersRange, "players-range"},
    AddonWordRow{AddonWord::TierForKind, "tier-for-kind"},
    AddonWordRow{AddonWord::DeathTier, "death-tier"},
    AddonWordRow{AddonWord::CountForKind, "count-for-kind"},
    AddonWordRow{AddonWord::PointRange, "point-range"},
    AddonWordRow{AddonWord::YawRange, "yaw-range"},
    AddonWordRow{AddonWord::Device, "device"},
    AddonWordRow{AddonWord::Dot, "dot"},
    AddonWordRow{AddonWord::Mark, "mark"},
    AddonWordRow{AddonWord::Cr, "cr"},
    AddonWordRow{AddonWord::Io, "io"},
    AddonWordRow{AddonWord::Memory, "memory"},
    AddonWordRow{AddonWord::Internal, "internal"},
    AddonWordRow{AddonWord::Report, "report"},
    AddonWordRow{AddonWord::Store, "store"},
};

constexpr std::array kStages{AddonWord::S0, AddonWord::S1, AddonWord::S2, AddonWord::S3,
                             AddonWord::S4, AddonWord::S5, AddonWord::S6, AddonWord::S7};
constexpr std::array kJsonTypes{AddonWord::Object,  AddonWord::Array,   AddonWord::String,
                                AddonWord::Integer, AddonWord::Decimal, AddonWord::Boolean};
constexpr std::array kManifestRecords{AddonWord::Manifest, AddonWord::Game, AddonWord::Provides,
                                      AddonWord::Palette, AddonWord::Settings};
constexpr std::array kPartRoles{AddonWord::Definition};
constexpr std::array kPackageClasses{AddonWord::Local, AddonWord::Shared};
constexpr std::array kSaveEffects{AddonWord::None, AddonWord::Play};

constexpr std::array kJsonNumberReasons{AddonWord::Plus,           AddonWord::LeadingZero,
                                        AddonWord::Digits,         AddonWord::EmptyFraction,
                                        AddonWord::FractionDigits, AddonWord::Exponent,
                                        AddonWord::NegativeZero,   AddonWord::TrailingZero};
constexpr std::array kManifestIdReasons{AddonWord::Length, AddonWord::Alphabet, AddonWord::First,
                                        AddonWord::Reserved};
constexpr std::array kManifestTextReasons{AddonWord::Empty, AddonWord::Length,
                                          AddonWord::EdgeSpace};
constexpr std::array kKindFieldReasons{AddonWord::NonePresent, AddonWord::Word, AddonWord::LevelKey,
                                       AddonWord::Source, AddonWord::SecondSet};
constexpr std::array kPaletteLenderReasons{AddonWord::Refused, AddonWord::Missing};
constexpr std::array kSettingBoundsReasons{AddonWord::Range, AddonWord::Order, AddonWord::Default};
constexpr std::array kSettingChoicesReasons{AddonWord::Count, AddonWord::Repeat,
                                            AddonWord::Default};
constexpr std::array kSettingValueReasons{AddonWord::Type, AddonWord::Bounds, AddonWord::Choice};
constexpr std::array kDefinitionFieldReasons{AddonWord::UnknownKey,   AddonWord::MissingKey,
                                             AddonWord::LevelKey,     AddonWord::Source,
                                             AddonWord::Empty,        AddonWord::Word,
                                             AddonWord::Name,         AddonWord::DuplicateId,
                                             AddonWord::TimeRange,    AddonWord::EveryWithoutLimit,
                                             AddonWord::Range,        AddonWord::PlayersRange,
                                             AddonWord::TierForKind,  AddonWord::DeathTier,
                                             AddonWord::CountForKind, AddonWord::PointRange,
                                             AddonWord::YawRange};
constexpr std::array kPackUnportableNameReasons{AddonWord::Device, AddonWord::Dot};
constexpr std::array kPackTextReasons{AddonWord::Mark, AddonWord::Cr};
constexpr std::array kCheckFailedReasons{AddonWord::Io,       AddonWord::Memory, AddonWord::Bounds,
                                         AddonWord::Internal, AddonWord::Report, AddonWord::Store};

consteval AddonValueRow text(std::string_view name) {
    return {.name = name, .type = AddonValueType::Text, .words = {}};
}

consteval AddonValueRow word(std::string_view name, std::span<const AddonWord> words) {
    return {.name = name, .type = AddonValueType::Text, .words = words};
}

consteval AddonValueRow reason(std::span<const AddonWord> words) {
    return word("reason", words);
}

consteval AddonValueRow count(std::string_view name) {
    return {.name = name, .type = AddonValueType::Count, .words = {}};
}

consteval AddonValueRow bytes(std::string_view name) {
    return {.name = name, .type = AddonValueType::Bytes, .words = {}};
}

consteval AddonValueRow id(std::string_view name) {
    return {.name = name, .type = AddonValueType::Id, .words = {}};
}

consteval AddonValueRow version(std::string_view name) {
    return {.name = name, .type = AddonValueType::Version, .words = {}};
}

consteval AddonValueRow path() {
    return {.name = "path", .type = AddonValueType::Path, .words = {}};
}

consteval AddonValueRow optional(AddonValueRow value) {
    value.mayBeAbsent = true;
    return value;
}

consteval AddonCodeRow codeRow(AddonCode code, std::string_view spelling,
                               AddonCodeSeverity severity, AddonCodeClass codeClass,
                               std::initializer_list<AddonValueRow> values) {
    const usize stop = spelling.find('.');
    AddonCodeRow row{.code = code,
                     .spelling = spelling,
                     .family = spelling.substr(0, stop),
                     .name = spelling.substr(stop + 1),
                     .severity = severity,
                     .codeClass = codeClass,
                     .failureReason = std::nullopt,
                     .valueSlots = {},
                     .valueCount = 0};
    for (const AddonValueRow& value : values) {
        row.valueSlots.at(row.valueCount) = value;
        ++row.valueCount;
    }
    return row;
}

consteval AddonCodeRow intakeError(AddonCode code, std::string_view spelling,
                                   std::initializer_list<AddonValueRow> values = {}) {
    return codeRow(code, spelling, AddonCodeSeverity::Error, AddonCodeClass::Intake, values);
}

consteval AddonCodeRow verbError(AddonCode code, std::string_view spelling,
                                 std::initializer_list<AddonValueRow> values = {}) {
    return codeRow(code, spelling, AddonCodeSeverity::Error, AddonCodeClass::Verb, values);
}

consteval AddonCodeRow verbNote(AddonCode code, std::string_view spelling,
                                std::initializer_list<AddonValueRow> values = {}) {
    return codeRow(code, spelling, AddonCodeSeverity::Note, AddonCodeClass::Verb, values);
}

consteval AddonCodeRow storeError(AddonCode code, std::string_view spelling,
                                  std::initializer_list<AddonValueRow> values = {}) {
    return codeRow(code, spelling, AddonCodeSeverity::Error, AddonCodeClass::Store, values);
}

consteval AddonCodeRow storeNote(AddonCode code, std::string_view spelling,
                                 std::initializer_list<AddonValueRow> values = {}) {
    return codeRow(code, spelling, AddonCodeSeverity::Note, AddonCodeClass::Store, values);
}

consteval AddonCodeRow playWarning(AddonCode code, std::string_view spelling,
                                   std::initializer_list<AddonValueRow> values) {
    return codeRow(code, spelling, AddonCodeSeverity::Warning, AddonCodeClass::Play, values);
}

consteval AddonCodeRow playNote(AddonCode code, std::string_view spelling,
                                std::initializer_list<AddonValueRow> values) {
    return codeRow(code, spelling, AddonCodeSeverity::Note, AddonCodeClass::Play, values);
}

consteval AddonCodeRow failing(AddonWord reason, AddonCodeRow error) {
    error.failureReason = reason;
    return error;
}

consteval AddonCodeRow storeFailure(AddonCode code, std::string_view spelling,
                                    std::initializer_list<AddonValueRow> values = {}) {
    return failing(AddonWord::Store, storeError(code, spelling, values));
}

constexpr std::array kCodes{
    failing(AddonWord::Io, intakeError(FileUnreadable, "file.unreadable", {count("os")})),
    failing(AddonWord::Io,
            intakeError(FileChanged, "file.changed", {bytes("expected"), bytes("found")})),
    intakeError(FileTooLarge, "file.too-large", {bytes("size"), bytes("limit")}),
    failing(AddonWord::Io,
            intakeError(FileIdentity, "file.identity", {id("expected"), id("found")})),
    intakeError(ContainerTruncated, "container.truncated", {bytes("size"), bytes("needed")}),
    intakeError(ContainerMagic, "container.magic"),
    intakeError(ContainerFormat, "container.format", {count("found"), count("highest")}),
    intakeError(ContainerCount, "container.count", {count("found")}),
    intakeError(ContainerIndexSize, "container.index-size", {bytes("found")}),
    intakeError(ContainerTrailing, "container.trailing", {bytes("extra")}),
    intakeError(IndexNameLength, "index.name-length", {optional(count("record")), count("found")}),
    intakeError(IndexOverrun, "index.overrun", {count("record")}),
    intakeError(IndexSlack, "index.slack", {bytes("unused")}),
    intakeError(IndexFirst, "index.first"),
    intakeError(IndexOrder, "index.order", {count("record")}),
    intakeError(IndexDuplicate, "index.duplicate", {count("record"), text("name")}),
    intakeError(IndexEmptyPart, "index.empty-part", {count("record"), text("name")}),
    intakeError(NameAlphabet, "name.alphabet",
                {optional(count("record")), count("at"), count("byte")}),
    intakeError(NameSegment, "name.segment", {optional(count("record")), count("at")}),
    intakeError(NameRoot, "name.root", {optional(count("record"))}),
    intakeError(NameSuffix, "name.suffix", {optional(count("record"))}),
    intakeError(JsonByte, "json.byte", {count("byte")}),
    intakeError(JsonWhitespace, "json.whitespace"),
    intakeError(JsonEscape, "json.escape", {count("byte")}),
    intakeError(JsonString, "json.string"),
    intakeError(JsonNumber, "json.number", {reason(kJsonNumberReasons)}),
    intakeError(JsonLiteral, "json.literal"),
    intakeError(JsonDepth, "json.depth"),
    intakeError(JsonTruncated, "json.truncated"),
    intakeError(JsonTrailing, "json.trailing"),
    intakeError(JsonDuplicateKey, "json.duplicate-key", {text("key")}),
    intakeError(JsonKeyOrder, "json.key-order", {text("key")}),
    intakeError(JsonSetOrder, "json.set-order"),
    intakeError(JsonType, "json.type", {optional(text("key")), word("expected", kJsonTypes)}),
    intakeError(JsonEmptyOptional, "json.empty-optional", {text("key")}),
    intakeError(ManifestTooLarge, "manifest.too-large", {bytes("size")}),
    intakeError(ManifestUnknownKey, "manifest.unknown-key",
                {text("key"), word("in", kManifestRecords), optional(text("nearest"))}),
    intakeError(ManifestReservedKey, "manifest.reserved-key", {text("key")}),
    intakeError(ManifestMissingKey, "manifest.missing-key",
                {text("key"), word("in", kManifestRecords)}),
    intakeError(ManifestLevelKey, "manifest.level-key",
                {text("key"), count("needs"), count("declared")}),
    intakeError(ManifestFormat, "manifest.format", {count("found")}),
    intakeError(ManifestId, "manifest.id", {reason(kManifestIdReasons)}),
    intakeError(ManifestVersion, "manifest.version", {text("key")}),
    intakeError(ManifestText, "manifest.text", {text("key"), reason(kManifestTextReasons)}),
    intakeError(ManifestCount, "manifest.count", {text("key"), count("found"), count("limit")}),
    intakeError(ManifestName, "manifest.name", {text("key"), count("entry")}),
    intakeError(ManifestDuplicateName, "manifest.duplicate-name", {text("key"), text("name")}),
    intakeError(ManifestExpansion, "manifest.expansion"),
    intakeError(ManifestModule, "manifest.module", {text("module"), optional(count("needs"))}),
    intakeError(ManifestPartMissing, "manifest.part-missing", {text("in"), text("name")}),
    intakeError(ManifestPartSuffix, "manifest.part-suffix",
                {text("part"), word("role", kPartRoles)}),
    intakeError(ManifestPartFolder, "manifest.part-folder",
                {text("part"), word("needs", kPackageClasses)}),
    intakeError(ManifestPartSize, "manifest.part-size",
                {text("part"), bytes("size"), bytes("limit")}),
    intakeError(ManifestPartTwice, "manifest.part-twice", {text("part")}),
    intakeError(ManifestPartUnnamed, "manifest.part-unnamed", {text("part")}),
    intakeError(ApiUnknown, "api.unknown", {count("declared")}),
    intakeError(ApiNewer, "api.newer", {count("declared"), count("highest")}),
    intakeError(ApiDraft, "api.draft",
                {count("declared"), optional(count("found")), count("needs")}),
    intakeError(GameTooOld, "game.too-old", {version("needs"), version("have")}),
    intakeError(KindUnknown, "kind.unknown", {text("kind"), optional(text("nearest"))}),
    intakeError(KindUnavailable, "kind.unavailable", {text("kind")}),
    intakeError(KindLevel, "kind.level", {text("kind"), count("needs"), count("declared")}),
    intakeError(
        KindField, "kind.field",
        {text("kind"), optional(text("name")), optional(text("key")), reason(kKindFieldReasons)}),
    intakeError(PaletteKind, "palette.kind", {optional(text("name"))}),
    intakeError(PaletteRef, "palette.ref", {optional(text("name")), count("at")}),
    intakeError(PaletteLender, "palette.lender",
                {optional(text("name")), reason(kPaletteLenderReasons)}),
    intakeError(ExpansionUndeclared, "expansion.undeclared",
                {optional(text("name")), text("source")}),
    intakeError(ExpansionShared, "expansion.shared",
                {text("name"), text("source"), count("declared")}),
    intakeError(SettingField, "setting.field", {optional(text("name")), text("key")}),
    intakeError(SettingBounds, "setting.bounds",
                {optional(text("name")), reason(kSettingBoundsReasons)}),
    intakeError(SettingChoices, "setting.choices",
                {optional(text("name")), reason(kSettingChoicesReasons)}),
    intakeError(SettingRoomCount, "setting.room-count", {count("found")}),
    verbError(SettingUndeclared, "setting.undeclared", {text("name")}),
    verbError(SettingValue, "setting.value", {text("name"), reason(kSettingValueReasons)}),
    intakeError(ClassSharedPart, "class.shared-part", {text("part")}),
    intakeError(ClassSharedEntry, "class.shared-entry", {text("key"), text("name")}),
    intakeError(DefinitionFormat, "definition.format", {optional(count("found")), count("needs")}),
    intakeError(DefinitionField, "definition.field",
                {count("offset"), text("key"), reason(kDefinitionFieldReasons)}),
    intakeError(DefinitionCount, "definition.count", {count("found"), count("limit")}),
    intakeError(DefinitionPalette, "definition.palette", {text("name")}),
    storeError(DefinitionClash, "definition.clash",
               {text("kind"), text("thing"), id("first"), id("second")}),
    storeError(DefinitionSum, "definition.sum", {text("level"), count("found"), count("limit")}),
    failing(AddonWord::Bounds,
            intakeError(IntakeBounds, "intake.bounds", {word("stage", kStages)})),
    failing(AddonWord::Memory, intakeError(IntakeMemory, "intake.memory",
                                           {word("stage", kStages), optional(bytes("bytes"))})),
    failing(AddonWord::Internal,
            intakeError(IntakeInternal, "intake.internal", {word("stage", kStages)})),
    verbError(PackNoManifest, "pack.no-manifest"),
    verbError(PackLink, "pack.link", {path()}),
    verbError(PackNameCase, "pack.name-case", {path()}),
    verbError(PackUnportableName, "pack.unportable-name",
              {path(), reason(kPackUnportableNameReasons)}),
    verbError(PackUnnamedFile, "pack.unnamed-file", {path()}),
    verbNote(PackLeftOut, "pack.left-out", {path()}),
    verbError(PackSourceSize, "pack.source-size", {path(), bytes("size"), bytes("limit")}),
    verbError(PackText, "pack.text", {path(), count("offset"), reason(kPackTextReasons)}),
    verbError(PackTooManyFiles, "pack.too-many-files", {count("found")}),
    failing(AddonWord::Io, verbError(PackOutput, "pack.output", {count("os")})),
    storeError(PackageMissing, "package.missing"),
    storeError(PackageCorrupt, "package.corrupt"),
    storeError(PackageNotRegular, "package.not-regular"),
    storeFailure(PackageNotLocal, "package.not-local"),
    storeFailure(PackageUnreadable, "package.unreadable", {optional(count("os"))}),
    storeFailure(PackageChanged, "package.changed"),
    storeNote(PackageAdopted, "package.adopted"),
    storeError(StoreRootRefused, "store.root-refused"),
    storeError(StoreNotAStore, "store.not-a-store"),
    storeFailure(StoreBusy, "store.busy"),
    storeFailure(StoreUnwritable, "store.unwritable", {optional(count("os"))}),
    storeFailure(StoreNoSpace, "store.no-space", {bytes("needed"), bytes("free")}),
    storeError(StoreFull, "store.full", {count("found"), count("limit"), count("removing")}),
    storeError(StoreNameTaken, "store.name-taken"),
    storeError(StoreSourceInside, "store.source-inside"),
    storeFailure(StoreNoLock, "store.no-lock", {optional(count("os"))}),
    storeFailure(StoreLockMoved, "store.lock-moved"),
    storeFailure(StoreLink, "store.link"),
    storeFailure(StoreNewer, "store.newer",
                 {optional(version("needs")), optional(version("have"))}),
    storeFailure(StoreIndexUnreadable, "store.index-unreadable", {optional(count("os"))}),
    storeFailure(StoreIndexNotLocal, "store.index-not-local"),
    storeFailure(StoreDamaged, "store.damaged"),
    storeFailure(StoreIncomplete, "store.incomplete"),
    storeFailure(StoreUnpublishable, "store.unpublishable"),
    storeFailure(StorePathTooLong, "store.path-too-long"),
    storeError(StoreTargetInside, "store.target-inside"),
    storeError(StoreTargetExists, "store.target-exists"),
    storeError(StoreUnknownPackage, "store.unknown-package", {text("id")}),
    storeError(StoreAmbiguousId, "store.ambiguous-id", {text("id"), count("found")}),
    storeNote(StoreRepaired, "store.repaired", {count("dropped")}),
    storeNote(StoreRebuilt, "store.rebuilt",
              {count("restored"), count("adopted"), count("refused")}),
    storeNote(StoreLeftover, "store.leftover"),
    storeNote(StoreNowTrusted, "store.now-trusted"),
    storeNote(StorePublishDeferred, "store.publish-deferred"),
    storeNote(StoreDone, "store.done", {optional(id("package"))}),
    playWarning(OpenName, "open.name", {text("name")}),
    playWarning(OpenLoad, "open.load", {text("name")}),
    playNote(RefusedTravel, "refused.travel", {text("entry"), text("level")}),
    playNote(RefusedPool, "refused.pool", {text("entry"), text("level")}),
    playNote(RefusedLimit, "refused.limit", {text("entry"), text("level")}),
    verbNote(CheckAccepted, "check.accepted",
             {id("id"), word("class", kPackageClasses), text("kinds"), word("save", kSaveEffects),
              count("api"), count("draft"), count("parts"), bytes("size"), count("intake"),
              optional(count("pack"))}),
    verbNote(CheckRefused, "check.refused", {count("errors")}),
    verbNote(CheckFailed, "check.failed", {reason(kCheckFailedReasons)}),
    verbNote(CheckUsage, "check.usage", {optional(text("argument"))}),
    verbNote(CheckTruncated, "check.truncated"),
};

static_assert(kCodes.size() == static_cast<usize>(AddonCode::End));
static_assert(kWords.size() == static_cast<usize>(AddonWord::End));

} // namespace

std::span<const AddonValueRow> AddonCodeRow::values() const {
    return std::span(valueSlots).first(valueCount);
}

std::span<const AddonCodeRow> AddonCodeFlyweight::rows() {
    return kCodes;
}

const AddonCodeRow& AddonCodeFlyweight::row(AddonCode code) {
    return kCodes.at(static_cast<usize>(code));
}

std::string_view AddonCodeFlyweight::spelling(AddonWord word) {
    return kWords.at(static_cast<usize>(word)).spelling;
}

std::string_view AddonCodeFlyweight::spelling(AddonCodeSeverity severity) {
    switch (severity) {
    case AddonCodeSeverity::Error: return "error";
    case AddonCodeSeverity::Warning: return "warning";
    case AddonCodeSeverity::Note: break;
    }
    return "note";
}

} // namespace gdl
