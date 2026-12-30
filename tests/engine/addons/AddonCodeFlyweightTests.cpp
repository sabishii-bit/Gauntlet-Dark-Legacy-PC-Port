#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

struct ExpectedCode {
    AddonCode code;
    std::string_view row;
};

struct ExpectedWord {
    AddonWord word;
    std::string_view spelling;
};

std::vector<ExpectedCode> expectedCodes() {
    using enum AddonCode;
    return {
        {FileUnreadable, "file.unreadable error:io intake os:count"},
        {FileChanged, "file.changed error:io intake expected:bytes found:bytes"},
        {FileTooLarge, "file.too-large error intake size:bytes limit:bytes"},
        {FileIdentity, "file.identity error:io intake expected:id found:id"},
        {ContainerTruncated, "container.truncated error intake size:bytes needed:bytes"},
        {ContainerMagic, "container.magic error intake"},
        {ContainerFormat, "container.format error intake found:count highest:count"},
        {ContainerCount, "container.count error intake found:count"},
        {ContainerIndexSize, "container.index-size error intake found:bytes"},
        {ContainerTrailing, "container.trailing error intake extra:bytes"},
        {IndexNameLength, "index.name-length error intake record:count? found:count"},
        {IndexOverrun, "index.overrun error intake record:count"},
        {IndexSlack, "index.slack error intake unused:bytes"},
        {IndexFirst, "index.first error intake"},
        {IndexOrder, "index.order error intake record:count"},
        {IndexDuplicate, "index.duplicate error intake record:count name:text"},
        {IndexEmptyPart, "index.empty-part error intake record:count name:text"},
        {NameAlphabet, "name.alphabet error intake record:count? at:count byte:count"},
        {NameSegment, "name.segment error intake record:count? at:count"},
        {NameRoot, "name.root error intake record:count?"},
        {NameSuffix, "name.suffix error intake record:count?"},
        {JsonByte, "json.byte error intake byte:count"},
        {JsonWhitespace, "json.whitespace error intake"},
        {JsonEscape, "json.escape error intake byte:count"},
        {JsonString, "json.string error intake"},
        {JsonNumber, "json.number error intake reason:text=plus|leading-zero|digits|empty-fraction"
                     "|fraction-digits|exponent|negative-zero|trailing-zero"},
        {JsonLiteral, "json.literal error intake"},
        {JsonDepth, "json.depth error intake"},
        {JsonTruncated, "json.truncated error intake"},
        {JsonTrailing, "json.trailing error intake"},
        {JsonDuplicateKey, "json.duplicate-key error intake key:text"},
        {JsonKeyOrder, "json.key-order error intake key:text"},
        {JsonSetOrder, "json.set-order error intake"},
        {JsonType, "json.type error intake key:text? "
                   "expected:text=object|array|string|integer|decimal|boolean"},
        {JsonEmptyOptional, "json.empty-optional error intake key:text"},
        {ManifestTooLarge, "manifest.too-large error intake size:bytes"},
        {ManifestUnknownKey, "manifest.unknown-key error intake key:text "
                             "in:text=manifest|game|provides|palette|settings nearest:text?"},
        {ManifestReservedKey, "manifest.reserved-key error intake key:text"},
        {ManifestMissingKey, "manifest.missing-key error intake key:text "
                             "in:text=manifest|game|provides|palette|settings"},
        {ManifestLevelKey, "manifest.level-key error intake key:text needs:count declared:count"},
        {ManifestFormat, "manifest.format error intake found:count"},
        {ManifestId, "manifest.id error intake reason:text=length|alphabet|first|reserved"},
        {ManifestVersion, "manifest.version error intake key:text"},
        {ManifestText, "manifest.text error intake key:text reason:text=empty|length|edge-space"},
        {ManifestCount, "manifest.count error intake key:text found:count limit:count"},
        {ManifestName, "manifest.name error intake key:text entry:count"},
        {ManifestDuplicateName, "manifest.duplicate-name error intake key:text name:text"},
        {ManifestExpansion, "manifest.expansion error intake"},
        {ManifestModule, "manifest.module error intake module:text needs:count?"},
        {ManifestPartMissing, "manifest.part-missing error intake in:text name:text"},
        {ManifestPartSuffix, "manifest.part-suffix error intake part:text role:text=definition"},
        {ManifestPartFolder, "manifest.part-folder error intake part:text needs:text=local|shared"},
        {ManifestPartSize, "manifest.part-size error intake part:text size:bytes limit:bytes"},
        {ManifestPartTwice, "manifest.part-twice error intake part:text"},
        {ManifestPartUnnamed, "manifest.part-unnamed error intake part:text"},
        {ApiUnknown, "api.unknown error intake declared:count"},
        {ApiNewer, "api.newer error intake declared:count highest:count"},
        {ApiDraft, "api.draft error intake declared:count found:count? needs:count"},
        {GameTooOld, "game.too-old error intake needs:version have:version"},
        {KindUnknown, "kind.unknown error intake kind:text nearest:text?"},
        {KindUnavailable, "kind.unavailable error intake kind:text"},
        {KindLevel, "kind.level error intake kind:text needs:count declared:count"},
        {KindField, "kind.field error intake kind:text name:text? key:text? "
                    "reason:text=none-present|word|level-key|source|second-set"},
        {PaletteKind, "palette.kind error intake name:text?"},
        {PaletteRef, "palette.ref error intake name:text? at:count"},
        {PaletteLender, "palette.lender error intake name:text? reason:text=refused|missing"},
        {ExpansionUndeclared, "expansion.undeclared error intake name:text? source:text"},
        {ExpansionShared, "expansion.shared error intake name:text source:text declared:count"},
        {SettingField, "setting.field error intake name:text? key:text"},
        {SettingBounds, "setting.bounds error intake name:text? reason:text=range|order|default"},
        {SettingChoices,
         "setting.choices error intake name:text? reason:text=count|repeat|default"},
        {SettingRoomCount, "setting.room-count error intake found:count"},
        {SettingUndeclared, "setting.undeclared error verb name:text"},
        {SettingValue, "setting.value error verb name:text reason:text=type|bounds|choice"},
        {ClassSharedPart, "class.shared-part error intake part:text"},
        {ClassSharedEntry, "class.shared-entry error intake key:text name:text"},
        {DefinitionFormat, "definition.format error intake found:count? needs:count"},
        {DefinitionField,
         "definition.field error intake offset:count key:text reason:text=unknown-key|missing-key"
         "|level-key|source|empty|word|name|duplicate-id|time-range|every-without-limit|range"
         "|players-range|tier-for-kind|death-tier|count-for-kind|point-range|yaw-range"},
        {DefinitionCount, "definition.count error intake found:count limit:count"},
        {DefinitionPalette, "definition.palette error intake name:text"},
        {DefinitionClash, "definition.clash error store kind:text thing:text first:id second:id"},
        {DefinitionSum, "definition.sum error store level:text found:count limit:count"},
        {IntakeBounds, "intake.bounds error:bounds intake stage:text=S0|S1|S2|S3|S4|S5|S6|S7"},
        {IntakeMemory,
         "intake.memory error:memory intake stage:text=S0|S1|S2|S3|S4|S5|S6|S7 bytes:bytes?"},
        {IntakeInternal,
         "intake.internal error:internal intake stage:text=S0|S1|S2|S3|S4|S5|S6|S7"},
        {PackNoManifest, "pack.no-manifest error verb"},
        {PackLink, "pack.link error verb path:path"},
        {PackNameCase, "pack.name-case error verb path:path"},
        {PackUnportableName, "pack.unportable-name error verb path:path reason:text=device|dot"},
        {PackUnnamedFile, "pack.unnamed-file error verb path:path"},
        {PackLeftOut, "pack.left-out note verb path:path"},
        {PackSourceSize, "pack.source-size error verb path:path size:bytes limit:bytes"},
        {PackText, "pack.text error verb path:path offset:count reason:text=mark|cr"},
        {PackTooManyFiles, "pack.too-many-files error verb found:count"},
        {PackOutput, "pack.output error:io verb os:count"},
        {PackageMissing, "package.missing error store"},
        {PackageCorrupt, "package.corrupt error store"},
        {PackageNotRegular, "package.not-regular error store"},
        {PackageNotLocal, "package.not-local error:store store"},
        {PackageUnreadable, "package.unreadable error:store store os:count?"},
        {PackageChanged, "package.changed error:store store"},
        {PackageAdopted, "package.adopted note store"},
        {StoreRootRefused, "store.root-refused error store"},
        {StoreNotAStore, "store.not-a-store error store"},
        {StoreBusy, "store.busy error:store store"},
        {StoreUnwritable, "store.unwritable error:store store os:count?"},
        {StoreNoSpace, "store.no-space error:store store needed:bytes free:bytes"},
        {StoreFull, "store.full error store found:count limit:count removing:count"},
        {StoreNameTaken, "store.name-taken error store"},
        {StoreSourceInside, "store.source-inside error store"},
        {StoreNoLock, "store.no-lock error:store store os:count?"},
        {StoreLockMoved, "store.lock-moved error:store store"},
        {StoreLink, "store.link error:store store"},
        {StoreNewer, "store.newer error:store store needs:version? have:version?"},
        {StoreIndexUnreadable, "store.index-unreadable error:store store os:count?"},
        {StoreIndexNotLocal, "store.index-not-local error:store store"},
        {StoreDamaged, "store.damaged error:store store"},
        {StoreIncomplete, "store.incomplete error:store store"},
        {StoreUnpublishable, "store.unpublishable error:store store"},
        {StorePathTooLong, "store.path-too-long error:store store"},
        {StoreTargetInside, "store.target-inside error store"},
        {StoreTargetExists, "store.target-exists error store"},
        {StoreUnknownPackage, "store.unknown-package error store id:text"},
        {StoreAmbiguousId, "store.ambiguous-id error store id:text found:count"},
        {StoreRepaired, "store.repaired note store dropped:count"},
        {StoreRebuilt, "store.rebuilt note store restored:count adopted:count refused:count"},
        {StoreLeftover, "store.leftover note store"},
        {StoreNowTrusted, "store.now-trusted note store"},
        {StorePublishDeferred, "store.publish-deferred note store"},
        {StoreDone, "store.done note store package:id?"},
        {OpenName, "open.name warning play name:text"},
        {OpenLoad, "open.load warning play name:text"},
        {RefusedTravel, "refused.travel note play entry:text level:text"},
        {RefusedPool, "refused.pool note play entry:text level:text"},
        {RefusedLimit, "refused.limit note play entry:text level:text"},
        {CheckAccepted, "check.accepted note verb id:id class:text=local|shared kinds:text "
                        "save:text=none|play api:count draft:count parts:count size:bytes "
                        "intake:count pack:count?"},
        {CheckRefused, "check.refused note verb errors:count"},
        {CheckFailed, "check.failed note verb reason:text=io|memory|bounds|internal|report|store"},
        {CheckUsage, "check.usage note verb argument:text?"},
        {CheckTruncated, "check.truncated note verb"},
    };
}

std::vector<ExpectedWord> expectedWords() {
    using enum AddonWord;
    return {
        {S0, "S0"},
        {S1, "S1"},
        {S2, "S2"},
        {S3, "S3"},
        {S4, "S4"},
        {S5, "S5"},
        {S6, "S6"},
        {S7, "S7"},
        {Object, "object"},
        {Array, "array"},
        {String, "string"},
        {Integer, "integer"},
        {Decimal, "decimal"},
        {Boolean, "boolean"},
        {Manifest, "manifest"},
        {Game, "game"},
        {Provides, "provides"},
        {Palette, "palette"},
        {Settings, "settings"},
        {Definition, "definition"},
        {Local, "local"},
        {Shared, "shared"},
        {None, "none"},
        {Play, "play"},
        {Plus, "plus"},
        {LeadingZero, "leading-zero"},
        {Digits, "digits"},
        {EmptyFraction, "empty-fraction"},
        {FractionDigits, "fraction-digits"},
        {Exponent, "exponent"},
        {NegativeZero, "negative-zero"},
        {TrailingZero, "trailing-zero"},
        {Length, "length"},
        {Alphabet, "alphabet"},
        {First, "first"},
        {Reserved, "reserved"},
        {Empty, "empty"},
        {EdgeSpace, "edge-space"},
        {NonePresent, "none-present"},
        {Word, "word"},
        {LevelKey, "level-key"},
        {Source, "source"},
        {SecondSet, "second-set"},
        {Refused, "refused"},
        {Missing, "missing"},
        {Range, "range"},
        {Order, "order"},
        {Default, "default"},
        {Count, "count"},
        {Repeat, "repeat"},
        {Type, "type"},
        {Bounds, "bounds"},
        {Choice, "choice"},
        {UnknownKey, "unknown-key"},
        {MissingKey, "missing-key"},
        {Name, "name"},
        {DuplicateId, "duplicate-id"},
        {TimeRange, "time-range"},
        {EveryWithoutLimit, "every-without-limit"},
        {PlayersRange, "players-range"},
        {TierForKind, "tier-for-kind"},
        {DeathTier, "death-tier"},
        {CountForKind, "count-for-kind"},
        {PointRange, "point-range"},
        {YawRange, "yaw-range"},
        {Device, "device"},
        {Dot, "dot"},
        {Mark, "mark"},
        {Cr, "cr"},
        {Io, "io"},
        {Memory, "memory"},
        {Internal, "internal"},
        {Report, "report"},
        {Store, "store"},
    };
}

std::string_view severityText(AddonCodeSeverity severity) {
    switch (severity) {
    case AddonCodeSeverity::Error: return "error";
    case AddonCodeSeverity::Warning: return "warning";
    case AddonCodeSeverity::Note: return "note";
    }
    return "";
}

std::string_view classText(AddonCodeClass codeClass) {
    switch (codeClass) {
    case AddonCodeClass::Intake: return "intake";
    case AddonCodeClass::Verb: return "verb";
    case AddonCodeClass::Store: return "store";
    case AddonCodeClass::Play: return "play";
    }
    return "";
}

std::string_view typeText(AddonValueType type) {
    switch (type) {
    case AddonValueType::Text: return "text";
    case AddonValueType::Count: return "count";
    case AddonValueType::Bytes: return "bytes";
    case AddonValueType::Id: return "id";
    case AddonValueType::Version: return "version";
    case AddonValueType::Path: return "path";
    case AddonValueType::Time: return "time";
    }
    return "";
}

std::string rowText(const AddonCodeRow& row) {
    std::string text(row.spelling);
    text.append(" ").append(severityText(row.severity));
    if (row.failureReason) {
        text.append(":").append(AddonCodeFlyweight::spelling(*row.failureReason));
    }
    text.append(" ").append(classText(row.codeClass));
    for (const AddonValueRow& value : row.values()) {
        text.append(" ").append(value.name).append(":").append(typeText(value.type));
        text.append(value.mayBeAbsent ? "?" : "");
        std::string_view mark = "=";
        for (const AddonWord word : value.words) {
            text.append(mark).append(AddonCodeFlyweight::spelling(word));
            mark = "|";
        }
    }
    return text;
}

bool isHyphenated(std::string_view text) {
    const bool lowerCase = std::ranges::all_of(
        text, [](char letter) { return letter == '-' || (letter >= 'a' && letter <= 'z'); });
    return lowerCase && !text.empty() && !text.starts_with('-') && !text.ends_with('-') &&
           !text.contains("--");
}

} // namespace

TEST_CASE(
    "the table holds each add-on code in its place with its severity, reason, class and values",
    "[addons][codes]") {
    const auto expected = expectedCodes();
    const auto rows = AddonCodeFlyweight::rows();
    CHECK(expected.size() == 140);
    REQUIRE(rows.size() == expected.size());
    for (usize place = 0; place < rows.size(); ++place) {
        CAPTURE(place);
        CHECK(rowText(rows[place]) == expected[place].row);
        CHECK(rows[place].code == expected[place].code);
        CHECK(&AddonCodeFlyweight::row(expected[place].code) == &rows[place]);
    }
}

TEST_CASE("a code is a family, a full stop and hyphenated lower-case words, and none comes twice",
          "[addons][codes]") {
    std::set<std::string_view> spellings;
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        CHECK(std::string(row.family) + "." + std::string(row.name) == row.spelling);
        CHECK(isHyphenated(row.family));
        CHECK(isHyphenated(row.name));
        CHECK(spellings.insert(row.spelling).second);
    }
}

TEST_CASE("a code names each of its values once and a closed list names each word once",
          "[addons][codes]") {
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        std::set<std::string_view> names;
        for (const AddonValueRow& value : row.values()) {
            CAPTURE(value.name);
            CHECK(isHyphenated(value.name));
            CHECK(names.insert(value.name).second);
            CHECK((value.words.empty() || value.type == AddonValueType::Text));
            CHECK((value.name != "reason" || !value.words.empty()));
            const std::set<AddonWord> words(value.words.begin(), value.words.end());
            CHECK(words.size() == value.words.size());
        }
    }
}

TEST_CASE("each word that a code may carry has one spelling and serves some code",
          "[addons][codes]") {
    const auto expected = expectedWords();
    REQUIRE(expected.size() == static_cast<usize>(AddonWord::End));
    std::set<AddonWord> carried;
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        for (const AddonValueRow& value : row.values()) {
            carried.insert(value.words.begin(), value.words.end());
        }
    }
    std::set<std::string_view> spellings;
    for (const ExpectedWord& row : expected) {
        CAPTURE(row.spelling);
        CHECK(AddonCodeFlyweight::spelling(row.word) == row.spelling);
        CHECK(spellings.insert(row.spelling).second);
        CHECK(carried.contains(row.word));
    }
}

TEST_CASE("a severity is printed as one lower-case word", "[addons][codes]") {
    CHECK(AddonCodeFlyweight::spelling(AddonCodeSeverity::Error) == "error");
    CHECK(AddonCodeFlyweight::spelling(AddonCodeSeverity::Warning) == "warning");
    CHECK(AddonCodeFlyweight::spelling(AddonCodeSeverity::Note) == "note");
}
