// sdio::bus over the simulated card and controller: starting a card and refusing one,
// enabling a function, single registers, how a transfer is split, the turns, cancellation
// and the card's interrupt. What happens when commands and data are disturbed is in
// sdio_fault_test.cpp.
#include "bus_fixture.hpp"

#include <vtr/testing/panics.hpp>

#include <algorithm>
#include <cstdlib>
#include <memory>

using namespace vtr;
using enum sdio::addressing;
using namespace sdio::testing;

namespace {

// CMD53s that the controller ran, as (blocks?, count, address).
struct sent {
  bool blocks;
  std::uint32_t count, address;
  bool operator==(const sent&) const = default;
};
std::vector<sent> transfers(const sim_io_host& host) {
  std::vector<sent> out;
  for (const sd::command& c : host.commands) {
    if (c.index == sdio::cmd::io_rw_extended)
      out.push_back(
          {((c.argument >> 27) & 1) != 0, c.argument & 0x1ff, (c.argument >> 9) & 0x1'ffff});
  }
  return out;
}

} // namespace

// --- start -------------------------------------------------------------------------------------

TEST_CASE("start finds the card, its functions and its fastest mode") {
  fixture f;
  const sdio::card_info& card = f.bus().info();
  CHECK(f.bus().started());
  CHECK_EQ(card.manufacturer, 0x02d0);
  CHECK_EQ(card.product, 0xa9a6);
  CHECK_EQ(int{card.revision}, 0x32);
  CHECK_EQ(int{card.bus_width}, 4);
  CHECK_EQ(card.clock_hz, 25'000'000u);
  CHECK(!card.memory);
  CHECK_EQ(f.host.clock_hz, 25'000'000u);
  CHECK_EQ(int{f.host.width}, 4);
  CHECK(f.card.wide());
  CHECK(card.functions[1].present);
  CHECK_EQ(card.functions[1].max_block_size, 64);
  CHECK_EQ(int{card.functions[1].interface}, 0);
  CHECK_EQ(int{card.functions[2].interface}, 7);
  CHECK(!card.functions[3].present);
  CHECK_EQ(f.bus().stats().unanswered, 0u);
}

TEST_CASE("start waits for a card that powers up slowly, and gives up after its limit") {
  fixture slow({.power_up_polls = 50});
  CHECK(slow.bus().started());
  CHECK(slow.world.now() >= time::instant{} + sdio::power_up_poll * 50);

  fixture never({.power_up_polls = -1}, false);
  const time::instant begin = never.world.now();
  CHECK(never.run(never.bus().start()) == late);
  CHECK(!never.bus().started());
  CHECK(never.world.now() - begin >= sdio::power_up_limit);
  CHECK(never.world.now() - begin < sdio::power_up_limit * 2);
}

TEST_CASE("start gives up on an empty slot after its tries") {
  fixture f({}, false);
  f.card.removed = true;
  CHECK(f.run(f.bus().start()) == late);
  CHECK_EQ(std::ranges::count(f.card.log, sdio::cmd::io_send_op_cond), sdio::max_starts);
  f.host.present = false;
  CHECK(f.run(f.bus().start()) == gone);
  f.card.removed = false;
  f.host.present = true;
  CHECK(f.run(f.bus().start()) == good);
}

TEST_CASE("start refuses a card without functions, voltage or a mandatory tuple") {
  const ending unsupported = threw(thrown::invalid_argument, io::error::unsupported);
  fixture none({.functions = 0}, false);
  CHECK(none.run(none.bus().start()) == unsupported);
  fixture low({.voltages = 0x80}, false);
  CHECK(low.run(low.bus().start()) == unsupported);
  for (std::uint8_t n = 0; n < 3; ++n) {
    fixture f({}, false);
    f.card.common[f.card.cis_at[n]] = 0x80; // the first tuple is now another
    f.card.common[f.card.cis_at[n] + 1] = n == 0 ? 13 : 2;
    CHECK(f.run(f.bus().start()) == unsupported);
    CHECK(!f.bus().started());
  }
}

TEST_CASE("a function whose chain is empty is not there, and start succeeds") {
  fixture f({.functions = 3}, false);
  f.card.common[f.card.cis_at[2]] = 0xff;
  REQUIRE(f.run(f.bus().start()) == good);
  CHECK(!f.bus().info().functions[2].present);
  CHECK(f.bus().info().functions[3].present);
  CHECK(calling([&] { return f.bus().function(2); }) == refused);
  CHECK(calling([&] { return f.bus().function(0); }) == refused);
  CHECK(calling([&] { return f.bus().function(8); }) == refused);
  CHECK_EQ(int{f.bus().function(3).number()}, 3);
}

TEST_CASE("a low-speed card keeps one data line and its own clock") {
  fixture f({.capability = sdio::cccr::low_speed | sdio::cccr::multi_block, .speed = 0x48});
  CHECK_EQ(int{f.host.width}, 1);
  CHECK(!f.card.wide());
  CHECK_EQ(f.host.clock_hz, 400'000u);
  auto one = f.enabled(1);
  CHECK(f.run(one.write(0, counting, f.pattern(64))).end == good); // the pull-up is off

  fixture four({.capability = sdio::cccr::low_speed | sdio::cccr::low_speed_4bit, .speed = 0x48});
  CHECK_EQ(int{four.host.width}, 4);
}

TEST_CASE("a card faster than the bus gets the bus's clock, and one that names none 25 MHz") {
  fixture fast({.speed = 0x5a});
  CHECK_EQ(fast.host.clock_hz, 25'000'000u);
  fixture silent({.speed = 0});
  CHECK_EQ(silent.host.clock_hz, 25'000'000u);
  fixture slow({.capability = sdio::cccr::low_speed, .speed = 0});
  CHECK_EQ(slow.host.clock_hz, 400'000u);
}

TEST_CASE("a second start ends the functions handed out and starts the card anew") {
  fixture f;
  auto one = f.enabled(1);
  REQUIRE(f.run(f.bus().start()) == good);
  CHECK_EQ(f.card.resets, 1u); // the first start's reset met a card that was not selected
  CHECK(f.run(one.read_byte(0)).end == over);
  CHECK(f.run(one.enable({})) == over);
  CHECK(f.run(one.read(0, counting, 4, f.buffer())).end == over);
  CHECK(f.run(f.enabled(1).read_byte(0)).end == good);
}

TEST_CASE("a canceled start leaves the bus not started, and the next one succeeds") {
  fixture f({.power_up_polls = 20}, false);
  io::cancel_source stop;
  ending e;
  start_detached(fixture::settle(f.bus().start(stop.token()), e));
  f.go(time::milliseconds(35));
  CHECK(!e.finished);
  stop.request_cancel();
  REQUIRE(f.until([&] { return e.finished; }));
  CHECK(e == was_canceled);
  CHECK(!f.bus().started());
  CHECK(calling([&] { return f.bus().function(1); }) == over);
  CHECK(f.run(f.bus().start()) == good);
}

// --- enabling ----------------------------------------------------------------------------------

TEST_CASE("enable sets the block size, then waits until the function is ready") {
  fixture f;
  f.card.functions[1].ready_polls = 5;
  auto one = f.bus().function(1);
  CHECK(f.run(one.read_byte(0)).end == over); // not yet
  const time::instant begin = f.world.now();
  CHECK(f.run(one.enable({.block_size = 32})) == good);
  CHECK(f.world.now() - begin >= sdio::ready_poll * 5);
  CHECK_EQ(int{f.card.common[sdio::fbr::base(1) + sdio::fbr::block_size]}, 32);
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 2);
  CHECK(f.run(one.read_byte(0)).end == good);
  CHECK(f.run(one.enable({})) == threw(thrown::state_conflict, io::error::exists));

  auto two = f.bus().function(2);
  CHECK(f.run(two.enable({})) == good); // 512: the largest
  CHECK_EQ(int{f.card.common[sdio::fbr::base(2) + sdio::fbr::block_size + 1]}, 2);
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 6);
  CHECK(f.run(one.disable()) == good);
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 4);
  CHECK(f.run(one.read_byte(0)).end == over);
  CHECK(f.run(two.read_byte(0)).end == good);
}

TEST_CASE("enable refuses a block larger than the function's largest") {
  fixture f;
  auto one = f.bus().function(1);
  CHECK(f.run(one.enable({.block_size = 65})) == refused);
  CHECK(f.run(f.bus().function(2).enable({.block_size = 513})) == refused);
  CHECK(f.run(one.enable({.ready_limit = time::nanoseconds(-1)})) == refused);
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 0);
  CHECK(!sdio::function_config{.block_size = 513}.valid());
  CHECK(sdio::function_config{.block_size = 512}.valid());
}

TEST_CASE("a function that is not ready within its limit is disabled again") {
  struct {
    std::uint16_t ticks;
    time::duration asked, waits;
  } const cases[] = {{0, {}, time::seconds(1)},
                     {300, {}, time::seconds(3)},
                     {300, time::milliseconds(50), time::milliseconds(50)}};
  for (const auto& c : cases) {
    fixture f({.ready_ticks = c.ticks});
    f.card.functions[2].ready_polls = -1;
    auto two = f.bus().function(2);
    const time::instant begin = f.world.now();
    CHECK(f.run(two.enable({.ready_limit = c.asked})) == late);
    CHECK(f.world.now() - begin >= c.waits);
    CHECK(f.world.now() - begin <= c.waits + sdio::ready_poll * 2);
    CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 0);
    CHECK(f.run(two.read_byte(0)).end == over);
    f.card.functions[2].ready_polls = 0;
    CHECK(f.run(two.enable({})) == good);
  }
}

TEST_CASE("a canceled enable disables the function, and others work while it waits") {
  fixture f;
  auto one = f.enabled(1);
  f.card.functions[2].ready_polls = -1;
  io::cancel_source stop;
  ending e;
  start_detached(fixture::settle(f.bus().function(2).enable({}, stop.token()), e));
  f.go(time::milliseconds(45));
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 6);
  CHECK(f.run(one.read_byte(0)).end == good);
  CHECK(!e.finished);
  stop.request_cancel();
  REQUIRE(f.until([&] { return e.finished; }));
  CHECK(e == was_canceled);
  CHECK_EQ(int{f.card.common[sdio::cccr::io_enable]}, 2);
}

// --- registers ---------------------------------------------------------------------------------

TEST_CASE("a register is read and written at its address in its function") {
  fixture f;
  auto one = f.enabled(1);
  f.card.functions[1].memory[0x7fff] = 0x5a;
  const auto got = f.run(one.read_byte(0x7fff));
  CHECK(got.end == good);
  CHECK_EQ(int{*got.value}, 0x5a);
  CHECK(f.run(one.write_byte(0x1234, 0xa5)) == good);
  CHECK_EQ(int{f.card.functions[1].memory[0x1234]}, 0xa5);
  CHECK_EQ(f.card.functions[1].writes[0x1234], 1u);
  CHECK(f.run(one.read_byte(0x1'ffff)).end == good);
  CHECK(f.run(one.read_byte(0x2'0000)).end == refused);
  CHECK(f.run(one.write_byte(0x2'0000, 1)) == refused);
}

TEST_CASE("of function 0 every register is read and the maker's are written") {
  fixture f;
  const auto got = f.run(f.bus().read_common(sdio::cccr::revision));
  CHECK_EQ(int{*got.value}, 0x32);
  CHECK(f.run(f.bus().write_common(0xf0, 1)) == good);
  CHECK(f.run(f.bus().write_common(0xff, 2)) == good);
  CHECK_EQ(int{f.card.common[0xf0]}, 1);
  CHECK_EQ(int{f.card.common[0xff]}, 2);
  CHECK(f.run(f.bus().write_common(0xef, 1)) == refused);
  CHECK(f.run(f.bus().write_common(0x100, 1)) == refused);
  CHECK(f.run(f.bus().write_common(sdio::cccr::io_enable, 0xff)) == refused);
}

// --- transfers ---------------------------------------------------------------------------------

TEST_CASE("a transfer goes in blocks as far as they reach, and the rest in bytes") {
  fixture f;
  auto one = f.enabled(1); // blocks of 64
  auto m = f.run(one.write(0x100, counting, f.pattern(200)));
  CHECK(m.end == good);
  CHECK_EQ(m.bytes, 200u);
  CHECK_EQ(m.buffer.size(), 200u);
  CHECK(transfers(f.host) == std::vector<sent>{{true, 3, 0x100}, {false, 8, 0x1c0}});
  for (std::uint32_t i = 0; i < 200; ++i)
    CHECK_EQ(int{f.card.functions[1].memory[0x100 + i]}, int(i + 1));
  CHECK_EQ(int{f.card.functions[1].memory[0x100 + 200]}, 0);

  f.host.commands.clear();
  lease into = f.buffer();
  into.append(5);
  m = f.run(one.read(0x100, counting, 200, std::move(into)));
  CHECK(m.end == good);
  REQUIRE(m.buffer.size() == 205u); // appended
  for (std::uint32_t i = 0; i < 200; ++i)
    CHECK_EQ(std::to_integer<int>(m.buffer.bytes()[5 + i]), int(i + 1));
  CHECK_EQ(transfers(f.host).size(), 2u);
  CHECK_EQ(f.bus().stats().bytes_read, 200u);
  CHECK_EQ(f.bus().stats().bytes_written, 200u);
}

TEST_CASE("a FIFO stays at one address and gives exactly the bytes asked for") {
  fixture f;
  auto two = f.enabled(2);
  for (int i = 0; i < 2000; ++i)
    f.card.functions[2].fifo_out.push_back(static_cast<std::uint8_t>(i));
  const auto m = f.run(two.read(fifo_address, fixed, 1537, f.buffer()));
  CHECK(m.end == good);
  CHECK(transfers(f.host) == std::vector<sent>{{true, 3, fifo_address}, {false, 1, fifo_address}});
  CHECK_EQ(f.card.functions[2].fifo_out.size(), 2000u - 1537u);
  CHECK_EQ(std::to_integer<int>(m.buffer.bytes()[1536]), 1536 & 0xff);
  CHECK(f.run(two.write(fifo_address, fixed, f.pattern(513))).end == good);
  CHECK_EQ(f.card.functions[2].fifo_in.size(), 513u);
}

TEST_CASE("more than 511 blocks take a second command") {
  fixture f({.max_block_size = {0, 64, 128}});
  auto two = f.enabled(2);
  const auto m = f.run(two.read(fifo_address, fixed, 512 * 128, f.buffer()));
  CHECK(m.end == good);
  CHECK(transfers(f.host) == std::vector<sent>{{true, 511, fifo_address}, {true, 1, fifo_address}});
}

TEST_CASE("a card without blocks gets bytes, at most the function's largest at a time") {
  fixture f({.capability = 0});
  auto one = f.enabled(1);
  CHECK(f.run(one.write(0, counting, f.pattern(130))).end == good);
  CHECK(transfers(f.host) == std::vector<sent>{{false, 64, 0}, {false, 64, 64}, {false, 2, 128}});
  auto two = f.enabled(2);
  CHECK(f.run(two.write(0, counting, f.pattern(600))).end == good);
  CHECK(transfers(f.host) == std::vector<sent>{{false, 0, 0}, {false, 88, 512}}); // 0: 512
}

TEST_CASE("a transfer that cannot be is refused with nothing sent") {
  fixture f;
  auto one = f.enabled(1);
  CHECK(f.run(one.read(0, counting, 0, f.buffer())).end == refused);
  CHECK(f.run(one.read(0x2'0000, fixed, 1, f.buffer())).end == refused);
  CHECK(f.run(one.read(0x1'fffc, counting, 5, f.buffer())).end == refused);
  lease small = f.buffer();
  small.append(small.capacity() - 3);
  CHECK(f.run(one.read(0, counting, 4, std::move(small))).end == refused);
  CHECK(f.run(f.bus().function(2).read(0, counting, 4, f.buffer())).end == over);
  CHECK(f.card.log.empty());
  CHECK(f.run(one.read(0x1'fffc, counting, 4, f.buffer())).end == good);
  CHECK(f.run(one.read(0x1'ffff, fixed, 5, f.buffer())).end == good);
}

// --- turns and cancellation ----------------------------------------------------------------------

TEST_CASE("operations take turns in the order they asked") {
  fixture f;
  auto one = f.enabled(1);
  ending ends[6];
  for (std::uint8_t i = 0; i < 6; ++i)
    start_detached(fixture::settle(one.write_byte(0x10, i), ends[i]));
  REQUIRE(f.until([&] { return ends[5].finished; }));
  CHECK(std::ranges::all_of(ends, [](const ending& e) { return e == good; }));
  REQUIRE(f.host.commands.size() == 6u);
  for (std::uint8_t i = 0; i < 6; ++i)
    CHECK_EQ(int(f.host.commands[i].argument & 0xff), int{i});
}

TEST_CASE("a canceled operation that waits for its turn has sent nothing") {
  fixture f;
  auto one = f.enabled(1);
  io::cancel_source stop;
  fixture::moved first, second;
  ending third;
  start_detached(fixture::settle(one.write(0, counting, f.pattern(6400)), first));
  start_detached(
      fixture::settle(one.write(0, counting, f.pattern(10, 0xf0), stop.token()), second));
  start_detached(fixture::settle(one.write_byte(1, 9, stop.token()), third));
  stop.request_cancel();
  REQUIRE(f.until([&] { return first.end.finished && second.end.finished && third.finished; }));
  CHECK(first.end == good);
  CHECK(second.end == was_canceled);
  CHECK_EQ(second.buffer.size(), 10u);
  CHECK(third == was_canceled);
  CHECK_EQ(f.host.commands.size(), 1u);
}

TEST_CASE("an operation whose token has stopped sends nothing, also when the bus is free") {
  fixture f;
  auto one = f.enabled(1);
  auto two = f.bus().function(2);
  io::cancel_source stop;
  stop.request_cancel();
  const io::cancel_token token = stop.token();
  CHECK(f.run(one.write_byte(1, 9, token)) == was_canceled);
  CHECK(f.run(one.read_byte(1, token)).end == was_canceled);
  CHECK(f.run(f.bus().write_common(sdio::cccr::vendor, 1, token)) == was_canceled);
  CHECK(f.run(f.bus().read_common(0, token)).end == was_canceled);
  const auto wrote = f.run(one.write(0, counting, f.pattern(10, 0xf0), token));
  CHECK(wrote.end == was_canceled);
  CHECK_EQ(wrote.buffer.size(), 10u);
  CHECK(f.run(one.read(0, counting, 4, f.buffer(), token)).end == was_canceled);
  CHECK(f.run(two.enable({}, token)) == was_canceled);
  CHECK(f.run(one.disable(token)) == was_canceled);
  CHECK(f.run(f.bus().wait_interrupt(0b10, token)).end == was_canceled);
  CHECK(f.host.commands.empty());
  CHECK(f.run(one.write_byte(1, 9)) == good); // the function still runs
}

TEST_CASE("a canceled transfer stops between two commands, with its lease as it came") {
  for (const bool write : {false, true}) {
    fixture f({.max_block_size = {0, 64, 128}});
    auto two = f.enabled(2);
    io::cancel_source stop;
    fixture::moved m;
    lease data = f.buffer();
    data.append(write ? 512 * 128 : 3);
    start_detached(fixture::settle(
        write ? two.write(fifo_address, fixed, std::move(data), stop.token())
              : two.read(fifo_address, fixed, 512 * 128, std::move(data), stop.token()),
        m));
    REQUIRE(f.until([&] { return f.card.transferring(); }));
    stop.request_cancel();
    REQUIRE(f.until([&] { return m.end.finished; }));
    CHECK(m.end == was_canceled);
    CHECK_EQ(m.buffer.size(), write ? 512u * 128u : 3u);
    CHECK_EQ(transfers(f.host).size(), 1u);
    CHECK_EQ(f.bus().stats().aborts, 0u);
    CHECK_EQ(f.bus().stats().bytes_read + f.bus().stats().bytes_written, 511u * 128u);
  }
}

TEST_CASE("destroying a bus panics while a command runs or an interrupt is waited for") {
  for (const bool interrupt : {false, true}) {
    fixture f;
    fixture::started<std::uint8_t> s;
    const auto [aborted, text] = vtr::testing::panics_with([&] {
      auto waiting = fixture::settle(
          interrupt ? f.bus().wait_interrupt(0b10) : f.bus().read_common(sdio::cccr::vendor), s);
      waiting.handle().resume();
      if (interrupt)
        f.go(time::seconds(1)); // its commands are over: it waits for the card
      std::destroy_at(&f.ex_bus);
      std::_Exit(0);
    });
    CHECK(aborted);
    CHECK(text.contains("sdio: a bus was destroyed while an operation ran"));
  }
}

// --- the interrupt ------------------------------------------------------------------------

TEST_CASE("an interrupt is waited for, and gives the functions that have one") {
  fixture f;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(0b110), s));
  f.go(time::seconds(5));
  CHECK(!s.end.finished);
  CHECK_EQ(int{f.card.common[sdio::cccr::interrupt_enable]}, 0b111);
  CHECK(f.host.armed());
  f.card.functions[2].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK(s.end == good);
  CHECK_EQ(int{*s.value}, 0b100);
  CHECK(!f.host.armed());
  CHECK_EQ(f.bus().stats().idle_interrupts, 0u);
  // Not cleared: the next wait completes at once. Cleared: it waits.
  CHECK_EQ(int{*f.run(f.bus().wait_interrupt(0b110)).value}, 0b100);
  auto two = f.enabled(2);
  CHECK(f.run(two.write_byte(cause_address, 1)) == good);
  start_detached(fixture::settle(f.bus().wait_interrupt(0b110), s = {}));
  f.go(time::seconds(1));
  CHECK(!s.end.finished);
  f.card.functions[1].cause = f.card.functions[2].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK_EQ(int{*s.value}, 0b110);
}

TEST_CASE("an interrupt raised between two waits is seen by the second") {
  fixture f;
  f.card.functions[1].cause = true;
  CHECK_EQ(int{*f.run(f.bus().wait_interrupt(2)).value}, 2);
  auto one = f.enabled(1);
  CHECK(f.run(one.write_byte(cause_address, 1)) == good);
  f.card.functions[1].cause = true;
  f.go(time::seconds(1));
  CHECK_EQ(int{*f.run(f.bus().wait_interrupt(2)).value}, 2);
}

TEST_CASE("only the functions waited for may raise the interrupt") {
  fixture f;
  f.card.functions[1].cause = true;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(0b100), s));
  f.go(time::seconds(1));
  CHECK(!s.end.finished);
  CHECK_EQ(int{f.card.common[sdio::cccr::interrupt_enable]}, 0b101);
  CHECK_EQ(f.bus().stats().idle_interrupts, 0u);
  f.card.functions[2].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK_EQ(int{*s.value}, 0b100);
}

TEST_CASE("an interrupt held for no function is looked at once a millisecond, not always") {
  fixture f;
  auto one = f.enabled(1);
  f.card.idle_interrupt = true;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(2), s));
  f.go(time::milliseconds(100));
  CHECK(!s.end.finished);
  CHECK(f.bus().stats().idle_interrupts >= 95u);
  CHECK(f.bus().stats().idle_interrupts <= 101u);
  CHECK(f.run(one.read_byte(0)).end == good);
  f.card.functions[1].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK_EQ(int{*s.value}, 2);
}

TEST_CASE("a transfer goes on while an interrupt is waited for") {
  fixture f;
  auto two = f.enabled(2);
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(4), s));
  f.go();
  fixture::moved m;
  start_detached(fixture::settle(two.write(fifo_address, fixed, f.pattern(5120)), m));
  REQUIRE(f.until([&] { return f.card.transferring(); }));
  f.card.functions[2].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK(m.end == good);
  CHECK_EQ(int{*s.value}, 4);
}

TEST_CASE("a canceled wait ends, and leaves the interrupt to the next one") {
  fixture f;
  io::cancel_source stop;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(2, stop.token()), s));
  f.go();
  CHECK(f.host.armed());
  stop.request_cancel();
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK(s.end == was_canceled);
  CHECK(!f.host.armed());
  f.card.functions[1].cause = true;
  CHECK_EQ(int{*f.run(f.bus().wait_interrupt(2)).value}, 2);
}

TEST_CASE("an interrupt has one waiter, for functions that are there") {
  fixture f;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(2), s));
  f.go();
  CHECK(f.run(f.bus().wait_interrupt(4)).end == threw(thrown::state_conflict, io::error::exists));
  CHECK(f.run(f.bus().wait_interrupt(0)).end == refused);
  CHECK(f.run(f.bus().wait_interrupt(1)).end == refused);
  CHECK(f.run(f.bus().wait_interrupt(0b1010)).end == refused);
  CHECK(f.host.armed()); // the first one still waits
  f.card.functions[1].cause = true;
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK_EQ(int{*s.value}, 2);
}

TEST_CASE("a start ends the interrupt's waiter") {
  fixture f;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(2), s));
  f.go();
  CHECK(f.run(f.bus().start()) == good);
  REQUIRE(f.until([&] { return s.end.finished; }, time::milliseconds(1)));
  CHECK(s.end == over);
  f.card.functions[1].cause = true;
  CHECK_EQ(int{*f.run(f.bus().wait_interrupt(2)).value}, 2);
}
