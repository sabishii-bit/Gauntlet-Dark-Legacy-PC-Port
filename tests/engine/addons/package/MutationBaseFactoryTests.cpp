#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::HostilePackage;
using test::MutationBaseFactory;

namespace {

constexpr usize kEdge = 65'536;
constexpr usize kFarFromTheEnds = 200;

usize definitionsOf(const HostilePackage& package) {
    const IntakeResult result =
        test::BuiltManifestFacade::intakeOf(package.bytes, test::GameTablesFactory::create());
    REQUIRE(result.accepted.has_value());
    return result.accepted->definitions.size();
}

} // namespace

TEST_CASE("each base of the mutants is a package that the game accepts",
          "[addons][package][mutation]") {
    CHECK(definitionsOf(MutationBaseFactory::smallest()) == 0);
    CHECK(definitionsOf(MutationBaseFactory::everyKind()) == 1);
    CHECK(definitionsOf(MutationBaseFactory::twoDefinitions()) == 2);
    CHECK(definitionsOf(MutationBaseFactory::longDefinitions()) == 3);
}

TEST_CASE("three bases are short and the long one has parts across both edges of a window",
          "[addons][package][mutation]") {
    CHECK(MutationBaseFactory::smallest().bytes.size() == 175);
    CHECK(MutationBaseFactory::everyKind().bytes.size() < 8'192);
    CHECK(MutationBaseFactory::twoDefinitions().bytes.size() < 8'192);

    const HostilePackage longest = MutationBaseFactory::longDefinitions();
    CHECK(longest.bytes.size() >= 140'000);
    CHECK(longest.bytes.size() <= 200'000);
    for (const auto& [record, edge] :
         {std::pair{usize{2}, kEdge}, std::pair{usize{3}, 2 * kEdge}}) {
        const test::HostilePackageRecord& part = longest.records.at(record);
        CHECK(part.bodyOffset + kFarFromTheEnds < edge);
        CHECK(edge + kFarFromTheEnds < part.bodyOffset + part.bodyBytes);
    }
}

TEST_CASE("the two definitions can take each other's place", "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    CHECK(base.records.at(1).bodyBytes == base.records.at(2).bodyBytes);
}
