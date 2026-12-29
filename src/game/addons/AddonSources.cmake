set(GDL_ADDON_SOURCES
    addons/AddonVerbFlyweight.cpp
    addons/AddonVerbRequestBuilder.cpp
    addons/FindingLineBuilder.cpp)
target_sources(game PRIVATE ${GDL_ADDON_SOURCES})
