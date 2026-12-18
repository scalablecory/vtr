// Text formatting: numbers, durations, addresses, escaping, the template grammar, and the
// console sink's lines (time, colours, padding).
#include "log_fixture.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;
using log_tests::message;
using log_tests::string_out;

namespace {

struct text_out {
  std::string text;
  void write(std::string_view v) noexcept { text.append(v); }
};

std::string real(double v) {
  text_out o;
  log::write_real(o, v);
  return o.text;
}
std::string dur(std::int64_t ns) {
  text_out o;
  log::write_duration(o, ns);
  return o.text;
}
std::string esc(std::string_view v) {
  text_out o;
  log::write_escaped(o, v);
  return o.text;
}
// libstdc++'s shortest round-trip text: the oracle for a real.
std::string shortest(double v) {
  char buf[64];
  const auto r = std::to_chars(buf, buf + sizeof buf, v);
  return {buf, r.ptr};
}

bool parses(std::string_view t) {
  log::site s;
  const char* why = nullptr;
  return log::detail::parse_template(t, s, &why);
}

} // namespace

TEST_CASE("log text: reals print as the shortest text that reads back") {
  const double values[] = {
      1.0,     -1.0,        0.5,     2.5,        123456.0,     1234567.0, 0.0001,
      0.00001, 1e-300,      1e300,   3.14159265, -2.718281828, 999999.4,  999999.6,
      0.1,     1.0 / 3,     100.0,   1e6,        123.456,      4.9e-324,  1.7976931348623157e308,
      12.5,    0.000123456, 65536.0, 1e-5,       99999.95,     1e22,      -0.0};
  for (const double v : values)
    CHECK_EQ(real(v), shortest(v));
  CHECK_EQ(real(0.1), std::string("0.1"));
  CHECK_EQ(real(-0.0), std::string("-0"));
  CHECK_EQ(real(std::numeric_limits<double>::infinity()), std::string("inf"));
  CHECK_EQ(real(-std::numeric_limits<double>::infinity()), std::string("-inf"));
  CHECK_EQ(real(std::numeric_limits<double>::quiet_NaN()), std::string("nan"));
  CHECK_EQ(real(-std::numeric_limits<double>::quiet_NaN()), std::string("nan"));
}

TEST_CASE("log text: reals over the whole range read back to the same double") {
  std::uint64_t x = 0x9e3779b97f4a7c15u;
  int differ = 0;
  for (int i = 0; i < 20000; ++i) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    double v = 0;
    std::uint64_t bits = x & ~(std::uint64_t{0x7ff} << 52);
    bits |= (x % 2047) << 52; // finite: every normal exponent, and subnormals
    std::memcpy(&v, &bits, sizeof v);
    const std::string ours = real(v);
    if (ours != shortest(v) || std::strtod(ours.c_str(), nullptr) != v)
      ++differ;
  }
  CHECK_EQ(differ, 0);
}

TEST_CASE("log text: durations pick their unit and truncate to three decimals") {
  CHECK_EQ(dur(0), std::string("0 ns"));
  CHECK_EQ(dur(999), std::string("999 ns"));
  CHECK_EQ(dur(1000), std::string("1.000 us"));
  CHECK_EQ(dur(1'500), std::string("1.500 us"));
  CHECK_EQ(dur(999'999), std::string("999.999 us"));
  CHECK_EQ(dur(1'000'000), std::string("1.000 ms"));
  CHECK_EQ(dur(12'034'999), std::string("12.034 ms"));
  CHECK_EQ(dur(1'000'000'000), std::string("1.000 s"));
  CHECK_EQ(dur(86'400'000'000'000), std::string("86400.000 s"));
  CHECK_EQ(dur(-1'500'000), std::string("-1.500 ms"));
  CHECK_EQ(dur(-5), std::string("-5 ns"));
  CHECK_EQ(dur(std::numeric_limits<std::int64_t>::min()), std::string("-9223372036.854 s"));
  CHECK_EQ(dur(std::numeric_limits<std::int64_t>::max()), std::string("9223372036.854 s"));
}

TEST_CASE("log text: control bytes, DEL and ESC are escaped") {
  CHECK_EQ(esc("plain /path?x=1"), std::string("plain /path?x=1"));
  CHECK_EQ(esc("a\x1b[2Jb"), std::string("a\\x1b[2Jb"));
  CHECK_EQ(esc(std::string_view("\0\n\r\t\x7f", 5)), std::string("\\x00\\x0a\\x0d\\x09\\x7f"));
  CHECK_EQ(esc("\x1f "), std::string("\\x1f "));
}

TEST_CASE("log text: well-formed UTF-8 passes; malformed sequences are escaped byte by byte") {
  CHECK_EQ(esc("caf\xc3\xa9 \xe2\x86\x92 \xf0\x9f\x98\x80"),
           std::string("caf\xc3\xa9 \xe2\x86\x92 \xf0\x9f\x98\x80"));
  CHECK_EQ(esc("\xc0\xaf"), std::string("\\xc0\\xaf"));                   // overlong '/'
  CHECK_EQ(esc("\xe0\x80\xaf"), std::string("\\xe0\\x80\\xaf"));          // overlong, 3 bytes
  CHECK_EQ(esc("\xed\xa0\x80"), std::string("\\xed\\xa0\\x80"));          // a surrogate
  CHECK_EQ(esc("\xf4\x90\x80\x80"), std::string("\\xf4\\x90\\x80\\x80")); // past U+10FFFF
  CHECK_EQ(esc("\xe2\x86"), std::string("\\xe2\\x86"));                   // cut short
  CHECK_EQ(esc("\x80x"), std::string("\\x80x"));                          // a lone continuation
  CHECK_EQ(esc("\xe2\x86x"), std::string("\\xe2\\x86x")); // a sequence broken by ASCII
  CHECK_EQ(esc("\xff"), std::string("\\xff"));
}

namespace {
// The inverse of write_escaped: each `\xNN` back to its byte, anything else as is.
std::string unescape(std::string_view v) {
  std::string out;
  for (std::size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '\\' && i + 3 < v.size() && v[i + 1] == 'x') {
      out.push_back(
          static_cast<char>(std::strtoul(std::string(v.substr(i + 2, 2)).c_str(), nullptr, 16)));
      i += 3;
      continue;
    }
    out.push_back(v[i]);
  }
  return out;
}
} // namespace

TEST_CASE("log text: a backslash is escaped, so the escaping is reversible") {
  CHECK_EQ(esc("\\"), std::string("\\x5c"));
  // A peer's eight printable bytes do not read as an escaped ESC.
  CHECK_EQ(esc("\\x1b[2J"), std::string("\\x5cx1b[2J"));
  CHECK(esc("\\x1b[2J") != esc("\x1b[2J"));
  const std::string_view samples[] = {"\\x1b[2J",
                                      "\x1b[2J",
                                      "a\\\\b",
                                      "\\",
                                      "\xe2\x86\\x",
                                      "caf\xc3\xa9\\",
                                      std::string_view("\0\\\n", 3)};
  for (const std::string_view s : samples)
    CHECK_EQ(unescape(esc(s)), std::string(s));
}

TEST_CASE("log text: a sequence cut by the end of the text is escaped, not read past") {
  // Each a view into a longer buffer whose next byte would complete the sequence.
  const std::string whole = "x\xe2\x86\x92";
  CHECK_EQ(esc(std::string_view(whole).substr(0, 3)), std::string("x\\xe2\\x86"));
  CHECK_EQ(esc(std::string_view(whole).substr(0, 2)), std::string("x\\xe2"));
  const std::string four = "\xf0\x9f\x98\x80";
  CHECK_EQ(esc(std::string_view(four).substr(0, 3)), std::string("\\xf0\\x9f\\x98"));
}

TEST_CASE("log text: C1 controls and bidirectional overrides are escaped though well-formed") {
  CHECK_EQ(esc("\xc2\x9b"
               "2J"),
           std::string("\\xc2\\x9b2J"));                         // U+009B, CSI
  CHECK_EQ(esc("\xc2\xa0"), std::string("\xc2\xa0"));            // U+00A0 passes
  CHECK_EQ(esc("\xe2\x80\xae"), std::string("\\xe2\\x80\\xae")); // U+202E
  CHECK_EQ(esc("\xe2\x80\x8f"), std::string("\\xe2\\x80\\x8f")); // U+200F
  CHECK_EQ(esc("\xe2\x81\xa9"), std::string("\\xe2\\x81\\xa9")); // U+2069
  CHECK_EQ(esc("\xe2\x80\xaf"), std::string("\xe2\x80\xaf"));    // U+202F passes
}

TEST_CASE("log text: the template grammar") {
  CHECK(parses(""));
  CHECK(parses("no fields"));
  CHECK(parses("{a} and {b_2}"));
  CHECK(parses("{{literal}} {x}"));
  CHECK(!parses("{"));
  CHECK(!parses("{a"));
  CHECK(!parses("{}"));
  CHECK(!parses("a }"));
  CHECK(!parses("{a-b}"));
  CHECK(!parses("{a} {a}"));
  CHECK(parses("{a}{b}{c}{d}{e}{f}"));
  CHECK(!parses("{a}{b}{c}{d}{e}{f}{g}"));
  log::site s;
  const char* why = nullptr;
  REQUIRE(log::detail::parse_template("x {first} y {second}", s, &why));
  CHECK_EQ(s.field_count, 2u);
  CHECK(s.name(0) == "first");
  CHECK(s.name(1) == "second");
}

TEST_CASE("log text: doubled braces print once; fields go where their placeholders are") {
  manual_clock clock;
  using R = log::recording_sink<4>;
  log::logger<log::config, log::sinks<R>> lg(time::clock_ref(clock), log::sinks<R>(R{}));
  lg.info<log::cat::app, "{{x}} = {x}, }}{y}{{">(1, "two");
  lg.drain_some(1);
  CHECK_EQ(message(lg.sinks().get<0>()[0]), std::string("{x} = 1, }two{"));
}

TEST_CASE("log text: format_message keeps what fits and counts the rest") {
  manual_clock clock;
  using R = log::recording_sink<4>;
  log::logger<log::config, log::sinks<R>> lg(time::clock_ref(clock), log::sinks<R>(R{}));
  lg.info<log::cat::app, "abc {n}">(12345);
  lg.drain_some(1);
  std::array<char, 6> small{};
  CHECK(log::format_message(lg.sinks().get<0>()[0], small) == "abc 12");
  log::buffer_out out(small);
  log::write_message(out, lg.sinks().get<0>()[0]);
  CHECK_EQ(out.lost(), 3u);
}

namespace {
// A logger over one console sink into `text`; `Marks`: the sink's (an approximate UTC).
template <bool Marks = false>
struct basic_console_fixture {
  manual_clock clock;
  std::string text;
  int writes = 0;
  using console = log::console_sink<string_out, Marks>;
  log::logger<log::config, log::sinks<console>> lg;
  explicit basic_console_fixture(log::console_options o)
      : lg(time::clock_ref(clock), log::sinks<console>(console(string_out{&text, &writes}, o))) {}
  console& sink() { return lg.sinks().template get<0>(); }
};
using console_fixture = basic_console_fixture<>;

template <class Sink>
concept marks_approximate =
    requires(Sink& s) { s.set_approximate_utc_offset(time::duration{}, time::instant{}); };
} // namespace

TEST_CASE("log console: with marks, an approximate UTC as ~HH:MM:SS.cc, then exact UTC, then "
          "uptime") {
  basic_console_fixture<true> f({.colors = false, .uptime_origin = time::instant{1'000'000'000}});
  f.clock.at = time::instant{3'051'999'999};
  f.lg.info<log::cat::app, "boot">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("+2.051 I app  boot\n"));
  f.text.clear();
  // 12:04:31.207 of its day, marked approximate: centiseconds, as wide as the exact stamp.
  const time::duration utc =
      time::milliseconds(1'797'249'871'207) - time::nanoseconds(3'051'999'999);
  f.sink().set_approximate_utc_offset(utc, f.clock.at);
  f.lg.info<log::cat::ntp, "from the RTC">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("~12:04:31.20 I ntp  from the RTC\n"));
  f.text.clear();
  f.sink().set_utc_offset(utc, f.clock.at);
  f.lg.info<log::cat::ntp, "set">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("12:04:31.207 I ntp  set\n"));
  f.text.clear();
  f.sink().clear_utc_offset(f.clock.at);
  f.lg.info<log::cat::ntp, "lost">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("+2.051 I ntp  lost\n"));
  // Only a sink with marks takes an approximate offset.
  CHECK(marks_approximate<log::console_sink<string_out, true>>);
  CHECK(!marks_approximate<log::console_sink<string_out>>);
  // An approximate instant before 1970 prints as midnight.
  f.text.clear();
  f.sink().set_approximate_utc_offset(time::seconds(-7), f.clock.at);
  f.lg.info<log::cat::app, "early">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("~00:00:00.00 I app  early\n"));
}

TEST_CASE("log console: a record logged before a change of the wall clock keeps the time it "
          "had") {
  // Records wait in the rings (and in a paced console's send) while the host changes the
  // offset: each prints as it was logged, so a line answered with the RTC's time keeps its
  // mark, and every sink prints one record alike whenever it writes it.
  basic_console_fixture<true> f({.colors = false, .uptime_origin = time::instant{1'000'000'000}});
  const time::duration utc =
      time::milliseconds(1'797'249'871'207) - time::nanoseconds(3'051'999'999);
  f.clock.at = time::instant{3'051'999'999};
  f.lg.info<log::cat::app, "boot">();
  f.clock.at = time::instant{3'100'000'000};
  f.sink().set_approximate_utc_offset(utc, f.clock.at);
  f.lg.info<log::cat::http, "rtc">();
  f.clock.at = time::instant{3'200'000'000};
  f.sink().set_utc_offset(utc + time::milliseconds(2137), f.clock.at);
  f.lg.info<log::cat::ntp, "set">();
  f.lg.drain_some(3);
  // The boot line was logged before the RTC's time and waited through two changes: it
  // shows the one before the last (line_clock keeps one change back).
  CHECK_EQ(f.text, std::string("~12:04:31.20 I app  boot\n"
                               "~12:04:31.25 I http rtc\n"
                               "12:04:33.492 I ntp  set\n"));
  f.text.clear();
  // A change back to the uptime keeps the UTC of the records logged before it.
  f.lg.info<log::cat::ntp, "before">();
  f.clock.at = time::instant{3'300'000'000};
  f.sink().clear_utc_offset(f.clock.at);
  f.lg.info<log::cat::ntp, "lost">();
  f.lg.drain_some(2);
  CHECK_EQ(f.text, std::string("12:04:33.492 I ntp  before\n"
                               "+2.300 I ntp  lost\n"));
}

TEST_CASE("log console: without marks, a record logged before the wall clock keeps the uptime") {
  console_fixture f({.colors = false, .uptime_origin = time::instant{1'000'000'000}});
  f.clock.at = time::instant{3'051'999'999};
  f.lg.info<log::cat::dhcp, "lease">();
  f.clock.at = time::instant{3'100'000'000};
  f.sink().set_utc_offset(time::milliseconds(1'797'249'871'207) - time::nanoseconds(3'051'999'999),
                          f.clock.at);
  f.lg.info<log::cat::ntp, "set">();
  f.lg.drain_some(2);
  CHECK_EQ(f.text, std::string("+2.051 I dhcp lease\n"
                               "12:04:31.255 I ntp  set\n"));
}

TEST_CASE("log console: uptime before a wall clock, UTC after, and back") {
  console_fixture f({.colors = false, .uptime_origin = time::instant{1'000'000'000}});
  f.clock.at = time::instant{3'051'999'999};
  f.lg.info<log::cat::dhcp, "lease {a}">(io::ipv4_address::from_octets(10, 0, 2, 15));
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("+2.051 I dhcp lease 10.0.2.15\n"));
  f.text.clear();
  // 1797249871.207 s after 1970 is 12:04:31.207 of its day.
  f.sink().set_utc_offset(time::milliseconds(1'797'249'871'207) - time::nanoseconds(3'051'999'999),
                          f.clock.at);
  f.lg.warning<log::cat::ntp, "step">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("12:04:31.207 W ntp  step\n"));
  f.text.clear();
  f.sink().clear_utc_offset(f.clock.at);
  f.lg.info<log::cat::ntp, "lost">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("+2.051 I ntp  lost\n"));
}

TEST_CASE("log console: an instant before the uptime origin prints with a minus") {
  console_fixture f({.colors = false, .uptime_origin = time::instant{2'000'000'000}});
  f.clock.at = time::instant{500'000'000};
  f.lg.info<log::cat::app, "early">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("-1.500 I app  early\n"));
}

TEST_CASE("log console: an instant before 1970 prints as midnight") {
  console_fixture f({.colors = false, .uptime_origin = {}});
  f.clock.at = time::instant{5'000'000'000};
  f.sink().set_utc_offset(time::seconds(-7), f.clock.at); // two seconds before 1970
  f.lg.info<log::cat::app, "early">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("00:00:00.000 I app  early\n"));
}

TEST_CASE("log console: colours by level and category, each reset before the next part") {
  console_fixture f({.colors = true, .uptime_origin = {}});
  f.lg.info<log::cat::dhcp, "lease">();
  f.lg.error<log::cat::tls, "alert {n}">(40);
  f.lg.drain_some(2);
  CHECK_EQ(f.text,
           std::string("+0.000 \x1b[37mI\x1b[0m \x1b[32mdhcp\x1b[0m lease\n"
                       "+0.000 \x1b[91mE\x1b[0m \x1b[35mtls\x1b[0m  \x1b[91malert 40\x1b[0m\n"));
}

TEST_CASE("log console: field text cannot drive the terminal; the template's own text is kept") {
  console_fixture f({.colors = false, .uptime_origin = {}});
  f.lg.info<log::cat::http, "GET {path}">("/\x1b]0;owned\x07");
  f.lg.drain_some(1);
  CHECK_EQ(f.text, std::string("+0.000 I http GET /\\x1b]0;owned\\x07\n"));
}

TEST_CASE("log console: a line goes out whole in console_chunk pieces") {
  console_fixture f({.colors = false, .uptime_origin = {}});
  const std::string a(60, 'a');
  f.lg.info<log::cat::app, "{a} {b} {c}">(std::string_view(a), 1.5, std::string_view(a));
  f.lg.drain_some(1);
  // 14 bytes of prefix, then 60, " 1.5 ", the 4 bytes of room left and "...", a newline.
  CHECK_EQ(f.text, "+0.000 I app  " + a + " 1.5 aaaa...\n");
  CHECK_EQ(f.writes, 1); // 87 bytes: one chunk
  f.text.clear();
  f.writes = 0;
  f.lg.info<log::cat::app,
            "0123456789012345678901234567890123456789012345678901234567890123456789"
            "0123456789012345678901234567890123456789012345678901234567890123456789"
            "0123456789012345678901234567890123456789012345678901234567890123456789"
            "0123456789012345678901234567890123456789012345678901234567890123456789">();
  f.lg.drain_some(1);
  CHECK_EQ(f.text.size(), 14u + 280 + 1);
  CHECK_EQ(f.writes, 3); // 295 bytes: 128, 128, 39
  CHECK(f.text.ends_with("6789\n"));
}

TEST_CASE("log console: through a text_target, the line goes to the target it was made over, "
          "a copy's too") {
  std::string text, other;
  int writes = 0, other_writes = 0;
  string_out out{&text, &writes};
  string_out elsewhere{&other, &other_writes};
  log::text_target target(out);
  log::text_target copy(target);        // the copy constructor, not the one over an output
  target = log::text_target(elsewhere); // the copy still writes to `out`
  using console = log::console_sink<log::text_target>;
  manual_clock clock;
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock),
      log::sinks<console>(console(copy, {.colors = false, .uptime_origin = {}})));
  lg.info<log::cat::app, "hello {n}">(7u);
  lg.drain_some(1);
  CHECK_EQ(text, std::string("+0.000 I app  hello 7\n"));
  CHECK_EQ(writes, 1);
  CHECK(other.empty());
}

TEST_CASE("log console: SGR codes for the palette") {
  static_assert(log::sgr_foreground(0) == 30);
  static_assert(log::sgr_foreground(7) == 37);
  static_assert(log::sgr_foreground(8) == 90);
  static_assert(log::sgr_foreground(15) == 97);
  CHECK_EQ(log::sgr_foreground(1), 31u);
  CHECK_EQ(log::level_letter(log::level::debug), 'D');
  CHECK_EQ(log::level_letter(log::level::notice), 'N');
}
