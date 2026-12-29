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
