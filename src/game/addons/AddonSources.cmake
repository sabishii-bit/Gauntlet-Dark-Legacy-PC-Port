set(GDL_ADDON_SOURCES
    addons/AddonVerbFacade.cpp
    addons/AddonVerbFlyweight.cpp
    addons/AddonVerbRequestBuilder.cpp
    addons/FindingLineBuilder.cpp
    addons/VerbReportBuilder.cpp)
target_sources(game PRIVATE ${GDL_ADDON_SOURCES})
