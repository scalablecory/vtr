// Makes a clock from a 32-bit timer that starts again at zero every 18 seconds.
#include <cstdint>
#include <cstdio>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/fixed.hpp>

namespace timebase = vtr::timebase;

namespace {
// The hardware, in place of a register: a 240 MHz timer that runs 3 ppm fast.
std::uint32_t timer_after(std::int64_t milliseconds) {
  return static_cast<std::uint32_t>(milliseconds * 240'000'720 / 1000);
}

void show(const char* when, timebase::instant t) {
  const auto parts = timebase::split_decimal(t.v, 1'000'000'000, 0); // seconds and nanoseconds
  std::printf("%-22s %lld.%09llu s\n", when, static_cast<long long>(parts.seconds),
              static_cast<unsigned long long>(parts.units));
}
} // namespace

int main() {
  // guide: counter
  timebase::counter_extender<32> timer; // counts on where the 32 bits start again
  const auto start = timebase::instant::from_seconds(0);
  timebase::counter_map clock(timer.update(timer_after(0)), start,
                              timebase::period_from_hz(240'000'000));

  for (int second = 5; second <= 3600; second += 5) // more often than every 8.9 s
    timer.update(timer_after(second * 1000));
  show("after an hour:", clock.apply(timer.value()));

  // It is 3 ppm fast. From here on a count is a little shorter; nothing jumps.
  clock.set_period(timer.value(), timebase::period_from_hz(240'000'720));
  show("the same moment:", clock.apply(timer.value()));
  show("half a second later:", clock.apply(timer.extend(timer_after(3600'500))));

  // When does the timer show 3602 s sharp?
  const auto at = clock.inverse(timebase::instant::from_seconds(3602));
  std::printf("set the alarm to       %u\n", static_cast<std::uint32_t>(at.count));
  // guide: end
}
