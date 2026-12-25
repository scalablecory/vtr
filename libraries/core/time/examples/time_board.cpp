// A clock made from a chip's counter, which counts 54 million times in a second.
#include <cstdint>
#include <cstdio>
#include <vtr/time/text.hpp>
#include <vtr/time/tick_scale.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;

// guide: board
std::uint64_t counter = 0; // on a board, a register

struct board_clock {
  time::tick_scale scale = time::tick_scale::from_hz(54'000'000);
  time::instant now() noexcept { return {static_cast<std::int64_t>(scale.to_ns(counter))}; }
};

int main() {
  board_clock clock;
  const time::instant start = clock.now();
  counter += 135'000;
  std::printf("%s\n", time::text(clock.now() - start).c_str());

  // The other way: at which count has a millisecond, 1,000,000 ns, certainly passed?
  std::printf("after %llu counts\n",
              static_cast<unsigned long long>(clock.scale.deadline_tick(1'000'000)));
}
// guide: end
