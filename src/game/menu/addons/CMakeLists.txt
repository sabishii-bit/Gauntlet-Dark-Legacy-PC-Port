add_library(game_addon_page STATIC
    AddonPageContent.h
    AddonPageContentProxy.h
    AddonPageContentProxy.cpp
    AddonPageEntryStrategy.h
    AddonPageEntryStrategy.cpp
    AddonPageLayout.h
    AddonPageLimits.h
    AddonPageRowBuilder.h
    AddonPageRowBuilder.cpp
    AddonPageWindowIterator.h
    AddonPageWindowIterator.cpp
    AddonPageWordFlyweight.h
    AddonPageWordFlyweight.cpp)
add_library(gdl::game_addon_page ALIAS game_addon_page)
target_link_libraries(game_addon_page
    PUBLIC gdl::engine_addon_store gdl::engine_addons gdl::engine_base)
gdl_apply_compiler_options(game_addon_page)
set_target_properties(game_addon_page PROPERTIES FOLDER "game")
