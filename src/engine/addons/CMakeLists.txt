add_subdirectory(lane)
add_subdirectory(package)

add_library(engine_addons STATIC
    AddonCodeFlyweight.h
    AddonCodeFlyweight.cpp
    EscapedText.h
    FileNameTextAdapter.h
    FileNameTextAdapter.cpp
    Finding.h
    FindingListBuilder.h
    FindingListBuilder.cpp
    FindingPlaceAdapter.h
    FindingPlaceAdapter.cpp
    PackageFileAdapter.h
    PackageFileAdapter.cpp
    PackageIdTextAdapter.h
    PackageIdTextAdapter.cpp
    PackageMemoryAdapter.h
    PackageMemoryAdapter.cpp
    SettingValueRuleChain.h
    SettingValueRuleChain.cpp
    packing/CanonicalJsonBuilder.h
    packing/CanonicalJsonBuilder.cpp
    packing/DefinitionTextBuilder.h
    packing/DefinitionTextBuilder.cpp
    packing/FolderCheckFacade.h
    packing/FolderCheckFacade.cpp
    packing/FolderPackFacade.h
    packing/FolderPackFacade.cpp
    packing/ManifestTextBuilder.h
    packing/ManifestTextBuilder.cpp
    packing/PackageImageBuilder.h
    packing/PackageImageBuilder.cpp
    packing/PartSourceRuleChain.h
    packing/PartSourceRuleChain.cpp
    packing/ProjectDefinitionFacade.h
    packing/ProjectDefinitionFacade.cpp
    packing/ProjectFolderIterator.h
    packing/ProjectFolderIterator.cpp
    packing/ProjectSourceAdapter.h
    packing/ProjectSourceAdapter.cpp)
add_library(gdl::engine_addons ALIAS engine_addons)
target_link_libraries(engine_addons PUBLIC gdl::engine_addon_reader gdl::engine_base)
gdl_apply_compiler_options(engine_addons)
set_target_properties(engine_addons PROPERTIES FOLDER "engine")
add_subdirectory(store)
