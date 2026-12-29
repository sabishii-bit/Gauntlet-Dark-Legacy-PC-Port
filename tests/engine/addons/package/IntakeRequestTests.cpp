#include <array>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::BuiltManifestFacade;

TEST_CASE("a request asks for the manifest, 256 MiB at most, no id and the first revision",
          "[addons][package]") {
    const std::array<u8, 1> bytes{};
    PackageMemoryAdapter source(bytes);
    const PackageKindCatalog kinds = BuiltManifestFacade::walkKinds();
    const IntakeRequest request{.source = source,
                                .tables = BuiltManifestFacade::intakeTables({}, kinds)};
    CHECK(request.depth == IntakeDepth::Manifest);
    CHECK(request.mostFileBytes == 268'435'456);
    CHECK_FALSE(request.expectedId.has_value());
    CHECK(request.tables.revision == 1);
}

TEST_CASE("the depths go from the manifest to everything", "[addons][package]") {
    CHECK(IntakeDepth::Manifest < IntakeDepth::Definitions);
    CHECK(IntakeDepth::Definitions < IntakeDepth::Full);
}
