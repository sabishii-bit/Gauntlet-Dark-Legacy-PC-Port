set(GDL_ADDON_SOURCES
    addons/AddonVerbFlyweight.cpp
    addons/AddonVerbRequestBuilder.cpp)
target_sources(game PRIVATE ${GDL_ADDON_SOURCES})
