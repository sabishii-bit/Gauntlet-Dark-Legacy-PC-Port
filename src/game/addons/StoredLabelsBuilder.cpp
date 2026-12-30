#include "game/addons/StoredLabelsBuilder.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/core/Types.h"

#include "game/addons/GameIntakeFacade.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"

namespace gdl::game {

namespace {

std::vector<std::string> sortedKindNames(u64 kindMask, const PackageKindCatalog& kinds) {
    std::vector<std::string> names;
    for (const PackageKind& kind : kinds.all()) {
        if ((kindMask & (u64{1} << kind.number)) != 0) {
            names.emplace_back(kind.name);
        }
    }
    std::ranges::sort(names);
    return names;
}

std::string givenOrEmpty(const PackageManifest& manifest, const std::optional<JsonText>& text) {
    return text ? manifest.bytes.characters(*text) : std::string();
}

std::variant<bool, std::string> presetValue(const PackageManifest& manifest, const KindField& field,
                                            const EntryValue& value) {
    if (field.form == KindFieldForm::Boolean) {
        return value.number != 0;
    }
    return manifest.bytes.characters(value.text);
}

std::vector<StoredPresetField> presetOf(const PackageManifest& manifest) {
    const std::span entries = std::span(manifest.provided).first(manifest.providedCount);
    std::vector<StoredPresetField> preset;
    usize place = 0;
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        const auto setsTheField = [place](const ProvidedEntry& entry) {
            return entry.kind == RoomPresetCheckStrategy::kKindNumber &&
                   entry.values.at(place).given;
        };
        const auto first = std::ranges::find_if(entries, setsTheField);
        if (first != entries.end()) {
            preset.push_back({.name = std::string(field.key),
                              .value = presetValue(manifest, field, first->values.at(place))});
        }
        ++place;
    }
    return preset;
}

} // namespace

PackageJudge StoredLabelsBuilder::judgeOf(std::string gameVersion) {
    return [version = std::move(gameVersion)](PackageSource& source, IntakeDepth depth,
                                              const PackageId& expectedId) {
        GameIntakeFacade game(version);
        const IntakeTables tables = game.tables();
        JudgedPackage judged{
            .result = PackageIntakeFacade::read({.source = source,
                                                 .depth = depth,
                                                 .mostFileBytes = StoreLimits::kMostPackageBytes,
                                                 .expectedId = expectedId,
                                                 .tables = tables})};
        if (judged.result.accepted) {
            judged.labels = build(*judged.result.accepted, tables.manifest.kinds);
        }
        return judged;
    };
}

StoredLabels StoredLabelsBuilder::build(const AcceptedPackage& package,
                                        const PackageKindCatalog& kinds) {
    const PackageManifest& manifest = package.manifest;
    return {.version = manifest.version,
            .api = manifest.api,
            .draft = manifest.draft.value_or(0),
            .lowestGame = manifest.lowestGame.value_or(VersionNumbers{}),
            .packageClass = package.facts.packageClass,
            .kinds = sortedKindNames(package.facts.kinds, kinds),
            .title = manifest.bytes.characters(manifest.title),
            .author = givenOrEmpty(manifest, manifest.author),
            .summary = givenOrEmpty(manifest, manifest.summary),
            .license = givenOrEmpty(manifest, manifest.license),
            .saveEffect = package.facts.saveEffect,
            .preset = presetOf(manifest)};
}

} // namespace gdl::game
