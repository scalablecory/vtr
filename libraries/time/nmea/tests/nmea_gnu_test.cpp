// nmea_test's refused field types once more, built with the compiler's extensions on, CMake's
// default (-std=gnu++23).
#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif
#define NMEA_SUITE "nmea gnu"
#include "nmea_other_types.hpp"
