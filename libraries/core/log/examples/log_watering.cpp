// A greenhouse waters its beds at night: the watering takes minutes, each bed's valve is
// open for a while inside it, and the log shows each as a line that starts and ends, tied
// by its number. Halfway through, the gardener asks the valves to say more.
#include <cstdio>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/operation.hpp>

using namespace vtr;

struct screen {
  void write(std::string_view text) noexcept { std::fwrite(text.data(), 1, text.size(), stdout); }
};

struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

inline constexpr log::category watering{log::cat::app_first, "water", 12};
inline constexpr log::category valves{log::cat::app_first + 1, "valve", 14};

// A level per category that can change while the program runs: one byte for each
// category number up to the valves'. Debug lines are kept in the program, and off until
// asked for.
struct settings : log::config {
  static constexpr log::level min_level = log::level::debug;
  static constexpr std::size_t level_slots = valves.id + 1;
};

int main() {
  hand_clock clock;
  using console = log::console_sink<screen>;
  log::logger<settings, log::sinks<console>> night(time::clock_ref(clock),
                                                   log::sinks<console>(console(screen{}, {})));
  for (const log::category& each : {watering, valves})
    (void)night.set_level(each, log::level::info);

  {
    // The whole watering is one operation; each bed's valve is another, under it.
    auto round = night.start<watering, "night watering of {beds} beds">(3);
    for (int bed = 1; bed <= 3; ++bed) {
      if (bed == 2) // the gardener wants to see the flow too
        (void)night.set_level(valves, log::level::debug);
      auto valve = night.start<valves, "bed {bed} open">(round.id(), bed);
      // Its state now, for a screen that draws a line per operation; the console skips it.
      valve.status<"flowing">();
      clock.at += time::seconds(40);
      night.debug<valves, "bed {bed}: {litres} l so far">(bed, 2.5);
      clock.at += time::seconds(50);
      if (bed == 3) {
        valve.failed<"bed {bed}: no flow, valve stuck">(bed);
        break; // the round stops here
      }
      valve.done<"bed {bed} watered">(bed);
      round.progress<"{bed} of 3 done">(bed);
    }
    clock.at += time::milliseconds(500);
  } // `round` was not ended: it goes as cancelled.
  night.drain_some(64);
}
