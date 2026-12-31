#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/MountedUseObserver.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/core/SpecialMembers.h"

#include "game/addons/RunnableAddon.h"
#include "game/addons/play/AddonPlayMediator.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/addons/play/RunFindingObserver.h"

namespace gdl::game {

class AddonPlayFacade final : public AddonPlayMediator, public MountedUseObserver {
public:
    AddonPlayFacade(AddonSessionFacade& session, std::string gameVersion,
                    std::shared_ptr<const RunnableAddon> folder, std::FILE* output);
    ~AddonPlayFacade() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(AddonPlayFacade);

    std::shared_ptr<const AddonPlaySet> setInPlay() const override;
    void noteStageOpened(bool addOnsActHere) override;
    void report(const PlayFinding& finding) override;
    void notePlacement(const PlacementNote& note) override;

    void begin() override;
    bool wants(const MountedAddon& mounted) const override;
    JudgedPackage read(PackageSource& source, const MountedAddon& mounted) override;
    void takeList(std::shared_ptr<const MountedAddonList> list) override;

    bool isReady() const;
    bool waitUntilReady(std::chrono::milliseconds longest) const;

private:
    using SharedAddon = std::shared_ptr<const PlayableAddon>;

    struct PresentShortfall {
        PackageId addon;
        std::optional<AddonCode> ofTheSet = std::nullopt;
        std::optional<AddonCode> ofTheStages = std::nullopt;
        std::optional<AddonCode> shown = std::nullopt;
    };

    JudgedPackage readAndKeep(PackageSource& source, const PackageId& addon, AddonOrigin origin);
    bool isTheFolder(const PackageId& addon) const;
    bool entersTheLastRun(const SetFinding& finding) const;
    std::vector<SharedAddon> playableAddonsOf(const MountedAddonList& list) const;
    SharedAddon typedFormOf(const AddonRow& row) const;
    PresentShortfall& shortfallOf(const PackageId& addon);
    void showWhatHolds(PresentShortfall& shortfall);

    AddonSessionFacade& m_session;
    std::string m_gameVersion;
    std::shared_ptr<const RunnableAddon> m_folder;
    RunFindingObserver m_findings;
    std::vector<SharedAddon> m_readAddons;

    mutable std::mutex m_guard;
    mutable std::condition_variable m_becomesReady;
    std::shared_ptr<const AddonPlaySet> m_setInPlay;
    std::vector<PresentShortfall> m_shortfalls;
    bool m_isReady = false;
};

} // namespace gdl::game
