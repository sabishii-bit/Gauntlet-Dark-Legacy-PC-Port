find_package(Catch2 CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(VulkanHeaders CONFIG REQUIRED)
find_package(volk CONFIG REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
include(Catch)
# gdl_add_debug_reports(<target>): a Catch2 program reports Windows Debug runtime failures on
# stderr and fails instead of opening a dialog. The source is the program's own: a library's
# object that nothing references never reaches the link.
function(gdl_add_debug_reports target)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/tests/HeadlessDebugReports.cpp")
endfunction()
add_subdirectory(expansions/audio)

set(GDL_PLAY_SCENE_TESTS
    game/scenes/PlaySceneTests.cpp game/scenes/PlaySceneArrivalTests.cpp
    game/scenes/PlaySceneDepartureTests.cpp game/scenes/PlaySceneSurvivalTests.cpp
    game/scenes/PlaySceneProgressionTests.cpp game/scenes/PlaySceneChimeraTests.cpp
    game/scenes/PlaySceneArenaTests.cpp game/scenes/PlaySceneAbilitiesTests.cpp
    game/scenes/PlaySceneEncountersTests.cpp game/scenes/PlaySceneDeveloperTests.cpp)
include(UnitTests.cmake)
include(AddonTests.cmake)

target_link_libraries(tests PRIVATE gdl::engine gdl::formats gdl::game Catch2::Catch2WithMain SDL3::SDL3)
gdl_add_debug_reports(tests)
# Each mod's tests sit in tests/mods/<folder> and join the suite with the mod itself.
file(GLOB GDL_MOD_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mods/*/*.cpp")
target_sources(tests PRIVATE ${GDL_MOD_TESTS})
target_link_libraries(tests PRIVATE gdl::mods)
# Focused native gameplay/presentation checks without unrelated GPU or full-suite builds.
add_executable(gameplayregressions
    game/enemies/EnemiesTests.cpp game/critters/CombatantTests.cpp engine/world/TreeModelTests.cpp
    game/scenes/PostShopReturnTests.cpp
    game/level/LevelFixturesTests.cpp
    game/party/PowerupCompanionTests.cpp game/config/GameConfigTests.cpp
    game/shop/ShopTests.cpp game/characters/AutoSaveTests.cpp
    game/level/SecretChallengeTests.cpp game/scenes/PlaySceneChallengeTests.cpp
    game/audio/LevelSoundscapeTests.cpp game/scenes/PlaySceneAmbienceTests.cpp
    game/audio/LevelSoundscapeDepartureTests.cpp
    game/scenes/PlaySceneSwitchTests.cpp game/level/TriggerCuesTests.cpp
    engine/world/WorldAnimatorTests.cpp
    fixtures/NativeModelFixture.cpp fixtures/ReferenceObj.cpp fixtures/NativeSoundBank.cpp)
target_link_libraries(gameplayregressions PRIVATE gdl::game Catch2::Catch2WithMain)
gdl_add_debug_reports(gameplayregressions)
target_include_directories(gameplayregressions PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(gameplayregressions PRIVATE
    GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}" GDL_TEST_UNPACKED_DIR="${GDL_UNPACKED_DIR}"
    GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
gdl_apply_compiler_options(gameplayregressions)
set_target_properties(gameplayregressions PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
# Focused character-form, inventory and progression regressions with native gameplay checks.
add_executable(playerformtests game/party/PojoTests.cpp game/party/PojoVoiceTests.cpp game/characters/NameCheatsTests.cpp
    game/characters/InventoryTests.cpp game/characters/CharacterSaveTests.cpp
    game/party/PlayerFigureTests.cpp game/party/PlayerArsenalTests.cpp
    game/party/PlayerMissilesTests.cpp
    game/effects/EffectTreesTests.cpp
    game/party/PlayerAttacksTests.cpp
    game/party/PlayerAttacksBlowPathsTests.cpp
    game/party/PartyPickupsTests.cpp ${GDL_PLAY_SCENE_TESTS}
    game/characters/CharacterProfileTests.cpp
    game/characters/CharacterProfileOpeningTests.cpp
    game/party/PowerupCompanionTests.cpp fixtures/NativeModelFixture.cpp
    fixtures/ReferenceObj.cpp fixtures/NativeSoundBank.cpp)
target_link_libraries(playerformtests PRIVATE gdl::game Catch2::Catch2WithMain)
gdl_add_debug_reports(playerformtests)
target_include_directories(playerformtests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(playerformtests PRIVATE
    GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}" GDL_TEST_UNPACKED_DIR="${GDL_UNPACKED_DIR}"
    GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
gdl_apply_compiler_options(playerformtests)
set_target_properties(playerformtests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
if(GDL_ENABLE_NETPLAY)
    target_link_libraries(tests PRIVATE gdl::engine_net)
    target_sources(tests PRIVATE engine/net/SessionTransportTests.cpp game/app/OnlineRunTests.cpp
        game/netplay/NativeCampaignTransportTests.cpp)
    # Fast, asset-free native adapter and room checks, separate from GPU fixtures.
    add_executable(netplaytests engine/net/SessionTransportTests.cpp
        engine/net/ClosingTransportsTests.cpp
        engine/io/Sha256Tests.cpp game/netplay/AssetDigestTests.cpp
        game/netplay/NativeTreeCheckTests.cpp game/online/NetplayMenuTests.cpp
        game/netplay/HostedRoomTests.cpp game/netplay/OnlineSessionTests.cpp
        game/netplay/HostedRoomLateJoinTests.cpp game/netplay/HostAloneSessionTests.cpp
        game/netplay/OnlineJoinTests.cpp
        game/app/SessionNoticeObserverTests.cpp
        game/app/CommandLineTests.cpp)
    target_link_libraries(netplaytests PRIVATE gdl::game gdl::engine_net Catch2::Catch2WithMain)
    gdl_add_debug_reports(netplaytests)
    target_include_directories(netplaytests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(netplaytests PRIVATE GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
    gdl_apply_compiler_options(netplaytests)
    set_target_properties(netplaytests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
    # Focused native gameplay regressions without rebuilding unrelated test suites.
    add_executable(netplayplaytests game/netplay/OnlinePartyTests.cpp
        engine/assets/AssetScopeTests.cpp
        engine/world/WorldSceneTests.cpp
        engine/world/WorldSceneTempleTests.cpp
        engine/world/TreeModelTests.cpp
        game/rollback/ShotIdentityTests.cpp
        game/party/PlayerArsenalTests.cpp
        game/rollback/InputJournalTests.cpp
        game/audio/LevelSoundscapeDepartureTests.cpp
        game/scenes/play/PlayPartyFacadeTests.cpp
        game/party/PartyPickupsTests.cpp
        game/party/PotionEmissionTests.cpp
        game/party/PotionFlightTests.cpp
        game/enemies/OpponentPlacementsTests.cpp
        game/party/PlayerAttacksLocalRewindTests.cpp
        game/party/PlayerRuntimeLocalRewindTests.cpp
        game/enemies/LevelOpponentsLocalRewindTests.cpp
        game/enemies/OpponentLootCheckpointTests.cpp
        game/rollback/CanonicalDigestSinkTests.cpp
        game/party/PlayerCompanionLocalRewindTests.cpp
        game/party/PartyLightingTests.cpp
        game/critters/CombatantProjectilesLocalRewindTests.cpp
        game/level/ExitPortalsLocalRewindTests.cpp
        game/level/LevelTransportersLocalRewindTests.cpp
        game/level/ChestsLocalRewindTests.cpp
        game/level/LockedGatesLocalRewindTests.cpp
        game/level/BreakablesLocalRewindTests.cpp
        game/level/SafeRocksLocalRewindTests.cpp
        game/level/StaticSceneryLocalRewindTests.cpp
        game/level/RubbleLocalRewindTests.cpp
        game/level/TrapsLocalRewindTests.cpp
        game/level/FallingSceneryLocalRewindTests.cpp
        game/level/DestructibleWallsLocalRewindTests.cpp
        game/level/RotatorsLocalRewindTests.cpp
        game/level/PlacedItemsLocalRewindTests.cpp
        game/level/PreparedPickupBirthTests.cpp
        game/level/LevelFixturesLocalRewindTests.cpp
        game/level/LevelWorldLocalRewindTests.cpp
        game/camera/TowerCameraLocalRewindTests.cpp
        engine/world/WorldLocalRewindTests.cpp
        engine/world/WorldCollapsedCollisionTests.cpp
        engine/world/WorldCollisionTests.cpp
        engine/world/ParticleFieldTests.cpp
        game/level/WorldDestructionLocalRewindTests.cpp
        game/enemies/EnemyFeedbackEmissionTests.cpp
        game/level/LevelTriggersLocalRewindTests.cpp
        game/party/PartyDamageTests.cpp
        game/hud/HelpMessagesTests.cpp
        game/party/PlayerArsenalLocalRewindTests.cpp
        game/party/MoveStrikesLocalRewindTests.cpp
        game/rollback/EffectIdentityTests.cpp
        engine/world/ParticleCheckpointTests.cpp
        game/effects/EffectTreesLocalRewindTests.cpp
        game/level/WorldMotionTests.cpp
        game/party/TurboEmissionTests.cpp
        game/party/TurboEffectResourcesTests.cpp
        game/party/PlayerMissilesTests.cpp
        game/party/PlayerMissilesLocalRewindTests.cpp
        game/effects/EffectTreesPoolLocalRewindTests.cpp
        game/party/MeleeGeometryTests.cpp
        game/players/KnockbackTests.cpp
        game/enemies/EnemyAnimatorLocalRewindTests.cpp
        game/enemies/EnemiesLocalRewindTests.cpp
        engine/math/Mt19937Tests.cpp
        engine/world/AmbientDimmerTests.cpp
        game/enemies/GeneratorsLocalRewindTests.cpp
        game/enemies/EnemyMissilesLocalRewindTests.cpp
        game/enemies/PlacedEnemiesTests.cpp
        game/critters/CritterStatuesLocalRewindTests.cpp
        game/enemies/OpponentSimulationTests.cpp
        game/enemies/LevelOpponentsTests.cpp
        game/enemies/LevelOpponentsDeathTests.cpp
        game/enemies/EnemyMissilesTests.cpp
        game/enemies/GeneratorsTests.cpp
        game/players/TurboMeterTests.cpp game/players/TurboMoveTests.cpp
        game/players/MeleeSelectionTests.cpp
        engine/world/AnimationPlayerTests.cpp engine/world/WorldAnimatorTests.cpp
        game/players/PlayerAnimatorTests.cpp
        game/online/OnlineCompletionTests.cpp
        game/online/OnlineLevelEntryTests.cpp
        engine/audio/SoundPlayerTests.cpp
        game/app/OnlineRunTests.cpp game/netplay/NativeCampaignTransportTests.cpp
        game/scenes/TitleSceneTests.cpp
        game/rollback/ConsoleActionTests.cpp game/rollback/SharedConsoleWordsTests.cpp
        game/rollback/InputCommandTests.cpp
        game/rollback/InputTimelineTests.cpp game/rollback/SessionInputsTests.cpp
        game/netplay/MatchSessionTests.cpp game/netplay/ShopSyncTests.cpp game/players/CursorAimTests.cpp
        game/netplay/MatchControlTests.cpp
        game/netplay/MatchSessionMembershipTests.cpp
        game/netplay/MatchSessionDropTests.cpp
        game/party/PartyMotionTests.cpp game/party/PartyFiguresTests.cpp
        game/party/FloorRidingTests.cpp
        game/party/PlayerAttacksTests.cpp game/enemies/EnemiesTests.cpp
        fixtures/NativeModelFixture.cpp fixtures/ReferenceObj.cpp fixtures/NativeSoundBank.cpp)
    target_link_libraries(netplayplaytests PRIVATE gdl::game Catch2::Catch2WithMain)
    gdl_add_debug_reports(netplayplaytests)
    target_include_directories(netplayplaytests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(netplayplaytests PRIVATE
        GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}"
        GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
    gdl_apply_compiler_options(netplayplaytests)
    if(MSVC)
        target_link_options(netplayplaytests PRIVATE /STACK:16777216) # as the suite's, below
    endif()
    set_target_properties(netplayplaytests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
    # Actual gameplay, independent-process determinism observations; no replicas.
    find_package(lz4 CONFIG REQUIRED)
    set(GDL_STAGE_PROBE
        game/rollback/ProbeOptionsBuilder.cpp
        game/rollback/ProbeWorkloadFactory.cpp
        game/rollback/StageOpeningJsonAdapter.cpp
        game/rollback/StageChainProbeBuilder.cpp
        game/rollback/StageFollowerFacade.cpp
        game/rollback/LoadTimingCommand.cpp)
    add_executable(nativeprobe game/rollback/NativeSimulationProbe.cpp game/rollback/NativeProbeLink.cpp
        ${GDL_STAGE_PROBE})
    target_link_libraries(nativeprobe PRIVATE gdl::game gdl::mods gdl::engine_net lz4::lz4)
    if(MSVC)
        target_link_options(nativeprobe PRIVATE /STACK:16777216)
    endif()
    target_include_directories(nativeprobe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(nativeprobe PRIVATE
        GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}" GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
    gdl_apply_compiler_options(nativeprobe)
    set_target_properties(nativeprobe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
    target_sources(netplayplaytests PRIVATE game/level/SimulationSeedTests.cpp
        game/menu/PauseInvitationTests.cpp
        game/audio/SceneSoundEventsTests.cpp
        game/party/PlayerNativeStateTests.cpp
        game/enemies/EnemiesDeathTests.cpp
        game/scenes/NativePresentationReadinessTests.cpp
        game/rollback/HintInputCommandTests.cpp game/rollback/NativeHintInputTests.cpp
        game/rollback/ShopOrderCommandTests.cpp game/rollback/NativeShopOrderTests.cpp
        game/netplay/NativeAgreementSceneTests.cpp
        game/netplay/NativeAgreementTests.cpp
        game/netplay/OnlineNativeBootstrapTests.cpp game/online/NativeOnlinePlayTests.cpp
        game/online/StageOpeningBuilderTests.cpp
        game/online/StageOpeningProfileTests.cpp
        game/online/StageFollowerTests.cpp
        game/online/NativeCullTests.cpp
        game/scenes/PlaySceneAdmissionTests.cpp
        game/online/NativeStageJoinTests.cpp
        game/online/TravelOpeningTests.cpp
        game/online/NativeRollbackFollowerTests.cpp
        game/rollback/RollbackFollowerTests.cpp
        game/online/NativeHostAloneTests.cpp
        game/online/SecretReturnCommandTests.cpp
        game/online/StageFollowerSecretTests.cpp
        ${GDL_STAGE_PROBE}
        game/rollback/ProbeOptionsBuilderTests.cpp
        game/rollback/ProbeWorkloadFactoryTests.cpp
        game/rollback/StageOpeningJsonAdapterTests.cpp
        game/rollback/StageChainProbeBuilderTests.cpp
        game/rollback/StageFollowerFacadeTests.cpp
        game/rollback/LoadTimingCommandTests.cpp
        game/online/NativeOnlinePlaySecretTests.cpp
        game/online/NativeOnlineInputTests.cpp
        game/online/ExpansionRollbackTests.cpp
        game/online/NativeOnlineTravelTests.cpp
        game/online/TowerShopTests.cpp game/online/TowerShopSavePointTests.cpp
        game/app/NativeOnlineIdentityTests.cpp game/app/NumericWitnessTests.cpp
        game/rollback/SimulationObservationTests.cpp game/scenes/PlaySceneSimulationCameraTests.cpp
        game/rollback/LockstepInputsTests.cpp game/rollback/LockstepInputs.cpp game/rollback/MatchLockstepTests.cpp
        game/rollback/MatchJournalTests.cpp
        game/online/NativeRollbackLifecycleTests.cpp game/online/NativePlaySetupTests.cpp
        game/audio/SpeechTimingTests.cpp)
    add_executable(simulationtests game/level/SimulationSeedTests.cpp
        engine/io/NativeStateDigestTests.cpp
        engine/io/Sha256Tests.cpp game/rollback/CanonicalDigestSinkTests.cpp
        engine/world/WorldCollisionTests.cpp engine/world/WorldAnimatorTests.cpp
        engine/world/WorldSceneTests.cpp
        engine/world/WorldSceneTempleTests.cpp
        game/party/PlayerNativeStateTests.cpp
        game/enemies/EnemyMissilesNativeDigestTests.cpp
        game/critters/CombatantProjectilesNativeDigestTests.cpp
        game/level/LevelTriggersNativeDigestTests.cpp
        game/level/SecretChallengeNativeDigestTests.cpp
        game/level/NativeStateResourcesTests.cpp
        engine/assets/MessageTableTests.cpp
        engine/assets/BitmapFontTests.cpp
        engine/ui/TextPainterTests.cpp
        game/enemies/GeneratorNativeDigestTests.cpp
        game/enemies/EnemiesNativeDigestTests.cpp
        game/critters/CombatantNativeDigestTests.cpp
        game/enemies/PlacedEnemiesNativeDigestTests.cpp
        game/enemies/OpponentOwnersNativeDigestTests.cpp
        game/critters/CritterStatuesNativeDigestTests.cpp
        game/camera/CameraMeterNativeDigestTests.cpp
        game/effects/EffectTreesNativeDigestTests.cpp
        game/party/PlayerAttackNativeDigestTests.cpp
        game/party/PlayerFigureNativeDigestTests.cpp
        game/level/LevelWorldNativeDigestTests.cpp
        game/level/LevelFixturesNativeDigestTests.cpp
        game/audio/SceneAudioNativeDigestTests.cpp
        game/scenes/SceneTravelNativeDigestTests.cpp
        game/hud/SceneHudNativeDigestTests.cpp
        game/scenes/PlaySceneNativeStateDigestTests.cpp
        game/enemies/EnemiesDeathTests.cpp game/enemies/EnemyAnimatorTests.cpp
        game/enemies/LevelOpponentsDeathTests.cpp
        engine/world/AnimationPlayerTests.cpp
        game/scenes/PlaySceneLocalRewindTests.cpp
        game/scenes/PlaySceneConsoleTests.cpp
        game/scenes/PlaySceneCommandPlaybackTests.cpp
        game/scenes/ConsoleStageFacadeTests.cpp
        game/scenes/PlaySceneOutputTests.cpp
        game/rollback/SimulationObserverBossTests.cpp
        game/rollback/NativeRollbackSceneTests.cpp
        game/online/NativeRollbackDriverTests.cpp
        game/scenes/PlaySceneControlEqualityTests.cpp
        game/audio/SceneSoundEventsTests.cpp
        game/level/TriggerCuesTests.cpp
        game/party/PlayerAttacksLocalRewindTests.cpp
        game/party/MoveStrikesLocalRewindTests.cpp
        game/enemies/LevelOpponentsLocalRewindTests.cpp
        game/enemies/EnemyMissilesLocalRewindTests.cpp
        game/enemies/PlacedEnemiesTests.cpp
        game/critters/CritterStatuesLocalRewindTests.cpp
        game/hud/BossMeterTests.cpp
        game/level/ExitPortalsLocalRewindTests.cpp
        game/level/LevelTransportersLocalRewindTests.cpp
        game/party/PortalDepartureTests.cpp
        game/tower/LevelArrivalPresentationTests.cpp
        game/tower/SumnerFigureTests.cpp
        game/hud/PartyHudTests.cpp
        game/hud/ChallengeHudTests.cpp
        game/hud/LevelMessagesTests.cpp
        game/tower/SumnerVisitTests.cpp
        game/widgets/ScrollBoxTests.cpp
        game/tower/HintMenuTests.cpp
        game/widgets/BurnDialogueScrollTests.cpp
        game/tower/SumnerHintsTests.cpp
        game/tower/TowerPromotionTests.cpp
        game/bosses/BossVictoryPresentationTests.cpp
        game/bosses/LegendPresentationTests.cpp
        engine/world/WorldLocalRewindTests.cpp
        game/level/PlacedItemsLocalRewindTests.cpp game/level/PlacedItemsTests.cpp
        game/level/SafeRocksLocalRewindTests.cpp game/level/RubbleLocalRewindTests.cpp
        game/level/LevelTriggersLocalRewindTests.cpp
        game/level/LevelWorldLocalRewindTests.cpp game/level/LevelFixturesLocalRewindTests.cpp
        game/level/FallingSceneryLocalRewindTests.cpp game/level/DestructibleWallsLocalRewindTests.cpp
        game/level/WorldDestructionLocalRewindTests.cpp game/level/SkorneArenaTests.cpp
        game/enemies/GeneratorsTests.cpp game/enemies/GeneratorsLocalRewindTests.cpp
        game/critters/CombatantLocalRewindTests.cpp
        game/critters/CrittersLocalRewindTests.cpp
        game/bosses/BossLocalRewindTests.cpp
        engine/world/TreePoseTests.cpp
        engine/world/ParticleLocalRewindTests.cpp engine/world/ParticleSystemTests.cpp
        game/effects/EffectTreesLocalRewindTests.cpp game/effects/EffectTreesTests.cpp
        game/level/ItemFigureLocalRewindTests.cpp
        game/level/ChestsLocalRewindTests.cpp game/level/LockedGatesLocalRewindTests.cpp
        game/level/BreakablesLocalRewindTests.cpp game/level/TrapsLocalRewindTests.cpp
        game/level/StaticSceneryLocalRewindTests.cpp
        game/level/RotatorsLocalRewindTests.cpp
        game/effects/EffectTreesPoolLocalRewindTests.cpp
        game/party/PlayerMissilesTests.cpp game/party/PlayerMissilesLocalRewindTests.cpp
        game/critters/CombatantProjectilesTests.cpp game/critters/CombatantProjectilesLocalRewindTests.cpp
        game/tower/TowerRelicsTests.cpp
        game/camera/TowerCameraTests.cpp game/camera/TowerCameraLocalRewindTests.cpp
        game/party/PowerupCompanionTests.cpp game/party/PlayerFamiliarTests.cpp
        game/rollback/LocalStateHistoryTests.cpp
        game/rollback/LocalOwnerContractTests.cpp
        game/netplay/RollbackExchangeTests.cpp
        game/audio/NativeSoundIdentityTests.cpp game/scenes/PlaySceneSoundIdentityTests.cpp
        game/rollback/RollbackInputsTests.cpp
        game/rollback/FrameEventLedgerTests.cpp
        game/party/PlayerLocalRewindTests.cpp
        game/party/PlayerSimulationEqualityTests.cpp
        game/party/PlayerRuntimeLocalRewindTests.cpp
        game/party/PlayerCompanionLocalRewindTests.cpp game/party/PlayerFigureTests.cpp
        game/party/PartyMotionTests.cpp game/party/PartyFiguresTests.cpp
        game/rollback/NativeProbeTimingTests.cpp
        ${GDL_STAGE_PROBE}
        game/rollback/ProbeOptionsBuilderTests.cpp
        game/rollback/ProbeWorkloadFactoryTests.cpp
        game/rollback/StageOpeningJsonAdapterTests.cpp
        game/rollback/StageChainProbeBuilderTests.cpp
        game/rollback/StageFollowerFacadeTests.cpp
        game/rollback/LoadTimingCommandTests.cpp
        game/enemies/EnemiesLocalRewindTests.cpp engine/world/TextureAnimatorTests.cpp
        game/scenes/NativePresentationReadinessTests.cpp
        engine/app/ApplicationTimingTests.cpp
        game/rollback/ConsoleActionTests.cpp game/rollback/SharedConsoleWordsTests.cpp
        game/rollback/InputCommandTests.cpp
        game/rollback/HintInputCommandTests.cpp game/rollback/NativeHintInputTests.cpp
        game/rollback/ShopOrderCommandTests.cpp game/rollback/NativeShopOrderTests.cpp
        game/netplay/NativeAgreementSceneTests.cpp
        game/netplay/NativeAgreementTests.cpp
        game/netplay/OnlineSessionTests.cpp game/netplay/OnlineNativeBootstrapTests.cpp
        game/online/NativeOnlinePlayTests.cpp
        game/online/StageOpeningBuilderTests.cpp
        game/online/StageOpeningProfileTests.cpp
        game/online/StageFollowerTests.cpp
        game/online/NativeCullTests.cpp
        game/scenes/PlaySceneAdmissionTests.cpp
        game/online/NativeStageJoinTests.cpp
        game/online/TravelOpeningTests.cpp
        game/online/NativeRollbackFollowerTests.cpp
        game/rollback/RollbackFollowerTests.cpp
        game/online/NativeHostAloneTests.cpp
        game/online/SecretReturnCommandTests.cpp
        game/online/StageFollowerSecretTests.cpp
        game/online/NativeOnlinePlaySecretTests.cpp
        game/online/NativeOnlineInputTests.cpp
        game/online/ExpansionRollbackTests.cpp
        game/online/NativeOnlineTravelTests.cpp game/online/TowerShopTests.cpp
        game/online/TowerShopSavePointTests.cpp
        game/app/OnlineRunTests.cpp
        game/netplay/NativeCampaignTransportTests.cpp
        game/netplay/OnlinePartyTests.cpp
        game/app/NativeOnlineIdentityTests.cpp game/app/NumericWitnessTests.cpp engine/assets/StringTableTests.cpp
        game/rollback/SimulationObservationTests.cpp game/scenes/PlaySceneSimulationCameraTests.cpp
        game/rollback/LockstepInputsTests.cpp game/rollback/LockstepInputs.cpp game/rollback/MatchLockstepTests.cpp
        game/rollback/MatchJournalTests.cpp
        game/netplay/MatchSessionTests.cpp game/netplay/ShopSyncTests.cpp game/shop/ShopTests.cpp
        game/netplay/MatchControlTests.cpp
        game/netplay/MatchSessionMembershipTests.cpp
        game/netplay/MatchSessionDropTests.cpp
        game/scenes/AfterLevelDrawPinTests.cpp
    game/scenes/AfterLevelLiveScreenTests.cpp
    game/scenes/AfterLevelLookTests.cpp
    game/scenes/AfterLevelSceneTests.cpp
        game/online/NativeRollbackLifecycleTests.cpp game/online/NativePlaySetupTests.cpp
        game/audio/SpeechTimingTests.cpp
        game/audio/VoiceQueueTests.cpp game/audio/LevelSoundscapeTests.cpp
        game/audio/LevelSoundscapeDepartureTests.cpp
        game/bosses/BossSequenceTests.cpp fixtures/NativeSoundBank.cpp fixtures/NativeModelFixture.cpp
        fixtures/ReferenceObj.cpp game/party/PlayerAttacksTests.cpp game/party/PartyPickupsTests.cpp
        ${GDL_PLAY_SCENE_TESTS} engine/math/Mt19937Tests.cpp)
    target_link_libraries(simulationtests PRIVATE gdl::game Catch2::Catch2WithMain)
    gdl_add_debug_reports(simulationtests)
    target_include_directories(simulationtests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(simulationtests PRIVATE
        GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}" GDL_TEST_UNPACKED_DIR="${GDL_UNPACKED_DIR}"
        GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")
    gdl_apply_compiler_options(simulationtests)
    if(MSVC)
        target_link_options(simulationtests PRIVATE /STACK:16777216) # as the suite's, below
    endif()
    set_target_properties(simulationtests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
endif()
target_sources(tests PRIVATE engine/io/Sha256Tests.cpp game/netplay/AssetDigestTests.cpp
    game/netplay/NativeTreeCheckTests.cpp
    game/scenes/PlaySceneLocalRewindTests.cpp
    game/scenes/PlaySceneConsoleTests.cpp
    game/scenes/PlaySceneCommandPlaybackTests.cpp
    game/scenes/ConsoleStageFacadeTests.cpp
    game/scenes/PlaySceneOutputTests.cpp
    game/rollback/SimulationObserverBossTests.cpp
    game/rollback/NativeRollbackSceneTests.cpp
    game/online/NativeRollbackDriverTests.cpp
    game/scenes/PlaySceneControlEqualityTests.cpp
    game/audio/SceneSoundEventsTests.cpp
    game/scenes/NativePresentationReadinessTests.cpp
    game/rollback/HintInputCommandTests.cpp game/rollback/NativeHintInputTests.cpp
    game/rollback/ShopOrderCommandTests.cpp game/rollback/NativeShopOrderTests.cpp
    game/online/NetplayMenuTests.cpp
    game/level/SimulationSeedTests.cpp game/rollback/SimulationObservationTests.cpp
    game/scenes/PlaySceneSimulationCameraTests.cpp game/online/NativePlaySetupTests.cpp
    game/online/NativeRollbackLifecycleTests.cpp game/rollback/LockstepInputsTests.cpp game/rollback/LockstepInputs.cpp
    game/netplay/NativeAgreementSceneTests.cpp
    game/rollback/MatchLockstepTests.cpp game/netplay/NativeAgreementTests.cpp
    game/rollback/MatchJournalTests.cpp
    game/netplay/OnlineNativeBootstrapTests.cpp game/online/NativeOnlinePlayTests.cpp
    game/online/StageOpeningBuilderTests.cpp
    game/online/StageOpeningProfileTests.cpp
    game/online/StageFollowerTests.cpp
    game/online/NativeCullTests.cpp
    game/scenes/PlaySceneAdmissionTests.cpp
    game/online/NativeStageJoinTests.cpp
    game/online/TravelOpeningTests.cpp
    game/online/NativeRollbackFollowerTests.cpp
    game/rollback/RollbackFollowerTests.cpp
    game/online/NativeHostAloneTests.cpp
    game/online/SecretReturnCommandTests.cpp
    game/online/StageFollowerSecretTests.cpp
    game/online/NativeOnlinePlaySecretTests.cpp
    game/online/NativeOnlineInputTests.cpp
    game/online/ExpansionRollbackTests.cpp
    game/online/NativeOnlineTravelTests.cpp
    game/online/TowerShopTests.cpp game/online/TowerShopSavePointTests.cpp
    game/app/NativeOnlineIdentityTests.cpp game/app/NumericWitnessTests.cpp game/audio/SpeechTimingTests.cpp)
target_link_libraries(tests PRIVATE Vulkan::Headers volk::volk GPUOpen::VulkanMemoryAllocator)
target_link_libraries(tests PRIVATE gdl::expansion_formats gdl::expansion_audio)
target_sources(tests PRIVATE
    expansions/ExpansionIsolationTests.cpp
    expansions/shared/app/LegendsConsoleWordsTests.cpp
    expansions/shared/app/LegendsCoinRoomMementoTests.cpp
    expansions/shared/app/LegendsCompletionTests.cpp
    expansions/shared/app/LegendsGatewaysTests.cpp
    expansions/shared/app/LegendsHudStylesTests.cpp
    expansions/shared/app/LegendsSoundtracksTests.cpp
    expansions/shared/app/LegendsTitleBackdropsTests.cpp
    expansions/shared/app/LegendsWorldMusicTests.cpp
    expansions/shared/app/LegendsTravelTests.cpp
    expansions/shared/audio/RestoredSpeechTests.cpp
    expansions/n64/audio/LegendsAnnouncementsTests.cpp
    expansions/n64/audio/LegendsAnnouncementIntegrationTests.cpp
    expansions/n64/audio/MortBankTests.cpp)
if(GDL_LEGENDS_AUDIO)
    target_sources(tests PRIVATE
        expansions/n64/audio/N64LegendsStreamTests.cpp
        expansions/n64/audio/N64SongTimingTests.cpp
        expansions/n64/audio/N64LegendsEffectsTests.cpp
        expansions/n64/audio/LegendsSoundsTests.cpp
        expansions/n64/audio/LegendsSpeechTests.cpp
        expansions/n64/shop/LegendsN64ShopSoundsTests.cpp
        expansions/n64/scenes/LegendsMotionSoundsTests.cpp)
    target_link_libraries(tests PRIVATE gdl::legends_audio_native)
    gdl_configure_legends_audio_source(expansions/n64/audio/N64LegendsEffectsTests.cpp)
    gdl_configure_legends_audio_source(expansions/n64/audio/N64SongTimingTests.cpp)
    # Sequence timing is independent of gameplay and installed game assets.
    add_executable(legends_song_timing_tests expansions/n64/audio/N64SongTimingTests.cpp)
    target_link_libraries(legends_song_timing_tests PRIVATE
        Catch2::Catch2WithMain gdl::legends_audio_native)
    gdl_add_debug_reports(legends_song_timing_tests)
    gdl_apply_compiler_options(legends_song_timing_tests)
    set_target_properties(legends_song_timing_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>" FOLDER "tests")
    add_test(NAME legends_song_timing COMMAND legends_song_timing_tests)
    add_dependencies(tests legends_song_timing_tests)
else()
    target_sources(tests PRIVATE expansions/n64/audio/N64LegendsDisabledTests.cpp)
endif()
target_include_directories(tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(tests PRIVATE
    VK_NO_PROTOTYPES
    GDL_TEST_ASSET_DIR="${GDL_ASSET_DIR}"
    GDL_TEST_UNPACKED_DIR="${GDL_UNPACKED_DIR}"
    GDL_TEST_DATA_DIR="${GDL_DATA_DIR}")

gdl_apply_compiler_options(tests)
# The enemy pool is tens of kilobytes a copy and the rewind tests hold many: MSVC's
# megabyte of stack is not enough, where the other platforms' eight is.
if(MSVC)
    target_link_options(tests PRIVATE /STACK:16777216)
endif()

# Shares bin/ with the game so the compiled shaders and dependency DLLs are found.
set_target_properties(tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
# The program the process tests start apart from themselves, built with them in every
# configuration, netplay or not; the tests are told where it is.
add_executable(processprobe engine/platform/ProcessProbe.cpp)
target_link_libraries(processprobe PRIVATE gdl::engine_base)
gdl_add_debug_reports(processprobe)
gdl_apply_compiler_options(processprobe)
set_target_properties(processprobe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
target_compile_definitions(tests PRIVATE GDL_PROCESS_PROBE="$<TARGET_FILE:processprobe>")
add_executable(hardeningprobe engine/io/checked/CheckedLibraryProbe.cpp)
target_include_directories(hardeningprobe PRIVATE "${PROJECT_SOURCE_DIR}/src")
gdl_add_debug_reports(hardeningprobe)
gdl_apply_compiler_options(hardeningprobe)
gdl_harden_target(hardeningprobe)
set_target_properties(hardeningprobe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
target_compile_definitions(tests PRIVATE GDL_HARDENING_PROBE="$<TARGET_FILE:hardeningprobe>")
add_library(addonfixtures STATIC ${GDL_ADDON_FIXTURES})
target_link_libraries(addonfixtures
    PUBLIC gdl::engine_addons gdl::engine_base
    PRIVATE Catch2::Catch2)
target_include_directories(addonfixtures PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gdl_apply_compiler_options(addonfixtures)
gdl_harden_target(addonfixtures)
set_target_properties(addonfixtures PROPERTIES FOLDER "tests")
target_link_libraries(tests PRIVATE addonfixtures)
add_executable(addonstoreprobe engine/platform/AddonStoreProbe.cpp)
target_link_libraries(addonstoreprobe PRIVATE gdl::engine_base)
target_include_directories(addonstoreprobe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gdl_add_debug_reports(addonstoreprobe)
gdl_apply_compiler_options(addonstoreprobe)
gdl_use_utf8_code_page(addonstoreprobe)
set_target_properties(addonstoreprobe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
add_library(addonstorefixtures STATIC ${GDL_ADDON_STORE_FIXTURES})
target_link_libraries(addonstorefixtures
    PUBLIC addonfixtures gdl::game_addon_play gdl::game_addon_verbs
    PRIVATE nlohmann_json::nlohmann_json Catch2::Catch2)
target_include_directories(addonstorefixtures PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(addonstorefixtures PRIVATE GDL_STORE_PROBE="$<TARGET_FILE:addonstoreprobe>")
gdl_apply_compiler_options(addonstorefixtures)
set_target_properties(addonstorefixtures PROPERTIES FOLDER "tests")
target_link_libraries(tests PRIVATE addonstorefixtures)
add_executable(addonreadertests ${GDL_ADDON_READER_TESTS})
target_link_libraries(addonreadertests PRIVATE
    addonfixtures gdl::game_addon_catalog gdl::engine_addons gdl::engine_addon_lane
    gdl::engine_checked_io gdl::engine_base Catch2::Catch2WithMain)
target_include_directories(addonreadertests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gdl_add_debug_reports(addonreadertests)
gdl_apply_compiler_options(addonreadertests)
gdl_harden_target(addonreadertests)
set_target_properties(addonreadertests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
add_executable(addonstoretests ${GDL_ADDON_STORE_TESTS})
target_link_libraries(addonstoretests PRIVATE
    addonstorefixtures gdl::game_addon_page gdl::game_addon_play gdl::game_addon_verbs
    gdl::engine_addons gdl::engine_base
    nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
target_include_directories(addonstoretests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gdl_add_debug_reports(addonstoretests)
gdl_apply_compiler_options(addonstoretests)
set_target_properties(addonstoretests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    FOLDER "tests")
add_dependencies(addonstoretests addonstoreprobe)
add_dependencies(tests
    addonreadertests
    addonstoreprobe
    addonstoretests
    expansion_audio_tests
    gauntlet
    gauntlet_shaders
    hardeningprobe
    processprobe)

# Unit tests are discovered individually; the GPU integration tests run as one
# CTest entry labelled "gpu" so machines without a display can skip them
# with `ctest -LE gpu`. Tests tagged [assets] skip themselves when the game
# data is not installed.
set(GDL_TEST_DISCOVERY_FILTER "~[gpu]" CACHE STRING
    "Catch2 discovery filter of [tag] and ~[tag] patterns only (public release runners exclude private asset tests)")
# Cases tagged [serial] hold real network peers or audio playback to wall-clock deadlines
# that a machine loaded by `ctest -j` can make them miss, so ctest runs each one alone.
include(GdlTestDiscovery)
gdl_test_discovery_specs("${GDL_TEST_DISCOVERY_FILTER}" gdl_parallel_tests gdl_serial_tests)
catch_discover_tests(tests TEST_SPEC "${gdl_parallel_tests}" TEST_PREFIX "unit.")
catch_discover_tests(tests TEST_SPEC "${gdl_serial_tests}" TEST_PREFIX "unit."
    PROPERTIES RUN_SERIAL TRUE)
catch_discover_tests(addonreadertests TEST_SPEC "${gdl_parallel_tests}" TEST_PREFIX "reader.")
catch_discover_tests(addonstoretests TEST_SPEC "${gdl_parallel_tests}" TEST_PREFIX "store.")
add_test(NAME gpu.integration COMMAND tests "[gpu]")
set_tests_properties(gpu.integration PROPERTIES LABELS gpu)
