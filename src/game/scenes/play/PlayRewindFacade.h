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
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayMemento {
public:
    PlayMemento();
    ~PlayMemento();
    PlayMemento(PlayMemento&&) noexcept;
    PlayMemento& operator=(PlayMemento&&) noexcept;
    PlayMemento(const PlayMemento&) = delete;
    PlayMemento& operator=(const PlayMemento&) = delete;

private:
    friend class PlayRewindFacade;
    struct Data;
    std::unique_ptr<Data> m_data;
};

class PlayRewindFacade {
public:
    PlayRewindFacade(LevelSoundscape& audioRef, TextureSet& staticTexturesRef,
                     PlaySessionState& sessionRef, PlayPartyFacade& partyRef,
                     PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                     PlayTravelState& travelRef, PlayCameraMediator& camerasRef,
                     PlayHudFacade& hudLayerRef, PlayConsoleFacade& consoleRef)
        : m_audio(audioRef), m_staticTextures(staticTexturesRef), m_session(sessionRef),
          m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_cameras(camerasRef), m_hudLayer(hudLayerRef), m_console(consoleRef) {}

    using LocalSnapshot = PlayMemento;
    struct NativeDigestProfile {
        struct Sample {
            std::string_view owner;
            f64 microseconds = 0;

            std::optional<NativeStateDigest::Digest> runningDigest;
        };
        std::vector<Sample> samples;
    };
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
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;
    bool registerNativeDigestResources();
    bool appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
                           NativeDigestProfile* profile = nullptr) const;

    static const auto& sceneOwners();
    NativeStateResources m_nativeDigestResources;
};
}
