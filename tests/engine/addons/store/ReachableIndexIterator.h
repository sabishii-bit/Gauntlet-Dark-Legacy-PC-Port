#pragma once

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/math/Mt19937.h"

namespace gdl::test {

enum class ReachedActKind : u8 {
    Install,
    PutInByHand,
    OpenAgain,
    SwitchOn,
    SwitchOff,
    MoveInOrder,
    SetAtABound,
    SetEachAtABound,
    SetPastABound,
    Remove
};

inline constexpr std::array<std::string_view, 10> kReachedActWords{
    "install", "put in by hand", "open again",          "switch on",        "switch off",
    "move",    "set at a bound", "set each at a bound", "set past a bound", "remove"};

struct ReachedAct {
    ReachedActKind kind = ReachedActKind::Install;
    std::string code;
    std::vector<std::string> published;

    bool operator==(const ReachedAct&) const = default;
};

struct BoundedSetting {
    std::string name;
    std::vector<std::string> wordsAtABound;
    std::vector<std::string> wordsPastABound;
};

struct BoundedPackage {
    SamplePackage package;
    std::vector<BoundedSetting> settings;
};

enum class ReachedStart : u8 { NoStore, OneEntryBelowTheMost };

class ReachableIndexIterator {
public:
    explicit ReachableIndexIterator(u32 seed, ReachedStart start = ReachedStart::NoStore);

    ReachedAct next();

private:
    usize roll(usize sides) { return m_dice() % sides; }
    template <class Element> const Element& oneOf(std::span<const Element> elements) {
        return elements[roll(elements.size())];
    }

    void layAllButOne();
    ReachedActKind drawKind();
    void drawDay();
    std::string perform(ReachedActKind kind);

    std::string install();
    std::string putInByHand();
    std::string openAgain();
    std::string turn(bool enabled);
    std::string moveInOrder();
    std::string setAValue(bool isPastABound);
    std::string setEachValue();
    std::string giveValue(std::string_view word, const BoundedSetting& setting,
                          std::span<const std::string> words);
    std::string remove();

    bool isListed(const BoundedPackage& candidate) const;
    const BoundedPackage& drawPackage();
    std::string_view drawWordFor(const BoundedPackage& chosen);

    Mt19937 m_dice;
    opened::OpenedStoreFixture m_store;
    std::vector<BoundedPackage> m_packages;
    std::vector<std::string> m_published;
    std::unique_ptr<OpenStore> m_opened;
};

} // namespace gdl::test
