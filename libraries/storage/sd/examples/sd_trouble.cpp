// A program that keeps its card open, and what it meets: a bad transfer, a card that is pulled
// and put back, another card, and an empty slot.
#include <array>
#include <cstddef>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

namespace sd = vtr::sd;
using card_type = sd::card<sd::testing::sim_host, vtr::exec::executor>;

// guide: read
struct alignas(4) sector { // not a variable with alignas: GCC 14 ignores that in a coroutine
  std::array<std::byte, 512> bytes;
};

vtr::task<void> read(card_type& card, const char* when) {
  sector block;
  const char* said = "read";
  try {
    const auto done = co_await card.read_blocks(7, 1, vtr::lease::borrow(block.bytes));
    done.status.value();
  } catch (const vtr::failure& e) {
    said = e.what();
  }
  std::printf("%-26s %s\n", when, said);
  if (card.exchanged()) { // what the program remembers is of a card that is gone
    const auto found = co_await card.init({});
    std::printf("%-26s %s\n", "  so init():", found ? "a card" : vtr::errc_name(found.error()));
  }
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  sd::testing::sim_card in_slot;
  sd::testing::sim_host slot(in_slot);
  card_type card(slot, loop);
  const auto run = [&](const char* when) { vtr::exec::run(loop, read(card, when), world, slot); };

  run("before init():");
  vtr::exec::run(
      loop, [](card_type& c) -> vtr::task<void> { (co_await c.init({})).value(); }(card), world,
      slot);
  run("a good card:");
  in_slot.data_crc_errors = 1; // a bad contact
  run("a bit lost on the way:");
  run("again:");

  in_slot.power_cycle(); // taken out and put back, unseen
  run("pulled and put back:");
  run("again:");

  in_slot.o_.serial = 2;
  in_slot.power_cycle();
  run("another card:");
  run("again:");
  run("and then:");

  in_slot.removed = true;
  run("no card:");
  run("again:");
}
