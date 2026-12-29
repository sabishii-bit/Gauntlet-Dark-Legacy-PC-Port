set(GDL_ADDON_TESTS
    engine/io/checked/CheckedLibraryTests.cpp
    engine/platform/BinaryOutputAdapterTests.cpp
    game/addons/AddonVerbFlyweightTests.cpp
    game/addons/AddonVerbRequestBuilderTests.cpp
    game/scenes/StepFixture.cpp
    game/scenes/StepFixtureTests.cpp
    game/scenes/SyntheticStageBuilder.cpp
    game/scenes/SyntheticStageBuilderTests.cpp)
target_sources(tests PRIVATE ${GDL_ADDON_TESTS})
set(GDL_ADDON_READER_TESTS
    engine/io/checked/CheckedAccessErrorTests.cpp
    engine/io/checked/CheckedBytesProxyTests.cpp
    engine/io/checked/Sha256AdapterTests.cpp
    fixtures/AllocationLedgerObserver.cpp
    fixtures/AllocationLedgerObserverTests.cpp)
