add_library(engine_checked_io STATIC
    BoundedBufferFactory.h
    BoundedBufferFactory.cpp
    CheckedAccessError.h
    CheckedAccessError.cpp
    CheckedBytesProxy.h
    CheckedBytesProxy.cpp
    CheckedLibrary.h
    Sha256Adapter.h
    Sha256Adapter.cpp)
add_library(gdl::engine_checked_io ALIAS engine_checked_io)
target_link_libraries(engine_checked_io PUBLIC gdl::engine_base)
gdl_apply_compiler_options(engine_checked_io)
gdl_harden_target(engine_checked_io)
set_target_properties(engine_checked_io PROPERTIES FOLDER "engine")
