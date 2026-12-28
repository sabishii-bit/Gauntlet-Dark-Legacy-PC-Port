function(gdl_harden_target target)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _MSVC_STL_HARDENING=1)
    else()
        target_compile_definitions(${target} PRIVATE
            _GLIBCXX_ASSERTIONS
            _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
    endif()
endfunction()
