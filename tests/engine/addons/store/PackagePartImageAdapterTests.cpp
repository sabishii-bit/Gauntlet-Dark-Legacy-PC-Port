#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PackagePartImageAdapter.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"

#include "game/addons/FileRecipeFactory.h"
#include "game/addons/GameIntakeFacade.h"

using namespace gdl;

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kGameVersion = "1.1.0";

struct PackageImage {
    std::shared_ptr<const Bytes> bytes;
    std::shared_ptr<const AcceptedPackage> accepted;

    Bytes partOf(usize part) const {
        const PackagePart& wanted = accepted->parts.parts.at(part);
        Bytes body;
        for (usize place = 0; place < wanted.bytes; ++place) {
            body.push_back(bytes->at(wanted.place + place));
        }
        return body;
    }
};

PackageImage acceptedImage() {
    Bytes bytes = test::FileRecipeFactory::create("evening-walk-package").bytes.value();
    game::GameIntakeFacade intake(kGameVersion);
    PackageMemoryAdapter source(bytes);
    IntakeResult result = PackageIntakeFacade::read(
        {.source = source, .depth = IntakeDepth::Manifest, .tables = intake.tables()});
    REQUIRE(result.accepted.has_value());
    return {.bytes = std::make_shared<const Bytes>(std::move(bytes)),
            .accepted =
                std::make_shared<const AcceptedPackage>(std::move(result.accepted).value())};
}

TEST_CASE("each part of an image in memory is given byte for byte", "[addons][store]") {
    const PackageImage image = acceptedImage();
    PackagePartImageAdapter reader(image.bytes, image.accepted);
    REQUIRE(image.accepted->parts.parts.size() == 2);

    for (const usize part : {usize{1}, usize{0}, usize{1}}) {
        INFO("part " << part);
        const std::optional<Bytes> given = reader.readPart(part);
        REQUIRE(given.has_value());
        CHECK((*given == image.partOf(part)));
        CHECK(given->size() == image.accepted->parts.parts.at(part).bytes);
    }
}

TEST_CASE("the image in memory and the file on the disk give the same parts", "[addons][store]") {
    const PackageImage image = acceptedImage();
    test::HostileFolderBuilder scratch("package-part-both");
    scratch.file("walk.gwad", std::string(image.bytes->begin(), image.bytes->end()));
    PlatformStoreFileSystemAdapter disk;
    test::StoreClockProxy clock;
    std::vector<AddonCode> told;
    StoreFileOpening opening = disk.open(scratch.path() / "walk.gwad");
    REQUIRE(opening.file != nullptr);

    PackagePartProxy ofFile(std::move(opening.file), image.accepted, RefusalRetryStrategy(clock),
                            [&](AddonCode code) { told.push_back(code); });
    PackagePartImageAdapter ofImage(image.bytes, image.accepted);
    const std::vector<PackagePartReader*> readers{&ofFile, &ofImage};
    for (usize part = 0; part < image.accepted->parts.parts.size(); ++part) {
        for (PackagePartReader* reader : readers) {
            INFO("part " << part);
            CHECK((reader->readPart(part) == image.partOf(part)));
        }
    }
    CHECK(told.empty());
}

TEST_CASE("a part outside the package or outside the image gives nothing", "[addons][store]") {
    const PackageImage image = acceptedImage();
    PackagePartImageAdapter whole(image.bytes, image.accepted);
    CHECK_FALSE(whole.readPart(image.accepted->parts.parts.size()).has_value());

    const usize begin = image.accepted->parts.parts.at(1).place;
    for (const usize length : {image.bytes->size() - 1, begin, begin - 1}) {
        INFO("an image of " << length << " bytes");
        Bytes bytes = *image.bytes;
        bytes.resize(length);
        PackagePartImageAdapter cut(std::make_shared<const Bytes>(std::move(bytes)),
                                    image.accepted);
        CHECK_FALSE(cut.readPart(1).has_value());
    }
}

TEST_CASE("the image and its package live as long as the one who reads them", "[addons][store]") {
    std::optional<PackageImage> image = acceptedImage();
    const Bytes expected = image->partOf(1);
    PackagePartImageAdapter reader(image->bytes, image->accepted);
    image.reset();
    CHECK((reader.readPart(1) == expected));
}

} // namespace
