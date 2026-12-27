// Compiled only, by CMakeLists.txt: a hosted program has end_of_output, and an image, which
// has no standard output, does not, so a call there is an error and not a silent success.
#include <vtr/core/endian.hpp> // so that there is a vtr without it
#include <vtr/core/output.hpp>

int ends() { return vtr::end_of_output(); }
