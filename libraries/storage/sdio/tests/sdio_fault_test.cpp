// sdio::bus when commands, answers and data are disturbed: each thing that can happen to a
// command on the way, on a register read, a register write that counts, a FIFO and the
// card's own registers; R5's flags; transfers whose data fails or stops; a card that is
// lost; a controller that shuts down or never completes. What must hold is decision 0219's
// items 5, 6, 9 and 10: nothing is done twice on a guess, and the card stays usable.
#include "bus_fixture.hpp"

#include <algorithm>

using namespace vtr;
using enum sdio::addressing;
using namespace sdio::testing;
using sdio::cmd::io_rw_direct;
using sdio::cmd::io_rw_extended;

// --- one disturbed command ----------------------------------------------------------------

TEST_CASE("a register write that came damaged is repeated, and carried out once") {
  fixture f;
  auto one = f.enabled(1);
  f.card.on_wire(wire::command_damaged, io_rw_direct);
  CHECK(f.run(one.write_byte(0x10, 7)) == good);
  CHECK_EQ(f.card.functions[1].writes[0x10], 1u);
  const auto& s = f.bus().stats();
  CHECK_EQ(s.unanswered, 1u);
  CHECK_EQ(s.questions, 1u);
  CHECK_EQ(s.refused, 1u);
  CHECK_EQ(s.repeats, 1u);
  CHECK_EQ(s.unknown_effects, 0u);
}

TEST_CASE("a register write whose command or answer was lost fails, and is not repeated") {
  for (const wire what : {wire::command_dropped, wire::answer_dropped, wire::answer_damaged}) {
    fixture f;
    auto one = f.enabled(1);
    f.card.on_wire(what, io_rw_direct);
    CHECK(f.run(one.write_byte(0x10, 7)) == (what == wire::answer_damaged ? failed : late));
    CHECK_EQ(f.card.functions[1].writes[0x10], what == wire::command_dropped ? 0u : 1u);
    const auto& s = f.bus().stats();
    CHECK_EQ(s.unanswered, what == wire::answer_damaged ? 0u : 1u);
    CHECK_EQ(s.damaged_answers, what == wire::answer_damaged ? 1u : 0u);
    CHECK_EQ(s.questions, 1u);
    CHECK_EQ(s.repeats, 0u);
    CHECK_EQ(s.unknown_effects, 1u);
    CHECK(!f.bus().lost());
    CHECK(f.run(one.write_byte(0x10, 8)) == good);
  }
}

TEST_CASE("a register read of a function is repeated only when the card had refused it") {
  for (const wire what :
       {wire::command_dropped, wire::command_damaged, wire::answer_dropped, wire::answer_damaged}) {
    fixture f;
    auto one = f.enabled(1);
    f.card.on_wire(what, io_rw_direct);
    const auto got = f.run(one.read_byte(3));
    CHECK_EQ(got.end.kind == thrown::none, what == wire::command_damaged);
    CHECK_EQ(f.bus().stats().repeats, what == wire::command_damaged ? 1u : 0u);
    CHECK(f.run(one.read_byte(3)).end == good);
  }
}

TEST_CASE("the card's own registers are repeated whatever was lost, and the maker's are not") {
  for (const wire what :
       {wire::command_dropped, wire::command_damaged, wire::answer_dropped, wire::answer_damaged}) {
    fixture f;
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(int{*f.run(f.bus().read_common(sdio::cccr::revision)).value}, 0x32);
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(int{*f.run(f.bus().read_common(0xef)).value}, 0);
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(int{*f.run(f.bus().read_common(f.card.cis_at[0])).value}, 0x15);
    CHECK_EQ(f.bus().stats().repeats, 3u);
    CHECK_EQ(f.bus().stats().unknown_effects, 0u);
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(f.run(f.bus().write_common(0xf0, 1)) == good, what == wire::command_damaged);
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(f.run(f.bus().read_common(0xf0)).end == good, what == wire::command_damaged);
    // A function's basic registers have a window that moves when it is read.
    f.card.on_wire(what, io_rw_direct);
    CHECK_EQ(f.run(f.bus().read_common(0x10f)).end == good, what == wire::command_damaged);
  }
}

TEST_CASE("a FIFO read that came damaged is repeated and loses nothing") {
  fixture f;
  auto two = f.enabled(2);
  for (int i = 0; i < 1100; ++i)
    f.card.functions[2].fifo_out.push_back(static_cast<std::uint8_t>(i));
  f.card.on_wire(wire::command_damaged, io_rw_extended, 2);
  auto m = f.run(two.read(fifo_address, fixed, 1100, f.buffer()));
  CHECK(m.end == good);
  REQUIRE(m.buffer.size() == 1100u);
  for (int i = 0; i < 1100; ++i)
    CHECK_EQ(std::to_integer<int>(m.buffer.bytes()[static_cast<std::size_t>(i)]), i & 0xff);
  CHECK_EQ(f.bus().stats().repeats, 2u);
  CHECK_EQ(f.card.aborts, 2u); // the question of a transfer
  // The second command of one.
  f.card.on_wire(wire::command_damaged, io_rw_extended, 1, 1);
  CHECK(f.run(two.write(fifo_address, fixed, f.pattern(700))).end == good);
  CHECK_EQ(f.card.functions[2].fifo_in.size(), 700u);
}

TEST_CASE("a FIFO is never read or written again on a guess") {
  for (const wire what : {wire::command_dropped, wire::answer_dropped, wire::answer_damaged}) {
    for (const bool write : {false, true}) {
      fixture f;
      auto two = f.enabled(2);
      f.card.functions[2].fifo_out.assign(2048, 1);
      f.card.on_wire(what, io_rw_extended);
      const auto m = write ? f.run(two.write(fifo_address, fixed, f.pattern(1024)))
                           : f.run(two.read(fifo_address, fixed, 1024, f.buffer()));
      CHECK(m.end == (what == wire::answer_damaged ? failed : late));
      CHECK_EQ(std::ranges::count(f.card.log, io_rw_extended), 1);
      CHECK_EQ(f.bus().stats().unknown_effects, 1u);
      CHECK_EQ(f.card.aborts, 1u);
      CHECK(!f.card.transferring()); // what the card may have begun was stopped
      CHECK(f.run(two.write(fifo_address, fixed, f.pattern(1024))).end == good);
    }
  }
}

TEST_CASE("a command is repeated at most twice") {
  fixture f;
  auto one = f.enabled(1);
  // Each command is damaged and each question between is not.
  f.card.on_wire(wire::command_damaged, io_rw_extended, 3);
  CHECK(f.run(one.write(0, counting, f.pattern(4))).end == late);
  CHECK_EQ(std::ranges::count(f.card.log, io_rw_extended), 3);
  CHECK_EQ(f.bus().stats().repeats, 2u);
  CHECK_EQ(f.bus().stats().refused, 3u);
  CHECK_EQ(f.bus().stats().unknown_effects, 0u); // the card had said no each time
  CHECK(f.run(one.write(0, counting, f.pattern(4))).end == good);
}

TEST_CASE("a later question's flag says nothing of the command") {
  fixture f;
  auto one = f.enabled(1);
  // The write is carried out and its answer lost; the first question is damaged; the second
  // one is answered, with COM_CRC_ERROR for the first.
  f.card.on_wire(wire::answer_dropped, io_rw_direct);
  f.card.on_wire(wire::command_damaged, io_rw_direct);
  CHECK(f.run(one.write_byte(0x10, 7)) == late);
  CHECK_EQ(f.card.functions[1].writes[0x10], 1u);
  CHECK_EQ(f.bus().stats().questions, 2u);
  CHECK_EQ(f.bus().stats().refused, 0u);
  CHECK_EQ(f.bus().stats().unknown_effects, 1u);
}

TEST_CASE("a card that calls the command illegal is not sent it again") {
  fixture f;
  auto one = f.enabled(1);
  f.card.on_wire(wire::command_illegal, io_rw_direct);
  CHECK(f.run(one.read_byte(1)).end == late);
  f.card.on_wire(wire::command_illegal, io_rw_direct);
  CHECK(f.run(f.bus().read_common(0)).end == late); // though it would be safe
  CHECK_EQ(f.bus().stats().refused, 2u);
  CHECK_EQ(f.bus().stats().repeats, 0u);
  CHECK_EQ(f.bus().stats().unknown_effects, 0u);
  CHECK(f.run(one.read_byte(1)).end == good);
}

// --- R5's flags ---------------------------------------------------------------------------

TEST_CASE("each flag about the command fails it, and a transfer is stopped without its data") {
  for (const std::uint32_t flag :
       {sdio::flag::error, sdio::flag::function_number, sdio::flag::out_of_range}) {
    fixture f;
    auto one = f.enabled(1);
    f.card.functions[1].refuse = flag;
    CHECK(f.run(one.read_byte(0)).end == failed);
    CHECK_EQ(f.bus().stats().questions, 0u);
    f.card.functions[1].refuse = flag;
    CHECK(f.run(one.write_byte(0, 1)) == failed);
    f.card.functions[1].refuse = flag;
    const time::instant begin = f.world.now();
    CHECK(f.run(one.read(0, counting, 128, f.buffer())).end == failed);
    CHECK(f.world.now() == begin); // no timeout was waited for
    CHECK_EQ(f.card.aborts, 1u);
    CHECK_EQ(f.bus().stats().failed_flags, 3u);
    CHECK_EQ(f.bus().stats().repeats, 0u);
    CHECK(f.run(one.read(0, counting, 128, f.buffer())).end == good);
  }
}

TEST_CASE("a flag about the command before is counted and stops nothing") {
  fixture f;
  auto one = f.enabled(1);
  const auto before = f.bus().stats().late_reports;
  (void)f.card.command({sd::cmd::send_csd, 0, {}}); // not legal for an I/O card
  const auto m = f.run(one.read(0, counting, 128, f.buffer()));
  CHECK(m.end == good);
  CHECK_EQ(m.buffer.size(), 128u);
  CHECK_EQ(f.bus().stats().late_reports, before + 1);
}

// --- data ---------------------------------------------------------------------------------

TEST_CASE("a transfer whose data fails or stops is ended, stopped and not repeated") {
  for (const bool write : {false, true}) {
    for (const bool damaged : {false, true}) {
      fixture f;
      auto two = f.enabled(2);
      (damaged ? f.card.damage_block : f.card.stop_after_blocks) = 1;
      const auto m = write ? f.run(two.write(fifo_address, fixed, f.pattern(2048)))
                           : f.run(two.read(fifo_address, fixed, 2048, f.buffer()));
      CHECK(m.end == (damaged ? failed : late));
      CHECK_EQ(std::ranges::count(f.card.log, io_rw_extended), 1);
      CHECK_EQ(f.card.aborts, 1u);
      CHECK_EQ(f.bus().stats().data_errors, 1u);
      CHECK_EQ(f.bus().stats().aborts, 1u);
      CHECK_EQ(f.bus().stats().unanswered, 0u);
      CHECK_EQ(f.bus().stats().unknown_effects, 0u);
      f.card.stop_after_blocks = -1;
      CHECK(f.run(two.read(fifo_address, fixed, 2048, f.buffer())).end == good);
    }
  }
}

TEST_CASE("an operation that waits behind one that fails begins after the abort") {
  fixture f;
  auto two = f.enabled(2);
  f.card.stop_after_blocks = 1;
  fixture::moved first;
  ending second;
  start_detached(fixture::settle(two.write(fifo_address, fixed, f.pattern(2048)), first));
  start_detached(fixture::settle(two.write_byte(5, 1), second));
  REQUIRE(f.until([&] { return first.end.finished && second.finished; }));
  CHECK(first.end == late);
  CHECK(second == good);
  REQUIRE(f.host.commands.size() == 3u);
  CHECK_EQ(f.host.commands[1].argument, sdio::direct_write(0, sdio::cccr::io_abort, 2));
  CHECK_EQ(f.host.commands[2].argument, sdio::direct_write(2, 5, 1));
}

// --- a lost card --------------------------------------------------------------------------

TEST_CASE("a card that answers no question is lost, and every operation says so until a start") {
  fixture f;
  auto one = f.enabled(1);
  fixture::started<std::uint8_t> waiter;
  start_detached(fixture::settle(f.bus().wait_interrupt(2), waiter));
  f.go();
  ending behind;
  f.card.removed = true;
  f.card.log.clear();
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(one.read_byte(0), s));
  start_detached(fixture::settle(one.write_byte(0, 1), behind));
  REQUIRE(f.until([&] { return s.end.finished && behind.finished && waiter.end.finished; },
                  time::milliseconds(1)));
  CHECK(s.end == gone);
  CHECK(behind == gone);
  CHECK(waiter.end == gone);
  CHECK(f.bus().lost());
  CHECK_EQ(f.card.log.size(), 1u + sdio::max_questions);
  CHECK_EQ(f.bus().stats().lost_cards, 1u);
  CHECK(f.run(one.read(0, counting, 4, f.buffer())).end == gone);
  CHECK(f.run(one.enable({})) == gone);
  CHECK(f.run(one.disable()) == gone);
  CHECK(f.run(f.bus().read_common(0)).end == gone);
  CHECK(f.run(f.bus().wait_interrupt(2)).end == gone);
  CHECK(calling([&] { return f.bus().function(1); }) == gone);
  CHECK_EQ(f.card.log.size(), 1u + sdio::max_questions); // nothing was sent
}

TEST_CASE("a start brings a lost card back, and functions from before it are over") {
  fixture f;
  auto one = f.enabled(1);
  f.card.removed = true;
  CHECK(f.run(one.read_byte(0)).end == gone);
  f.card.removed = false;
  f.card.power_cycle();
  CHECK(f.run(f.bus().start()) == good);
  CHECK(!f.bus().lost());
  CHECK(f.run(one.read_byte(0)).end == over);
  CHECK(f.run(f.enabled(1).read_byte(0)).end == good);
}

TEST_CASE("one answer to three questions keeps the card, and none loses it") {
  fixture f;
  auto one = f.enabled(1);
  f.card.on_wire(wire::command_dropped, io_rw_direct, 3); // the command and two questions
  CHECK(f.run(one.read_byte(0)).end == late);
  CHECK(!f.bus().lost());
  CHECK_EQ(f.bus().stats().questions, 3u);
  // A damaged answer cannot be read, so it does not count as one.
  f.card.on_wire(wire::answer_damaged, io_rw_direct, 4);
  CHECK(f.run(one.read_byte(0)).end == gone);
  CHECK(f.bus().lost());
}

TEST_CASE("a card that does not take the abort is lost") {
  fixture f;
  auto two = f.enabled(2);
  f.card.stop_after_blocks = 0;
  f.card.refuse_abort = true;
  CHECK(f.run(two.read(fifo_address, fixed, 512, f.buffer())).end == gone);
  CHECK(f.bus().lost());
}

TEST_CASE("a slot that reports no card loses it at once") {
  fixture f;
  auto one = f.enabled(1);
  f.host.present = false;
  CHECK(f.run(one.read_byte(0)).end == gone);
  CHECK(f.bus().lost());
  CHECK_EQ(f.bus().stats().questions, 0u);
}

// --- start under disturbance --------------------------------------------------------------

TEST_CASE("one disturbed command does not keep a card from starting") {
  for (const std::uint8_t index : {sdio::cmd::io_send_op_cond, sd::cmd::send_relative_addr,
                                   sd::cmd::select_card, sdio::cmd::io_rw_direct}) {
    for (const wire what : {wire::command_dropped, wire::command_damaged, wire::answer_dropped,
                            wire::answer_damaged}) {
      for (const unsigned skip : {0u, 1u, 40u}) {
        fixture f({}, false);
        f.card.on_wire(what, index, 1, skip);
        CHECK(f.run(f.bus().start()) == good);
        CHECK(f.run(f.enabled(1).read_byte(0)).end == good);
      }
    }
  }
}

TEST_CASE("a card lost while it is being described fails the start") {
  fixture f({}, false);
  f.card.on_wire(wire::command_dropped, io_rw_direct, 4, 20);
  CHECK(f.run(f.bus().start()) == gone);
  CHECK(!f.bus().started());
  CHECK(f.run(f.bus().start()) == good);
}

// --- the controller -----------------------------------------------------------------------

TEST_CASE("a controller that shut down ends operations as closed") {
  fixture f;
  auto one = f.enabled(1);
  f.host.closed = true;
  CHECK(f.run(one.read_byte(0)).end == over);
  CHECK(f.run(one.write(0, counting, f.pattern(4))).end == over);
  CHECK(f.run(f.bus().start()) == over);
}

TEST_CASE("a controller that never completes is bounded by the bus's limits") {
  fixture f;
  auto one = f.enabled(1);
  f.host.stuck = true;
  const time::instant begin = f.world.now();
  CHECK(f.run(one.read_byte(0)).end == gone);
  CHECK(f.world.now() - begin >= sdio::access_limit * (1 + sdio::max_questions));
  CHECK(f.world.now() - begin < sdio::access_limit * (2 + sdio::max_questions));
}

TEST_CASE("a transfer's limit grows with its bytes") {
  fixture f({.capability = sdio::cccr::low_speed | sdio::cccr::multi_block, .speed = 0x48});
  auto two = f.enabled(2); // 400 kHz on one line: 20 us a byte
  fixture::moved m;
  start_detached(fixture::settle(two.read(fifo_address, fixed, 100 * 512, f.buffer()), m));
  REQUIRE(f.until([&] { return f.card.transferring(); }));
  f.host.stuck = true;
  f.go(time::microseconds(1'000'000 + 100 * 512 * 20 - 1));
  CHECK_EQ(f.bus().stats().data_errors, 0u);
  f.go(time::microseconds(1));
  CHECK_EQ(f.bus().stats().data_errors, 1u);
  f.host.stuck = false;
  REQUIRE(f.until([&] { return m.end.finished; }));
  CHECK(m.end == late);
}
