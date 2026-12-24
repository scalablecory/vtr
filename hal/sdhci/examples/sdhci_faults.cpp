// A slot's bad days: a card that is pulled out and put back, another card in its place, a card
// that is locked and one that is worn. A program reads a block after each, and says what it learns.
#include "slot_bench.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/sd/card.hpp>

namespace {

using card_type = vtr::sd::card<bench::driver, vtr::exec::executor>;
alignas(4) std::array<std::byte, 512> storage;

// guide: again
// Reads a block. Asks for the card anew when it is another one than before.
vtr::task<void> look(card_type& card, const char* after) {
  std::printf("%-20s ", after);
  try {
    if (card.exchanged() && !co_await card.init({})) {
      std::puts("no card yet");
      co_return;
    }
    (void)co_await card.read_blocks(0, 1, vtr::lease::borrow(storage));
    std::printf("read from card %08x\n", vtr::sd::parse_cid(card.info().cid).serial);
  } catch (const vtr::failure& failed) {
    std::printf("%s%s\n", failed.what(), card.exchanged() ? ": it is another card, or none" : "");
  }
}
// guide: end

vtr::task<void> day(bench& on) {
  // guide: day
  card_type card(on.host, on.loop);
  (void)co_await card.init({});
  co_await look(card, "at first:");

  on.slot.pull_card();
  co_await look(card, "pulled out:");
  on.slot.put_card();
  co_await look(card, "put back:");

  on.slot.pull_card();
  on.slot.card.o_.serial = 0xcafe; // somebody has a second card
  on.slot.put_card();
  co_await look(card, "another one:");
  co_await look(card, "and again:");

  on.slot.card.data_crc_errors = 1; // the wires are bad for a moment
  co_await look(card, "a bad contact:");
  co_await look(card, "and again:");
  // guide: end
}

} // namespace

int main() {
  slot_model slot;
  bench on{.slot = slot};
  if (!on.start())
    return 1;
  on.run(day(on));
}
