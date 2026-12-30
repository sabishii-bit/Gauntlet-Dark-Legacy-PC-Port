#include "game/addons/GameIntakeFacade.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/packing/FolderCheckFacade.h"

#include "game/addons/GameVersionAdapter.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::game {

namespace {

AddonWord classWord(PackageClass packageClass) {
    return packageClass == PackageClass::Shared ? AddonWord::Shared : AddonWord::Local;
}

AddonWord saveWord(SaveEffect effect) {
    switch (effect) {
    case SaveEffect::None: return AddonWord::None;
    case SaveEffect::Play: return AddonWord::Play;
    case SaveEffect::More: break;
    }
    throw std::logic_error("no code has a word for this effect on a save");
}

std::vector<std::string> kindNames(u64 mask, const PackageKindCatalog& kinds) {
    std::vector<std::string> names;
    for (const PackageKind& kind : kinds.all()) {
        if ((mask & (u64{1} << kind.number)) != 0) {
            names.emplace_back(kind.name);
        }
    }
    return names;
}

std::optional<std::string> givenText(const PackageManifest& manifest,
                                     const std::optional<JsonText>& text) {
    return text ? std::optional{manifest.bytes.characters(*text)} : std::nullopt;
}

} // namespace

GameIntakeFacade::GameIntakeFacade(std::string_view gameVersion)
    : m_gameVersion(GameVersionAdapter::numbersOf(gameVersion)),
      m_kinds(AddonKindCatalogFactory::create()) {}

IntakeTables GameIntakeFacade::tables() {
    return {.manifest = {.levels = ManifestKeyFlyweight::levels(),
                         .modules = ManifestKeyFlyweight::modules(),
                         .expansions = KnownWordFlyweight::kExpansions,
                         .game = m_gameVersion,
                         .kinds = m_kinds,
                         .checks = m_checks}};
}

FolderPackResult GameIntakeFacade::checkFolder(const std::filesystem::path& folder,
                                               const EscapedText& folderPath,
                                               FindingListBuilder& findings) {
    FolderPackResult result =
        FolderCheckFacade::check({.folder = folder, .folderPath = folderPath, .tables = tables()});
    std::ranges::for_each(result.findings, [&](const Finding& finding) { findings.add(finding); });
    return result;
}

AcceptedAddon GameIntakeFacade::factsOf(const AcceptedPackage& package, u64 fileBytes) const {
    const PackageManifest& manifest = package.manifest;
    return {.package = packageIdText(package.identity.id),
            .addon = manifest.bytes.characters(manifest.id),
            .title = manifest.bytes.characters(manifest.title),
            .version = GameVersionAdapter::textOf(manifest.version),
            .author = givenText(manifest, manifest.author),
            .summary = givenText(manifest, manifest.summary),
            .license = givenText(manifest, manifest.license),
            .packageClass = classWord(package.facts.packageClass),
            .kinds = kindNames(package.facts.kinds, m_kinds),
            .saveEffect = saveWord(package.facts.saveEffect),
            .api = manifest.api,
            .draft = manifest.draft.value_or(0),
            .parts = static_cast<u32>(package.parts.parts.size()),
            .bytes = fileBytes,
            .intakeRevision = package.intakeRevision};
}

const StageListCheckStrategy& GameIntakeFacade::stageLists() const noexcept {
    return m_checks.stageLists();
}

} // namespace gdl::game
