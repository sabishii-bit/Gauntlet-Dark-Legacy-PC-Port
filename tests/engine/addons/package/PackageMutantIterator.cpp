#include "engine/addons/package/PackageMutantIterator.h"

#include <stdexcept>
#include <utility>

#include "engine/addons/package/PackageMutationStrategy.h"

namespace gdl::test {

namespace {

constexpr u32 kSeedShift = 28;
constexpr u32 kBaseShift = 24;
constexpr u32 kMostSeed = 15;
constexpr u32 kMostBase = 15;
constexpr u32 kSpreadOverAllBits = 0x9E37'79B9U;

} // namespace

PackageMutantIterator::PackageMutantIterator(const HostilePackage& base, const MutantSeries& series)
    : m_base(base), m_series(series) {
    if (series.seed > kMostSeed || series.base > kMostBase || series.mutants > kMostMutants) {
        throw std::out_of_range("a series of mutants does not fit its seed");
    }
}

bool PackageMutantIterator::hasNext() const noexcept {
    return m_next < m_series.mutants;
}

PackageMutant PackageMutantIterator::next() {
    if (!hasNext()) {
        throw std::out_of_range("a series of mutants is read past its end");
    }
    return mutantOf(m_next++);
}

PackageMutant PackageMutantIterator::mutantOf(u32 number) const {
    MutationDice dice(diceSeed(m_series, number));
    const PackageMutationStrategy& mutation = PackageMutationStrategy::pickedFor(m_base, dice);
    HostilePackage package = m_base;
    mutation.change(package, dice);
    return {.number = number, .mutation = mutation.name, .bytes = std::move(package.bytes)};
}

u32 PackageMutantIterator::diceSeed(const MutantSeries& series, u32 number) noexcept {
    const u32 own = series.ownSeed * kSpreadOverAllBits;
    return ((series.seed << kSeedShift) | (series.base << kBaseShift) | number) ^ own;
}

} // namespace gdl::test
