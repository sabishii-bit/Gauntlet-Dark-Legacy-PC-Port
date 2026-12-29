#include "engine/addons/packing/FolderPackFacade.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <span>
#include <utility>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PaletteNameDecorator.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/packing/DefinitionTextBuilder.h"
#include "engine/addons/packing/ManifestTextBuilder.h"
#include "engine/addons/packing/PackageImageBuilder.h"
#include "engine/core/Error.h"
#include "engine/io/File.h"

namespace gdl {

namespace {

FindingPlace placeOf(const std::optional<SourcePosition>& position) {
    return position ? FindingPlace{.line = position->line, .column = position->column}
                    : FindingPlace{};
}

std::vector<u8> bytesOf(const std::string& text) {
    return {text.begin(), text.end()};
}

u64 mostDefinitionBytes(const PackageKindCatalog& kinds) {
    const auto row = std::ranges::find(kinds.roles(), PartRole::Definition, &PartRoleRow::role);
    return row == kinds.roles().end() ? 0 : row->cap;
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
    const std::optional<std::vector<u8>> bytes =
        readSource(*source.file, PackageLimits::kMostManifestSourceBytes);
    if (!bytes) {
        return;
    }
    RefusalObserver observer = RefusalObserver::keepingAll();
    const SourceVerdict verdict =
        SourceTextFacade::readManifest(*bytes, m_request.tables.manifest, observer, *m_manifest);
    add(observer, verdict.failure);
}

void FolderPackFacade::matchParts() {
    std::vector<std::string> names;
    for (const SourcePart& part : m_manifest->parts) {
        PartSource source = m_sources.sourceOf(
            {.name = part.name, .entry = part.entry, .place = placeOf(part.position)});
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
    const DefinitionSiteBuilder sites(m_manifest->manifest, rules.kinds);
    std::vector<Finding> unknownNames;
    rules.checks.beginPackage();
    for (const usize index : partsInPackageOrder()) {
        PartInWork& part = m_parts.at(index);
        if (const std::optional<DefinitionSite> site = sites.siteOf(index)) {
            readDefinition(part, *site, sites, unknownNames);
            judgeDefinitionSize(index);
        }
        m_packedBytes += part.body.size();
        if (m_packedBytes > m_request.mostFileBytes) {
            refuseTheLength();
            break;
        }
    }
    std::ranges::move(unknownNames, std::back_inserter(m_result.findings));
}

void FolderPackFacade::readDefinition(PartInWork& part, const DefinitionSite& site,
                                      const DefinitionSiteBuilder& sites,
                                      std::vector<Finding>& unknownNames) {
    const std::optional<std::vector<u8>> bytes =
        readSource(*part.file, PackageLimits::kMostDefinitionSourceBytes);
    if (!bytes) {
        return;
    }
    const ManifestRuleSet& rules = m_request.tables.manifest;
    const std::vector<std::string> palette = sites.paletteNames();
    const u16 format = rowOfLevel(site.kind, m_manifest->manifest.api).value_or(KindLevel{}).schema;
    DefinitionTextBuilder text(rules.checks.openDefinition(site, m_manifest->manifest), format);
    RefusalObserver unknown = RefusalObserver::keepingAll();
    PaletteNameDecorator builder(text, palette, part.name, unknown);
    RefusalObserver observer = RefusalObserver::keepingAll();
    const SourceVerdict verdict = SourceTextFacade::readDefinition(
        *bytes, sites.rulesOf(site, rules.expansions, part.name), builder, observer);
    add(observer, verdict.failure);
    for (const PackageRefusal& refusal : unknown.refusals()) {
        unknownNames.push_back(FindingPlaceAdapter::inFolder(
            m_request.folderPath, refusal,
            placeOf(SourceTextFacade::positionOf(*bytes, refusal.place.value_or(0)))));
    }
    if (verdict.sound) {
        part.body = bytesOf(text.text());
    }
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

void FolderPackFacade::judgeDefinitionSize(usize part) {
    const u64 bytes = m_parts.at(part).body.size();
    const u64 mostBytes = mostDefinitionBytes(m_request.tables.manifest.kinds);
    if (bytes > mostBytes) {
        const SourcePart& named = m_manifest->parts.at(part);
        m_result.findings.push_back(Finding{
            .path = FindingPlaceAdapter::fileInFolder(m_request.folderPath, kProjectManifestName),
            .place = placeOf(named.position),
            .code = AddonCode::ManifestPartSize,
            .values = {RefusalValue::ofText(named.name), RefusalValue::ofInteger(bytes),
                       RefusalValue::ofInteger(mostBytes)}});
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

std::optional<std::vector<u8>> FolderPackFacade::readSource(const ProjectFile& file,
                                                            u64 mostBytes) {
    try {
        FileStream stream(file.path);
        if (stream.size() <= mostBytes) {
            return stream.readExact(static_cast<usize>(stream.size()));
        }
        Finding finding = findingOnFile(file, AddonCode::PackSourceSize);
        finding.values = {RefusalValue::ofText(FileNameTextAdapter::fromBytes(file.name)),
                          RefusalValue::ofInteger(stream.size()),
                          RefusalValue::ofInteger(mostBytes)};
        m_result.findings.push_back(std::move(finding));
    } catch (const FileError& error) {
        Finding finding = findingOnFile(file, AddonCode::FileUnreadable);
        finding.values = {
            RefusalValue{.form = RefusalValueForm::Integer, .integer = error.systemError()}};
        m_result.findings.push_back(std::move(finding));
    }
    return std::nullopt;
}

std::vector<std::string_view> FolderPackFacade::partNames() const {
    std::vector<std::string_view> names;
    names.reserve(m_parts.size());
    for (const PartInWork& part : m_parts) {
        names.push_back(part.name);
    }
    return names;
}

std::vector<usize> FolderPackFacade::partsInPackageOrder() const {
    std::vector<usize> order(m_parts.size());
    std::iota(order.begin(), order.end(), usize{0});
    std::ranges::sort(order, {}, [this](usize part) { return m_parts.at(part).name; });
    return order;
}

bool FolderPackFacade::isSound() const noexcept {
    return m_result.findings.empty();
}

void FolderPackFacade::add(const PackageRefusal& refusal) {
    m_result.findings.push_back(
        FindingPlaceAdapter::inFolder(m_request.folderPath, refusal, placeOf(refusal.source)));
}

void FolderPackFacade::add(const RefusalObserver& observer,
                           const std::optional<PackageRefusal>& failure) {
    for (const PackageRefusal& refusal : observer.refusals()) {
        add(refusal);
    }
    if (failure) {
        add(*failure);
    }
}

Finding FolderPackFacade::findingOnFile(const ProjectFile& file, AddonCode code) const {
    return Finding{.path = FindingPlaceAdapter::fileInFolder(
                       m_request.folderPath, FileNameTextAdapter::fromBytes(file.name)),
                   .code = code,
                   .values = {}};
}

} // namespace gdl
