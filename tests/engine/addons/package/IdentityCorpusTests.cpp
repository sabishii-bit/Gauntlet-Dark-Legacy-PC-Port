#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::HostilePackage;
using test::HostilePackageBuilder;
using test::RefusalVector;

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kStageListManifest =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";

HostilePackage stageListPackage() {
    return HostilePackageBuilder()
        .part("addon.json", kStageListManifest)
        .part("shared/stages.json", test::kWalkDefinition)
        .build();
}

PackageId idOf(std::span<const u8> bytes) {
    return PackageId{.bytes = test::PlainIdentityBuilder(bytes).build().id};
}

std::function<Bytes()> bytesOf(Bytes bytes) {
    return [copy = std::move(bytes)] { return copy; };
}

Bytes withBitFlippedInTheDefinition() {
    HostilePackage package = stageListPackage();
    package.bytes.at(package.records.at(1).bodyOffset + 9) ^= 1U;
    return package.bytes;
}

Bytes withLastQuotationMarkOverwritten() {
    HostilePackage package = stageListPackage();
    const usize mark = kStageListManifest.rfind('"');
    package.bytes.at(package.records.at(0).bodyOffset + mark) = 'x';
    return package.bytes;
}

std::vector<RefusalVector> identityVectors() {
    using enum AddonCode;
    const Bytes sound = stageListPackage().bytes;
    const PackageId soundId = idOf(sound);
    const PackageId otherId = idOf(HostilePackageBuilder::stableExample().build().bytes);
    return {
        RefusalVector{.name = "identity/other-file",
                      .build = bytesOf(sound),
                      .code = FileIdentity,
                      .expectedId = otherId},
        RefusalVector{.name = "identity/altered-unopened-part",
                      .build = withBitFlippedInTheDefinition,
                      .code = FileIdentity,
                      .depth = IntakeDepth::Manifest,
                      .expectedId = soundId},
        RefusalVector{.name = "identity/altered-and-broken",
                      .build = withLastQuotationMarkOverwritten,
                      .code = FileIdentity,
                      .expectedId = soundId},
        RefusalVector{.name = "identity/broken-as-expected",
                      .build = withLastQuotationMarkOverwritten,
                      .code = JsonTruncated,
                      .expectedId = idOf(withLastQuotationMarkOverwritten())},
        RefusalVector{.name = "identity/too-large-with-id",
                      .build = bytesOf(sound),
                      .code = FileTooLarge,
                      .mostFileBytes = sound.size() - 1,
                      .expectedId = soundId},
    };
}

std::vector<std::string> none() {
    return {};
}

} // namespace

std::vector<RefusalVector> test::identityCorpus() {
    return identityVectors();
}

TEST_CASE("each file that is not the expected one is refused with its code",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return BuiltManifestFacade::answerTo(bytes, vector);
        });
    const std::vector<RefusalVector> vectors = identityVectors();
    CHECK(vectors.size() == 5);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("the package behind the identity vectors is accepted with its own id",
          "[addons][package][corpus]") {
    const Bytes sound = stageListPackage().bytes;
    const IntakeResult result = BuiltManifestFacade::intakeOf(sound, {}, idOf(sound));
    CHECK_FALSE(result.refusal.has_value());
    REQUIRE(result.accepted.has_value());
    CHECK(result.accepted->identity.id == idOf(sound));
}
