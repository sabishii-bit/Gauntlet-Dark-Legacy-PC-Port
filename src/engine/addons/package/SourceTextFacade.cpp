#include "engine/addons/package/SourceTextFacade.h"

#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/SourcePlaceVisitor.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

namespace {

constexpr usize kMarkBytes = 3;

struct SourceStage {
    IntakeStage stage = IntakeStage::S3;
    AddonWord word = AddonWord::S3;
    std::string_view part;
    usize mostBytes = 0;
    std::optional<u64> askedBytes = std::nullopt;
};

struct TextFault {
    usize place = 0;
    AddonWord reason = AddonWord::Mark;
};

bool beginsMark(const CheckedBytesProxy& text, usize at) {
    return text.size() - at >= kMarkBytes && text.u8At(at) == 0xEF && text.u8At(at + 1) == 0xBB &&
           text.u8At(at + 2) == 0xBF;
}

bool isLoneCarriageReturn(const CheckedBytesProxy& text, usize at) {
    return text.u8At(at) == '\r' && (at + 1 == text.size() || text.u8At(at + 1) != '\n');
}

std::optional<TextFault> textFaultOf(const CheckedBytesProxy& text) {
    for (usize at = 0; at < text.size(); ++at) {
        if (beginsMark(text, at)) {
            return TextFault{.place = at, .reason = AddonWord::Mark};
        }
        if (isLoneCarriageReturn(text, at)) {
            return TextFault{.place = at, .reason = AddonWord::Cr};
        }
    }
    return std::nullopt;
}

PackageRefusal textRefusal(const SourceStage& stage, const TextFault& fault) {
    return PackageRefusal{.code = AddonCode::PackText,
                          .stage = stage.stage,
                          .part = std::string(stage.part),
                          .place = fault.place,
                          .values = {RefusalValue::ofText(stage.part),
                                     RefusalValue::ofInteger(fault.place),
                                     RefusalValue::ofWord(fault.reason)}};
}

SourceVerdict failureOf(const SourceStage& stage, AddonCode code) {
    return SourceVerdict{.failure = PackageRefusal{.code = code,
                                                   .stage = stage.stage,
                                                   .values = {RefusalValue::ofWord(stage.word)}}};
}

SourceVerdict missingMemory(const SourceStage& stage) {
    return SourceVerdict{
        .failure = PackageRefusal{.code = AddonCode::IntakeMemory,
                                  .stage = stage.stage,
                                  .values = {RefusalValue::ofWord(stage.word),
                                             stage.askedBytes.has_value()
                                                 ? RefusalValue::ofInteger(*stage.askedBytes)
                                                 : RefusalValue{}}}};
}

SourceVerdict tell(const SourcePlaceVisitor& places, SourceFindings findings,
                   RefusalObserver& observer) {
    const SourceVerdict verdict{.sound = findings.refusals.empty() && findings.complete,
                                .complete = findings.complete};
    for (PackageRefusal& refusal : findings.refusals) {
        places.visit(refusal);
        if (observer.goesOn()) {
            observer.observe(std::move(refusal));
        }
    }
    return verdict;
}

template <typename Reading>
SourceVerdict readTested(std::span<const u8> bytes, const SourceStage& stage,
                         RefusalObserver& observer, const Reading& read) {
    const CheckedBytesProxy text(bytes);
    if (text.size() > stage.mostBytes) {
        throw CheckedAccessError(AccessFault::Range);
    }
    const SourcePlaceVisitor places(text);
    if (const std::optional<TextFault> fault = textFaultOf(text)) {
        SourceFindings findings;
        findings.complete = false;
        findings.refusals.push_back(textRefusal(stage, *fault));
        return tell(places, std::move(findings), observer);
    }
    return read(text, places);
}

template <typename Reading>
SourceVerdict readGuarded(std::span<const u8> bytes, const SourceStage& stage,
                          RefusalObserver& observer, const Reading& read) {
    AddonCode code = AddonCode::IntakeInternal;
    try {
        return readTested(bytes, stage, observer, read);
    } catch (const CheckedAccessError&) {
        code = AddonCode::IntakeBounds;
    } catch (const std::out_of_range&) {
        code = AddonCode::IntakeBounds;
    } catch (const std::bad_alloc&) {
        code = AddonCode::IntakeMemory;
    } catch (...) {
        code = AddonCode::IntakeInternal;
    }
    return code == AddonCode::IntakeMemory ? missingMemory(stage) : failureOf(stage, code);
}

} // namespace

SourceVerdict SourceTextFacade::readManifest(std::span<const u8> bytes,
                                             const ManifestRuleSet& rules,
                                             RefusalObserver& observer,
                                             SourceManifest& manifest) noexcept {
    SourceStage stage{.stage = IntakeStage::S3,
                      .word = AddonWord::S3,
                      .part = kManifestPartName,
                      .mostBytes = PackageLimits::kMostManifestSourceBytes};
    return readGuarded(
        bytes, stage, observer,
        [&](const CheckedBytesProxy& text, const SourcePlaceVisitor& places) {
            const PackagePartTable noParts;
            const ManifestBuilder builder(rules, PackageLimits::kFormatNumber, noParts);
            const SourceVerdict verdict =
                tell(places, builder.buildFromSource(text, manifest, stage.askedBytes), observer);
            for (SourcePart& part : manifest.parts) {
                places.visit(part.position, part.place);
            }
            return verdict.sound && !manifest.keepsItsLimits()
                       ? failureOf(stage, AddonCode::IntakeInternal)
                       : verdict;
        });
}

SourceVerdict SourceTextFacade::readDefinition(std::span<const u8> bytes,
                                               const DefinitionRuleSet& rules,
                                               DefinitionBuilder& builder,
                                               RefusalObserver& observer) noexcept {
    const SourceStage stage{.stage = IntakeStage::S5,
                            .word = AddonWord::S5,
                            .part = rules.partName,
                            .mostBytes = PackageLimits::kMostDefinitionSourceBytes};
    return readGuarded(bytes, stage, observer,
                       [&](const CheckedBytesProxy& text, const SourcePlaceVisitor& places) {
                           DefinitionDirector director =
                               DefinitionDirector::overSourceText(text, rules, builder);
                           const SourceVerdict verdict =
                               tell(places, director.constructAll(), observer);
                           return builder.saveEffect() > rules.kind.saveEffect
                                      ? failureOf(stage, AddonCode::IntakeInternal)
                                      : verdict;
                       });
}

std::optional<SourcePosition> SourceTextFacade::positionOf(std::span<const u8> bytes,
                                                           u64 place) noexcept {
    try {
        SourcePosition position;
        SourcePlaceVisitor(CheckedBytesProxy(bytes)).visit(position, place);
        return position;
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace gdl
