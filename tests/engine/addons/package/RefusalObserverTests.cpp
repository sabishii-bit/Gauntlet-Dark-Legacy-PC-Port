#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalObserver.h"

using namespace gdl;

namespace {

PackageRefusal earlier() {
    return {.code = AddonCode::ManifestText,
            .stage = IntakeStage::S3,
            .part = "addon.json",
            .place = 90};
}

PackageRefusal later() {
    return {
        .code = AddonCode::ManifestId, .stage = IntakeStage::S3, .part = "addon.json", .place = 20};
}

} // namespace

TEST_CASE("an observer that stops at the first refusal keeps that one alone", "[addons][package]") {
    RefusalObserver observer = RefusalObserver::stoppingAtTheFirst();
    CHECK(observer.goesOn());
    CHECK(observer.refusals().empty());

    CHECK_FALSE(observer.observe(earlier()));
    CHECK_FALSE(observer.goesOn());
    CHECK_FALSE(observer.observe(later()));
    CHECK_FALSE(observer.goesOn());
    CHECK(observer.refusals() == std::vector{earlier()});
}

TEST_CASE("an observer that keeps all refusals goes on, and holds them in the order they came",
          "[addons][package]") {
    RefusalObserver observer = RefusalObserver::keepingAll();
    CHECK(observer.goesOn());
    CHECK(observer.refusals().empty());

    CHECK(observer.observe(earlier()));
    CHECK(observer.observe(later()));
    CHECK(observer.observe(earlier()));
    CHECK(observer.goesOn());
    CHECK(observer.refusals() == std::vector{earlier(), later(), earlier()});
}
