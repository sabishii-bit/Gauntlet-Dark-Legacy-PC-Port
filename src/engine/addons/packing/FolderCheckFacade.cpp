#include "engine/addons/packing/FolderCheckFacade.h"

#include <algorithm>
#include <iterator>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageClassRuleChain.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/addons/packing/ManifestTextBuilder.h"
#include "engine/addons/packing/ProjectDefinitionFacade.h"
#include "engine/addons/packing/ProjectSourceAdapter.h"

namespace gdl {

namespace {

bool mayHideThePalette(const PackageRefusal& refusal) {
    const std::span<const JsonKeyRow> keys = ManifestKeyFlyweight::manifestRecord().rows;
    const auto palette = std::ranges::find(
        keys, ManifestKeyFlyweight::spelling(ManifestKey::Palette), &JsonKeyRow::key);
    const u32 member = refusal.source.value_or(SourcePosition{}).rank.front();
    return member == 0 || std::cmp_equal(member, palette - keys.begin() + 1);
}

void append(std::vector<Finding>& findings, std::vector<Finding> added) {
    std::ranges::move(added, std::back_inserter(findings));
}

} // namespace

FolderPackResult FolderCheckFacade::check(const FolderPackRequest& request) {
    FolderCheckFacade facade(request);
    facade.readManifest();
    facade.matchParts();
    facade.judgeManifestSize();
    facade.judgeClass();
    facade.readDefinitions();
    return facade.conclude();
}

FolderCheckFacade::FolderCheckFacade(const FolderPackRequest& request)
    : m_request(request),
      m_listing(ProjectFolderIterator::list(request.folder, request.folderPath)),
      m_sources(m_listing, request.folderPath), m_manifest(std::make_unique<SourceManifest>()) {}

void FolderCheckFacade::readManifest() {
    const PartSource manifest =
        m_sources.sourceOf({.name = std::string(kProjectManifestName), .entry = {}});
    if (manifest.file == nullptr) {
        return;
    }
    ProjectSource source = ProjectSourceAdapter::read(m_request.folderPath, *manifest.file,
                                                      PackageLimits::kMostManifestSourceBytes);
    if (!source.bytes) {
        m_ofTheManifest.push_back({.position = {}, .finding = std::move(source.finding).value()});
        return;
    }
    m_manifestBytes = std::move(*source.bytes);
    RefusalObserver observer = RefusalObserver::keepingAll();
    m_verdict = SourceTextFacade::readManifest(m_manifestBytes, m_request.tables.manifest, observer,
                                               *m_manifest);
    for (const PackageRefusal& refusal : observer.refusals()) {
        addToManifest(refusal);
        m_paletteIsInDoubt = m_paletteIsInDoubt || mayHideThePalette(refusal);
    }
    if (m_verdict.failure) {
        m_ofTheManifest.push_back(
            {.position = {},
             .finding = FindingPlaceAdapter::inSource(m_request.folderPath, *m_verdict.failure)});
        m_manifest = std::make_unique<SourceManifest>();
    }
}

void FolderCheckFacade::matchParts() {
    std::vector<std::string> names = m_manifest->alsoNamed;
    for (const SourcePart& part : m_manifest->parts) {
        PartSource source =
            m_sources.sourceOf({.name = part.name,
                                .entry = part.entry,
                                .place = FindingPlaceAdapter::placeInSource(part.position)});
        if (source.finding && !isRefusedAt(part.position)) {
            m_ofTheManifest.push_back(
                {.position = part.position, .finding = std::move(*source.finding)});
        }
        names.push_back(part.name);
        m_files.push_back(source.file);
    }
    if (m_verdict.complete) {
        m_ofUnnamedFiles = m_sources.unnamedFiles(names);
    }
    m_notes = m_sources.leftOutFiles(names);
}

void FolderCheckFacade::judgeManifestSize() {
    if (!m_verdict.sound) {
        return;
    }
    std::vector<std::string_view> names;
    std::ranges::transform(m_manifest->parts, std::back_inserter(names), &SourcePart::name);
    const ManifestRuleSet& rules = m_request.tables.manifest;
    const usize bytes = ManifestTextBuilder(rules.kinds, rules.expansions)
                            .build(m_manifest->manifest, names)
                            .size();
    if (bytes > PackageLimits::kMostManifestBytes) {
        addToManifest({.code = AddonCode::ManifestTooLarge,
                       .part = std::string(kProjectManifestName),
                       .values = {RefusalValue::ofInteger(bytes)}});
    }
}

void FolderCheckFacade::judgeClass() {
    if (!m_verdict.sound) {
        return;
    }
    const PackagePartTable noPartOutsideTheEntries;
    PackageFacts facts;
    std::optional<PackageRefusal> refusal =
        PackageClassRuleChain(m_request.tables.manifest.kinds)
            .judge(m_manifest->manifest, noPartOutsideTheEntries, facts);
    if (refusal) {
        refusal->source = SourceTextFacade::positionOf(m_manifestBytes, refusal->place.value_or(0));
        m_ofTheClass = FindingPlaceAdapter::inSource(m_request.folderPath, *refusal);
    }
}

void FolderCheckFacade::readDefinitions() {
    if (!m_verdict.complete) {
        return;
    }
    const ManifestRuleSet& rules = m_request.tables.manifest;
    const ProjectDefinitionFacade definitions(*m_manifest, rules, m_request.folderPath);
    rules.checks.beginPackage();
    for (const usize part : definitions.partsInPackageOrder()) {
        const ProjectFile* const file = m_files.at(part);
        std::optional<ProjectDefinition> read =
            file == nullptr ? std::nullopt : definitions.read(part, *file);
        if (!read) {
            continue;
        }
        append(m_ofDefinitions, std::move(read->findings));
        if (!m_paletteIsInDoubt) {
            append(m_ofUnknownNames, std::move(read->unknownNames));
        }
        if (read->sizeFinding) {
            m_ofTheManifest.push_back({.position = m_manifest->parts.at(part).position,
                                       .finding = std::move(*read->sizeFinding)});
        }
    }
}

FolderPackResult FolderCheckFacade::conclude() {
    std::ranges::stable_sort(m_ofTheManifest, {}, [](const ManifestFinding& told) {
        return std::tuple(told.position.rank, told.position.line, told.position.column);
    });
    FolderPackResult result;
    result.findings = m_listing.findings;
    std::ranges::transform(m_ofTheManifest, std::back_inserter(result.findings),
                           &ManifestFinding::finding);
    append(result.findings, std::move(m_ofUnnamedFiles));
    if (m_ofTheClass) {
        result.findings.push_back(std::move(*m_ofTheClass));
    }
    append(result.findings, std::move(m_ofDefinitions));
    append(result.findings, std::move(m_ofUnknownNames));
    if (result.findings.empty()) {
        result = FolderPackFacade::pack(m_request);
    }
    append(result.findings, std::move(m_notes));
    return result;
}

void FolderCheckFacade::addToManifest(const PackageRefusal& refusal) {
    m_ofTheManifest.push_back(
        {.position = refusal.source.value_or(SourcePosition{}),
         .finding = FindingPlaceAdapter::inSource(m_request.folderPath, refusal)});
}

bool FolderCheckFacade::isRefusedAt(const SourcePosition& position) const {
    return std::ranges::contains(m_ofTheManifest, position, &ManifestFinding::position);
}

} // namespace gdl
