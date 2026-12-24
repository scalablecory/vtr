// The log goes to the screen, and what the gardener must know goes to her telephone too.
#include "greenhouse.hpp"

#include <vtr/log/text.hpp>

using namespace vtr;

// guide: sink
// Tells the gardener about warnings and worse, and remembers the coldest frost.
class gardener {
public:
  void write(const log::record& event) noexcept {
    if (event.lvl() < log::level::warning)
      return;
    char text[160];
    const std::string_view message = log::format_message(event, text);
    std::printf("  [telephone] %.*s\n", static_cast<int>(message.size()), message.data());

    for (std::size_t i = 0; i < event.field_count(); ++i) {
      const log::field_view field = event.field(i);
      if (field.name == "degrees" && field.value.real < coldest_)
        coldest_ = field.value.real;
    }
  }
  [[nodiscard]] double coldest() const noexcept { return coldest_; }

private:
  double coldest_ = 5;
};
// guide: end

struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  // guide: use
  gardener ada;
  using both = log::sinks<console, gardener&>;
  log::logger<settings, both> events(time::clock_ref(clock), both(console(screen{}, {}), ada));

  for (const double degrees : {6.0, 4.5, 3.5}) {
    check_temperature(events, degrees);
    clock.at += time::seconds(60);
  }
  events.drain_some(64);
  std::printf("coldest: %.1f\n", ada.coldest());
  // guide: end
}
