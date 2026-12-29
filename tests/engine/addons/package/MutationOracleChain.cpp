#include "engine/addons/package/MutationOracleChain.h"

#include <algorithm>
#include <array>
#include <exception>
#include <memory>
#include <string_view>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/packing/ManifestTextBuilder.h"
#include "engine/addons/packing/PackageImageBuilder.h"

#include "fixtures/AllocationLedgerObserver.h"

namespace gdl::test {

namespace {

constexpr std::array kShallowerDepths{IntakeDepth::Manifest, IntakeDepth::Definitions};

std::string_view nameOf(IntakeDepth depth) {
    switch (depth) {
    case IntakeDepth::Manifest: return "manifest";
    case IntakeDepth::Definitions: return "definitions";
    case IntakeDepth::Full: return "full";
    }
    return "unknown";
}

bool isSamePackage(const AcceptedPackage& one, const AcceptedPackage& other) {
    return one.identity.id == other.identity.id &&
           one.identity.chunkTable == other.identity.chunkTable && one.parts == other.parts &&
           one.manifest == other.manifest && one.facts == other.facts &&
           one.definitions == other.definitions && one.intakeRevision == other.intakeRevision;
}

bool isSameAnswer(const IntakeResult& one, const IntakeResult& other) {
    return one.refusal == other.refusal && one.accepted.has_value() == other.accepted.has_value() &&
           (!one.accepted.has_value() || isSamePackage(*one.accepted, *other.accepted));
}

bool isAlikeAtEveryDepth(const PackageRefusal& refusal) {
    return refusal.stage <= IntakeStage::S4;
}

} // namespace

struct MutationOracleChain::Reading {
    std::span<const u8> mutant;
    std::unique_ptr<const IntakeResult> result;
    AllocationAccount account;
};

MutationOracleChain::MutationOracleChain(const ManifestTables& tables, std::span<const u8> base,
                                         Reader reader)
    : m_tables(tables), m_kinds(BuiltManifestFacade::kindsOf(tables)), m_reader(std::move(reader)),
      m_base(base.begin(), base.end()), m_baseId(PlainIdentityBuilder(base).build().id) {}

MutantVerdict MutationOracleChain::judge(std::span<const u8> mutant) const {
    MutantVerdict verdict;
    try {
        const Reading reading = readingOf(mutant, IntakeDepth::Full);
        verdict.accepted = reading.result->accepted.has_value();
        judgeAnswer(reading, verdict.faults);
        judgeMemory(reading, verdict.faults);
        judgeRepetition(reading, verdict.faults);
        judgeCopy(reading, verdict.faults);
        judgeIdentity(reading, verdict.faults);
        judgeDepths(reading, verdict.faults);
    } catch (const std::exception& error) {
        verdict.faults.push_back(std::string("an exception was thrown: ") + error.what());
    }
    return verdict;
}

IntakeResult MutationOracleChain::answerTo(std::span<const u8> mutant, IntakeDepth depth) const {
    if (m_reader) {
        return m_reader(mutant, depth);
    }
    PackageMemoryAdapter source(mutant);
    return PackageIntakeFacade::read(
        IntakeRequest{.source = source,
                      .depth = depth,
                      .tables = BuiltManifestFacade::intakeTables(m_tables, m_kinds)});
}

MutationOracleChain::Reading MutationOracleChain::readingOf(std::span<const u8> mutant,
                                                            IntakeDepth depth) const {
    m_tables.checks.beginPackage();
    AllocationLedgerObserver ledger;
    IntakeResult result = answerTo(mutant, depth);
    const AllocationAccount account = ledger.finish();
    return {.mutant = mutant,
            .result = std::make_unique<const IntakeResult>(std::move(result)),
            .account = account};
}

void MutationOracleChain::judgeAnswer(const Reading& reading, std::vector<std::string>& faults) {
    const IntakeResult& result = *reading.result;
    if (result.accepted.has_value() == result.refusal.has_value()) {
        faults.emplace_back("the answer is not either an acceptance or a refusal");
    }
    if (!result.refusal.has_value()) {
        return;
    }
    const auto row =
        std::ranges::find(AddonCodeFlyweight::rows(), result.refusal->code, &AddonCodeRow::code);
    if (row == AddonCodeFlyweight::rows().end() || row->codeClass != AddonCodeClass::Intake) {
        faults.emplace_back("the code is not in the table of intake");
    } else if (row->family == "intake") {
        faults.push_back("the reader failed with " + std::string(row->spelling));
    }
}

void MutationOracleChain::judgeMemory(const Reading& reading, std::vector<std::string>& faults) {
    for (std::string& fault : RefusalVectorVisitor::memoryFaults(reading.account)) {
        faults.push_back(std::move(fault));
    }
}

void MutationOracleChain::judgeRepetition(const Reading& reading,
                                          std::vector<std::string>& faults) const {
    if (!isSameAnswer(*reading.result, *readingOf(reading.mutant, IntakeDepth::Full).result)) {
        faults.emplace_back("the second reading differs");
    }
}

void MutationOracleChain::judgeCopy(const Reading& reading,
                                    std::vector<std::string>& faults) const {
    if (!reading.result->accepted.has_value()) {
        return;
    }
    const AcceptedPackage& package = *reading.result->accepted;
    std::vector<std::string_view> names;
    std::vector<PackageImagePart> parts;
    for (const PackagePart& part : package.parts.parts) {
        names.emplace_back(part.name);
        parts.push_back(
            {.name = part.name, .body = reading.mutant.subspan(part.place, part.bytes)});
    }
    const std::string manifest =
        ManifestTextBuilder(m_kinds, m_tables.expansions).build(package.manifest, names);
    if (!std::ranges::equal(manifest, parts.front().body, {},
                            [](char character) { return static_cast<u8>(character); })) {
        faults.emplace_back("the manifest that is written back differs");
    }
    std::ranges::reverse(parts);
    std::vector<u8> image;
    if (PackageImageBuilder(PackageLimits::kMostImportedBytes).build(parts, image).has_value() ||
        !std::ranges::equal(image, reading.mutant)) {
        faults.emplace_back("the package that is built from the parts differs");
    }
}

void MutationOracleChain::judgeIdentity(const Reading& reading,
                                        std::vector<std::string>& faults) const {
    if (!reading.result->accepted.has_value()) {
        return;
    }
    const std::array<u8, 32>& id = reading.result->accepted->identity.id.bytes;
    if (id != PlainIdentityBuilder(reading.mutant).build().id) {
        faults.emplace_back("the id is not the one of the bytes");
    }
    if (id == m_baseId && !std::ranges::equal(reading.mutant, m_base)) {
        faults.emplace_back("the id is the one of the base");
    }
}

void MutationOracleChain::judgeDepths(const Reading& reading,
                                      std::vector<std::string>& faults) const {
    const IntakeResult& full = *reading.result;
    for (const IntakeDepth depth : kShallowerDepths) {
        const Reading shallower = readingOf(reading.mutant, depth);
        const std::string where = "at the depth " + std::string(nameOf(depth)) + " ";
        if (full.accepted.has_value() && !shallower.result->accepted.has_value()) {
            faults.push_back(where + "the package is refused");
        }
        if (full.refusal.has_value() && isAlikeAtEveryDepth(*full.refusal) &&
            shallower.result->refusal != full.refusal) {
            faults.push_back(where + "the refusal differs");
        }
        if (depth == IntakeDepth::Manifest &&
            shallower.account.largestRequest > IntakeMemoryCeiling::kLargestManifestRequest) {
            faults.push_back(where + "one request has " +
                             std::to_string(shallower.account.largestRequest) + " bytes");
        }
    }
}

} // namespace gdl::test
