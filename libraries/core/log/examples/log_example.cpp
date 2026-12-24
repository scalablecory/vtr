// A greenhouse says what happens during a night, a line for each event.
#include <cstdio>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;

// Where the lines go: anything with this function.
struct screen {
  void write(std::string_view text) noexcept { std::fwrite(text.data(), 1, text.size(), stdout); }
};

// A clock set by hand, so that this program prints the same each time.
struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  using console = log::console_sink<screen>;
  log::logger<log::config, log::sinks<console>> night(time::clock_ref(clock),
                                                      log::sinks<console>(console(screen{}, {})));

  night.info<log::cat::app, "the night begins at {degrees} degrees">(18.5);
  clock.at += time::seconds(3 * 3600);
  night.warning<log::cat::app, "bed {bed} is dry: {percent}% water">(3, 12);
  clock.at += time::milliseconds(250);
  night.info<log::cat::app, "valve {name} open for {how_long}">("north", time::seconds(90));

  night.drain_some(64); // write what has been logged
}
