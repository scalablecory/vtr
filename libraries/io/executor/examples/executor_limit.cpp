// A valve that has five seconds to open, and a launch that waits for one of two answers.
#include "valve.hpp"

#include <cstdio>
#include <optional>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// guide: race
// Stands in for a radio: what was said, or nothing when `stop` came first.
task<std::optional<const char*>> listen(exec::executor& ex, time::duration after, const char* word,
                                        io::cancel_token stop) {
  if (!co_await ex.sleep_for(after, stop))
    co_return std::nullopt;
  co_return word;
}

task<void> hear_one(exec::executor& ex, time::duration crew_takes) {
  const auto heard =
      co_await exec::first_answer([&](auto stop) { return listen(ex, 4_s, "go", stop); },
                                  [&](auto stop) { return listen(ex, crew_takes, "hold", stop); });
  if (heard)
    std::printf("%2d s: %s says %s\n", seconds(ex), heard.index == 0 ? "ground" : "the crew",
                *heard.value);
}
// guide: end

task<void> morning(exec::executor& ex) {
  // guide: morning
  for (const int turns : {3, 60}) {
    const bool open = co_await open_in_time(ex, turns);
    std::printf("%2d s: %s\n", seconds(ex), open ? "the valve is open" : "the valve is stuck");
  }
  for (const time::duration crew_takes : {90_s, 2_s})
    co_await hear_one(ex, crew_takes);
  // guide: end
}

} // namespace

int main() {
  sim::world world; // a clock that jumps to what comes next
  exec::run(world, morning);
}
