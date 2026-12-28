set(GDL_ADDON_TESTS
    engine/io/checked/CheckedLibraryTests.cpp
    game/scenes/StepFixture.cpp
    game/scenes/StepFixtureTests.cpp
    game/scenes/SyntheticStageBuilder.cpp
    game/scenes/SyntheticStageBuilderTests.cpp)
target_sources(tests PRIVATE ${GDL_ADDON_TESTS})
