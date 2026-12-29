#include <array>
#include <functional>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/FailingAllocatorProxy.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/RecordingKindProxy.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/WalkDefinitionBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::FailingAllocatorProxy;
using test::HostilePackageBuilder;

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr usize kLongDefinition = 200'000;
constexpr usize kLongestDefinition = 1'048'576;
constexpr std::array kDepths{IntakeDepth::Manifest, IntakeDepth::Definitions, IntakeDepth::Full};
constexpr usize kChunkTableOfTheLongWalk = usize{4} * 32;
constexpr usize kChunkTableOfTwoChunks = usize{2} * 32;

enum class KindCall : u8 { Package, Definition, PackageCheck };

struct SizedRequest {
    IntakeStage stage;
    RefusalValue bytes;

    bool operator==(const SizedRequest& other) const = default;
};

Bytes walkWith(std::string_view definition) {
    return HostilePackageBuilder()
        .part("addon.json", kEveningWalk)
        .part("shared/stages.json", definition)
        .build()
        .bytes;
}

Bytes longWalk() {
    return walkWith(std::string(kLongDefinition, '\x01'));
}

PackageId idOf(std::span<const u8> bytes) {
    return PackageId{.bytes = test::PlainIdentityBuilder(bytes).build().id};
}

PackageRefusal readerFault(AddonCode code, IntakeStage stage, AddonWord word) {
    return PackageRefusal{.code = code, .stage = stage, .values = {RefusalValue::ofWord(word)}};
}

struct Fault {
    AddonCode code;
    std::function<void()> raise;
};

std::vector<Fault> faults() {
    using enum AddonCode;
    return {
        {.code = IntakeBounds, .raise = [] { throw CheckedAccessError(AccessFault::Range); }},
        {.code = IntakeBounds, .raise = [] { throw std::out_of_range("scripted"); }},
        {.code = IntakeMemory, .raise = [] { throw std::bad_alloc(); }},
        {.code = IntakeInternal, .raise = [] { throw std::runtime_error("scripted"); }},
        {.code = IntakeInternal, .raise = [] { throw 7; }},
    };
}

class ThrowingSourceProxy final : public PackageSource {
public:
    ThrowingSourceProxy(std::span<const u8> bytes, usize failingRead, std::function<void()> raise)
        : m_subject(bytes), m_failingRead(failingRead), m_raise(std::move(raise)) {}

    SourceByteCount fileBytes() override { return m_subject.fileBytes(); }

    SourceByteCount read(std::span<u8> window) override {
        if (m_subject.readsAsked() + 1 == m_failingRead) {
            m_raise();
        }
        return m_subject.read(window);
    }

private:
    test::ScriptedSourceProxy m_subject;
    usize m_failingRead;
    std::function<void()> m_raise;
};

} // namespace

TEST_CASE("a package accepted at the depth of the manifest says what it is", "[addons][package]") {
    const Bytes bytes = longWalk();
    const test::PlainIdentity plain = test::PlainIdentityBuilder(bytes).build();
    const IntakeResult result =
        BuiltManifestFacade::intakeOf(bytes, {.depth = IntakeDepth::Manifest});
    CHECK_FALSE(result.refusal.has_value());
    REQUIRE(result.accepted.has_value());
    const AcceptedPackage& package = *result.accepted;

    CHECK(package.identity.id.bytes == plain.id);
    Bytes hashes;
    for (const std::array<u8, 32>& hash : plain.chunkHashes) {
        hashes.insert(hashes.end(), hash.begin(), hash.end());
    }
    CHECK(plain.chunkHashes.size() == 4);
    CHECK(package.identity.chunkTable.hashes == hashes);
    REQUIRE(package.parts.parts.size() == 2);
    CHECK(package.parts.parts[0].name == "addon.json");
    CHECK(package.parts.parts[1].name == "shared/stages.json");
    CHECK(package.parts.parts[1].bytes == kLongDefinition);
    CHECK(package.manifest.bytes.characters(package.manifest.title) == "Evening Walk");
    CHECK(package.manifest.paletteCount == 1);
    CHECK(package.facts == PackageFacts{.packageClass = PackageClass::Shared,
                                        .kinds = 2,
                                        .saveEffect = SaveEffect::Play,
                                        .saveEffectIsUpperBound = true});
    CHECK(package.definitions.empty());
    CHECK(package.intakeRevision == 1);
}

TEST_CASE("the depth of the manifest checks each entry once and reads no definition",
          "[addons][package]") {
    test::RecordingKindProxy checks(test::kNoKindChecks);
    const Bytes bytes = walkWith("\x01\xff{");
    CHECK(BuiltManifestFacade::intakeOf(bytes, {.checks = checks, .depth = IntakeDepth::Manifest})
              .accepted.has_value());
    REQUIRE(checks.entries().size() == 1);
    CHECK(checks.entries()[0].kind == 1);
    CHECK(checks.definitions().empty());
    CHECK(checks.packageChecks().empty());
}

TEST_CASE("each depth reads its own parts once and gives the same id", "[addons][package]") {
    const Bytes bytes = walkWith(test::WalkDefinitionBuilder::ofBytes(kLongDefinition));
    for (const IntakeDepth depth : kDepths) {
        CAPTURE(static_cast<int>(depth));
        const bool isDeep = depth != IntakeDepth::Manifest;
        test::RecordingKindProxy checks(test::kNoKindChecks);
        const IntakeResult result =
            BuiltManifestFacade::intakeOf(bytes, {.checks = checks, .depth = depth}, idOf(bytes));
        REQUIRE(result.accepted.has_value());
        CHECK(result.accepted->identity.id == idOf(bytes));
        CHECK(result.accepted->identity.chunkTable.hashes.size() == 128);
        CHECK(result.accepted->definitions.size() == (isDeep ? 1 : 0));
        CHECK(result.accepted->facts.saveEffectIsUpperBound != isDeep);
        CHECK(checks.entries().size() == 1);
        CHECK(checks.definitions().size() == (isDeep ? 1 : 0));
        CHECK(checks.packageChecks().size() == (isDeep ? 1 : 0));
    }
}

TEST_CASE("the checks of a kind hear of each new package before its first window",
          "[addons][package]") {
    using enum KindCall;
    std::vector<KindCall> calls;
    test::RecordingKindProxy checks(test::kNoKindChecks);
    checks.beforeEachPackage([&calls] { calls.push_back(Package); })
        .beforeEachDefinition([&calls] { calls.push_back(Definition); })
        .beforeEachPackageCheck([&calls] { calls.push_back(PackageCheck); });
    const Bytes sound = walkWith(test::kWalkDefinition);
    for (const IntakeDepth depth : {IntakeDepth::Definitions, IntakeDepth::Full}) {
        CAPTURE(static_cast<int>(depth));
        calls.clear();
        CHECK(BuiltManifestFacade::intakeOf(walkWith("{}"), {.checks = checks, .depth = depth})
                  .refusal.has_value());
        CHECK(calls == std::vector{Package, Definition});
        for (int read = 0; read < 2; ++read) {
            calls.clear();
            CHECK(BuiltManifestFacade::intakeOf(sound, {.checks = checks, .depth = depth})
                      .accepted.has_value());
            CHECK(calls == std::vector{Package, Definition, PackageCheck});
        }
    }
    calls.clear();
    CHECK(BuiltManifestFacade::intakeOf(sound, {.checks = checks, .depth = IntakeDepth::Manifest})
              .accepted.has_value());
    CHECK(calls == std::vector{Package});

    calls.clear();
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    test::ScriptedSourceProxy unreadable(sound);
    unreadable.refuseRead(1, 5);
    CHECK(PackageIntakeFacade::read(
              {.source = unreadable,
               .depth = IntakeDepth::Manifest,
               .tables = BuiltManifestFacade::intakeTables({.checks = checks}, kinds)})
              .refusal.has_value());
    CHECK(calls == std::vector{Package});
}

TEST_CASE("no byte of a picture is looked at before a reader of pictures exists",
          "[addons][package]") {
    const std::string sound(kEveningWalk);
    std::string backdrop = sound;
    backdrop.replace(sound.find("stage-list"), 10, "title-backdrop");
    std::string assets = sound;
    assets.insert(sound.find(R"(,"palette")"), R"(,"assets":[{"name":"moon","kind":"picture"}])");
    for (const IntakeDepth depth : kDepths) {
        CAPTURE(static_cast<int>(depth));
        for (const auto& [manifest, code] : {std::pair{backdrop, AddonCode::KindUnavailable},
                                             std::pair{assets, AddonCode::ManifestLevelKey}}) {
            const Bytes bytes = HostilePackageBuilder()
                                    .part("addon.json", manifest)
                                    .part("shared/moon.qoi", std::string(kLongDefinition, 'q'))
                                    .part("shared/stages.json", test::kWalkDefinition)
                                    .build()
                                    .bytes;
            test::RecordingKindProxy checks(test::kNoKindChecks);
            const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
            test::ScriptedSourceProxy source(bytes);
            const IntakeResult result = PackageIntakeFacade::read(
                {.source = source,
                 .depth = depth,
                 .tables = BuiltManifestFacade::intakeTables({.checks = checks}, kinds)});
            REQUIRE(result.refusal.has_value());
            CHECK(result.refusal->code == code);
            CHECK(result.refusal->stage == IntakeStage::S3);
            CHECK(checks.definitions().empty());
            CHECK(source.readsAsked() == 1);
        }
    }
}

TEST_CASE("the two examples of the container are refused for their level and for their kind",
          "[addons][package]") {
    const IntakeResult stable =
        BuiltManifestFacade::intakeOf(HostilePackageBuilder::stableExample().build().bytes);
    CHECK_FALSE(stable.accepted.has_value());
    REQUIRE(stable.refusal.has_value());
    CHECK(stable.refusal->code == AddonCode::ApiDraft);
    CHECK(stable.refusal->stage == IntakeStage::S3);

    const IntakeResult draft =
        BuiltManifestFacade::intakeOf(HostilePackageBuilder::draftExample().build().bytes);
    CHECK_FALSE(draft.accepted.has_value());
    REQUIRE(draft.refusal.has_value());
    CHECK(draft.refusal->code == AddonCode::KindUnavailable);
    CHECK(draft.refusal->stage == IntakeStage::S3);
}

TEST_CASE("a refusal names the stage that gave it", "[addons][package]") {
    const Bytes sound = walkWith("{}");
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    test::ScriptedSourceProxy unreadable(sound);
    unreadable.refuseRead(1, 5);
    CHECK(PackageIntakeFacade::read({.source = unreadable, .tables = tables}).refusal ==
          PackageRefusal{.code = AddonCode::FileUnreadable,
                         .stage = IntakeStage::S0,
                         .values = {RefusalValue::ofInteger(5)}});

    PackageMemoryAdapter large(sound);
    CHECK(PackageIntakeFacade::read(
              {.source = large, .mostFileBytes = sound.size() - 1, .tables = tables})
              .refusal.value()
              .stage == IntakeStage::S1);

    const Bytes slack =
        HostilePackageBuilder::stableExample().slackAfterRecords(std::array<u8, 1>{}).build().bytes;
    CHECK(BuiltManifestFacade::intakeOf(slack).refusal.value().stage == IntakeStage::S2);

    const PackageId other{};
    CHECK(BuiltManifestFacade::intakeOf(sound, {}, other).refusal.value().stage == IntakeStage::S7);
}

TEST_CASE("a fault of a kind's check becomes a refusal and ends the read at once",
          "[addons][package]") {
    const Bytes bytes = longWalk();
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    for (const Fault& fault : faults()) {
        CAPTURE(static_cast<int>(fault.code));
        test::RecordingKindProxy checks(test::kNoKindChecks);
        checks.beforeEachEntry(fault.raise);
        test::ScriptedSourceProxy source(bytes);
        const IntakeResult result = PackageIntakeFacade::read(
            {.source = source,
             .expectedId = idOf(bytes),
             .tables = BuiltManifestFacade::intakeTables({.checks = checks}, kinds)});
        CHECK_FALSE(result.accepted.has_value());
        CHECK(result.refusal == readerFault(fault.code, IntakeStage::S3, AddonWord::S3));
        CHECK(source.readsAsked() == 1);
    }
}

TEST_CASE("a fault at the start, in a definition or in a package check names its stage alone",
          "[addons][package]") {
    const Bytes bytes = walkWith(test::kWalkDefinition);
    for (const Fault& fault : faults()) {
        CAPTURE(static_cast<int>(fault.code));
        test::RecordingKindProxy beginning(test::kNoKindChecks);
        beginning.beforeEachPackage(fault.raise);
        CHECK(BuiltManifestFacade::intakeOf(bytes, {.checks = beginning}).refusal ==
              readerFault(fault.code, IntakeStage::S0, AddonWord::S0));
        test::RecordingKindProxy opening(test::kNoKindChecks);
        opening.beforeEachDefinition(fault.raise);
        CHECK(BuiltManifestFacade::intakeOf(bytes, {.checks = opening}).refusal ==
              readerFault(fault.code, IntakeStage::S5, AddonWord::S5));
        test::RecordingKindProxy judging(test::kNoKindChecks);
        judging.beforeEachPackageCheck(fault.raise);
        CHECK(BuiltManifestFacade::intakeOf(bytes, {.checks = judging}).refusal ==
              readerFault(fault.code, IntakeStage::S6, AddonWord::S6));
    }
}

TEST_CASE("a fault of the source becomes a refusal with the stage that was running",
          "[addons][package]") {
    const Bytes bytes = longWalk();
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    for (const Fault& fault : faults()) {
        CAPTURE(static_cast<int>(fault.code));
        ThrowingSourceProxy first(bytes, 1, fault.raise);
        CHECK(PackageIntakeFacade::read({.source = first, .tables = tables}).refusal ==
              readerFault(fault.code, IntakeStage::S0, AddonWord::S0));
        ThrowingSourceProxy later(bytes, 3, fault.raise);
        CHECK(PackageIntakeFacade::read(
                  {.source = later, .depth = IntakeDepth::Manifest, .tables = tables})
                  .refusal == readerFault(fault.code, IntakeStage::S7, AddonWord::S7));
    }
}

TEST_CASE("tables that break a promise are a fault of the reader and not of the package",
          "[addons][package]") {
    const Bytes bytes = walkWith(test::kWalkDefinition);
    const IntakeResult unnumbered = BuiltManifestFacade::intakeOf(bytes, {.revision = 0});
    CHECK_FALSE(unnumbered.accepted.has_value());
    CHECK(unnumbered.refusal ==
          readerFault(AddonCode::IntakeInternal, IntakeStage::S7, AddonWord::S7));
    CHECK(BuiltManifestFacade::intakeOf(bytes, {.revision = 9}).accepted.value().intakeRevision ==
          9);

    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    test::ScriptedSourceProxy source(bytes);
    CHECK(PackageIntakeFacade::read(
              {.source = source, .tables = BuiltManifestFacade::intakeTables({}, kinds)})
              .refusal == readerFault(AddonCode::IntakeInternal, IntakeStage::S0, AddonWord::S0));
    CHECK(source.lengthsAsked() == 0);
}

TEST_CASE("each request for memory that fails is answered as missing memory, with the size that a "
          "bounded buffer asked for",
          "[addons][package]") {
    if (!FailingAllocatorProxy::mayRefuse()) {
        SKIP("a refused request ends the program with this library's debug containers");
    }
    const Bytes bytes = longWalk();
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    const PackageId expected = idOf(bytes);
    bool accepted = false;
    std::optional<PackageRefusal> refusal;
    const FailingAllocatorProxy allocator([&] {
        PackageMemoryAdapter source(bytes);
        IntakeResult result = PackageIntakeFacade::read({.source = source,
                                                         .depth = IntakeDepth::Manifest,
                                                         .expectedId = expected,
                                                         .tables = tables});
        accepted = result.accepted.has_value();
        refusal = std::move(result.refusal);
    });

    const usize requests = allocator.runServingAll().requests;
    CHECK(accepted);
    REQUIRE(requests > 4);
    std::set<IntakeStage> stages;
    std::vector<SizedRequest> sized;
    for (usize request = 1; request <= requests; ++request) {
        CAPTURE(request);
        allocator.runRefusing(request);
        CHECK_FALSE(accepted);
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::IntakeMemory);
        CHECK(refusal->values[0].form == RefusalValueForm::Word);
        stages.insert(refusal->stage);
        if (refusal->values[1] != RefusalValue{}) {
            sized.push_back({.stage = refusal->stage, .bytes = refusal->values[1]});
        }
    }
    CHECK(stages == std::set<IntakeStage>{IntakeStage::S0, IntakeStage::S2, IntakeStage::S3,
                                          IntakeStage::S7});
    CHECK(sized ==
          std::vector{SizedRequest{.stage = IntakeStage::S3,
                                   .bytes = RefusalValue::ofInteger(kEveningWalk.size())},
                      SizedRequest{.stage = IntakeStage::S7,
                                   .bytes = RefusalValue::ofInteger(kChunkTableOfTheLongWalk)}});
    allocator.runServingAll();
    CHECK(accepted);
    CHECK_FALSE(refusal.has_value());
}

TEST_CASE("each bounded buffer up to a definition tells the size that it asked for in vain",
          "[addons][package]") {
    if (!FailingAllocatorProxy::mayRefuse()) {
        SKIP("a refused request ends the program with this library's debug containers");
    }
    constexpr usize kDefinitionBytes = 70'000;
    const Bytes bytes = walkWith(test::WalkDefinitionBuilder::ofBytes(kDefinitionBytes));
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    std::optional<PackageRefusal> refusal;
    const FailingAllocatorProxy allocator([&] {
        PackageMemoryAdapter source(bytes);
        refusal = PackageIntakeFacade::read(
                      {.source = source, .depth = IntakeDepth::Full, .tables = tables})
                      .refusal;
    });
    const usize requests = allocator.runServingAll().requests;
    REQUIRE_FALSE(refusal.has_value());
    std::vector<SizedRequest> sized;
    for (usize request = 1; request <= requests; ++request) {
        CAPTURE(request);
        allocator.runRefusing(request);
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::IntakeMemory);
        if (refusal->values[1] != RefusalValue{}) {
            sized.push_back({.stage = refusal->stage, .bytes = refusal->values[1]});
        }
    }
    CHECK(sized ==
          std::vector{SizedRequest{.stage = IntakeStage::S3,
                                   .bytes = RefusalValue::ofInteger(kEveningWalk.size())},
                      SizedRequest{.stage = IntakeStage::S5,
                                   .bytes = RefusalValue::ofInteger(kDefinitionBytes)},
                      SizedRequest{.stage = IntakeStage::S5,
                                   .bytes = RefusalValue::ofInteger(kChunkTableOfTwoChunks)}});
}

TEST_CASE("intake with the longest definition stays below its memory ceiling",
          "[addons][package]") {
    const Bytes bytes = walkWith(test::WalkDefinitionBuilder::ofBytes(kLongestDefinition));
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    PackageMemoryAdapter source(bytes);
    test::AllocationLedgerObserver ledger;
    const IntakeResult result =
        PackageIntakeFacade::read({.source = source, .depth = IntakeDepth::Full, .tables = tables});
    const test::AllocationAccount account = ledger.finish();
    CHECK(result.accepted.has_value());
    CHECK(account.largestRequest >= kLongestDefinition);
    CHECK(account.largestRequest <= test::IntakeMemoryCeiling::kLargestRequest);
    CHECK(std::cmp_less(account.peakLive - account.stillLive,
                        test::IntakeMemoryCeiling::kWorkingSet));
}

TEST_CASE("intake at the depth of the manifest stays below its memory ceiling",
          "[addons][package]") {
    const Bytes bytes = longWalk();
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeTables tables = BuiltManifestFacade::intakeTables({}, kinds);
    PackageMemoryAdapter source(bytes);
    test::AllocationLedgerObserver ledger;
    const IntakeResult result = PackageIntakeFacade::read(
        {.source = source, .depth = IntakeDepth::Manifest, .tables = tables});
    const test::AllocationAccount account = ledger.finish();
    CHECK(result.accepted.has_value());
    CHECK(account.largestRequest >= 65'536);
    CHECK(account.largestRequest <= test::IntakeMemoryCeiling::kLargestManifestRequest);
    CHECK(std::cmp_less(account.peakLive - account.stillLive,
                        test::IntakeMemoryCeiling::kWorkingSet));
}
