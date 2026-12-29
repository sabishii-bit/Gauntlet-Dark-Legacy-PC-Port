#include "game/addons/AddonCheckCommand.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/PackageFileAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/FolderCheckFacade.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::game {

namespace {

constexpr char kVersionSeparator = '.';
constexpr std::string_view kMarksAfterTheNumbers = "-+";
constexpr std::array<std::string_view, 2> kSourceFolders{"local", "shared"};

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

AcceptedAddon factsOf(const AcceptedPackage& package, const PackageKindCatalog& kinds,
                      u64 fileBytes) {
    const PackageManifest& manifest = package.manifest;
    return {.package = packageIdText(package.identity.id),
            .addon = manifest.bytes.characters(manifest.id),
            .title = manifest.bytes.characters(manifest.title),
            .version = versionTextOf(manifest.version),
            .author = givenText(manifest, manifest.author),
            .summary = givenText(manifest, manifest.summary),
            .license = givenText(manifest, manifest.license),
            .packageClass = classWord(package.facts.packageClass),
            .kinds = kindNames(package.facts.kinds, kinds),
            .saveEffect = saveWord(package.facts.saveEffect),
            .api = manifest.api,
            .draft = manifest.draft.value_or(0),
            .parts = static_cast<u32>(package.parts.parts.size()),
            .bytes = fileBytes,
            .intakeRevision = package.intakeRevision};
}

bool isFolder(const std::filesystem::path& path) {
    std::error_code unknown;
    return std::filesystem::is_directory(path, unknown);
}

bool isAmongTheSources(const std::filesystem::path& folder, const std::filesystem::path& file) {
    std::error_code unknown;
    const std::filesystem::path home = std::filesystem::weakly_canonical(folder, unknown);
    const std::filesystem::path place = std::filesystem::weakly_canonical(file, unknown);
    const std::filesystem::path inside = place.lexically_relative(home);
    return inside == kProjectManifestName ||
           (!inside.empty() && std::ranges::contains(kSourceFolders, *inside.begin()));
}

std::string_view depthOption() {
    return std::ranges::find(AddonVerbFlyweight::options(), AddonOption::Depth,
                             &AddonOptionRow::option)
        ->name;
}

IntakeDepth intakeDepthOf(AddonCheckDepth depth) {
    return depth == AddonCheckDepth::Manifest ? IntakeDepth::Manifest : IntakeDepth::Full;
}

} // namespace

AddonCheckCommand::AddonCheckCommand(std::string gameVersion, PackageIntake intake)
    : m_gameVersion(std::move(gameVersion)), m_intake(std::move(intake)) {}

std::optional<AddonUsageFault>
AddonCheckCommand::usageFault(const AddonVerbRequest& request) const {
    const std::filesystem::path path = paths::fromUtf8(request.arguments.at(0));
    if (!isFolder(path)) {
        return std::nullopt;
    }
    if (request.depthGiven) {
        return AddonUsageFault{.argument = std::string(depthOption())};
    }
    if (request.report && isAmongTheSources(path, paths::fromUtf8(*request.report))) {
        return AddonUsageFault{.argument = request.report};
    }
    return std::nullopt;
}

std::optional<AcceptedAddon> AddonCheckCommand::perform(const AddonVerbRequest& request,
                                                        std::string_view judgedPath,
                                                        FindingListBuilder& findings) {
    const std::filesystem::path path = paths::fromUtf8(request.arguments.at(0));
    const PackageKindCatalog kinds = AddonKindCatalogFactory::create();
    AddonKindCheckComposite checks;
    const IntakeTables tables{.manifest = {.levels = ManifestKeyFlyweight::levels(),
                                           .modules = ManifestKeyFlyweight::modules(),
                                           .expansions = KnownWordFlyweight::kExpansions,
                                           .game = versionNumbersOf(m_gameVersion),
                                           .kinds = kinds,
                                           .checks = checks}};
    if (isFolder(path)) {
        const FolderPackResult folder = FolderCheckFacade::check(
            {.folder = path, .folderPath = std::string(judgedPath), .tables = tables});
        std::ranges::for_each(folder.findings,
                              [&](const Finding& finding) { findings.add(finding); });
        return folder.accepted
                   ? std::optional{factsOf(*folder.accepted, kinds, folder.image.size())}
                   : std::nullopt;
    }
    PackageFileAdapter file(path);
    const IntakeResult judged =
        m_intake({.source = file, .depth = intakeDepthOf(request.depth), .tables = tables});
    if (judged.refusal) {
        findings.add(FindingPlaceAdapter::inPackage(judgedPath, *judged.refusal));
        return std::nullopt;
    }
    if (!judged.accepted) {
        return std::nullopt;
    }
    return factsOf(*judged.accepted, kinds, file.fileBytes().bytes);
}

} // namespace gdl::game
