add_library(engine_addon_reader STATIC
    AddonCode.h
    JsonShapeDecorator.h
    JsonShapeDecorator.cpp
    JsonTextIterator.h
    JsonTextIterator.cpp
    JsonTokenIterator.h
    JsonTokenIterator.cpp
    NameRuleChain.h
    NameRuleChain.cpp
    NearestWordVisitor.h
    NearestWordVisitor.cpp
    PackageFactsBuilder.h
    PackageFactsBuilder.cpp
    PackageHeaderBuilder.h
    PackageHeaderBuilder.cpp
    PackageIdentity.h
    PackageIdentityBuilder.h
    PackageIdentityBuilder.cpp
    PackageKind.h
    PackageKindCatalog.h
    PackageKindCatalog.cpp
    PackageLimits.h
    PackagePartTable.h
    PackagePartTable.cpp
    PackageRefusal.h
    PackageRefusal.cpp
    PackageSource.h
    PackageTextAdapter.h
    PackageTextAdapter.cpp
    PackageWindowIterator.h
    PackageWindowIterator.cpp
    PartIndexBuilder.h
    PartIndexBuilder.cpp
    RefusalObserver.h
    RefusalObserver.cpp)
add_library(gdl::engine_addon_reader ALIAS engine_addon_reader)
target_link_libraries(engine_addon_reader PUBLIC gdl::engine_checked_io)
gdl_apply_compiler_options(engine_addon_reader)
gdl_harden_target(engine_addon_reader)
set_target_properties(engine_addon_reader PROPERTIES FOLDER "engine")
