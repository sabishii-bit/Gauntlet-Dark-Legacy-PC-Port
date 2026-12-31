add_subdirectory(catalog)
add_subdirectory(play)

find_package(nlohmann_json CONFIG REQUIRED)

add_library(game_addon_verbs STATIC
    AddonCheckCommand.h
    AddonCheckCommand.cpp
    AddonPackCommand.h
    AddonPackCommand.cpp
    AddonRunCommand.h
    AddonRunCommand.cpp
    AddonStoreProxy.h
    AddonStoreProxy.cpp
    AddonVerbCommand.h
    AddonVerbFacade.h
    AddonVerbFacade.cpp
    AddonVerbFactory.h
    AddonVerbFactory.cpp
    AddonVerbFlyweight.h
    AddonVerbFlyweight.cpp
    AddonVerbRequest.h
    AddonVerbRequestBuilder.h
    AddonVerbRequestBuilder.cpp
    FindingLineBuilder.h
    FindingLineBuilder.cpp
    GameIntakeFacade.h
    GameIntakeFacade.cpp
    GameVersionAdapter.h
    GameVersionAdapter.cpp
    OutputPlaceRuleChain.h
    OutputPlaceRuleChain.cpp
    PipeSignalMemento.h
    PipeSignalMemento.cpp
    RoomPresetClashStrategy.h
    RoomPresetClashStrategy.cpp
    RunnableAddon.h
    SourceOverwriteRuleChain.h
    SourceOverwriteRuleChain.cpp
    StoreFindingAdapter.h
    StoreFindingAdapter.cpp
    StoredLabelsBuilder.h
    StoredLabelsBuilder.cpp
    VerbReportBuilder.h
    VerbReportBuilder.cpp)
add_library(gdl::game_addon_verbs ALIAS game_addon_verbs)
target_link_libraries(game_addon_verbs
    PUBLIC gdl::engine_addon_store gdl::engine_addons gdl::game_addon_catalog
    PRIVATE nlohmann_json::nlohmann_json)
gdl_apply_compiler_options(game_addon_verbs)
set_target_properties(game_addon_verbs PROPERTIES FOLDER "game")
