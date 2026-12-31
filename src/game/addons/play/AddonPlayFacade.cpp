#include "game/addons/play/AddonPlayFacade.h"

#include <algorithm>
#include <span>
#include <utility>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/StoreMode.h"

#include "game/addons/play/AddonPlaySetBuilder.h"
#include "game/addons/play/PlayableAddonBuilder.h"

namespace gdl::game {

namespace {

SetFinding findingOf(const PackageId& addon, const PackageRefusal& refusal) {
    SetFinding finding{.id = addon, .code = refusal.code};
    std::ranges::copy(refusal.values, finding.values.begin());
    return finding;
}

std::optional<AddonCode> reasonOfTheSet(std::span<const SetFinding> findings,
                                        const PackageId& addon) {
    const auto finding = std::ranges::find(findings, addon, &SetFinding::id);
    return finding == findings.end() ? std::nullopt : std::optional(finding->code);
}

bool leavesThingsOut(AddonCode code) {
    return code == AddonCode::OpenName || code == AddonCode::OpenLoad;
}

} // namespace

AddonPlayFacade::AddonPlayFacade(AddonSessionFacade& session, std::string gameVersion,
                                 std::shared_ptr<const RunnableAddon> folder, std::FILE* output)
    : m_session(session), m_gameVersion(std::move(gameVersion)), m_folder(std::move(folder)),
      m_findings(output, m_folder.get()), m_setInPlay(std::make_shared<const AddonPlaySet>()) {}

std::shared_ptr<const AddonPlaySet> AddonPlayFacade::setInPlay() const {
    const std::scoped_lock held(m_guard);
    return m_setInPlay;
}

void AddonPlayFacade::noteStageOpened(bool addOnsActHere) {
    if (addOnsActHere && !setInPlay()->addons.empty()) {
        m_session.noteLevelStarted();
    }
}

void AddonPlayFacade::report(const PlayFinding& finding) {
    m_findings.takeFinding(finding);
    if (!leavesThingsOut(finding.code)) {
        return;
    }
    const std::scoped_lock held(m_guard);
    m_session.noteShortfall(finding.addon, finding.code);
    PresentShortfall& shortfall = shortfallOf(finding.addon);
    if (!shortfall.ofTheStages) {
        shortfall.ofTheStages = finding.code;
    }
    showWhatHolds(shortfall);
}

void AddonPlayFacade::notePlacement(const PlacementNote& note) {
    m_findings.takePlacement(note);
}

void AddonPlayFacade::begin() {
    if (m_folder == nullptr || m_folder->package->facts.packageClass != PackageClass::Shared) {
        return;
    }
    const PackageId& id = m_folder->package->identity.id;
    PackageMemoryAdapter source(m_folder->image);
    const JudgedPackage judged = readAndKeep(source, id, AddonOrigin::Folder);
    if (const std::optional<PackageRefusal>& refusal = judged.result.refusal) {
        m_findings.takeFinding(findingOf(id, *refusal));
        m_session.noteStopped(id, refusal->code);
    }
}

bool AddonPlayFacade::wants(const MountedAddon& mounted) const {
    return PlayableAddonBuilder::needsReading(*mounted.package);
}

JudgedPackage AddonPlayFacade::read(PackageSource& source, const MountedAddon& mounted) {
    return readAndKeep(source, mounted.id, mounted.origin);
}

void AddonPlayFacade::takeList(std::shared_ptr<const MountedAddonList> list) {
    const PlaySetVerdict verdict = AddonPlaySetBuilder::build(playableAddonsOf(*list));
    for (const SetFinding& finding : verdict.findings) {
        m_findings.takeFinding(finding);
    }
    const std::scoped_lock held(m_guard);
    m_setInPlay = verdict.set;
    for (const SetFinding& finding : verdict.findings) {
        if (entersTheLastRun(finding)) {
            m_session.noteShortfall(finding.id, finding.code);
        }
    }
    for (const AddonRow& row : list->rows) {
        if (row.state == AddonRowState::Mounted) {
            PresentShortfall& shortfall = shortfallOf(row.id);
            shortfall.ofTheSet = reasonOfTheSet(verdict.findings, row.id);
            showWhatHolds(shortfall);
        }
    }
    m_isReady = list->settled || list->mode == StoreMode::Waiting;
    m_becomesReady.notify_all();
}

bool AddonPlayFacade::isReady() const {
    const std::scoped_lock held(m_guard);
    return m_isReady;
}

bool AddonPlayFacade::waitUntilReady(std::chrono::milliseconds longest) const {
    std::unique_lock held(m_guard);
    return m_becomesReady.wait_for(held, longest, [this] { return m_isReady; });
}

JudgedPackage AddonPlayFacade::readAndKeep(PackageSource& source, const PackageId& addon,
                                           AddonOrigin origin) {
    PlayableReading reading = PlayableAddonBuilder::build(source, addon, m_gameVersion, origin);
    if (reading.addon) {
        m_readAddons.push_back(std::make_shared<const PlayableAddon>(*std::move(reading.addon)));
    }
    return std::move(reading.judged);
}

bool AddonPlayFacade::isTheFolder(const PackageId& addon) const {
    return m_folder != nullptr && m_folder->package->identity.id == addon;
}

bool AddonPlayFacade::entersTheLastRun(const SetFinding& finding) const {
    if (finding.code == AddonCode::DefinitionSum) {
        return finding.exceedsByItself;
    }
    return m_folder == nullptr ||
           !std::ranges::contains(
               finding.values, RefusalValue::ofText(packageIdText(m_folder->package->identity.id)));
}

std::vector<AddonPlayFacade::SharedAddon>
AddonPlayFacade::playableAddonsOf(const MountedAddonList& list) const {
    std::vector<SharedAddon> addons;
    for (const AddonRow& row : list.rows) {
        if (row.state != AddonRowState::Mounted || row.packageClass != PackageClass::Shared) {
            continue;
        }
        if (SharedAddon addon = typedFormOf(row)) {
            addons.push_back(std::move(addon));
        }
    }
    return addons;
}

AddonPlayFacade::SharedAddon AddonPlayFacade::typedFormOf(const AddonRow& row) const {
    const auto read =
        std::ranges::find(m_readAddons, row.id, [](const SharedAddon& addon) { return addon->id; });
    if (read != m_readAddons.end()) {
        return *read;
    }
    std::optional<PlayableAddon> unread =
        isTheFolder(row.id) ? std::nullopt : PlayableAddonBuilder::buildUnread(*row.mounted);
    return unread ? std::make_shared<const PlayableAddon>(*std::move(unread)) : nullptr;
}

AddonPlayFacade::PresentShortfall& AddonPlayFacade::shortfallOf(const PackageId& addon) {
    const auto known = std::ranges::find(m_shortfalls, addon, &PresentShortfall::addon);
    return known != m_shortfalls.end()
               ? *known
               : m_shortfalls.emplace_back(PresentShortfall{.addon = addon});
}

void AddonPlayFacade::showWhatHolds(PresentShortfall& shortfall) {
    const std::optional<AddonCode> present =
        shortfall.ofTheSet ? shortfall.ofTheSet : shortfall.ofTheStages;
    if (present != shortfall.shown) {
        shortfall.shown = present;
        m_session.showShortfall(shortfall.addon, present);
    }
}

} // namespace gdl::game
