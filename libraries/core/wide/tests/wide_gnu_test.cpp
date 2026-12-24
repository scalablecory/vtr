// The same suite as a project has it that leaves the compiler's extensions on, which is
// CMake's default (-std=gnu++23): __int128 is an integral type there.
#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif
#define WIDE_SUITE "wide gnu"
#include "wide_tests.hpp"
