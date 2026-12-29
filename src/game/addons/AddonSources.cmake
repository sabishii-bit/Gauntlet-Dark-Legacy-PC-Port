set(GDL_ADDON_SOURCES
    addons/AddonCheckCommand.cpp
    addons/AddonPackCommand.cpp
    addons/AddonRunCommand.cpp
    addons/AddonVerbFacade.cpp
    addons/AddonVerbFlyweight.cpp
    addons/AddonVerbRequestBuilder.cpp
    addons/FindingLineBuilder.cpp
    addons/GameIntakeFacade.cpp
    addons/SourceOverwriteRuleChain.cpp
    addons/VerbReportBuilder.cpp)
target_sources(game PRIVATE ${GDL_ADDON_SOURCES})
