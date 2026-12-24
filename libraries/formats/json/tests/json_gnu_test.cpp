// json_writer_test's refused types once more, built with the compiler's extensions on, CMake's
// default (-std=gnu++23).
#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif
#define JSON_SUITE "json gnu"
#include "json_other_integers.hpp"
