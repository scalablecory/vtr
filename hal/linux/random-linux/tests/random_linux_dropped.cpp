// A `fill` whose answer is dropped draws a warning, for the buffer may not be random: its
// CMake test expects it for case 1 (CMakeLists.txt); case 0 must compile without one.
#include <vtr/random/getrandom.hpp>

bool key(std::span<std::byte> out) {
  vtr::random::getrandom_source source;
#if VTR_CASE == 0
  return source.fill(out);
#else
  source.fill(out);
  return true;
#endif
}
