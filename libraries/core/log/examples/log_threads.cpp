// Two pumps, each with a thread of its own, and the main thread writes the log.
#include "greenhouse.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>

using namespace vtr;

// guide: settings
// Who is calling? 0 is the thread that writes the log, and must be. Each other has its own.
thread_local std::size_t my_number = 99; // none yet

struct several : settings {
  static constexpr std::size_t cores = 3;
  static std::size_t core() noexcept {
    if (my_number >= cores)
      std::abort(); // a thread that did not say who it is
    return my_number;
  }
};
// guide: end

struct system_clock {
  time::instant now() noexcept {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
  }
};

// Counts instead of printing, since the threads take turns as they like.
struct counter {
  std::int64_t seen = 0;
  std::int64_t out_of_order = 0;
  std::array<std::int64_t, several::cores> last{};

  void write(const log::record& event) noexcept {
    if (event.cat().id != watering.id)
      return; // a report of events that were left out
    ++seen;
    const std::int64_t litre = event.field(0).value.sint;
    out_of_order += litre <= last[event.core] ? 1 : 0;
    last[event.core] = litre;
  }
};

int main() {
  system_clock clock;
  log::logger<several, log::sinks<counter>> events(time::clock_ref(clock),
                                                   log::sinks<counter>(counter{}));
  // guide: threads
  my_number = 0;
  std::atomic<int> working = 2;
  const auto pump = [&](std::size_t number) {
    my_number = number;
    for (int litre = 1; litre <= 1000; ++litre)
      events.info<watering, "litre {number}">(litre);
    --working;
  };
  {
    const std::jthread north(pump, 1);
    const std::jthread south(pump, 2);
    while (working > 0)
      events.drain_some(64);
  }
  while (events.drain_some(64) != 0) {
  } // the last ones
  // guide: end

  const counter& count = events.sinks().get<0>();
  const auto left_out = static_cast<std::int64_t>(events.stats().dropped);
  std::printf("written or counted as left out: %d, out of order: %d\n",
              static_cast<int>(count.seen + left_out), static_cast<int>(count.out_of_order));
}
