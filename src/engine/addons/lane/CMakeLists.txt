add_library(engine_addon_lane STATIC
    LaneTail.h
    LaneTailBuilder.h
    LaneTailBuilder.cpp)
add_library(gdl::engine_addon_lane ALIAS engine_addon_lane)
target_link_libraries(engine_addon_lane PUBLIC gdl::engine_checked_io)
gdl_apply_compiler_options(engine_addon_lane)
gdl_harden_target(engine_addon_lane)
set_target_properties(engine_addon_lane PROPERTIES FOLDER "engine")
