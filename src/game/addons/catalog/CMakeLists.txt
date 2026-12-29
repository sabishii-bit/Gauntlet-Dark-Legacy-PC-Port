add_library(game_addon_catalog STATIC
    AddonKindCatalogFactory.h
    AddonKindCatalogFactory.cpp
    KnownWordFlyweight.h
    PaletteKindRow.h
    RoomPresetCheckStrategy.h
    RoomPresetCheckStrategy.cpp)
add_library(gdl::game_addon_catalog ALIAS game_addon_catalog)
target_link_libraries(game_addon_catalog PUBLIC gdl::engine_addon_reader)
gdl_apply_compiler_options(game_addon_catalog)
set_target_properties(game_addon_catalog PROPERTIES FOLDER "game")
