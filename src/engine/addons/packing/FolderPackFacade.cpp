#include "engine/addons/packing/FolderPackFacade.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <span>
#include <utility>

#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/packing/ManifestTextBuilder.h"
#include "engine/addons/packing/PackageImageBuilder.h"
#include "engine/addons/packing/ProjectDefinitionFacade.h"
#include "engine/addons/packing/ProjectSourceAdapter.h"

namespace gdl {

namespace {

std::vector<u8> bytesOf(const std::string& text) {
    return {text.begin(), text.end()};
}

} // namespace

FolderPackResult FolderPackFacade::pack(const FolderPackRequest& request) {
    constexpr std::array kSteps{&FolderPackFacade::readManifest, &FolderPackFacade::matchParts,
                                &FolderPackFacade::readDefinitions, &FolderPackFacade::buildImage,
                                &FolderPackFacade::judgeImage};
    FolderPackFacade facade(request);
    for (const auto step : kSteps) {
        if (facade.isSound()) {
            (facade.*step)();
        }
    }
    return std::move(facade.m_result);
}

FolderPackFacade::FolderPackFacade(const FolderPackRequest& request)
    : m_request(request),
      m_listing(ProjectFolderIterator::list(request.folder, request.folderPath)),
      m_sources(m_listing, request.folderPath), m_manifest(std::make_unique<SourceManifest>()) {
    m_result.findings = m_listing.findings;
}

void FolderPackFacade::readManifest() {
    const PartSource source =
        m_sources.sourceOf({.name = std::string(kProjectManifestName), .entry = {}});
    if (source.file == nullptr) {
        return;
    }
    ProjectSource text = ProjectSourceAdapter::read(m_request.folderPath, *source.file,
                                                    PackageLimits::kMostManifestSourceBytes);
    if (!text.bytes) {
        m_result.findings.push_back(std::move(text.finding).value());
        return;
    }
    RefusalObserver observer = RefusalObserver::keepingAll();
    const SourceVerdict verdict = SourceTextFacade::readManifest(
        *text.bytes, m_request.tables.manifest, observer, *m_manifest);
    std::ranges::for_each(observer.refusals(), [this](const auto& told) { add(told); });
    if (verdict.failure) {
        add(*verdict.failure);
    }
}

void FolderPackFacade::matchParts() {
    std::vector<std::string> names;
    for (const SourcePart& part : m_manifest->parts) {
        PartSource source =
            m_sources.sourceOf({.name = part.name,
                                .entry = part.entry,
                                .place = FindingPlaceAdapter::placeInSource(part.position)});
        if (source.finding) {
            m_result.findings.push_back(std::move(*source.finding));
        }
        names.push_back(part.name);
        m_parts.push_back({.name = part.name, .file = source.file, .body = {}});
    }
    std::ranges::move(m_sources.unnamedFiles(names), std::back_inserter(m_result.findings));
}

void FolderPackFacade::readDefinitions() {
    const ManifestRuleSet& rules = m_request.tables.manifest;
    PartInWork& manifest = m_parts.front();
    manifest.body = bytesOf(ManifestTextBuilder(rules.kinds, rules.expansions)
                                .build(m_manifest->manifest, partNames()));
    judgeManifestSize();
    const ProjectDefinitionFacade definitions(*m_manifest, rules, m_request.folderPath);
    std::vector<Finding> unknownNames;
    rules.checks.beginPackage();
    for (const usize index : definitions.partsInPackageOrder()) {
        PartInWork& part = m_parts.at(index);
        if (std::optional<ProjectDefinition> read = definitions.read(index, *part.file)) {
            part.body = bytesOf(read->text);
            std::ranges::move(read->findings, std::back_inserter(m_result.findings));
            if (read->sizeFinding) {
                m_result.findings.push_back(std::move(*read->sizeFinding));
            }
            std::ranges::move(read->unknownNames, std::back_inserter(unknownNames));
        }
        m_packedBytes += part.body.size();
        if (m_packedBytes > m_request.mostFileBytes) {
            refuseTheLength();
            break;
        }
    }
    std::ranges::move(unknownNames, std::back_inserter(m_result.findings));
}

void FolderPackFacade::judgeManifestSize() {
    const PartInWork& manifest = m_parts.front();
    if (manifest.body.size() > PackageLimits::kMostManifestBytes) {
        add(PackageRefusal{.code = AddonCode::ManifestTooLarge,
                           .stage = IntakeStage::S2,
                           .part = std::string(manifest.name),
                           .values = {RefusalValue::ofInteger(manifest.body.size())}});
    }
}

void FolderPackFacade::refuseTheLength() {
    add(PackageRefusal{.code = AddonCode::FileTooLarge,
                       .values = {RefusalValue::ofInteger(m_packedBytes),
                                  RefusalValue::ofInteger(m_request.mostFileBytes)}});
}

void FolderPackFacade::buildImage() {
    std::vector<PackageImagePart> parts;
    parts.reserve(m_parts.size());
    for (const PartInWork& part : m_parts) {
        parts.push_back({.name = part.name, .body = part.body});
    }
    if (const std::optional<PackageRefusal> refusal =
            PackageImageBuilder(m_request.mostFileBytes).build(parts, m_result.image)) {
        add(*refusal);
    }
}

void FolderPackFacade::judgeImage() {
    PackageMemoryAdapter source(m_result.image);
    IntakeResult result = PackageIntakeFacade::read({.source = source,
                                                     .depth = IntakeDepth::Full,
                                                     .mostFileBytes = m_request.mostFileBytes,
                                                     .tables = m_request.tables});
    if (result.accepted) {
        m_result.accepted = std::make_unique<AcceptedPackage>(std::move(*result.accepted));
        return;
    }
    m_result.image.clear();
    if (result.refusal) {
        m_result.findings.push_back(
            FindingPlaceAdapter::inPackage(m_request.folderPath, *result.refusal));
    }
}

std::vector<std::string_view> FolderPackFacade::partNames() const {
    std::vector<std::string_view> names;
    names.reserve(m_parts.size());
    for (const PartInWork& part : m_parts) {
        names.push_back(part.name);
    }
    return names;
}

bool FolderPackFacade::isSound() const noexcept {
    return m_result.findings.empty();
}

void FolderPackFacade::add(const PackageRefusal& refusal) {
    m_result.findings.push_back(FindingPlaceAdapter::inSource(m_request.folderPath, refusal));
}

} // namespace gdl
