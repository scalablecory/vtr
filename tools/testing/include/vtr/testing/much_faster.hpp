// Whether one call takes far less time than another, for a test that an answer is kept and not
// asked for again: a mutant that asks each time gives every answer right, only later.
#pragma once

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <limits>

namespace vtr::testing {

// True when `quick()` takes less than a third of the time of `slow()`, each in the best of 20
// rounds of 1,000 calls, taken in turns: what else runs on the computer slows some rounds and
// not all. Each call has an effect that the compiler keeps, a volatile read or write.
template <class Quick, class Slow>
bool much_faster(Quick quick, Slow slow) {
  constexpr std::int64_t longest = std::numeric_limits<std::int64_t>::max();
  const auto now_ns = [] {
    std::timespec now{};
    (void)std::timespec_get(&now, TIME_UTC);
    return static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
  };
  const auto round_ns = [&](auto& call) {
    const std::int64_t began = now_ns();
    for (int i = 0; i < 1000; ++i)
      call();
    const std::int64_t took = now_ns() - began;
    return took >= 0 ? took : longest; // somebody set the clock back: no round
  };
  std::int64_t best_quick = longest, best_slow = longest;
  for (int i = 0; i < 20; ++i) {
    best_quick = std::min(best_quick, round_ns(quick));
    best_slow = std::min(best_slow, round_ns(slow));
  }
  return best_quick < best_slow / 3;
}

} // namespace vtr::testing
