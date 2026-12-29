#include "engine/addons/package/PackageIntakeFacade.h"

#include <new>
#include <optional>
#include <stdexcept>
#include <utility>

#include "engine/addons/package/PackageClassRuleChain.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageRuleChain.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/addons/package/PartStageVisitor.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

namespace {

struct IntakeProgress {
    IntakeStage stage = IntakeStage::S0;
    std::optional<u64> askedBytes;
};

AddonWord spellingOf(IntakeStage stage) {
    switch (stage) {
    case IntakeStage::S0: return AddonWord::S0;
    case IntakeStage::S1: return AddonWord::S1;
    case IntakeStage::S2: return AddonWord::S2;
    case IntakeStage::S3: return AddonWord::S3;
    case IntakeStage::S4: return AddonWord::S4;
    case IntakeStage::S5: return AddonWord::S5;
    case IntakeStage::S6: return AddonWord::S6;
    case IntakeStage::S7: return AddonWord::S7;
    }
    return AddonWord::End;
}

IntakeResult faultOfTheReader(AddonCode code, IntakeStage stage) {
    return IntakeResult{
        .refusal = PackageRefusal{
            .code = code, .stage = stage, .values = {RefusalValue::ofWord(spellingOf(stage))}}};
}

IntakeResult missingMemory(const IntakeProgress& progress) {
    const RefusalValue bytes = progress.askedBytes.has_value()
                                   ? RefusalValue::ofInteger(*progress.askedBytes)
                                   : RefusalValue{};
    return IntakeResult{.refusal = PackageRefusal{
                            .code = AddonCode::IntakeMemory,
                            .stage = progress.stage,
                            .values = {RefusalValue::ofWord(spellingOf(progress.stage)), bytes}}};
}

bool agreeOnTheHighestLevel(const ManifestRuleSet& rules) {
    u16 highest = 0;
    for (const ApiLevelRow& row : rules.levels) {
        highest = row.level;
    }
    return highest == rules.kinds.highestLevel();
}

std::optional<PackageRefusal> judgeManifest(PackageWindowIterator& windows,
                                            const IntakeRequest& request, IntakeProgress& progress,
                                            AcceptedPackage& package) {
    if (std::optional<PackageRefusal> refusal = windows.toFirst()) {
        return refusal;
    }
    const CheckedBytesProxy window = windows.window();

    progress.stage = IntakeStage::S1;
    PackageHeader header;
    if (std::optional<PackageRefusal> refusal =
            PackageHeaderBuilder(windows.fileBytes(), request.mostFileBytes)
                .build(window, header)) {
        return refusal;
    }

    progress.stage = IntakeStage::S2;
    if (std::optional<PackageRefusal> refusal =
            PartIndexBuilder(windows.fileBytes(), header).build(window, package.parts)) {
        return refusal;
    }

    progress.stage = IntakeStage::S3;
    const ManifestRuleSet& rules = request.tables.manifest;
    const PackagePart& manifest = package.parts.parts.at(0);
    if (std::optional<PackageRefusal> refusal =
            ManifestBuilder(rules, PackageLimits::kFormatNumber, package.parts)
                .build(window.slice(manifest.place, manifest.bytes), package.manifest,
                       progress.askedBytes)) {
        return refusal;
    }

    progress.stage = IntakeStage::S4;
    return PackageClassRuleChain(rules.kinds).judge(package.manifest, package.parts, package.facts);
}

std::optional<PackageRefusal> judgeDefinitions(PackageWindowIterator& windows,
                                               const ManifestRuleSet& rules,
                                               IntakeProgress& progress, AcceptedPackage& package) {
    progress.stage = IntakeStage::S5;
    RefusalObserver unknownNames = RefusalObserver::stoppingAtTheFirst();
    if (std::optional<PackageRefusal> refusal =
            PartStageVisitor(rules, unknownNames, progress.askedBytes).visit(windows, package)) {
        return refusal;
    }

    progress.stage = IntakeStage::S6;
    return PackageRuleChain(rules.checks).judge(package.manifest, unknownNames);
}

IntakeResult readInStages(const IntakeRequest& request, IntakeProgress& progress) {
    const ManifestRuleSet& rules = request.tables.manifest;
    if (!agreeOnTheHighestLevel(rules)) {
        return faultOfTheReader(AddonCode::IntakeInternal, progress.stage);
    }
    rules.checks.beginPackage();
    AcceptedPackage package;
    package.intakeRevision = request.tables.revision;
    PackageWindowIterator windows(request.source, request.mostFileBytes, request.expectedId);
    std::optional<PackageRefusal> refusal = judgeManifest(windows, request, progress, package);
    if (!refusal.has_value() && request.depth != IntakeDepth::Manifest) {
        refusal = judgeDefinitions(windows, rules, progress, package);
    }
    const u64 fileBytes = windows.fileBytes();

    progress.stage = IntakeStage::S7;
    refusal =
        std::move(windows).conclude(std::move(refusal), package.identity, progress.askedBytes);
    if (refusal.has_value()) {
        return IntakeResult{.refusal = std::move(refusal)};
    }
    if (!package.keepsItsPromises(rules.kinds, fileBytes, request.depth, request.expectedId)) {
        return faultOfTheReader(AddonCode::IntakeInternal, progress.stage);
    }
    return IntakeResult{.accepted = std::move(package)};
}

} // namespace

IntakeResult PackageIntakeFacade::read(const IntakeRequest& request) {
    IntakeProgress progress;
    try {
        return readInStages(request, progress);
    } catch (const CheckedAccessError&) {
        return faultOfTheReader(AddonCode::IntakeBounds, progress.stage);
    } catch (const std::out_of_range&) {
        return faultOfTheReader(AddonCode::IntakeBounds, progress.stage);
    } catch (const std::bad_alloc&) {
        return missingMemory(progress);
    } catch (...) {
        return faultOfTheReader(AddonCode::IntakeInternal, progress.stage);
    }
}

} // namespace gdl
