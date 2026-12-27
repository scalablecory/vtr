// How a neighborhood (vtr/net/neighborhood.hpp) knows that its machine has slept: from two clocks
// of the system, one that stands still meanwhile and one that goes on. It needs no permission and
// no subscription, and takes the time of three readings.
//
//   std::uint32_t my_neighborhood::sleeps() noexcept { return watch_.sleeps(read_clocks()); }
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::net {

// The two clocks at one moment, the one that sleeps read before and after the other. A program that
// is interrupted between two readings is not taken for a machine that slept.
struct clocks_now {
  time::duration awake_before; // without the time asleep, as all three from any moment on
  time::duration all;          // with it
  time::duration awake_after;
};

// Compares them with what they were. A neighborhood has one, and gives it the clocks.
class sleep_watch {
public:
  // How long a neighborhood's changed() may take to see that the machine is awake again, when
  // nothing else wakes the program.
  static constexpr time::duration seen_within = time::seconds(5);

  explicit sleep_watch(const clocks_now& first) noexcept
      : most_asleep_(first.all - first.awake_before) {}

  // How often the machine was found to have slept since this was made; however short, and two
  // sleeps between two calls are one.
  std::uint32_t sleeps(const clocks_now& now) noexcept {
    const time::duration most = now.all - now.awake_before;
    if (now.all - now.awake_after > most_asleep_) {
      ++count_;
      most_asleep_ = most;
    } else {
      most_asleep_ = std::min(most_asleep_, most);
    }
    return count_;
  }

private:
  time::duration most_asleep_; // the time asleep until the last call is no more than this
  std::uint32_t count_ = 0;
};

} // namespace vtr::net
