// Which card is in the slot? Here the slot and the card are models.
#include "card_report.hpp"
#include "slot_bench.hpp"

#include <cstdarg>
#include <cstdio>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look(bench& on) {
  vtr::sd::card card(on.host, on.loop);
  co_await report(card, &print);
}

} // namespace

int main() {
  slot_model slot;
  bench on{.slot = slot};
  if (!on.start()) {
    std::puts("the controller does not start");
    return 1;
  }
  on.run(look(on));

  slot.pull_card();
  on.run(look(on));
}
