// Shows what flash chip is on the bus, and then what an empty socket looks like.
#include "bench.hpp"
#include "chip_facts.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

int main() {
  bench on;
  constexpr std::array start{std::byte{'v'}, std::byte{'t'}, std::byte{'r'}, std::byte{'1'}};
  std::ranges::copy(start, on.cells.begin()); // what an earlier program left there

  bench::chip_type chip(on.loop, on.line, on.buffers);
  on.run(chip_facts::show(chip, std::printf));

  on.bus.connect(0, nullptr); // no chip any more
  on.run(chip_facts::show(chip, std::printf));
}
