#pragma once

#include <span> // IWYU pragma: keep

#if defined(_MSC_VER)
#if !_MSVC_STL_HARDENING_ARRAY || !_MSVC_STL_HARDENING_SPAN || !_MSVC_STL_HARDENING_VECTOR
#error "The checked mode is not in force: _MSVC_STL_HARDENING=1 and toolset 14.44 are needed"
#endif
#elif defined(__GLIBCXX__)
#if !defined(_GLIBCXX_ASSERTIONS)
#error "The checked mode is not in force: _GLIBCXX_ASSERTIONS is needed"
#endif
#else
#error "The checked mode has not been proven with this standard library"
#endif
