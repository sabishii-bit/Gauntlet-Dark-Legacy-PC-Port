#pragma once
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/NativeStateResources.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayRewindFacade {
public:
    PlayRewindFacade(LevelSoundscape& audioRef, TextureSet& staticTexturesRef,
                     PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                     PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                     PlayTravelFacade& travelRef, PlayCameraChain& camerasRef,
                     PlayHudFacade& hudLayerRef, PlayConsoleFacade& consoleRef)
        : m_audio(audioRef), m_staticTextures(staticTexturesRef), m_session(sessionRef),
          m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_cameras(camerasRef), m_hudLayer(hudLayerRef), m_console(consoleRef) {}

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
    LevelSoundscape& m_audio;
    TextureSet& m_staticTextures;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraChain& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;
    bool registerNativeDigestResources();
    bool appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
                           NativeDigestProfile* profile = nullptr) const;

    static const auto& sceneOwners();
    NativeStateResources m_nativeDigestResources;
};
}
