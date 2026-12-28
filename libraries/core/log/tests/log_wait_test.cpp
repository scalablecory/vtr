// Waits (decision 0244 amendment A4): what a live operation waits on, as an aside marked
// site::wait. A deadline travels as the time left at the record's instant; an amount as the
// message's own fields; the end of a wait as its own record. The console leaves them out,
// the feed (asides on) prints them with their own marker, and a closed or compiled-out
// token writes none.
#define LOG_SUITE "log"
#include "log_fixture.hpp"

#include <string>
#include <type_traits>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;
using log_tests::message;
using log_tests::string_out;

namespace {

using rec_sink = log::recording_sink<16>;
using rec_logger = log::logger<log::config, log::sinks<rec_sink>>;

struct fixture {
  manual_clock clock;
  rec_logger lg{time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{})};
  rec_sink& sink() { return lg.sinks().get<0>(); }
};

struct levels : log::config {
  static constexpr std::size_t level_slots = 16;
};
using runtime_logger = log::logger<levels, log::sinks<rec_sink>>;

std::string line_of(const log::record& r, bool asides) {
  std::string text;
  int writes = 0;
  log::console_sink<string_out> c(string_out{&text, &writes}, {.asides = asides});
  c.write(r);
  return text;
}

} // namespace

TEST_CASE("log: a wait with a deadline carries the time left at its instant, the feed alone "
          "prints it") {
  fixture f;
  f.clock.at = time::instant{1'000'000'000};
  auto lookup = f.lg.start<log::cat::dns, "A {name}">(std::string_view("pool.ntp.org"));
  f.clock.at = time::instant{1'200'000'000};
  lookup.wait<"answer from {server}">(time::instant{3'000'000'000},
                                      io::ipv4_address::from_octets(10, 0, 0, 1));
  f.clock.at = time::instant{1'500'000'000};
  lookup.waited();
  lookup.done<"found">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  const log::record& wait = f.sink()[1];
  CHECK(wait.kind() == log::kind::progress);
  CHECK(wait.where->aside);
  CHECK(!wait.where->quiet);
  CHECK(wait.where->wait == log::wait_mark::until);
  CHECK_EQ(wait.field_count(), 1u);
  CHECK_EQ(wait.wait_left().ns, 1'800'000'000);
  CHECK_EQ(wait.op_id(), lookup.id().value);
  CHECK_EQ(message(wait), "answer from 10.0.0.1");
  const log::record& over = f.sink()[2];
  CHECK(over.where->wait == log::wait_mark::over);
  CHECK(over.where->aside);
  CHECK_EQ(over.op_id(), lookup.id().value);
  CHECK(f.sink()[3].where->wait == log::wait_mark::none);
  CHECK_EQ(line_of(wait, false), "");
  CHECK_EQ(line_of(over, false), "");
  CHECK_EQ(line_of(wait, true), "+1.200 I dns  = #1 answer from 10.0.0.1, 1.8 s left\n");
  CHECK_EQ(line_of(over, true), "+1.500 I dns  = #1 resumed\n");
}

TEST_CASE("log: a wait for an amount has no time; one whose deadline is past is due") {
  fixture f;
  f.clock.at = time::instant{2'000'000'000};
  auto conn = f.lg.start<log::cat::net, "80 client {peer}">("10.0.0.4");
  conn.wait<"window {window}, {queued} queued">(0u, 12'288u);
  conn.wait<"SYN-ACK">(time::instant{1'000'000'000});
  conn.wait<"SYN-ACK">(time::instant{2'000'000'000}); // due at its own instant
  conn.done<"closed">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 5);
  const log::record& amount = f.sink()[1];
  CHECK(amount.where->wait == log::wait_mark::amount);
  CHECK_EQ(amount.field_count(), 2u);
  CHECK_EQ(line_of(amount, true), "+2.000 I net  = #1 window 0, 12288 queued\n");
  CHECK(f.sink()[2].where->wait == log::wait_mark::until);
  CHECK_EQ(f.sink()[2].wait_left().ns, -1'000'000'000);
  CHECK_EQ(line_of(f.sink()[2], true), "+2.000 I net  = #1 SYN-ACK, due\n");
  CHECK_EQ(line_of(f.sink()[3], true), "+2.000 I net  = #1 SYN-ACK, due\n");
}

TEST_CASE("log: a wait on a closed token, one off at run time and one compiled out write "
          "nothing") {
  fixture f;
  log::operation<rec_logger, log::level::info, log::cat::app> closed;
  closed.wait<"timer">(time::instant{5});
  closed.wait<"{n} queued">(3u);
  closed.waited();
  f.lg.drain_some(10);
  CHECK_EQ(f.sink().size(), 0u);

  manual_clock clock;
  runtime_logger lg{time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{})};
  lg.set_off(log::cat::dns);
  auto off = lg.start<log::cat::dns, "A {name}">("x.test");
  off.wait<"answer">(time::instant{5});
  off.waited();
  lg.drain_some(10);
  CHECK_EQ(lg.sinks().get<0>().size(), 0u);

  using out = log::operation<rec_logger, log::level::debug, log::cat::app>;
  static_assert(std::is_empty_v<out>);
  out gone;
  gone.wait<"timer">(time::instant{5});
  gone.wait<"{n} queued">(3u);
  gone.waited();
}
