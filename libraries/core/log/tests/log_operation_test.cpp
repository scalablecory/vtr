// Operations and run-time levels (decision 0244): the start, progress and end records and
// what ties them (id, parent, start instant), the token's ends (its destructor, a move, an
// assignment), a drop while an operation is open, levels changed while the program runs
// (also in the middle of an operation), the compiled-out token, and the console's lines.
#define LOG_SUITE "log"
#include "log_fixture.hpp"

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;
using log_tests::message;
using log_tests::string_out;

// The tests' reach into a logger's operation counters (next_id's wrap).
template <>
struct vtr::log::logger_test_access<void> {
  template <class L>
  static void set_started(L& lg, std::size_t core, std::uint32_t count) {
    lg.started_[core] = count;
  }
};

namespace {

using rec_sink = log::recording_sink<16>;
using rec_logger = log::logger<log::config, log::sinks<rec_sink>>;

struct fixture {
  manual_clock clock;
  rec_logger lg{time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{})};
  rec_sink& sink() { return lg.sinks().get<0>(); }
};

// Run-time levels for the library's categories (ids below 16), debug kept at compile time.
struct runtime : log::config {
  static constexpr log::level min_level = log::level::debug;
  static constexpr std::size_t level_slots = 16;
};
using runtime_logger = log::logger<runtime, log::sinks<rec_sink>>;
struct runtime_fixture {
  manual_clock clock;
  runtime_logger lg{time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{})};
  rec_sink& sink() { return lg.sinks().get<0>(); }
};

struct small_ring : log::config {
  static constexpr std::size_t ring_records = 4;
};

// Two cores, the calling one chosen by the test.
std::size_t calling = 0;
struct two_cores : log::config {
  static constexpr std::size_t cores = 2;
  static std::size_t core() noexcept { return calling; }
};

std::string console_line(const log::record& r) {
  std::string text;
  int writes = 0;
  log::console_sink<string_out> c(string_out{&text, &writes}, {});
  c.write(r);
  return text;
}

} // namespace

TEST_CASE("log: an operation's start, progress and done carry its id, parent and start") {
  fixture f;
  f.clock.at = time::instant{1000};
  auto query = f.lg.start<log::cat::ntp, "query {server}">(std::string_view("time.local"));
  CHECK(query.open());
  CHECK(query.id().value != 0);
  CHECK_EQ(query.started().ns, 1000);
  f.clock.at = time::instant{1500};
  query.progress<"request sent to {port}">(123u);
  f.clock.at = time::instant{3000};
  query.done<"offset {offset}">(time::microseconds(800));
  CHECK(!query.open());
  CHECK_EQ(f.lg.drain_some(10), 3u);
  REQUIRE(f.sink().size() == 3);
  const log::record& s = f.sink()[0];
  const log::record& p = f.sink()[1];
  const log::record& d = f.sink()[2];
  CHECK(s.kind() == log::kind::start);
  CHECK(p.kind() == log::kind::progress);
  CHECK(d.kind() == log::kind::done);
  for (const log::record* r : {&s, &p, &d}) {
    CHECK_EQ(r->op_id(), query.id().value);
    CHECK_EQ(r->parent(), 0u);
    CHECK_EQ(r->started().ns, 1000);
    CHECK(r->lvl() == log::level::info);
    CHECK(r->cat().text() == "ntp");
  }
  CHECK_EQ(s.at.ns, 1000);
  CHECK_EQ(p.at.ns, 1500);
  CHECK_EQ(d.at.ns, 3000);
  CHECK_EQ(message(s), std::string("query time.local"));
  CHECK_EQ(message(p), std::string("request sent to 123"));
  CHECK_EQ(message(d), std::string("offset 800.000 us"));
  CHECK_EQ(s.field_count(), 1u);
  CHECK(s.field(0).text == "time.local");
}

TEST_CASE("log: a child names its parent; ids differ and are never 0") {
  fixture f;
  auto request = f.lg.start<log::cat::http, "GET {path}">(std::string_view("/now"));
  auto lookup = f.lg.start<log::cat::dns, "lookup {name}">(request.id(), "upstream.test");
  auto bare = f.lg.start<log::level::debug, log::cat::dns, "no parent">();
  CHECK(!bare.open()); // debug is below the default min_level: compiled out
  CHECK(lookup.id() != request.id());
  lookup.done<"found">();
  request.done<"200">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  CHECK_EQ(f.sink()[1].parent(), request.id().value);
  CHECK_EQ(f.sink()[2].parent(), request.id().value); // the end carries it too
  CHECK_EQ(f.sink()[2].op_id(), lookup.id().value);
  CHECK_EQ(f.sink()[3].parent(), 0u);
}

TEST_CASE("log: next_id skips 0 when the counter wraps") {
  fixture f;
  log::logger_test_access<void>::set_started(f.lg, 0, 0xffffffffu);
  auto wrapped = f.lg.start<log::cat::app, "wrapped">();
  CHECK_EQ(wrapped.id().value, 1u);
  auto next = f.lg.start<log::cat::app, "next">();
  CHECK_EQ(next.id().value, 2u);
}

TEST_CASE("log: with several cores, ids are the core's count times the cores plus the core") {
  manual_clock clock;
  log::logger<two_cores, log::sinks<rec_sink>> lg(time::clock_ref(clock),
                                                  log::sinks<rec_sink>(rec_sink{}));
  calling = 0;
  auto a = lg.start<log::cat::app, "a">();
  calling = 1;
  auto b = lg.start<log::cat::app, "b">();
  auto c = lg.start<log::cat::app, "c">();
  calling = 0;
  auto d = lg.start<log::cat::app, "d">();
  CHECK_EQ(a.id().value, 2u); // 1 * 2 + 0
  CHECK_EQ(b.id().value, 3u); // 1 * 2 + 1
  CHECK_EQ(c.id().value, 5u); // 2 * 2 + 1
  CHECK_EQ(d.id().value, 4u); // 2 * 2 + 0
  log::logger_test_access<void>::set_started(lg, 0, 0x7fffffffu);
  auto wrapped = lg.start<log::cat::app, "wrapped">(); // 0x80000000 * 2 + 0 wraps to 0
  CHECK_EQ(wrapped.id().value, 2u);                    // skipped to 0x80000001 * 2
}

TEST_CASE("log: failed is a warning by default; an end may name its own level") {
  fixture f;
  auto a = f.lg.start<log::cat::dns, "a">();
  a.failed<"no such name">();
  auto b = f.lg.start<log::cat::http, "b">();
  b.done<log::level::notice, "404">();
  auto c = f.lg.start<log::level::error, log::cat::app, "c">();
  c.failed<"boom">(); // above warning: the start's
  auto d = f.lg.start<log::cat::app, "d">();
  d.failed<log::level::info, "expected">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 8);
  CHECK(f.sink()[1].kind() == log::kind::failed);
  CHECK(f.sink()[1].lvl() == log::level::warning);
  CHECK(f.sink()[3].kind() == log::kind::done);
  CHECK(f.sink()[3].lvl() == log::level::notice);
  CHECK(f.sink()[5].lvl() == log::level::error);
  CHECK(f.sink()[7].kind() == log::kind::failed);
  CHECK(f.sink()[7].lvl() == log::level::info);
  CHECK(log::failed_level(log::level::debug) == log::level::warning);
  CHECK(log::failed_level(log::level::error) == log::level::error);
}

TEST_CASE("log: a token nothing ended ends cancelled; an ended one ignores further calls") {
  fixture f;
  f.clock.at = time::instant{10};
  {
    auto op = f.lg.start<log::cat::tls, "handshake">();
    f.clock.at = time::instant{50};
  }
  {
    auto op = f.lg.start<log::cat::tls, "twice">();
    op.done<"first">();
    op.done<"second">();
    op.failed<"third">();
    op.progress<"late">();
  }
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  CHECK(f.sink()[1].kind() == log::kind::cancelled);
  CHECK_EQ(message(f.sink()[1]), std::string("cancelled"));
  CHECK_EQ(f.sink()[1].at.ns - f.sink()[1].started().ns, 40);
  CHECK(f.sink()[1].lvl() == log::level::info);
  CHECK(f.sink()[3].kind() == log::kind::done);
  CHECK_EQ(message(f.sink()[3]), std::string("first"));
}

TEST_CASE("log: a moved token carries its operation; assigning ends the old one") {
  fixture f;
  auto first = f.lg.start<log::cat::app, "first">();
  const std::uint32_t first_id = first.id().value;
  auto moved = std::move(first);
  CHECK(!first.open()); // NOLINT(bugprone-use-after-move): a moved-from token is closed
  CHECK(moved.open());
  CHECK_EQ(moved.id().value, first_id);
  first.done<"ignored">(); // NOLINT(bugprone-use-after-move)
  auto second = f.lg.start<log::cat::app, "second">();
  moved = std::move(second); // first is cancelled, moved now holds second
  CHECK(moved.open());
  CHECK(moved.id() != log::op_id{first_id});
  moved.done<"second done">();
  log::operation<rec_logger, log::level::info, log::cat::app> closed;
  CHECK(!closed.open());
  closed = f.lg.start<log::cat::app, "into closed">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 5);
  CHECK(f.sink()[2].kind() == log::kind::cancelled);
  CHECK_EQ(f.sink()[2].op_id(), first_id);
  CHECK(f.sink()[3].kind() == log::kind::done);
  CHECK(f.sink()[4].kind() == log::kind::start);
  closed.done<"end">();
  // A token assigned to itself keeps its operation.
  auto self = f.lg.start<log::cat::app, "self">();
  auto& alias = self;
  self = std::move(alias);
  CHECK(self.open());
}

TEST_CASE("log: released parts resume as the same operation, and a released token writes no "
          "end") {
  fixture f;
  f.clock.at = time::instant{5};
  auto parent = f.lg.start<log::cat::app, "parent">();
  auto op = f.lg.start<log::cat::dns, "lookup">(parent.id());
  const std::uint32_t id = op.id().value;
  const log::op_parts parts = op.release();
  CHECK(!op.open());
  CHECK_EQ(parts.id, id);
  CHECK_EQ(parts.parent, parent.id().value);
  CHECK_EQ(parts.started.ns, 5);
  CHECK_EQ(op.release().id, 0u); // released twice: nothing the second time
  {
    auto dropped_token = std::move(op); // closed: its destructor writes nothing
  }
  f.clock.at = time::instant{9};
  auto again = f.lg.resume<log::level::info, log::cat::dns>(parts);
  CHECK(again.open());
  CHECK(again.id() == log::op_id{id});
  again.done<"answer">();
  CHECK(!f.lg.resume<log::level::info, log::cat::dns>(log::op_parts{}).open());
  CHECK(!f.lg.resume<log::level::debug, log::cat::dns>(parts).open()); // compiled out
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 3);
  CHECK(f.sink()[2].kind() == log::kind::done);
  CHECK_EQ(f.sink()[2].op_id(), id);
  CHECK_EQ(f.sink()[2].parent(), parent.id().value);
  CHECK_EQ(f.sink()[2].started().ns, 5);
  CHECK_EQ(f.sink()[2].at.ns, 9);
}

TEST_CASE("log: a start the ring drops still opens the operation; the end follows the report") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 4; ++i)
    lg.info<log::cat::app, "fill {i}">(i);
  clock.at = time::instant{70};
  auto parent = lg.start<log::cat::http, "parent">();
  auto op = lg.start<log::cat::http, "dropped start">(parent.id());
  CHECK(op.open());
  CHECK_EQ(lg.stats().dropped, 2u);
  CHECK_EQ(lg.drain_some(10), 5u); // the fills, then the report once every ring is empty
  clock.at = time::instant{90};
  op.done<"end">();
  CHECK_EQ(lg.drain_some(10), 1u);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 6);
  CHECK(s[4].kind() == log::kind::drops);
  CHECK_EQ(message(s[4]), std::string("dropped 2 records on core 0"));
  CHECK(s[5].kind() == log::kind::done);
  CHECK_EQ(s[5].op_id(), op.id().value);
  CHECK_EQ(s[5].parent(), parent.id().value);
  CHECK_EQ(s[5].started().ns, 70); // a renderer draws it from the end alone
  CHECK(log::of_operation(log::kind::start));
  CHECK(!log::of_operation(log::kind::event));
  CHECK(!log::of_operation(log::kind::drops));
  CHECK(log::ends_operation(log::kind::cancelled));
  CHECK(!log::ends_operation(log::kind::progress));
}

TEST_CASE("log: run-time levels filter events and starts by category") {
  runtime_fixture f;
  CHECK(f.lg.level_of(log::cat::dns) == log::level::debug);
  f.lg.debug<log::cat::dns, "kept">();
  CHECK(f.lg.set_level(log::cat::dns, log::level::warning));
  CHECK(f.lg.level_of(log::cat::dns) == log::level::warning);
  f.lg.info<log::cat::dns, "below">();
  f.lg.warning<log::cat::dns, "at">();
  f.lg.debug<log::cat::http, "other category">();
  auto off_start = f.lg.start<log::cat::dns, "info start">();
  CHECK(!off_start.open());
  CHECK_EQ(off_start.id().value, 0u);
  off_start.done<"nothing">();
  CHECK(f.lg.set_off(log::cat::http));
  CHECK(!f.lg.level_of(log::cat::http).has_value());
  f.lg.error<log::cat::http, "off">();
  f.lg.set_all(log::level::notice);
  f.lg.notice<log::cat::http, "on again">();
  f.lg.info<log::cat::http, "below notice">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  CHECK_EQ(message(f.sink()[0]), std::string("kept"));
  CHECK_EQ(message(f.sink()[1]), std::string("at"));
  CHECK_EQ(message(f.sink()[2]), std::string("other category"));
  CHECK_EQ(message(f.sink()[3]), std::string("on again"));
  const log::category beyond{40, "far", 7};
  CHECK(!f.lg.set_level(beyond, log::level::debug));
  CHECK(!f.lg.set_off(beyond));
  CHECK(!f.lg.level_of(beyond).has_value());
  const log::category last{15, "last", 7};
  CHECK(f.lg.set_off(last));
  CHECK(!f.lg.level_of(last).has_value());
}

TEST_CASE("log: an operation started while on writes its progress and end after its category "
          "goes off") {
  runtime_fixture f;
  auto op = f.lg.start<log::cat::ntp, "query">();
  f.lg.set_off(log::cat::ntp);
  op.progress<"sent">();
  f.lg.info<log::cat::ntp, "an event, now off">();
  op.done<"reply">();
  auto later = f.lg.start<log::cat::ntp, "not started">();
  CHECK(!later.open());
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 3);
  CHECK(f.sink()[0].kind() == log::kind::start);
  CHECK(f.sink()[1].kind() == log::kind::progress);
  CHECK(f.sink()[2].kind() == log::kind::done);
}

TEST_CASE("log: a compiled-out operation is an empty token that writes nothing") {
  fixture f;
  using quiet = log::operation<rec_logger, log::level::debug, log::cat::app>;
  static_assert(std::is_empty_v<quiet>);
  static_assert(std::is_trivially_destructible_v<quiet>);
  static_assert(!std::is_empty_v<log::operation<rec_logger, log::level::info, log::cat::app>>);
  auto op = f.lg.start<log::level::debug, log::cat::app, "hidden {n}">(1);
  static_assert(std::is_same_v<decltype(op), quiet>);
  op.progress<"p {n}">(2);
  op.done<"d">();
  op.done<log::level::error, "e">();
  op.failed<"f">();
  op.failed<log::level::error, "g">();
  op.cancel();
  CHECK(!op.open());
  CHECK_EQ(op.id().value, 0u);
  CHECK_EQ(op.started().ns, 0);
  CHECK_EQ(f.lg.drain_some(10), 0u);
  // A pointer, an instant and two ids: 24 bytes on both pointer widths at most.
  CHECK(sizeof(log::operation<rec_logger, log::level::info, log::cat::app>) <= 24u);
}

TEST_CASE("log: the console ties an operation's lines by id") {
  fixture f;
  f.clock.at = time::instant{1'204'000'000};
  auto request = f.lg.start<log::cat::http, "GET {path}">(std::string_view("/now"));
  auto lookup = f.lg.start<log::cat::dns, "lookup {name}">(request.id(), "upstream.test");
  f.clock.at = time::instant{1'218'500'000};
  lookup.done<"found">();
  request.progress<"fetching">();
  f.clock.at = time::instant{1'247'000'000};
  request.failed<"502">();
  {
    auto quick = f.lg.start<log::cat::tls, "quick">();
    f.clock.at = time::instant{1'247'312'999};
  }
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 7);
  const std::string r = std::to_string(request.id().value);
  const std::string d = std::to_string(lookup.id().value);
  CHECK_EQ(console_line(f.sink()[0]), "+1.204 I http > #" + r + " GET /now\n");
  CHECK_EQ(console_line(f.sink()[1]),
           "+1.204 I dns  > #" + d + " lookup upstream.test (in #" + r + ")\n");
  CHECK_EQ(console_line(f.sink()[2]), "+1.218 I dns  < #" + d + " (14 ms) found\n");
  CHECK_EQ(console_line(f.sink()[3]), "+1.218 I http ~ #" + r + " fetching\n");
  CHECK_EQ(console_line(f.sink()[4]), "+1.247 W http x #" + r + " (43 ms) 502\n");
  CHECK_EQ(console_line(f.sink()[5]), "+1.247 I tls  > #3 quick\n");
  CHECK_EQ(console_line(f.sink()[6]), "+1.247 I tls  < #3 (312 us) cancelled\n");
}

TEST_CASE("log: a status is a progress record of its operation that the console leaves out") {
  fixture f;
  f.clock.at = time::instant{1'000'000'000};
  auto connection = f.lg.start<log::cat::net, "HTTP client {peer}">("10.0.0.4");
  connection.status<"{version} · {n} requests">("HTTP/1.1", 2u);
  connection.progress<"draining">(); // a progress beside it still has its line
  connection.done<"closed">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  const log::record& status = f.sink()[1];
  CHECK(status.kind() == log::kind::progress);
  CHECK(status.where->quiet);
  CHECK(!f.sink()[2].where->quiet);
  CHECK_EQ(status.op_id(), connection.id().value);
  CHECK_EQ(message(status), "HTTP/1.1 · 2 requests");
  CHECK_EQ(console_line(status), "");
  CHECK_EQ(console_line(f.sink()[2]), "+1.000 I net  ~ #1 draining\n");
  // What a queue before the console asks (queued.hpp): the status prints nothing, even
  // where asides are asked for; the progress does.
  std::string text;
  int writes = 0;
  const log::console_sink<string_out> plain(string_out{&text, &writes}, {});
  const log::console_sink<string_out> feed(string_out{&text, &writes}, {.asides = true});
  CHECK(!plain.prints(status));
  CHECK(!feed.prints(status));
  CHECK(plain.prints(f.sink()[2]));
}

TEST_CASE("log: an aside is a progress record the console prints only when asked for asides") {
  fixture f;
  f.clock.at = time::instant{1'000'000'000};
  auto request = f.lg.start<log::cat::http, "GET /">();
  request.aside<"acked at {t}">(time::milliseconds(82));
  request.progress<"sending">(); // a progress beside it still has its line
  request.done<"200">();
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 4);
  const log::record& aside = f.sink()[1];
  CHECK(aside.kind() == log::kind::progress);
  CHECK(aside.where->aside);
  CHECK(!aside.where->quiet);
  CHECK(!f.sink()[2].where->aside);
  CHECK_EQ(aside.op_id(), request.id().value);
  CHECK_EQ(message(aside), "acked at 82.000 ms");
  CHECK_EQ(console_line(aside), "");
  CHECK_EQ(console_line(f.sink()[2]), "+1.000 I http ~ #1 sending\n");
  std::string fed;
  int writes = 0;
  log::console_sink<string_out> feed(string_out{&fed, &writes}, {.asides = true});
  feed.write(aside);
  CHECK_EQ(fed, "+1.000 I http ~ #1 acked at 82.000 ms\n");
  // What a queue before the console asks (queued.hpp): the aside prints only in the feed.
  const log::console_sink<string_out> plain(string_out{&fed, &writes}, {});
  CHECK(!plain.prints(aside));
  CHECK(feed.prints(aside));
  CHECK(plain.prints(f.sink()[2]));
}

TEST_CASE("log: an aside event carries the instant it is given, in its ring's push order, "
          "and the console prints it only when asked for asides") {
  fixture f;
  f.clock.at = time::instant{5'000'000'000};
  f.lg.info<log::cat::app, "now">();
  // A step taken at 1.205 s that the logger hears of at 5 s.
  f.lg.aside_at<log::level::info, log::cat::boot, "memory {mib} MiB">(time::instant{1'205'000'000},
                                                                      208);
  f.lg.drain_some(10);
  REQUIRE(f.sink().size() == 2);
  CHECK_EQ(f.sink()[0].at.ns, 5'000'000'000);
  const log::record& step = f.sink()[1];
  CHECK_EQ(step.at.ns, 1'205'000'000);
  CHECK(step.kind() == log::kind::event);
  CHECK(step.where->aside);
  CHECK(!step.where->quiet);
  CHECK(!f.sink()[0].where->aside);
  CHECK_EQ(step.cat().text(), "boot");
  CHECK_EQ(message(step), "memory 208 MiB");
  CHECK_EQ(console_line(step), "");
  std::string fed;
  int writes = 0;
  log::console_sink<string_out> feed(string_out{&fed, &writes}, {.asides = true});
  feed.write(step);
  CHECK_EQ(fed, "+1.205 I boot memory 208 MiB\n");
}

TEST_CASE("log: the console colours an operation's mark by its kind") {
  fixture f;
  auto op = f.lg.start<log::cat::app, "x">();
  op.done<"y">();
  f.lg.drain_some(10);
  std::string text;
  int writes = 0;
  log::console_sink<string_out> c(string_out{&text, &writes}, {.colors = true});
  c.write(f.sink()[1]);
  CHECK(text.find("\x1b[92m<\x1b[0m #") != std::string::npos);
  CHECK(log::kind_color(log::kind::start) == 15);
  CHECK(log::kind_color(log::kind::progress) == 8);
  CHECK(log::kind_color(log::kind::done) == 10);
  CHECK(log::kind_color(log::kind::failed) == 9);
  CHECK(log::kind_color(log::kind::cancelled) == 11);
  CHECK(log::operation_marker(log::kind::cancelled) == "<");
  CHECK(log::operation_marker(log::kind::done) == "<");
}

TEST_CASE("log: an elapsed time is short and truncated") {
  const auto text = [](std::int64_t ns) {
    std::string out;
    int writes = 0;
    string_out o{&out, &writes};
    log::write_elapsed(o, time::duration{ns});
    return out;
  };
  CHECK_EQ(text(-5), std::string("0 us"));
  CHECK_EQ(text(999), std::string("0 us"));
  CHECK_EQ(text(999'999), std::string("999 us"));
  CHECK_EQ(text(1'000'000), std::string("1.0 ms"));
  CHECK_EQ(text(2'399'999), std::string("2.3 ms"));
  CHECK_EQ(text(9'999'999), std::string("9.9 ms"));
  CHECK_EQ(text(10'000'000), std::string("10 ms"));
  CHECK_EQ(text(999'999'999), std::string("999 ms"));
  CHECK_EQ(text(1'000'000'000), std::string("1.0 s"));
  CHECK_EQ(text(125'390'000'000), std::string("125.3 s"));
}
