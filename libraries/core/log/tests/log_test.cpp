// The logger on one core: records and their fields, compile-time filtering, the ring's
// bounds and drop reports, fan-out to several sinks, the recording sink and the console
// sink's lines.
#define LOG_SUITE "log"
#include "log_fixture.hpp"
#include "log_other_types.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;
using log_tests::message;
using log_tests::string_out;

namespace {

struct small_ring : log::config {
  static constexpr std::size_t ring_records = 4;
  static constexpr log::level min_level = log::level::debug;
};

struct no_dns : log::config {
  template <log::category C>
  static constexpr bool enabled = C.id != log::cat::dns.id;
};

using rec_sink = log::recording_sink<16>;
using rec_logger = log::logger<log::config, log::sinks<rec_sink>>;

struct fixture {
  manual_clock clock;
  rec_logger lg{time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{})};
  rec_sink& sink() { return lg.sinks().get<0>(); }
};

} // namespace

namespace {
struct ring_3 : log::config {
  static constexpr std::size_t ring_records = 3;
};
struct ring_1 : log::config {
  static constexpr std::size_t ring_records = 1;
};
struct cores_0 : log::config {
  static constexpr std::size_t cores = 0;
};
struct cores_256 : log::config {
  static constexpr std::size_t cores = 256;
};
struct no_poll : log::config {
  static constexpr time::duration remote_poll = time::duration::zero();
};
struct no_pause : log::config {
  static constexpr time::duration failure_pause = time::nanoseconds(-1);
};
struct cores_255 : log::config {
  static constexpr std::size_t cores = 255;
  static constexpr std::size_t ring_records = 2;
};
} // namespace

TEST_CASE("log: valid refuses each out-of-range configuration value") {
  CHECK(log::valid(log::config{}));
  CHECK(log::valid(small_ring{}));
  CHECK(log::valid(cores_255{}));
  CHECK(!log::valid(ring_3{}));
  CHECK(!log::valid(ring_1{}));
  CHECK(!log::valid(cores_0{}));
  CHECK(!log::valid(cores_256{}));
  CHECK(!log::valid(no_poll{}));
  CHECK(!log::valid(no_pause{}));
}

TEST_CASE("log: a record holds its site, instant and every field type") {
  fixture f;
  f.clock.at = time::instant{1234};
  const auto v6 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);
  f.lg.info<log::cat::dhcp, "{s} {u} {d} {b} {t} {a4}">(
      std::int16_t{-5}, 7u, 2.5, true, time::milliseconds(3),
      io::ipv4_address::from_octets(10, 0, 2, 15));
  f.lg.notice<log::cat::app, "{a6} {txt}">(v6, std::string_view("hi"));
  CHECK_EQ(f.lg.drain_some(10), 2u);
  REQUIRE(f.sink().size() == 2);
  const log::record& r = f.sink()[0];
  CHECK_EQ(r.at.ns, 1234);
  CHECK(r.lvl() == log::level::info);
  CHECK(r.cat().text() == "dhcp");
  CHECK_EQ(r.field_count(), 6u);
  CHECK(r.field(0).name == "s");
  CHECK(r.field(0).type == log::field_type::signed_int);
  CHECK_EQ(r.field(0).value.sint, -5);
  CHECK(r.field(1).type == log::field_type::unsigned_int);
  CHECK_EQ(r.field(1).value.uint, 7u);
  CHECK(r.field(2).type == log::field_type::real);
  CHECK(r.field(3).type == log::field_type::boolean);
  CHECK(r.field(4).type == log::field_type::duration);
  CHECK_EQ(r.field(4).value.ns, 3'000'000);
  CHECK(r.field(5).type == log::field_type::ipv4);
  CHECK(r.field(5).name == "a4");
  CHECK_EQ(message(r), std::string("-5 7 2.5 true 3.000 ms 10.0.2.15"));
  const log::record& r2 = f.sink()[1];
  CHECK(r2.lvl() == log::level::notice);
  CHECK(r2.field(0).type == log::field_type::ipv6);
  CHECK(r2.field(1).type == log::field_type::text);
  CHECK(r2.field(1).text == "hi");
  CHECK_EQ(message(r2), std::string("2001:db8::1 hi"));
}

TEST_CASE("log: text past the record's capacity is truncated, flagged, at a UTF-8 boundary") {
  fixture f;
  const std::string a(60, 'a');
  // 60 bytes; then two 3-byte characters with 4 bytes of room: the first whole, the
  // second not cut; then "zz" with 1 byte of room left.
  f.lg.info<log::cat::app, "{a}{b}{c}">(std::string_view(a), "\xe2\x82\xac\xe2\x82\xac", "zz");
  f.lg.drain_some(1);
  const log::record& r = f.sink()[0];
  CHECK_EQ(r.field(0).text.size(), 60u);
  CHECK(!r.field(0).truncated);
  CHECK(r.field(1).text == "\xe2\x82\xac");
  CHECK(r.field(1).truncated);
  CHECK(r.field(2).text == "z");
  CHECK(r.field(2).truncated);
  CHECK_EQ(r.text_used, 64u);
  CHECK_EQ(message(r), a + "\xe2\x82\xac...z...");
  f.lg.info<log::cat::app, "{a}{b}">(std::string_view(a + "aaaa"), "x");
  f.lg.drain_some(1);
  CHECK(f.sink()[1].field(1).text.empty()); // no room at all
  CHECK(f.sink()[1].field(1).truncated);
  CHECK(!f.sink()[1].field(0).truncated);
}

TEST_CASE("log: a null C string is empty text") {
  fixture f;
  const char* none = nullptr;
  f.lg.info<log::cat::app, "[{s}]">(none);
  f.lg.drain_some(1);
  CHECK_EQ(message(f.sink()[0]), std::string("[]"));
  CHECK(!f.sink()[0].field(0).truncated);
}

TEST_CASE("log: a level below min_level makes no record") {
  fixture f;
  f.lg.debug<log::cat::app, "hidden">();
  f.lg.info<log::cat::app, "shown">();
  f.lg.error<log::cat::app, "loud">();
  CHECK_EQ(f.lg.drain_some(10), 2u);
  CHECK_EQ(message(f.sink()[0]), std::string("shown"));
  CHECK_EQ(message(f.sink()[1]), std::string("loud"));
  CHECK(!rec_logger::active<log::level::debug, log::cat::app>);
  CHECK(rec_logger::active<log::level::info, log::cat::app>);
}

TEST_CASE("log: a category the config disables makes no record") {
  manual_clock clock;
  log::logger<no_dns, log::sinks<rec_sink>> lg(time::clock_ref(clock),
                                               log::sinks<rec_sink>(rec_sink{}));
  lg.info<log::cat::dns, "query">();
  lg.info<log::cat::dhcp, "lease">();
  CHECK_EQ(lg.drain_some(10), 1u);
  CHECK(lg.sinks().get<0>()[0].cat().text() == "dhcp");
  CHECK(!decltype(lg)::active<log::level::error, log::cat::dns>);
}

TEST_CASE("log: a logger without sinks is never active") {
  manual_clock clock;
  log::logger<small_ring, log::sinks<>> lg{time::clock_ref(clock), log::sinks<>{}};
  lg.error<log::cat::app, "nowhere {n}">(1);
  CHECK_EQ(lg.drain_some(10), 0u);
  CHECK_EQ(lg.stats().dropped, 0u);
  CHECK(!decltype(lg)::active<log::level::error, log::cat::app>);
}

TEST_CASE("log: a full ring drops, counts, and reports the gap before the next record") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 7; ++i) {
    clock.at.ns = i;
    lg.info<log::cat::app, "n {i}">(i);
  }
  CHECK_EQ(lg.stats().dropped, 3u); // 4 kept, 3 dropped
  CHECK_EQ(lg.drain_some(2), 2u);   // n 0, n 1
  clock.at.ns = 100;
  lg.info<log::cat::app, "n {i}">(100);
  CHECK_EQ(lg.drain_some(10), 4u); // n 2, n 3, the warning, n 100
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 6);
  CHECK_EQ(message(s[3]), std::string("n 3"));
  CHECK_EQ(message(s[4]), std::string("dropped 3 records on core 0"));
  CHECK(s[4].lvl() == log::level::warning);
  CHECK(s[4].cat().text() == "log");
  CHECK_EQ(s[4].at.ns, 100); // at the gap: the next record's instant
  CHECK_EQ(message(s[5]), std::string("n 100"));
  const log::logger_stats st = lg.stats();
  CHECK_EQ(st.written, 6u);
  CHECK_EQ(st.drop_reports, 1u);
  CHECK_EQ(st.dropped, 3u);
}

TEST_CASE("log: two separate gaps are reported separately, each where it happened") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 5; ++i) // 4 kept, 1 dropped
    lg.info<log::cat::app, "a {i}">(i);
  lg.drain_some(4);
  for (int i = 0; i < 6; ++i) // a 5 carries the first gap; 4 kept, 2 dropped
    lg.info<log::cat::app, "b {i}">(i);
  lg.drain_some(10);
  lg.info<log::cat::app, "c">();
  lg.drain_some(10);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 11);
  CHECK_EQ(message(s[4]), std::string("dropped 1 records on core 0"));
  CHECK_EQ(message(s[5]), std::string("b 0"));
  CHECK_EQ(message(s[9]), std::string("dropped 2 records on core 0"));
  CHECK_EQ(message(s[10]), std::string("c"));
}

TEST_CASE("log: drops with no record after them are reported once every ring is empty") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 6; ++i) // 4 kept, 2 dropped: the end of a burst
    lg.info<log::cat::app, "a {i}">(i);
  clock.at.ns = 50;
  CHECK_EQ(lg.drain_some(10), 5u); // a 0 to a 3, then the warning
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 5);
  CHECK_EQ(message(s[4]), std::string("dropped 2 records on core 0"));
  CHECK_EQ(s[4].at.ns, 50); // when the drain found the rings empty
  CHECK_EQ(lg.drain_some(10), 0u);
  // The next record carries the same drops: they are not reported again.
  lg.info<log::cat::app, "b">();
  CHECK_EQ(lg.drain_some(10), 1u);
  REQUIRE(s.size() == 6);
  CHECK_EQ(message(s[5]), std::string("b"));
  CHECK_EQ(lg.stats().drop_reports, 1u);
  CHECK_EQ(lg.stats().dropped, 2u);
}

TEST_CASE("log: a group the ring has no room for is refused whole, reported as drops where it "
          "would have been") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  CHECK_EQ(lg.room(), 4u);
  lg.info<log::cat::app, "a">();
  lg.info<log::cat::app, "b">();
  CHECK_EQ(lg.room(), 2u);
  // A group of three: two would fit, so none is logged.
  REQUIRE(lg.room() < 3u);
  lg.refuse(3);
  CHECK_EQ(lg.room(), 2u);
  CHECK_EQ(lg.stats().dropped, 3u);
  CHECK_EQ(lg.drain_some(1), 1u); // a
  CHECK_EQ(lg.room(), 3u);
  // Now a group of three fits, and is logged whole.
  for (int i = 0; i < 3; ++i)
    lg.info<log::cat::app, "g {i}">(i);
  CHECK_EQ(lg.room(), 0u);
  CHECK_EQ(lg.drain_some(10), 5u); // b, the warning, g 0 to g 2
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 6);
  CHECK_EQ(message(s[1]), std::string("b"));
  CHECK_EQ(message(s[2]), std::string("dropped 3 records on core 0"));
  CHECK_EQ(message(s[3]), std::string("g 0"));
  CHECK_EQ(message(s[5]), std::string("g 2"));
  CHECK_EQ(lg.room(), 4u);
}

TEST_CASE("log: a reused slot's text area starts empty") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  const std::string t(40, 't');
  for (int i = 0; i < 12; ++i) { // three times round the four slots
    lg.info<log::cat::app, "{t}">(std::string_view(t));
    CHECK_EQ(lg.drain_some(1), 1u);
  }
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 12);
  for (std::size_t i = 0; i < s.size(); ++i) {
    CHECK_EQ(s[i].field(0).text.size(), 40u);
    CHECK(!s[i].field(0).truncated);
  }
}

TEST_CASE("log: the ring keeps order across many wraps of its indices") {
  manual_clock clock;
  using L = log::logger<small_ring, log::sinks<rec_sink>>;
  L lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  std::uint64_t next = 0;
  for (std::uint64_t i = 0; i < 1000; ++i) {
    lg.info<log::cat::app, "{i}">(i);
    if (i % 3 == 2)
      lg.drain_some(3);
  }
  lg.drain_some(10);
  const rec_sink& s = lg.sinks().get<0>();
  CHECK_EQ(lg.stats().dropped, 0u);
  CHECK_EQ(s.total(), 1000u);
  for (std::size_t i = 0; i < s.size(); ++i)
    CHECK_EQ(s[i].field(0).value.uint, 1000 - s.size() + next++);
}

TEST_CASE("log: drain_some writes at most max records") {
  fixture f;
  for (int i = 0; i < 5; ++i)
    f.lg.info<log::cat::app, "x">();
  CHECK_EQ(f.lg.drain_some(3), 3u);
  CHECK_EQ(f.sink().total(), 3u);
  CHECK_EQ(f.lg.drain_some(0), 0u);
  CHECK_EQ(f.lg.drain_some(9), 2u);
}

TEST_CASE("log: several sinks each get every record, in order, a reference sink included") {
  manual_clock clock;
  rec_sink held;
  std::string text;
  int writes = 0;
  using console = log::console_sink<string_out>;
  using S = log::sinks<rec_sink, rec_sink&, console>;
  log::logger<log::config, S> lg(time::clock_ref(clock),
                                 S(rec_sink{}, held, console(string_out{&text, &writes}, {})));
  lg.info<log::cat::app, "one">();
  lg.info<log::cat::app, "two">();
  lg.drain_some(5);
  CHECK_EQ(lg.sinks().get<0>().total(), 2u);
  CHECK_EQ(held.total(), 2u);
  CHECK_EQ(message(held[1]), std::string("two"));
  CHECK_EQ(text, std::string("+0.000 I app  one\n+0.000 I app  two\n"));
}

namespace {
// A sink that logs into its own logger from inside write (through a callback, as the
// sink cannot name the logger's type), once per `app` record.
struct echo_sink {
  void (*log_echo)(void* ctx) noexcept = nullptr;
  void* ctx = nullptr;
  rec_sink* seen = nullptr;
  void write(const log::record& r) noexcept {
    seen->write(r);
    if (r.cat().id == log::cat::app.id)
      log_echo(ctx);
  }
};
using echo_logger = log::logger<small_ring, log::sinks<echo_sink>>;
void log_echo(void* ctx) noexcept { static_cast<echo_logger*>(ctx)->info<log::cat::log, "echo">(); }
} // namespace

TEST_CASE("log: a sink that logs while it writes adds a record for a later drain") {
  manual_clock clock;
  rec_sink seen;
  echo_logger lg(time::clock_ref(clock),
                 log::sinks<echo_sink>(echo_sink{&log_echo, nullptr, &seen}));
  lg.sinks().get<0>().ctx = &lg;
  for (int i = 0; i < 4; ++i) // the ring is full
    lg.info<log::cat::app, "a {i}">(i);
  // a 0 is still in its slot while it is written: its echo finds the ring full and drops.
  CHECK_EQ(lg.drain_some(1), 1u);
  // a 1 to a 3 each make room for one echo; the first echo carries the gap.
  CHECK_EQ(lg.drain_some(10), 7u);
  REQUIRE(seen.size() == 8);
  CHECK_EQ(message(seen[3]), std::string("a 3"));
  CHECK_EQ(message(seen[4]), std::string("dropped 1 records on core 0"));
  CHECK_EQ(message(seen[5]), std::string("echo"));
  CHECK_EQ(message(seen[7]), std::string("echo"));
  CHECK_EQ(lg.drain_some(10), 0u);
}
