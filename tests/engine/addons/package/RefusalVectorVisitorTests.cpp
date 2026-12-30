#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::RefusalVector;
using test::RefusalVectorVisitor;

namespace {

using Faults = std::vector<std::string>;
using Refusal = std::optional<PackageRefusal>;

Faults none() {
    return {};
}

RefusalVector vectorOf(AddonCode code, AddonWord word = AddonWord::End) {
    return RefusalVector{.name = "made-up",
                         .build = [] { return std::vector<u8>{1, 2, 3}; },
                         .code = code,
                         .word = word};
}

PackageRefusal numberRefusal(AddonWord reason) {
    return PackageRefusal{.code = AddonCode::JsonNumber,
                          .stage = IntakeStage::S3,
                          .values = {RefusalValue{.form = RefusalValueForm::Word, .word = reason}}};
}

Faults faultsWith(Refusal answer, const RefusalVector& vector) {
    const RefusalVectorVisitor visitor(
        [&answer](std::span<const u8>, const RefusalVector&) { return answer; });
    return visitor.visit(vector);
}

} // namespace

TEST_CASE("a vector that is refused as it says has no fault", "[addons][package][corpus]") {
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::ContainerMagic},
                     vectorOf(AddonCode::ContainerMagic)) == none());
    CHECK(faultsWith(numberRefusal(AddonWord::Plus),
                     vectorOf(AddonCode::JsonNumber, AddonWord::Plus)) == none());
}

TEST_CASE("the reader gets the vector and the bytes that it builds", "[addons][package][corpus]") {
    Faults seen;
    const RefusalVectorVisitor visitor(
        [&seen](std::span<const u8> bytes, const RefusalVector& vector) {
            seen.push_back(vector.name + " " + std::to_string(bytes.size()));
            return Refusal(PackageRefusal{.code = AddonCode::ContainerMagic});
        });
    CHECK(visitor.visit(vectorOf(AddonCode::ContainerMagic)) == none());
    CHECK(seen == Faults{"made-up 3", "made-up 3"});
}

TEST_CASE("an accepted package, another code or another reason is a fault",
          "[addons][package][corpus]") {
    CHECK(faultsWith(std::nullopt, vectorOf(AddonCode::ContainerMagic)) ==
          Faults{"the package is accepted"});
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::ContainerCount},
                     vectorOf(AddonCode::ContainerMagic)) == Faults{"the code is container.count"});
    CHECK(faultsWith(numberRefusal(AddonWord::Plus),
                     vectorOf(AddonCode::JsonNumber, AddonWord::Digits)) ==
          Faults{"the reason is plus"});
    CHECK(faultsWith(numberRefusal(AddonWord::Plus), vectorOf(AddonCode::JsonNumber)) ==
          Faults{"the reason is plus"});
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::ContainerMagic},
                     vectorOf(AddonCode::ContainerMagic, AddonWord::Plus)) ==
          Faults{"the reason is none"});
}

TEST_CASE("another place or another value is a fault of a vector that names them",
          "[addons][package][corpus]") {
    const PackageRefusal answer{
        .code = AddonCode::JsonByte, .place = 7, .values = {RefusalValue::ofInteger('/')}};
    const auto faultsOf = [&answer](const std::optional<test::RefusalDetail>& detail) {
        RefusalVector vector = vectorOf(AddonCode::JsonByte);
        vector.detail = detail;
        return faultsWith(answer, vector);
    };
    CHECK(faultsOf(std::nullopt) == none());
    CHECK(faultsOf(test::RefusalDetail{.place = 7, .values = answer.values}) == none());
    CHECK(faultsOf(test::RefusalDetail{.place = 8, .values = answer.values}) ==
          Faults{"the place is 7"});
    CHECK(faultsOf(test::RefusalDetail{.values = answer.values}) == Faults{"the place is 7"});
    CHECK(faultsOf(test::RefusalDetail{.place = 7}) == Faults{"the values differ"});

    RefusalVector placed = vectorOf(AddonCode::ContainerMagic);
    placed.detail = test::RefusalDetail{.place = 0};
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::ContainerMagic}, placed) ==
          Faults{"the place is none"});
}

TEST_CASE("a value may be absent only where the row of its code says so",
          "[addons][package][corpus]") {
    const RefusalValue text = RefusalValue::ofText("walk");
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::KindUnknown, .values = {text}},
                     vectorOf(AddonCode::KindUnknown)) == none());
    CHECK(
        faultsWith(PackageRefusal{.code = AddonCode::KindUnknown, .values = {RefusalValue{}, text}},
                   vectorOf(AddonCode::KindUnknown)) == Faults{"no value is given for kind"});
    CHECK(RefusalVectorVisitor::valuesLeftOutOf({.code = AddonCode::KindLevel}) ==
          Faults{"kind", "needs", "declared"});
    CHECK(RefusalVectorVisitor::valuesLeftOutOf({.code = AddonCode::ContainerMagic}) == none());
}

TEST_CASE("a failure of the reader is a fault even when the vector names its code",
          "[addons][package][corpus]") {
    CHECK(faultsWith(PackageRefusal{.code = AddonCode::IntakeBounds,
                                    .values = {RefusalValue::ofWord(AddonWord::S1)}},
                     vectorOf(AddonCode::IntakeBounds)) ==
          Faults{"the reader failed instead of refusing"});

    const RefusalVectorVisitor throwing([](std::span<const u8>, const RefusalVector&) -> Refusal {
        throw std::out_of_range("past the end");
    });
    CHECK(throwing.visit(vectorOf(AddonCode::ContainerMagic)) ==
          Faults{"an exception left the reader: past the end"});
}

TEST_CASE("a second reading that differs from the first is a fault", "[addons][package][corpus]") {
    u64 place = 0;
    const RefusalVectorVisitor visitor([&place](std::span<const u8>, const RefusalVector&) {
        ++place;
        return Refusal(PackageRefusal{.code = AddonCode::ContainerMagic, .place = place});
    });
    CHECK(visitor.visit(vectorOf(AddonCode::ContainerMagic)) ==
          Faults{"the second reading differs"});
}

TEST_CASE("a reader that asks for more memory than intake may use is a fault",
          "[addons][package][corpus]") {
    const auto readerThatAsksFor = [](usize requests, usize bytes) {
        return RefusalVectorVisitor([=](std::span<const u8>, const RefusalVector&) {
            for (usize request = 0; request < requests; ++request) {
                ::operator delete(::operator new(bytes));
            }
            return Refusal(PackageRefusal{.code = AddonCode::ContainerMagic});
        });
    };
    const RefusalVector vector = vectorOf(AddonCode::ContainerMagic);
    CHECK(readerThatAsksFor(1, 1'048'576).visit(vector) == none());
    CHECK(readerThatAsksFor(1, 1'049'000).visit(vector) == Faults{"one request of 1049000 bytes"});
    const Faults faults = readerThatAsksFor(3, 1'000'000).visit(vector);
    REQUIRE(faults.size() == 1);
    CHECK(faults.front().starts_with("requests of "));
}

TEST_CASE("the requests of a reader may reach the working set of intake but not pass it",
          "[addons][package][corpus]") {
    const auto faultsOfTotal = [](usize total) {
        return RefusalVectorVisitor::memoryFaults(test::AllocationAccount{.totalRequested = total});
    };
    CHECK(faultsOfTotal(2'097'152) == none());
    CHECK(faultsOfTotal(2'097'153) == Faults{"requests of 2097153 bytes in all"});
}

TEST_CASE("the peak of the memory stays below the working set of intake",
          "[addons][package][corpus]") {
    const auto faultsOfPeak = [](s64 peak) {
        return RefusalVectorVisitor::memoryFaults(test::AllocationAccount{.peakLive = peak});
    };
    CHECK(faultsOfPeak(-1) == none());
    CHECK(faultsOfPeak(2'097'151) == none());
    CHECK(faultsOfPeak(2'097'152) == Faults{"a peak of 2097152 bytes"});
}
