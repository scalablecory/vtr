// sd: a card raised to high speed (high_speed.hpp) over the simulated card and host: the
// switch, a card or a controller that has none, a refused, damaged or unanswered switch,
// the block contract at 50 MHz, a card taken back to default speed for its errors, a card
// pulled, put back or changed, and cancellation. The simulated card checks at each command
// that the controller's clock and timing fit the speed the card is at.
#include "fixture.hpp"

#include <vtr/coro/when_all.hpp>
#include <vtr/sd/high_speed.hpp>

#include <vector>

using namespace vtr;
using sd::tests::buf_count;

namespace {

using card_t = sd::high_speed_card<sd::testing::sim_host, exec::executor>;
using fixture = sd::tests::card_fixture<card_t>;
constexpr auto switches = sd::cmd::switch_func;

// Data moves, and then the card and the controller are at one speed.
void check_speed(fixture& f, bool high) {
  CHECK(f.write(9, 2, 0x42).status.has_value());
  const auto back = f.read(9, 2);
  REQUIRE(back.status.has_value());
  CHECK(back.buffer.bytes()[1023] == std::byte{0x42});
  CHECK_EQ(f.card.high_speed(), high);
  CHECK_EQ(f.sc.high_speed(), high);
  CHECK_EQ(f.host.high_speed, high);
  CHECK_EQ(f.card.info().clock_hz, high ? 50'000'000u : 25'000'000u);
  CHECK_EQ(f.host.clock_hz, f.card.info().clock_hz);
}

task<void> flush_into(card_t& c, io::result<void>& out) {
  try {
    out = co_await c.flush();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
  }
}

} // namespace

TEST_CASE("sd high speed: a switch status gives the functions of group 1 and the one selected") {
  std::array<std::byte, sd::switch_status_bytes> status{};
  status[12] = std::byte{0x80};
  status[13] = std::byte{0x03};
  status[16] = std::byte{0xf1}; // group 2 refused, group 1 at function 1
  const auto s = sd::parse_switch_status(status);
  CHECK_EQ(s.supported, 0x8003u);
  CHECK_EQ(s.selected, 1u);
  CHECK(s.high_speed());
  status[13] = std::byte{0x01};
  CHECK(!sd::parse_switch_status(status).high_speed());
  status[13] = std::byte{0x03};
  status[16] = std::byte{0x0f};
  CHECK(!sd::parse_switch_status(status).high_speed());
}

TEST_CASE("sd high speed: the card and then the controller are switched to 50 MHz") {
  fixture f;
  REQUIRE(f.up);
  // The last commands: ACMD6, then the function asked for, switched to, and asked for again.
  const std::vector<std::uint8_t> want{55, 106, 6, 6, 6};
  REQUIRE(f.sc.log.size() > want.size());
  CHECK(std::equal(want.rbegin(), want.rend(), f.sc.log.rbegin()));
  CHECK_EQ(f.host.clock_sets, 3u); // 400 kHz, 25 MHz, 50 MHz
  check_speed(f, true);
  CHECK_EQ(f.card.speed_stats().raised, 1u);
}

TEST_CASE("sd high speed: SDHC passes the block contract") {
  for (const char* name : io::testing::block_case_names)
    sd::tests::contract_case<fixture>(name);
}

TEST_CASE("sd high speed: SDSC passes the block contract") {
  sd::testing::card_options o;
  o.high_capacity = false;
  for (const char* name : io::testing::block_case_names)
    sd::tests::contract_case<fixture>(name, o);
}

TEST_CASE("sd high speed: a controller without it leaves the card at default speed, not asked") {
  fixture f({}, false);
  f.host.can_high_speed = false;
  REQUIRE(f.init().has_value());
  CHECK_EQ(f.count(switches), 0u);
  check_speed(f, false);
}

TEST_CASE("sd high speed: a card without the switch command is not sent it") {
  sd::testing::card_options o;
  o.switch_command = false;
  fixture f(o);
  REQUIRE(f.up);
  CHECK_EQ(f.count(switches), 0u);
  check_speed(f, false);
}

TEST_CASE("sd high speed: a card without the function is asked once and stays at default speed") {
  sd::testing::card_options o;
  o.high_speed = false;
  fixture f(o);
  REQUIRE(f.up);
  CHECK_EQ(f.count(switches), 1u);
  CHECK_EQ(f.card.speed_stats().refused, 1u);
  check_speed(f, false);
}

TEST_CASE("sd high speed: a card that refuses the switch stays at default speed") {
  fixture f({}, false);
  f.sc.switch_refused = true;
  REQUIRE(f.init().has_value());
  CHECK_EQ(f.count(switches), 2u);
  CHECK_EQ(f.count(2), 1u); // CMD2: not identified again
  CHECK_EQ(f.card.speed_stats().refused, 1u);
  check_speed(f, false);
}

TEST_CASE("sd high speed: a damaged switch status has the card identified again, not switched") {
  for (int nth : {1, 2, 3}) { // the card is at default speed, just switched, at high speed
    fixture f({}, false);
    f.sc.bad_switch_status = nth;
    REQUIRE(f.init().has_value());
    CHECK_EQ(f.count(switches), static_cast<std::size_t>(nth));
    CHECK_EQ(f.count(2), 2u);
    CHECK_EQ(f.card.speed_stats().failed, 1u);
    check_speed(f, false);
    REQUIRE(f.init().has_value()); // the card is remembered
    CHECK_EQ(f.count(switches), static_cast<std::size_t>(nth));
    check_speed(f, false);
  }
}

TEST_CASE("sd high speed: a switch with no answer, or whose status is lost, is a failed one") {
  for (bool lost : {false, true}) {
    fixture f({}, false);
    if (lost) {
      f.host.lose_read_blocks = 1;
    } else { // a card whose CSD names a command it does not have
      f.sc.o_.switch_command = false;
      f.expect_violations = true;
    }
    REQUIRE(f.init().has_value());
    CHECK_EQ(f.count(switches), 1u);
    CHECK_EQ(f.card.speed_stats().failed, 1u);
    check_speed(f, false);
    CHECK_EQ(f.card.stats().reidentified, 0u); // the timeout did not leave the card lost
  }
}

TEST_CASE("sd high speed: three requests in a row that fail take the card to default speed") {
  fixture f;
  REQUIRE(f.up);
  f.sc.bad_after = 0;
  for (int i = 0; i < 3; ++i) {
    CHECK_EQ(f.card.high_speed(), true);
    const auto c = i == 1 ? f.write(3, 1, 1) : f.read(3);
    REQUIRE(!c.status);
    CHECK(c.status.error() == io::error::io_failure);
  }
  f.sc.bad_after = -1;   // the driver cannot know that the bus is good again
  check_speed(f, false); // the next request
  CHECK_EQ(f.card.speed_stats().fallen_back, 1u);
  CHECK_EQ(f.count(switches), 3u); // not tried again
  CHECK_EQ(f.card.stats().reidentified, 1u);
  REQUIRE(f.init().has_value()); // and it stays there
  check_speed(f, false);
  // Another card in the slot is tried.
  f.sc.o_.serial = 99;
  f.sc.power_cycle();
  REQUIRE(f.init().has_value());
  check_speed(f, true);
}

TEST_CASE("sd high speed: a request that succeeds starts the count of failures again") {
  fixture f;
  REQUIRE(f.up);
  for (int i = 0; i < 4; ++i) {
    f.sc.data_crc_errors = 1;
    CHECK(!f.read(3).status);
    if (i % 2 == 1)
      CHECK(f.read(3).status.has_value());
  }
  check_speed(f, true);
  CHECK_EQ(f.card.speed_stats().fallen_back, 0u);
}

TEST_CASE("sd high speed: a card pulled and put back is raised again by the next request") {
  for (int request = 0; request < 3; ++request) {
    fixture f;
    REQUIRE(f.up);
    f.sc.removed = true;
    CHECK(!f.read(1).status);
    const auto still = f.read(1);
    REQUIRE(!still.status);
    CHECK(still.status.error() == io::error::timed_out);
    f.sc.removed = false;
    f.sc.power_cycle();
    if (request == 0) {
      CHECK(f.read(1).status.has_value());
    } else if (request == 1) {
      CHECK(f.write(1, 1, 1).status.has_value());
    } else {
      io::result<void> flushed = std::unexpected(io::error::closed);
      REQUIRE(f.run(flush_into(f.card, flushed)));
      CHECK(flushed.has_value());
    }
    CHECK_EQ(f.card.stats().reidentified, 1u);
    CHECK_EQ(f.card.speed_stats().raised, 2u);
    check_speed(f, true);
  }
}

TEST_CASE("sd high speed: a slot that reports no card fails requests until there is one") {
  fixture f;
  REQUIRE(f.up);
  f.host.present = false;
  for (int i = 0; i < 2; ++i) {
    const auto gone = f.read(1);
    REQUIRE(!gone.status);
    CHECK(gone.status.error() == io::error::not_connected);
  }
  CHECK_EQ(f.buffers_free(), buf_count);
  f.host.present = true;
  f.sc.power_cycle();
  check_speed(f, true);
}

TEST_CASE("sd high speed: a card that only timed out once is asked, not identified again") {
  fixture f;
  REQUIRE(f.up);
  f.sc.no_answer.insert(sd::cmd::read_single_block);
  CHECK(!f.read(1).status);
  f.sc.no_answer.clear();
  check_speed(f, true);
  CHECK_EQ(f.card.stats().reidentified, 0u);
  CHECK_EQ(f.count(switches), 3u);
}

TEST_CASE("sd high speed: a card pulled while it is switched is raised once it is back") {
  for (bool detected : {false, true}) {
    fixture f({}, false);
    f.each_pass = [&] {
      if (f.count(switches) == 2)
        (detected ? f.host.present : f.sc.removed) = !detected;
    };
    CHECK(!f.init());
    f.each_pass = nullptr;
    f.host.present = true;
    f.sc.removed = false;
    f.sc.power_cycle();
    REQUIRE(f.init().has_value());
    check_speed(f, true);
  }
}

TEST_CASE("sd high speed: a card exchanged while it is switched is raised at the next init") {
  fixture f({}, false);
  f.expect_violations = true; // the new card is sent the next CMD6 while it is idle
  f.each_pass = [&] {
    if (f.count(switches) == 1 && f.sc.o_.serial != 99) {
      f.sc.o_.serial = 99;
      f.sc.power_cycle();
    }
  };
  REQUIRE(f.init().has_value());
  check_speed(f, false);
  REQUIRE(f.init().has_value());
  check_speed(f, true);
  f.each_pass = nullptr; // and so is the first one
  f.sc.o_.serial = sd::testing::card_options{}.serial;
  f.sc.power_cycle();
  REQUIRE(f.init().has_value());
  check_speed(f, true);
}

TEST_CASE("sd high speed: a canceled init is canceled at any point, and the next one raises") {
  struct body {
    static task<void> init(card_t& c, io::cancel_token stop, io::result<void>& out) {
      out = co_await c.init(stop);
    }
  };
  for (std::size_t after = 0; after <= 3; ++after) { // the switch commands the card has seen
    fixture f({}, false);
    io::cancel_source stop;
    f.each_pass = [&] {
      if (f.count(switches) >= after)
        stop.request_cancel();
    };
    io::result<void> out{};
    REQUIRE(f.run(body::init(f.card, stop.token(), out)));
    f.each_pass = nullptr;
    REQUIRE(!out);
    CHECK(out.error() == io::error::canceled);
    CHECK_EQ(f.card.speed_stats().failed, 0u); // the card is not to blame
    REQUIRE(f.init().has_value());
    check_speed(f, true);
  }
}

TEST_CASE("sd high speed: a request canceled while the card is raised leaves that to the next") {
  fixture f;
  REQUIRE(f.up);
  f.host.present = false;
  CHECK(!f.read(1).status);
  f.host.present = true;
  f.sc.power_cycle();
  io::cancel_source stop;
  f.each_pass = [&] {
    if (f.count(switches) == 5) // three at init(), then the switch itself
      stop.request_cancel();
  };
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(fixture::read_into(f.card, 1, 1, f.buffer(), stop.token(), out)));
  f.each_pass = nullptr;
  REQUIRE(!out.status);
  CHECK(out.status.error() == io::error::canceled);
  CHECK(!out.buffer.empty()); // a value: the lease comes back
  check_speed(f, true);
}

TEST_CASE("sd high speed: a request or an init while a request runs is refused") {
  struct body {
    static task<void> run(fixture& f, io::completion<std::size_t>& first,
                          io::completion<std::size_t>& second, io::result<void>& third) {
      co_await when_all(fixture::read_into(f.card, 1, 1, f.buffer(), {}, first),
                        fixture::read_into(f.card, 2, 1, f.buffer(), {}, second),
                        fixture::init_into(f.card, third));
    }
  };
  for (bool lost : {false, true}) { // the first one moves data, or has the card identified
    fixture f;
    REQUIRE(f.up);
    if (lost) {
      f.host.present = false;
      CHECK(!f.read(1).status);
      f.host.present = true;
      f.sc.power_cycle();
    }
    io::completion<std::size_t> first{std::unexpected(io::error::closed), {}};
    io::completion<std::size_t> second{std::unexpected(io::error::closed), {}};
    io::result<void> third{};
    REQUIRE(f.run(body::run(f, first, second, third)));
    CHECK(first.status.has_value());
    REQUIRE(!second.status);
    CHECK(second.status.error() == io::error::no_buffer_space);
    REQUIRE(!third);
    CHECK(third.error() == io::error::no_buffer_space);
    CHECK_EQ(f.card.stats().refused_busy, 2u);
    check_speed(f, true);
  }
}
