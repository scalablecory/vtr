// Checks a measurement on clocks whose answer is known without a computer.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/stability/streaming.hpp>

namespace stability = vtr::stability;

// guide: known
// The Allan variance over 1 and 2 seconds of a clock that is off by `off(second)` ns.
std::array<double, 2> measure(auto off) {
  std::array<stability::history<>::entry, 8> storage;
  stability::history<> history(storage);
  stability::adev<2> changes({1, 2}, 1'000'000'000);
  for (std::int64_t second = 0; second < 1000; ++second) {
    history.push(off(second));
    changes.update(history);
  }
  return {changes.variance(0)->to_double(), changes.variance(1)->to_double()};
}

int main() {
  // A clock that gains 1 us each second is wrong, and as steady as can be.
  const auto fast = measure([](std::int64_t second) { return 1000 * second; });
  // One that is off by 0 and 1 ns in turn: 2 ns squared, over 2, at 1 s; nothing at 2 s.
  const auto shaking = measure([](std::int64_t second) { return second % 2; });

  const bool right = fast[0] == 0 && fast[1] == 0 && shaking[0] == 2e-18 && shaking[1] == 0;
  std::puts(right ? "measured right" : "measured wrong");
}
// guide: end
