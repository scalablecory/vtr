// A `fill` whose answer is dropped draws a warning, for the buffer may not be random: its
// CMake tests expect it for cases 1 and 2 (CMakeLists.txt); case 0 must compile without one.
#include <vtr/random/hardware.hpp>

struct no_instructions {
  bool has_seed() { return false; }
  bool has_rand() { return false; }
  bool seed(std::uint64_t&) { return false; }
  bool rand(std::uint64_t&) { return false; }
  void pause() {}
};

bool key(std::span<std::byte> out) {
  vtr::random::hardware_source<no_instructions> cpu;
  vtr::random::seeded_source fixed(1);
#if VTR_CASE == 0
  return cpu.fill(out) && fixed.fill(out);
#elif VTR_CASE == 1
  cpu.fill(out);
  return fixed.fill(out);
#else
  fixed.fill(out);
  return cpu.fill(out);
#endif
}
