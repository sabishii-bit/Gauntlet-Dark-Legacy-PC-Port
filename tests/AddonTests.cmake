set(GDL_ADDON_TESTS
    game/scenes/StepFixture.cpp
    game/scenes/StepFixtureTests.cpp
    game/scenes/SyntheticStageBuilder.cpp
    game/scenes/SyntheticStageBuilderTests.cpp)
target_sources(tests PRIVATE ${GDL_ADDON_TESTS})
