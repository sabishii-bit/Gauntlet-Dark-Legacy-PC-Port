#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::RefusalVector;

namespace {

std::vector<u8> packageWithPart(std::string_view name) {
    return test::HostilePackageBuilder().part("addon.json", "{}").part(name, "x").build().bytes;
}

RefusalVector vectorOf(std::string_view vector, std::string_view partName, AddonCode code) {
    return RefusalVector{.name = "name/" + std::string(vector),
                         .build = [name = std::string(partName)] { return packageWithPart(name); },
                         .code = code};
}

std::vector<RefusalVector> nameVectors() {
    using enum AddonCode;
    return {
        vectorOf("traversal", "local/../x.qoi", NameSegment),
        vectorOf("absolute", "/etc/x.json", NameSegment),
        vectorOf("drive", "c:/x.json", NameAlphabet),
        vectorOf("backslash", "local\\a.qoi", NameAlphabet),
        vectorOf("stream", "local/a.qoi:x", NameAlphabet),
        vectorOf("upper-case", "local/A.qoi", NameAlphabet),
        vectorOf("nul", {"local/a\0.qoi", 12}, NameAlphabet),
        vectorOf("utf8", "local/\xC3\xA9.qoi", NameAlphabet),
        vectorOf("space", "local/a b.qoi", NameAlphabet),
        vectorOf("hidden", "local/.a.qoi", NameSegment),
        vectorOf("double-slash", "local//a.qoi", NameSegment),
        vectorOf("trailing-slash", "local/a/", NameSegment),
        vectorOf("root-file", "readme.json", NameRoot),
        vectorOf("other-folder", "assets/a.qoi", NameRoot),
        vectorOf("no-suffix", "local/readme", NameSuffix),
        vectorOf("trailing-dot", "local/a.qoi.", NameSuffix),
        vectorOf("long-suffix", "local/a.abcdefghi", NameSuffix),
    };
}

std::vector<std::string> none() {
    return {};
}

} // namespace

std::vector<RefusalVector> test::partNameCorpus() {
    return nameVectors();
}

TEST_CASE("each hostile part name is refused with its code inside a package",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return BuiltManifestFacade::answerTo(bytes, vector);
        });
    const std::vector<RefusalVector> vectors = nameVectors();
    CHECK(vectors.size() == 17);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("the package around the hostile names reaches the manifest with a sound name",
          "[addons][package][corpus]") {
    const std::optional<PackageRefusal> refusal =
        BuiltManifestFacade::intakeOf(packageWithPart("local/a.qoi")).refusal;
    REQUIRE(refusal.has_value());
    CHECK(refusal->stage == IntakeStage::S3);
}
