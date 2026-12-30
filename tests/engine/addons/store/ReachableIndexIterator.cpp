#include "engine/addons/store/ReachableIndexIterator.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageInstallCommand.h"
#include "engine/addons/store/PackageOrderCommand.h"
#include "engine/addons/store/PackageRemovalCommand.h"
#include "engine/addons/store/PackageSettingCommand.h"
#include "engine/addons/store/PackageSwitchCommand.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

#include "game/addons/RoomPresetClashStrategy.h"

namespace gdl::test {

namespace {

constexpr std::string_view kArriving = "arriving.gwad";
constexpr std::array kDays{u32{0}, recovered::kToday, StoreLimits::kLatestDay};
constexpr usize kActsForADay = 8;
constexpr usize kDrawsForAnyPackage = 3;
constexpr usize kDrawsForAnAddonId = 4;
constexpr usize kMovesForOneToTheEnd = 4;
constexpr usize kSettingKinds = 3;

struct WeightedAct {
    ReachedActKind kind;
    usize weight;
};

constexpr std::array kActs{WeightedAct{.kind = ReachedActKind::Install, .weight = 5},
                           WeightedAct{.kind = ReachedActKind::PutInByHand, .weight = 2},
                           WeightedAct{.kind = ReachedActKind::OpenAgain, .weight = 1},
                           WeightedAct{.kind = ReachedActKind::SwitchOn, .weight = 5},
                           WeightedAct{.kind = ReachedActKind::SwitchOff, .weight = 2},
                           WeightedAct{.kind = ReachedActKind::MoveInOrder, .weight = 3},
                           WeightedAct{.kind = ReachedActKind::SetAtABound, .weight = 8},
                           WeightedAct{.kind = ReachedActKind::SetEachAtABound, .weight = 1},
                           WeightedAct{.kind = ReachedActKind::SetPastABound, .weight = 2},
                           WeightedAct{.kind = ReachedActKind::Remove, .weight = 2}};

std::string longest(std::string_view beginning, usize number, usize length) {
    return std::format("{:-<{}}{:03}", beginning, length - 3, number);
}

std::string repeated(std::string_view text, usize times) {
    std::string repeated;
    for (usize time = 0; time < times; ++time) {
        repeated += text;
    }
    return repeated;
}

std::string joined(std::span<const std::string> texts) {
    std::string joined;
    for (const std::string& text : texts) {
        joined += (joined.empty() ? "" : ",") + text;
    }
    return joined;
}

std::string longestSettingName(usize number) {
    return longest("setting", number, PackageLimits::kLongestName);
}

BoundedPackage packageOf(std::string_view addon, std::string_view manifest,
                         std::vector<BoundedSetting> settings, bool hasStages = false) {
    HostilePackageBuilder builder;
    builder.part("addon.json", manifest);
    if (hasStages) {
        builder.part("shared/stages.json", kWalkDefinition);
    }
    SamplePackage package{
        .addon = std::string(addon), .version = 0, .bytes = builder.build().bytes, .id = {}};
    package.id = PlainIdentityBuilder::hexText(PlainIdentityBuilder(package.bytes).build().id);
    return {.package = std::move(package), .settings = std::move(settings)};
}

BoundedPackage narrowestPackage(std::string_view addon) {
    return packageOf(
        addon,
        std::format(R"({{"format":1,"id":"{}","version":[0,0,0],"api":1,"draft":1,"title":"A",)"
                    R"("uses":[],"provides":[{{"kind":"room-preset","name":"a","auto-aim":true}}],)"
                    R"("settings":[{{"name":"a","scope":"player","type":"boolean",)"
                    R"("default":false}}]}})",
                    addon),
        {{.name = "a", .wordsAtABound = {"false", "true"}, .wordsPastABound = {"0", ""}}});
}

BoundedPackage ordinaryPackage(std::string_view addon) {
    const std::string name = longestSettingName(1);
    return packageOf(
        addon,
        std::format(R"({{"format":1,"id":"{}","version":[1,0,3],"api":1,"draft":1,)"
                    R"("title":"Lantern Room","uses":[],"provides":[{{"kind":"room-preset",)"
                    R"("name":"rules","auto-aim":false}}],"settings":[{{"name":"{}",)"
                    R"("scope":"room","type":"integer","min":-4,"max":4,"default":2}}]}})",
                    addon, name),
        {{.name = name, .wordsAtABound = {"-4", "4"}, .wordsPastABound = {"-5", "5"}}});
}

BoundedSetting switchedSetting(usize number) {
    return {.name = longestSettingName(number),
            .wordsAtABound = {"false", "true"},
            .wordsPastABound = {"1", "yes"}};
}

BoundedSetting numberedSetting(usize number) {
    using Limits = std::numeric_limits<s32>;
    return {.name = longestSettingName(number),
            .wordsAtABound = {std::to_string(Limits::min()), std::to_string(Limits::max())},
            .wordsPastABound = {std::to_string(s64{Limits::min()} - 1),
                                std::to_string(s64{Limits::max()} + 1)}};
}

BoundedSetting chosenSetting(usize number) {
    BoundedSetting setting{.name = longestSettingName(number),
                           .wordsAtABound = {},
                           .wordsPastABound = {std::string(PackageLimits::kLongestName + 1, 'c')}};
    for (usize choice = 0; choice < PackageLimits::kMostChoices; ++choice) {
        setting.wordsAtABound.push_back(longest("choice", choice, PackageLimits::kLongestName));
    }
    return setting;
}

std::string choicesText(const BoundedSetting& setting) {
    std::vector<std::string> choices;
    std::ranges::transform(setting.wordsAtABound, std::back_inserter(choices),
                           [](std::string_view word) { return std::format(R"("{}")", word); });
    return joined(choices);
}

std::string typeText(const BoundedSetting& setting, usize number) {
    switch (number % kSettingKinds) {
    case 0: return R"("type":"boolean","default":true)";
    case 1:
        return std::format(R"("type":"integer","min":{},"max":{},"default":0)",
                           setting.wordsAtABound.front(), setting.wordsAtABound.back());
    default:
        return std::format(R"("type":"choice","choices":[{}],"default":"{}")", choicesText(setting),
                           setting.wordsAtABound.front());
    }
}

BoundedSetting widestSetting(usize number) {
    constexpr std::array kMakers{switchedSetting, numberedSetting, chosenSetting};
    return kMakers.at(number % kMakers.size())(number);
}

BoundedPackage widestPackage(std::string_view addon) {
    std::vector<BoundedSetting> settings;
    std::vector<std::string> texts;
    for (usize number = 0; number < PackageLimits::kMostSettings; ++number) {
        settings.push_back(widestSetting(number));
        texts.push_back(std::format(R"({{"name":"{}","scope":"{}",{}}})", settings.back().name,
                                    number < PackageLimits::kMostRoomSettings ? "room" : "player",
                                    typeText(settings.back(), number)));
    }
    return packageOf(
        addon,
        std::format(
            R"({{"format":1,"id":"{}","version":[65535,65535,65535],"api":1,"draft":1,)"
            R"("title":"{}","author":"{}","summary":"{}","license":"{}","game":{{"min":[1,2,0]}},)"
            R"("uses":[],"provides":[)"
            R"({{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}},)"
            R"({{"kind":"room-preset","name":"rules","difficulty":"hard","camera":"solo",)"
            R"("friendly-fire":"stun","auto-melee":true,"auto-activate":true,)"
            R"("expanded-shop":true,"auto-aim":true}}],"palette":[)"
            R"({{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}},)"
            R"({{"name":"crate","kind":"object","ref":"base:objects#CRATE","lender":"base:G1"}}],)"
            R"("settings":[{}]}})",
            addon, repeated(R"(\")", PackageLimits::kLongestTitle),
            repeated(R"(\\)", PackageLimits::kLongestAuthor),
            std::string(PackageLimits::kLongestSummary, '~'),
            std::string(PackageLimits::kLongestLicense, 'L'), joined(texts)),
        std::move(settings), true);
}

std::vector<BoundedPackage> everyPackage() {
    const std::array addons{std::string(PackageLimits::kShortestAddonId, 'a'), std::string("lamp"),
                            std::string("maze"), std::string(PackageLimits::kLongestAddonId, 'z')};
    std::vector<BoundedPackage> packages;
    for (const std::string& addon : addons) {
        packages.push_back(narrowestPackage(addon));
        packages.push_back(ordinaryPackage(addon));
        packages.push_back(widestPackage(addon));
    }
    return packages;
}

std::string spelled(AddonCode code) {
    return std::string(AddonCodeFlyweight::row(code).spelling);
}

template <class... Reasons> std::string codeOf(const std::variant<Reasons...>& refusal) {
    return std::visit([](const auto& reason) { return spelled(reason.code); }, refusal);
}

std::string codeOf(const PackageInstallRefusal& refusal) {
    return spelled(refusal.reason.code);
}

std::string codeOf(const PackageOrderRefusal& refusal) {
    return codeOf(refusal.reason);
}

template <class Value, class Refusal> std::string codeOf(const Expected<Value, Refusal>& ending) {
    return ending.has_value() ? std::string() : codeOf(ending.error());
}

bool isPublishOfAList(const StoreCall& call) {
    return call.kind == StoreCallKind::Replace && call.result == StoreCallResult::Done &&
           (call.target == recovered::kIndex || call.target == recovered::kEarlier);
}

bool needsAnOpenStore(ReachedActKind kind) {
    return kind != ReachedActKind::Install && kind != ReachedActKind::PutInByHand &&
           kind != ReachedActKind::OpenAgain;
}

std::string textOf(const std::vector<u8>& bytes) {
    return {bytes.begin(), bytes.end()};
}

} // namespace

ReachableIndexIterator::ReachableIndexIterator(u32 seed, ReachedStart start)
    : m_dice(seed), m_store("reachable-lists"), m_packages(everyPackage()) {
    m_store.disk().observeCalls([this](const StoreCall& ended) {
        if (isPublishOfAList(ended)) {
            m_published.push_back(m_store.text(ended.target->generic_string()));
        }
    });
    if (start == ReachedStart::OneEntryBelowTheMost) {
        layAllButOne();
    }
}

ReachedAct ReachableIndexIterator::next() {
    const ReachedActKind kind = drawKind();
    drawDay();
    std::string code = perform(kind);
    return {.kind = kind, .code = std::move(code), .published = std::exchange(m_published, {})};
}

void ReachableIndexIterator::layAllButOne() {
    StoreFolderBuilder& folder = m_store.builder().withoutIndex();
    for (usize number = 1; number < StoreLimits::kMostEntries; ++number) {
        folder.package(
            "received",
            narrowestPackage(longest("full", number, PackageLimits::kLongestAddonId)).package);
    }
    folder.build();
}

ReachedActKind ReachableIndexIterator::drawKind() {
    if (!std::filesystem::exists(m_store.root())) {
        return ReachedActKind::Install;
    }
    if (!m_store.has(recovered::kIndex)) {
        return ReachedActKind::OpenAgain;
    }
    usize sides = 0;
    for (const WeightedAct& act : kActs) {
        sides += act.weight;
    }
    usize rolled = roll(sides);
    const auto drawn = std::ranges::find_if(std::span(kActs), [&rolled](const WeightedAct& act) {
        const bool isDrawn = rolled < act.weight;
        rolled -= isDrawn ? 0 : act.weight;
        return isDrawn;
    });
    return m_opened == nullptr && needsAnOpenStore(drawn->kind) ? ReachedActKind::OpenAgain
                                                                : drawn->kind;
}

void ReachableIndexIterator::drawDay() {
    if (roll(kActsForADay) == 0) {
        m_store.clock().setDay(oneOf<u32>(kDays));
    }
}

std::string ReachableIndexIterator::perform(ReachedActKind kind) {
    switch (kind) {
    case ReachedActKind::Install: return install();
    case ReachedActKind::PutInByHand: return putInByHand();
    case ReachedActKind::OpenAgain: return openAgain();
    case ReachedActKind::SwitchOn: return turn(true);
    case ReachedActKind::SwitchOff: return turn(false);
    case ReachedActKind::MoveInOrder: return moveInOrder();
    case ReachedActKind::SetAtABound: return setAValue(false);
    case ReachedActKind::SetEachAtABound: return setEachValue();
    case ReachedActKind::SetPastABound: return setAValue(true);
    case ReachedActKind::Remove: return remove();
    }
    throw std::out_of_range("an act on a store has no way to be performed");
}

std::string ReachableIndexIterator::install() {
    m_opened.reset();
    m_store.scratch().file(kArriving, textOf(oneOf<BoundedPackage>(m_packages).package.bytes));
    const std::filesystem::path beside = m_store.root().parent_path();
    return codeOf(PackageInstallCommand(m_store.means(), opened::installationBeside(m_store.root()))
                      .execute({.source = beside / kArriving, .store = m_store.root()}));
}

std::string ReachableIndexIterator::putInByHand() {
    m_opened.reset();
    const SamplePackage& arriving = oneOf<BoundedPackage>(m_packages).package;
    m_store.scratch().file("store/" + recovered::in("received", arriving), textOf(arriving.bytes));
    return openAgain();
}

std::string ReachableIndexIterator::openAgain() {
    m_opened.reset();
    StoreOpening opening = m_store.open();
    if (opening.store == nullptr) {
        throw std::runtime_error("a store that only the acts wrote could not be opened");
    }
    m_opened = std::move(opening.store);
    return opening.code ? spelled(*opening.code) : std::string();
}

std::string ReachableIndexIterator::turn(bool enabled) {
    const game::RoomPresetClashStrategy clashes;
    return codeOf(PackageSwitchCommand(*m_opened, clashes)
                      .execute({.package = drawPackage().package.id, .enabled = enabled}));
}

std::string ReachableIndexIterator::moveInOrder() {
    PackageOrderRequest request{.package = drawWordFor(drawPackage())};
    if (roll(kMovesForOneToTheEnd) != 0) {
        request.neighbour = drawWordFor(drawPackage());
    }
    return codeOf(PackageOrderCommand(*m_opened).execute(request));
}

std::string ReachableIndexIterator::setAValue(bool isPastABound) {
    const BoundedPackage& chosen = drawPackage();
    const std::string_view word = drawWordFor(chosen);
    const auto& setting = oneOf<BoundedSetting>(chosen.settings);
    return giveValue(word, setting, isPastABound ? setting.wordsPastABound : setting.wordsAtABound);
}

std::string ReachableIndexIterator::setEachValue() {
    const BoundedPackage& chosen = drawPackage();
    const std::string_view word = drawWordFor(chosen);
    for (const BoundedSetting& setting : chosen.settings) {
        if (std::string code = giveValue(word, setting, setting.wordsAtABound); !code.empty()) {
            return code;
        }
    }
    return {};
}

std::string ReachableIndexIterator::giveValue(std::string_view word, const BoundedSetting& setting,
                                              std::span<const std::string> words) {
    return codeOf(PackageSettingCommand(*m_opened).execute(
        {.package = word, .name = setting.name, .value = oneOf<std::string>(words)}));
}

std::string ReachableIndexIterator::remove() {
    return codeOf(PackageRemovalCommand(*m_opened).execute(drawPackage().package.id));
}

bool ReachableIndexIterator::isListed(const BoundedPackage& candidate) const {
    const std::optional<PackageId> id = PackageIdTextAdapter::fromText(candidate.package.id);
    return std::ranges::any_of(m_opened->index().entries, [&id](const StoreEntry& entry) {
        return entry.id == id && !entry.removing;
    });
}

const BoundedPackage& ReachableIndexIterator::drawPackage() {
    std::vector<const BoundedPackage*> listed;
    for (const BoundedPackage& candidate : m_packages) {
        if (isListed(candidate)) {
            listed.push_back(&candidate);
        }
    }
    if (listed.empty() || roll(kDrawsForAnyPackage) == 0) {
        return oneOf<BoundedPackage>(m_packages);
    }
    return *oneOf<const BoundedPackage*>(listed);
}

std::string_view ReachableIndexIterator::drawWordFor(const BoundedPackage& chosen) {
    const bool isAddonId = roll(kDrawsForAnAddonId) == 0 && isListed(chosen);
    return isAddonId ? chosen.package.addon : chosen.package.id;
}

} // namespace gdl::test
