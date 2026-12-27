// Notes each start of a machine in files on an SD card, which a PC can read afterwards. The slot
// and the card are models, and `prepare` makes the card what a shop sells: one FAT partition,
// nothing in it.
#include "note_start.hpp"
#include "slot_bench.hpp"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/fat/drive.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/sd/card.hpp>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> prepare(bench& on) {
  vtr::sd::card card(on.host, on.loop);
  vtr::fat::drive drive(card);
  co_await drive.erase_and_format({.label = "CARD"});
}

// guide: days
vtr::task<void> days(bench& on) {
  vtr::sd::card card(on.host, on.loop);
  co_await note_start(card, &print);
  on.slot.pull_card();
  co_await note_start(card, &print);
  on.slot.put_card();
  co_await note_start(card, &print);

  vtr::fat::drive drive(card);
  std::array<char, 100> memory;
  const auto log = co_await drive.load(log_file, memory);
  print("%s:\n%s", log_file, std::string(log.value_or("no log\n")).c_str());
}
// guide: end

} // namespace

int main() {
  slot_model slot;
  const vtr::partition::mbr_entry part{.type = 0x0c, .first = 2048, .count = 126976};
  const bool divided = vtr::partition::build_mbr(slot.card.block(0), {&part, 1}, 0x1234);
  bench on{.slot = slot};
  if (!divided || !on.start())
    return 1;
  on.run(prepare(on));
  on.run(days(on));
}
