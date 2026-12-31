add_library(game_addon_play STATIC
    ActingStageRuleChain.h
    ActingStageRuleChain.cpp
    AddonPlayFacade.h
    AddonPlayFacade.cpp
    AddonPlayMediator.h
    AddonPlaySet.h
    AddonPlaySetBuilder.h
    AddonPlaySetBuilder.cpp
    ArrivalLimits.h
    ArrivalScheduleIterator.h
    ArrivalScheduleIterator.cpp
    LanePacingStrategy.h
    LanePacingStrategy.cpp
    PaletteLineBuilder.h
    PaletteLineBuilder.cpp
    PaletteWarmCommand.h
    PaletteWarmCommand.cpp
    PaletteWarmStrategy.h
    PlacementLine.h
    PlacementLineTextBuilder.h
    PlacementLineTextBuilder.cpp
    PlacementPoseAdapter.h
    PlacementPoseAdapter.cpp
    PlacementReport.h
    PlayFinding.h
    PlaySetVerdict.h
    PlayTicksAdapter.h
    PlayTicksAdapter.cpp
    PlayableAddonBuilder.h
    PlayableAddonBuilder.cpp
    RoomPresetBuilder.h
    RoomPresetBuilder.cpp
    RoomPresetSetBuilder.h
    RoomPresetSetBuilder.cpp
    RoomPresetValues.h
    RunFindingObserver.h
    RunFindingObserver.cpp
    StagePaletteBuilder.h
    StagePaletteBuilder.cpp
    StageScheduleBuilder.h
    StageScheduleBuilder.cpp
    StageSetRuleChain.h
    StageSetRuleChain.cpp)
add_library(gdl::game_addon_play ALIAS game_addon_play)
target_link_libraries(game_addon_play
    PUBLIC gdl::engine_addon_lane gdl::engine_addon_store gdl::game_addon_catalog
        gdl::game_addon_verbs gdl::engine_base)
gdl_apply_compiler_options(game_addon_play)
set_target_properties(game_addon_play PROPERTIES FOLDER "game")
