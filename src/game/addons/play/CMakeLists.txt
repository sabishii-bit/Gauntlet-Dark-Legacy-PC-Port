add_library(game_addon_play STATIC
    PlacementLine.h
    PlacementLineTextBuilder.h
    PlacementLineTextBuilder.cpp
    PlacementPoseAdapter.h
    PlacementPoseAdapter.cpp)
add_library(gdl::game_addon_play ALIAS game_addon_play)
target_link_libraries(game_addon_play
    PUBLIC gdl::engine_addon_lane gdl::engine_addon_store gdl::game_addon_catalog gdl::engine_base)
gdl_apply_compiler_options(game_addon_play)
set_target_properties(game_addon_play PROPERTIES FOLDER "game")
