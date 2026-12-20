#pragma once
#include <optional>

#include "engine/assets/TextureSet.h"
#include "engine/io/NativeStateDigest.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/NativeStateResources.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/scenes/play/PlayShopFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayMementoOriginator {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    PlayMementoOriginator(LevelSoundscape& audioRef, TextureSet& staticTexturesRef,
                          const PlayLevelContext& levelRef, PlayPartyFacade& partyRef,
                          PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                          PlayTravelFacade& travelRef, PlayCameraFacade& camerasRef,
                          PlayHudFacade& hudLayerRef, PlayConsoleFacade& consoleRef,
                          PlayShopFacade& shop)
        : m_audio(audioRef), m_staticTextures(staticTexturesRef), m_level(levelRef),
          m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_cameras(camerasRef), m_hudLayer(hudLayerRef), m_console(consoleRef), m_shop(shop) {}

    using LocalSnapshot = PlayMemento;
    using NativeDigestProfile = PlayDigestProfile;
    bool saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool restoreLocal(const LocalSnapshot& saved);
    bool matchesLocalControl(const LocalSnapshot& saved) const;
    std::optional<NativeStateDigest::Digest>
    nativeAgreementDigest(NativeDigestProfile* profile = nullptr);
    std::optional<NativeStateDigest::Digest> nativeLocalDigest(const LocalSnapshot& saved);
    bool nativePresentationReady() const;
    void clear() { m_nativeDigestResources.clear(); }

private:
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    LevelSoundscape& m_audio;
    TextureSet& m_staticTextures;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraFacade& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;
    PlayShopFacade& m_shop;
    void saveControl(PlayControlState& state) const;
    void restoreControl(const PlayControlState& state);
    bool registerNativeDigestResources();
    bool appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
                           NativeDigestProfile* profile = nullptr) const;

    static const auto& sceneOwners();
    NativeStateResources m_nativeDigestResources;
};
}
