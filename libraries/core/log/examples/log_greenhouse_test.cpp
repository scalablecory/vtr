// Tests what the greenhouse logs, without reading any text.
#include "greenhouse.hpp"

#include <vtr/log/recording.hpp>

using namespace vtr;

// guide: test
struct stopped_clock {
  time::instant now() noexcept { return {}; }
};

// How many warnings the greenhouse gives at this temperature.
int warnings_at(double degrees) {
  stopped_clock clock;
  using recording = log::sinks<log::recording_sink<8>>;
  log::logger<settings, recording> events(time::clock_ref(clock),
                                          recording(log::recording_sink<8>{}));
  check_temperature(events, degrees);
  events.drain_some(8);

  int warnings = 0;
  const auto& kept = events.sinks().get<0>();
  for (std::size_t i = 0; i < kept.size(); ++i)
    if (kept[i].lvl() == log::level::warning && kept[i].cat().id == heating.id &&
        kept[i].field(0).value.real == degrees)
      ++warnings;
  return warnings;
}

int main() {
  std::printf("4.9 degrees: %d warning, 5 degrees: %d\n", warnings_at(4.9), warnings_at(5));
}
// guide: end
