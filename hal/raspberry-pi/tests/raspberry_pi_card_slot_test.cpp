// pi::card_slot on a simulated Pi, with sd::card over it: a card that is written and read by its
// interrupt, with a line that never fires, no card, a card that is pulled out, a start that fails
// at each step, a second start and a shutdown.
#include "bench.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <vtr/coro/detached.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/sd/card.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using time::milliseconds;
using time::seconds;

namespace {

using bench_type = bench<pi::card_slot>;
using slot_type = pi::card_slot<board_type>;

// The slot is what sd::card needs, and says nothing of a lock switch that it cannot see.
static_assert(sd::high_speed_host<slot_type> && !sd::lock_switch_host<slot_type>);

alignas(64) std::array<std::byte, 1024> blocks;

task<void> meet(sd::card<slot_type, exec::executor>& card) {
  const auto met = co_await card.init({});
  REQUIRE(met.has_value());
}
// Writes two blocks from block 5 on, and reads them back.
task<void> use(sd::card<slot_type, exec::executor>& card, std::byte value) {
  blocks.fill(value);
  lease data = lease::borrow(blocks);
  data.commit(blocks.size());
  auto written = co_await card.write_blocks(5, std::move(data));
  CHECK(written.status.has_value());
  blocks.fill(std::byte{0});
  auto read = co_await card.read_blocks(5, 2, lease::borrow(blocks));
  CHECK(read.status.has_value());
  CHECK(blocks[0] == value);
  CHECK(blocks[1023] == value);
}

task<void> all_works(bench_type& b) {
  CHECK_EQ(b.start().words, "");
  CHECK(b.part.ready());
  sd::card card(b.part, b.time);
  co_await meet(card);
  co_await use(card, std::byte{0x3c});
}

// One read, and how it ended: nothing while it runs. `io_failure`'s code where it threw.
struct reading {
  std::optional<io::error> error{};
  bool done = false;
};
task<void> read_one(sd::card<slot_type, exec::executor>& card, reading& out) {
  try {
    auto read = co_await card.read_blocks(0, 1, lease::borrow(std::span(blocks).first(512)));
    if (!read.status)
      out.error = read.status.error();
  } catch (const failure& e) {
    out.error = e.code();
  }
  out.done = true;
}

} // namespace

TEST_CASE("pi card slot: a card is met, written and read, and the interrupt wakes the program") {
  bench_type b(pi::card_interrupt);
  b.run(all_works(b));
  CHECK(b.chip.interrupts(pi::card_interrupt) > 0);
  CHECK(b.chip.card_is_wired());
  // By interrupts alone: no request waited for the next look.
  CHECK(b.world.now() - time::instant{} < milliseconds(100));
}

TEST_CASE("pi card slot: a line that never fires makes answers late, and loses none") {
  bench_type b(pi::card_interrupt);
  b.chip.break_line(pi::card_interrupt);
  b.run(all_works(b));
  CHECK_EQ(b.chip.interrupts(pi::card_interrupt), 0u);
  CHECK_EQ(b.part.facts().stats().command_timeouts, 0u);
  CHECK(b.world.now() - time::instant{} > pi::look_period);
}

TEST_CASE("pi card slot: with nothing to do the processor sleeps as long as it likes") {
  bench_type b(pi::card_interrupt);
  CHECK(b.part.next_deadline() == time::instant::max());
  CHECK_EQ(b.start().words, "");
  CHECK(b.part.next_deadline() == time::instant::max());
}

TEST_CASE("pi card slot: a controller that stays busy is looked at each millisecond") {
  bench_type b(pi::card_interrupt, {.slot = {.capabilities = 0,
                                             .base_clock_hz = 200'000'000,
                                             .inhibit_sticks = true,
                                             .loses_close_writes = true}});
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    sd::request ask;
    ask.cmd = {.index = 0, .argument = 0, .response = sd::response_type::none};
    const time::instant from = on.time.now();
    co_await sd::submit(on.part, ask); // the controller stays busy with it
    REQUIRE(!ask.status);
    CHECK(on.time.now() - from < sdhci::inhibit_limit + milliseconds(5));
    CHECK(on.time.now() - from >= sdhci::inhibit_limit);
  }(b));
}

TEST_CASE("pi card slot: it starts without a card, and the card's init says that none is there") {
  bench_type b(pi::card_interrupt);
  b.chip.card_in = false;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    sd::card card(on.part, on.time);
    auto met = co_await card.init({});
    REQUIRE(!met.has_value());
    CHECK(met.error() == io::error::not_connected);
    on.chip.card_in = true;
    met = co_await card.init({});
    CHECK(met.has_value());
    co_await use(card, std::byte{0x11});
  }(b));
}

TEST_CASE("pi card slot: a card that is pulled out ends the request that runs") {
  bench_type b(pi::card_interrupt);
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    sd::card card(on.part, on.time);
    co_await meet(card);
    for (int round = 0; round < 3; ++round) {
      on.chip.card_in = false;
      reading one;
      start_detached(read_one(card, one));
      co_await on.sleep(sd::command_limit);
      CHECK(one.done);
      CHECK(one.error.has_value());
      on.chip.card_in = true;
      on.chip.card.power_cycle();
      co_await meet(card);
      co_await use(card, std::byte{0x22});
    }
  }(b));
}

TEST_CASE("pi card slot: a start that fails says why, and the next one works") {
  struct row {
    void (*fault)(sim_chip&, bool on);
    const char* words;
    errc code;
    thrown kind;
  };
  const row rows[] = {
      {[](sim_chip& chip, bool on) { chip.firmware.unknown_tags = on; },
       bcm2835::describe(bcm2835::property_error::tag_unanswered), errc::unsupported,
       thrown::invalid_argument},
      {[](sim_chip& chip, bool on) { chip.firmware.clocks[bcm2835::clock_id::emmc].on = !on; },
       pi::describe(pi::slot_error::no_clock), errc::unsupported, thrown::invalid_argument},
      {[](sim_chip& chip, bool on) { chip.slot.resets_stick = on; },
       sdhci::describe(sdhci::init_error::reset_timeout), errc::timed_out, thrown::io_failure},
  };
  for (const row& r : rows) {
    bench_type b(pi::card_interrupt);
    r.fault(b.chip, true);
    const ended how = b.start();
    CHECK_EQ(how.words, r.words);
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    CHECK(!b.part.ready());
    CHECK_EQ(b.chip.slot.commands, 0u);
    r.fault(b.chip, false);
    b.run(all_works(b));
  }
}

TEST_CASE("pi card slot: on another board nothing is touched") {
  bench_type b(pi::card_interrupt);
  b.chip.firmware.revision = 0xc03111;
  CHECK_EQ(b.start().words,
           "the program was made for another board: this one is a Raspberry Pi 4 Model B");
  CHECK(!b.chip.card_is_wired());
  CHECK_EQ(b.chip.slot.resets, 0u);
}

TEST_CASE("pi card slot: a shutdown ends the request that runs with closed, and it starts again") {
  bench_type b(pi::card_interrupt);
  b.run([](bench_type& on) -> task<void> {
    for (int round = 0; round < 3; ++round) {
      CHECK_EQ(on.start().words, "");
      sd::card card(on.part, on.time);
      co_await meet(card);
      reading one;
      start_detached(read_one(card, one));
      on.part.shutdown();
      CHECK(!on.part.ready());
      co_await on.sleep(milliseconds(1));
      CHECK(one.done);
      CHECK(one.error == io::error::closed);
      CHECK_EQ(on.start().words, "");
      co_await meet(card); // the controller forgot the card's clock
      co_await use(card, std::byte{0x44});
    }
  }(b));
}
