#include "game/addons/GameIntakeFacade.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/packing/FolderCheckFacade.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::game {

namespace {

constexpr char kVersionSeparator = '.';
constexpr std::string_view kMarksAfterTheNumbers = "-+";

VersionNumbers versionNumbersOf(std::string_view version) {
    std::string_view rest = version.substr(0, version.find_first_of(kMarksAfterTheNumbers));
    VersionNumbers numbers{};
    for (u16& number : numbers) {
        const std::string_view word = rest.substr(0, rest.find(kVersionSeparator));
        const char* const end = word.data() + word.size();
        const auto [stop, error] = std::from_chars(word.data(), end, number);
        if (error != std::errc{} || stop != end) {
            throw std::invalid_argument("the game's version does not begin with three numbers");
        }
        rest.remove_prefix(std::min(rest.size(), word.size() + 1));
    }
    if (!rest.empty()) {
        throw std::invalid_argument("the game's version has more than three numbers");
    }
    return numbers;
}

std::string versionTextOf(const VersionNumbers& version) {
    std::string text;
    for (const u16 number : version) {
        if (!text.empty()) {
            text += kVersionSeparator;
        }
        text += std::to_string(number);
    }
    return text;
}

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
    : m_gameVersion(versionNumbersOf(gameVersion)), m_kinds(AddonKindCatalogFactory::create()) {}

IntakeTables GameIntakeFacade::tables() {
    return {.manifest = {.levels = ManifestKeyFlyweight::levels(),
                         .modules = ManifestKeyFlyweight::modules(),
                         .expansions = KnownWordFlyweight::kExpansions,
                         .game = m_gameVersion,
                         .kinds = m_kinds,
                         .checks = m_checks}};
}

FolderPackResult GameIntakeFacade::checkFolder(const std::filesystem::path& folder,
                                               std::string_view folderPath,
                                               FindingListBuilder& findings) {
    FolderPackResult result = FolderCheckFacade::check(
        {.folder = folder, .folderPath = std::string(folderPath), .tables = tables()});
    std::ranges::for_each(result.findings, [&](const Finding& finding) { findings.add(finding); });
    return result;
}

AcceptedAddon GameIntakeFacade::factsOf(const AcceptedPackage& package, u64 fileBytes) const {
    const PackageManifest& manifest = package.manifest;
    return {.package = packageIdText(package.identity.id),
            .addon = manifest.bytes.characters(manifest.id),
            .title = manifest.bytes.characters(manifest.title),
            .version = versionTextOf(manifest.version),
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

} // namespace gdl::game
