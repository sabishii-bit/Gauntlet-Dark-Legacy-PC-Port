#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/addons/package/MutationOracleChain.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::ManifestTables;
using test::MutationBaseFactory;
using test::MutationOracleChain;

namespace {

using Bytes = std::vector<u8>;
using Faults = std::vector<std::string>;
using Change = std::function<void(AcceptedPackage&)>;

Faults none() {
    return {};
}

Bytes smallest() {
    return MutationBaseFactory::smallest().bytes;
}

IntakeResult honestAnswer(std::span<const u8> bytes, IntakeDepth depth) {
    ManifestTables tables = test::GameTablesFactory::create();
    tables.depth = depth;
    return test::BuiltManifestFacade::intakeOf(bytes, tables);
}

IntakeResult refusal(AddonCode code, IntakeStage stage = IntakeStage::S5) {
    return {.refusal = PackageRefusal{.code = code, .stage = stage}};
}

Faults faultsWith(MutationOracleChain::Reader reader, const Bytes& mutant = smallest()) {
    return MutationOracleChain(test::GameTablesFactory::create(), smallest(), std::move(reader))
        .judge(mutant)
        .faults;
}

Faults faultsWithEveryAnswer(const Change& change, const Bytes& mutant = smallest()) {
    return faultsWith(
        [&change](std::span<const u8> bytes, IntakeDepth depth) {
            IntakeResult result = honestAnswer(bytes, depth);
            change(result.accepted.value());
            return result;
        },
        mutant);
}

Faults faultsWithTheSecondAnswer(const Change& change) {
    usize readings = 0;
    return faultsWith([&](std::span<const u8> bytes, IntakeDepth depth) {
        IntakeResult result = honestAnswer(bytes, depth);
        ++readings;
        if (readings == 2) {
            change(result.accepted.value());
        }
        return result;
    });
}

} // namespace

TEST_CASE("the game's reader answers a sound and a broken package without a fault",
          "[addons][package][mutation]") {
    const MutationOracleChain oracle(test::GameTablesFactory::create(), smallest());
    const test::MutantVerdict sound = oracle.judge(MutationBaseFactory::everyKind().bytes);
    CHECK(sound.accepted);
    CHECK(sound.faults == none());
    const test::MutantVerdict broken = oracle.judge(Bytes{1, 2, 3});
    CHECK_FALSE(broken.accepted);
    CHECK(broken.faults == none());
}

TEST_CASE("an answer must be either an acceptance or a refusal with a code of intake",
          "[addons][package][mutation]") {
    const auto always = [](const IntakeResult& result) {
        return faultsWith([&result](std::span<const u8>, IntakeDepth) { return result; });
    };
    const Faults unclear{"the answer is not either an acceptance or a refusal"};
    CHECK(always({}) == unclear);
    IntakeResult both = honestAnswer(smallest(), IntakeDepth::Full);
    both.refusal = PackageRefusal{.code = AddonCode::JsonByte, .stage = IntakeStage::S5};
    CHECK(always(both) == unclear);

    const Faults unknown{"the code is not in the table of intake"};
    CHECK(always(refusal(AddonCode::JsonByte)) == none());
    CHECK(always(refusal(AddonCode::End)) == unknown);
    CHECK(always(refusal(AddonCode::PackLink)) == unknown);
}

TEST_CASE("a reader that fails instead of refusing is a fault", "[addons][package][mutation]") {
    const auto failing = [](AddonCode code) {
        return faultsWith([code](std::span<const u8>, IntakeDepth) { return refusal(code); });
    };
    CHECK(failing(AddonCode::IntakeBounds) == Faults{"the reader failed with intake.bounds"});
    CHECK(failing(AddonCode::IntakeMemory) == Faults{"the reader failed with intake.memory"});
    CHECK(failing(AddonCode::IntakeInternal) == Faults{"the reader failed with intake.internal"});
    CHECK(faultsWith([](std::span<const u8>, IntakeDepth) -> IntakeResult {
              throw std::runtime_error("scripted");
          }) == Faults{"an exception was thrown: scripted"});
}

TEST_CASE("a request beyond what the depth allows is a fault", "[addons][package][mutation]") {
    const auto askingAt = [](IntakeDepth greedy, usize requested) {
        return faultsWith([=](std::span<const u8> bytes, IntakeDepth depth) {
            if (depth == greedy) {
                ::operator delete(::operator new(requested));
            }
            return honestAnswer(bytes, depth);
        });
    };
    CHECK(askingAt(IntakeDepth::Full, 1'048'576) == none());
    CHECK(askingAt(IntakeDepth::Full, 1'049'000) == Faults{"one request of 1049000 bytes"});
    CHECK(askingAt(IntakeDepth::Manifest, 131'072) == none());
    CHECK(askingAt(IntakeDepth::Manifest, 132'000) ==
          Faults{"at the depth manifest one request has 132000 bytes"});
}

TEST_CASE("a second reading that differs in anything is a fault", "[addons][package][mutation]") {
    u64 place = 0;
    const Faults placed = faultsWith([&place](std::span<const u8>, IntakeDepth) {
        ++place;
        IntakeResult result = refusal(AddonCode::JsonByte);
        result.refusal->place = place;
        return result;
    });
    CHECK(placed == Faults{"the second reading differs"});
    CHECK(faultsWithTheSecondAnswer([](AcceptedPackage&) {}) == none());
    const std::vector<Change> changes{
        [](AcceptedPackage& package) { package.identity.id.bytes.at(31) ^= 1U; },
        [](AcceptedPackage& package) { package.identity.chunkTable.hashes.at(0) ^= 1U; },
        [](AcceptedPackage& package) { package.parts.parts.at(0).folder = PartFolder::Local; },
        [](AcceptedPackage& package) { package.manifest.version.at(2) = 9; },
        [](AcceptedPackage& package) { package.facts.saveEffect = SaveEffect::None; },
        [](AcceptedPackage& package) { package.definitions.push_back({.part = 1}); },
        [](AcceptedPackage& package) { package.intakeRevision = 2; },
    };
    for (usize change = 0; change < changes.size(); ++change) {
        CAPTURE(change);
        CHECK(faultsWithTheSecondAnswer(changes.at(change)) ==
              Faults{"the second reading differs"});
    }
}

TEST_CASE("an accepted package that does not give its own bytes again is a fault",
          "[addons][package][mutation]") {
    CHECK(faultsWithEveryAnswer([](AcceptedPackage&) {}) == none());
    CHECK(faultsWithEveryAnswer([](AcceptedPackage& package) {
              package.manifest.version.at(2) = 9;
          }) == Faults{"the manifest that is written back differs"});
    CHECK(faultsWithEveryAnswer([](AcceptedPackage& package) {
              package.parts.parts.at(0).name = "Addon.json";
          }) == Faults{"the package that is built from the parts differs"});
    CHECK(faultsWithEveryAnswer([](AcceptedPackage& package) { package.parts.parts.pop_back(); },
                                MutationBaseFactory::twoDefinitions().bytes) ==
          Faults{"an exception was thrown: a manifest names a part that is not in the list"});
}

TEST_CASE("an id that is not the one of the bytes or that is still the base's is a fault",
          "[addons][package][mutation]") {
    CHECK(faultsWithEveryAnswer([](AcceptedPackage& package) {
              package.identity.id.bytes.at(0) ^= 1U;
          }) == Faults{"the id is not the one of the bytes"});
    const auto baseId = test::PlainIdentityBuilder(smallest()).build().id;
    CHECK(faultsWithEveryAnswer(
              [&baseId](AcceptedPackage& package) { package.identity.id.bytes = baseId; },
              MutationBaseFactory::everyKind().bytes) ==
          Faults{"the id is not the one of the bytes", "the id is the one of the base"});
}

TEST_CASE("each depth accepts what the deepest accepts and refuses alike up to the class",
          "[addons][package][mutation]") {
    const auto refusingAt = [](IntakeDepth refusing) {
        return faultsWith([refusing](std::span<const u8> bytes, IntakeDepth depth) {
            return depth == refusing ? refusal(AddonCode::JsonByte) : honestAnswer(bytes, depth);
        });
    };
    CHECK(refusingAt(IntakeDepth::Manifest) ==
          Faults{"at the depth manifest the package is refused"});
    CHECK(refusingAt(IntakeDepth::Definitions) ==
          Faults{"at the depth definitions the package is refused"});

    const auto refusingOnlyFull = [](IntakeStage stage) {
        return faultsWith([stage](std::span<const u8> bytes, IntakeDepth depth) {
            return depth == IntakeDepth::Full ? refusal(AddonCode::JsonByte, stage)
                                              : honestAnswer(bytes, depth);
        });
    };
    CHECK(refusingOnlyFull(IntakeStage::S5) == none());
    CHECK(refusingOnlyFull(IntakeStage::S4) ==
          Faults{"at the depth manifest the refusal differs",
                 "at the depth definitions the refusal differs"});

    CHECK(faultsWith([](std::span<const u8>, IntakeDepth depth) {
              return refusal(depth == IntakeDepth::Manifest ? AddonCode::JsonByte
                                                            : AddonCode::JsonEscape,
                             IntakeStage::S3);
          }) == Faults{"at the depth manifest the refusal differs"});
}
