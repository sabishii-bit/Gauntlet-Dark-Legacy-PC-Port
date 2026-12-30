add_library(engine_addon_store STATIC
    DurablePublishCommand.h
    DurablePublishCommand.cpp
    EnableConflictStrategy.h
    FolderRuleChain.h
    FolderRuleChain.cpp
    IndexLoadChain.h
    IndexLoadChain.cpp
    IndexPublishCommand.h
    IndexPublishCommand.cpp
    IndexShapeVisitor.h
    IndexShapeVisitor.cpp
    MountPlanBuilder.h
    MountPlanBuilder.cpp
    PackageJudge.h
    PackagePartImageAdapter.h
    PackagePartImageAdapter.cpp
    PackagePartProxy.h
    PackagePartProxy.cpp
    PlatformStoreFileSystemAdapter.h
    PlatformStoreFileSystemAdapter.cpp
    RefusalRetryStrategy.h
    RefusalRetryStrategy.cpp
    SettingInheritanceBuilder.h
    SettingInheritanceBuilder.cpp
    StoreClock.h
    StoreEntryWordAdapter.h
    StoreEntryWordAdapter.cpp
    StoreFileSystem.h
    StoreFolderFacade.h
    StoreFolderFacade.cpp
    StoreFolderIterator.h
    StoreFolderIterator.cpp
    StoreIndexMemento.h
    StoreIndexMemento.cpp
    StoreIndexReadBuilder.h
    StoreIndexReadBuilder.cpp
    StoreIndexTextBuilder.h
    StoreIndexTextBuilder.cpp
    StoreLimits.h
    StoreLockProxy.h
    StoreLockProxy.cpp
    StorePathRuleChain.h
    StorePathRuleChain.cpp
    StoreRootRuleChain.h
    StoreRootRuleChain.cpp
    StoredLabels.h
    StoredNameAdapter.h
    StoredNameAdapter.cpp
    StoredSettingsBuilder.h
    StoredSettingsBuilder.cpp)
add_library(gdl::engine_addon_store ALIAS engine_addon_store)
target_link_libraries(engine_addon_store
    PUBLIC gdl::engine_addons gdl::engine_base
    PRIVATE nlohmann_json::nlohmann_json)
gdl_apply_compiler_options(engine_addon_store)
set_target_properties(engine_addon_store PROPERTIES FOLDER "engine")
