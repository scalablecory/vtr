// Says how far a clock drifts when its reference is lost, from a record made while it had
// one: how far it was off, in nanoseconds, a line each second.
#include <array>
#include <cstdio>
#include <vtr/stability/holdover.hpp>

namespace stability = vtr::stability;

int main() {
  // guide: holdover
  // Loses the reference at every second of the record. Each time the clock keeps the rate it
  // showed over the last hour, and is looked at 1 minute, 10 minutes, 1 hour and 4 hours on.
  stability::holdover<4> loss(3600, {60, 600, 3600, 14400});

  using history = stability::history<loss.moments>;
  static std::array<history::entry, 32768> storage;
  history recent(storage);
  for (long long off; std::scanf("%lld", &off) == 1;) {
    recent.push(off);
    loss.update(recent);
  }
  // guide: end

  std::puts("alone for   typically off by   at worst   tried");
  for (std::size_t i = 0; i < 4; ++i) {
    // guide: result
    const auto mean_square = loss.mean_square(i);
    const auto worst = loss.worst(i);
    if (mean_square && worst)
      std::printf("%4d min    %8.2f us     %8.2f us   %d times\n", int(loss.horizon(i) / 60),
                  mean_square->sqrt_to_double() / 1000, worst->to_double() / 1000,
                  int(loss.trials(i)));
    // guide: end
    else
      std::printf("%4d min    the record is too short\n", int(loss.horizon(i) / 60));
  }
}
