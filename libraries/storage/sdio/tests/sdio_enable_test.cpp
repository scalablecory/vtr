// sdio::bus over the simulated card: what the card and the bus believe of a function that is
// enabled again, enabled twice at once, or whose enabling failed, and of an interrupt mask
// whose write failed. The plain cases are in sdio_bus_test.cpp.
#include "bus_fixture.hpp"

using namespace vtr;
using namespace sdio::testing;

namespace {

constexpr ending taken = threw(thrown::state_conflict, io::error::exists);

// The next CMD52 but `before` is carried out three times, and each answer to it is lost.
void lose_answers(fixture& f, unsigned before = 0) {
  f.card.on_wire(wire::answer_dropped, sdio::cmd::io_rw_direct, 1, before);
  for (int repeat = 0; repeat < 2; ++repeat) // (a question comes between two of them)
    f.card.on_wire(wire::answer_dropped, sdio::cmd::io_rw_direct, 1, 1);
}
int io_enable(const fixture& f) { return f.card.common[sdio::cccr::io_enable]; }

} // namespace

TEST_CASE("only the lower 17 bits of a CIS pointer are used") {
  fixture f({}, false);
  f.card.common[sdio::fbr::base(1) + sdio::fbr::cis + 2] |= 0xfe;
  f.card.common[sdio::cccr::common_cis + 2] |= 0xfe;
  CHECK(f.run(f.bus().start()) == good);
}

TEST_CASE("a function enabled right after a disable is ready anew, not still") {
  fixture f;
  auto one = f.enabled(1);
  REQUIRE(f.run(one.disable()) == good);
  f.card.functions[1].still_ready_polls = 3;
  f.card.functions[1].ready_polls = 3;
  CHECK(f.run(one.enable({})) == good);
  CHECK_EQ(f.card.functions[1].still_ready_polls, 0);
  CHECK_EQ(f.card.functions[1].ready_polls, 0);
  CHECK_EQ(io_enable(f), 0b010);
}

TEST_CASE("a function that does not go off within the limit is left disabled") {
  fixture f;
  auto one = f.enabled(1);
  REQUIRE(f.run(one.disable()) == good);
  f.card.functions[1].still_ready_polls = 1'000'000;
  const time::instant begin = f.world.now();
  CHECK(f.run(one.enable({})) == late);
  CHECK(f.world.now() - begin >= sdio::ready_limit);
  CHECK(f.world.now() - begin <= sdio::ready_limit + sdio::ready_poll * 2);
  CHECK_EQ(io_enable(f), 0);
  f.card.functions[1].still_ready_polls = 0;
  CHECK(f.run(one.enable({})) == good);
}

TEST_CASE("a function that another enable is setting up cannot be enabled") {
  fixture f;
  auto one = f.bus().function(1);
  f.card.functions[1].ready_polls = 5;
  ending first, second;
  start_detached(fixture::settle(one.enable({.block_size = 64}), first));
  f.go();
  REQUIRE(!first.finished);
  start_detached(fixture::settle(one.enable({.block_size = 32}), second));
  REQUIRE(f.until([&] { return first.finished && second.finished; }));
  CHECK(first == good);
  CHECK(second == taken);
  CHECK_EQ(int{f.card.common[sdio::fbr::base(1) + sdio::fbr::block_size]}, 64);
  // The refused one took nothing with it: the function is enabled, and can be anew.
  CHECK(f.run(one.enable({})) == taken);
  CHECK(f.run(f.bus().function(2).enable({})) == good);
  CHECK_EQ(io_enable(f), 0b110);
  CHECK(f.run(one.disable()) == good);
  CHECK(f.run(one.enable({})) == good);
}

TEST_CASE("a start while a function is being enabled leaves it to be enabled anew") {
  fixture f({.power_up_polls = 0}); // a start takes no time
  auto one = f.bus().function(1);
  f.card.functions[1].ready_polls = -1;
  ending old, fresh;
  start_detached(fixture::settle(one.enable({}), old));
  f.go(time::milliseconds(5)); // it waits before it asks again
  REQUIRE(!old.finished);
  REQUIRE(f.run(f.bus().start()) == good);
  f.card.functions[1].ready_polls = 5;
  start_detached(fixture::settle(f.bus().function(1).enable({}), fresh));
  f.go();
  REQUIRE(!old.finished); // it ends while the new one is at work
  REQUIRE(f.until([&] { return old.finished; }));
  REQUIRE(!fresh.finished);
  CHECK(old == over);
  CHECK(f.run(f.bus().function(2).enable({})) == good);
  CHECK_EQ(io_enable(f), 0b110);
  REQUIRE(f.until([&] { return fresh.finished; }));
  CHECK(fresh == good);
}

TEST_CASE("a function whose enabling failed is not enabled by the next write, and is reset") {
  fixture f({.capability = 0}); // no block sizes: the first command is the enable register's
  lose_answers(f);
  CHECK(f.run(f.bus().function(1).enable({})) == late);
  REQUIRE(!f.bus().lost());
  CHECK_EQ(io_enable(f), 0b010); // the card carried it out
  CHECK(f.run(f.bus().function(2).enable({})) == good);
  CHECK_EQ(io_enable(f), 0b100);

  // One that still runs in the card is turned off before it is enabled again.
  lose_answers(f);
  CHECK(f.run(f.bus().function(2).disable()) == late);
  lose_answers(f);
  CHECK(f.run(f.bus().function(1).enable({})) == late);
  REQUIRE(io_enable(f) == 0b010 || io_enable(f) == 0b000);
  f.card.functions[1].still_ready_polls = 2;
  f.card.functions[1].ready_polls = 2;
  CHECK(f.run(f.bus().function(1).enable({})) == good);
  CHECK_EQ(f.card.functions[1].ready_polls, 0);
  CHECK_EQ(io_enable(f), 0b010);
}

TEST_CASE("an interrupt's mask is written again after a write of it that failed") {
  fixture f;
  f.card.functions[1].cause = true;
  REQUIRE(f.run(f.bus().wait_interrupt(0b010)).value == 0b010);
  f.card.functions[1].cause = false;
  lose_answers(f); // the card has the next wait's mask, and the bus does not know
  CHECK(f.run(f.bus().wait_interrupt(0b100)).end == late);
  REQUIRE(!f.bus().lost());
  CHECK_EQ(int{f.card.common[sdio::cccr::interrupt_enable]}, 0b101);
  f.card.functions[1].cause = true;
  io::cancel_source stop;
  fixture::started<std::uint8_t> s;
  start_detached(fixture::settle(f.bus().wait_interrupt(0b010, stop.token()), s));
  CHECK(f.until([&] { return s.end.finished; }, time::seconds(10)));
  stop.request_cancel(); // (so that a wait that is not over ends)
  REQUIRE(f.until([&] { return s.end.finished; }));
  CHECK(s.end == good);
}
