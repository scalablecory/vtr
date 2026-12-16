// The NTP clock as text (time_page.hpp): the time to the millisecond in RFC 3339 form,
// the status page's system lines, source table, replacements and pool counters, a page
// cut at a line when it does not fit, the handler over a clock in the arena, a full
// arena thrown, and the synchronized line as the clock's.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/arena_ref.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/time_page.hpp>

namespace web = vtr::web;
namespace ntp = vtr::ntp;

namespace {
constexpr std::int64_t s = 1'000'000'000;

// The time of a synchronized reading at `unix_ns`, as /now writes it.
std::string time_text(std::int64_t unix_ns) {
  char out[64];
  return std::string(web::format_time(
      web::wall_time{.unix_ns = unix_ns, .stratum = 2, .quality = web::time_quality::synchronized},
      out));
}

bool has_line(std::string_view text, std::string_view line) {
  std::size_t at = 0;
  while (at < text.size()) {
    const std::size_t end = text.find('\n', at);
    const std::string_view got = text.substr(at, end - at);
    if (got == line)
      return true;
    if (end == std::string_view::npos)
      break;
    at = end + 1;
  }
  return false;
}

// 192.0.2.`last`:123, mapped, as the status holds it.
vtr::io::ipv6_endpoint server(std::uint8_t last) {
  return vtr::io::ipv6_endpoint(
      vtr::io::ipv4_endpoint(vtr::io::ipv4_address::from_octets(192, 0, 2, last), 123));
}

web::time_status sample_status() {
  web::time_status st;
  st.name = "pool.ntp.org";
  st.wanted = 4;
  st.system = {.synchronized = true,
               .stratum = 2,
               .leap = 0,
               .poll = 6,
               .offset = -0.0001234,
               .jitter = 0.0000456,
               .frequency = 1.5e-6,
               .root_delay = 0.0125,
               .root_dispersion = 0.034,
               .since_update = 12.4,
               .system_peer = 0,
               .sources = 2,
               .steps = 1,
               .updates = 30};
  st.sources[0] = {.server = server(1),
                   .state = {.state = ntp::source_state::selected,
                             .reach = 0377,
                             .stratum = 1,
                             .leap = 0,
                             .poll = 10, // a RATE kiss lengthened it
                             .has_sample = true,
                             .offset = 0.0001,
                             .delay = 0.01,
                             .jitter = 0.00001,
                             .kisses = 1},
                   .since_added = 120.0};
  st.sources[1] = {.server = server(2),
                   .state = {.state = ntp::source_state::pending, .reach = 0, .poll = 6},
                   .since_added = 3.0};
  st.source_count = 2;
  st.replaced[0] = {.server = server(9), .ago = 300.0, .why = ntp::replace_reason::refused};
  st.replaced_count = 1;
  st.pool = {.lookups = 3,
             .lookup_failures = 1,
             .added = 3,
             .replaced_unreachable = 0,
             .replaced_refused = 1,
             .replaced_unselected = 0,
             .duplicates = 2,
             .held_out = 1,
             .short_answers = 1};
  st.now = web::wall_time{.unix_ns = 1797330030 * s + 123 * (s / 1000),
                          .stratum = 2,
                          .leap = 0,
                          .quality = web::time_quality::synchronized};
  return st;
}
} // namespace

TEST_CASE("time page: format_time writes UTC to the millisecond, before 1970 too") {
  CHECK_EQ(time_text(0), "1970-01-01T00:00:00.000Z (NTP, stratum 2)\n");
  CHECK_EQ(time_text(1483228799 * s + 999'999'999), "2016-12-31T23:59:59.999Z (NTP, stratum 2)\n");
  CHECK_EQ(time_text(951782400 * s),
           "2000-02-29T00:00:00.000Z (NTP, stratum 2)\n"); // a 400-year leap day
  CHECK_EQ(time_text(-1), "1969-12-31T23:59:59.999Z (NTP, stratum 2)\n");
  CHECK_EQ(time_text(4107542400 * s),
           "2100-03-01T00:00:00.000Z (NTP, stratum 2)\n"); // 2100 has no Feb 29
  char small[41];
  CHECK(web::format_time(web::wall_time{.stratum = 2, .quality = web::time_quality::synchronized},
                         small)
            .empty()); // 42 bytes do not fit 41
}

TEST_CASE("time page: format_time names the reading's quality") {
  char out[64];
  const web::wall_time rtc{.unix_ns = 1797330030 * s};
  CHECK_EQ(web::format_time(rtc, out), "2026-12-15T10:20:30.000Z (RTC, not synchronized)\n");
  const web::wall_time ntp{
      .unix_ns = 1797330030 * s, .stratum = 3, .quality = web::time_quality::synchronized};
  CHECK_EQ(web::format_time(ntp, out), "2026-12-15T10:20:30.000Z (NTP, stratum 3)\n");
  const web::wall_time free_running{
      .unix_ns = 1797330030 * s, .stratum = 3, .quality = web::time_quality::past_holdover};
  CHECK_EQ(web::format_time(free_running, out), "2026-12-15T10:20:30.000Z (NTP, past holdover)\n");
  // The longest, an RTC reading, fits 49 bytes.
  char exact[49];
  CHECK_EQ(web::format_time(rtc, exact).size(), 49u);
}

TEST_CASE("time page: the system lines give offset, jitter, frequency, stratum and roots") {
  char out[web::time_page_max];
  const std::string_view page = web::format_status(sample_status(), out);
  CHECK(has_line(page, "pool pool.ntp.org: 2 of 4 sources"));
  CHECK(has_line(page, "synchronized yes  stratum 2  leap 0  poll 64 s"));
  CHECK(has_line(page, "offset -0.000123 s  jitter 0.000046 s  frequency +1.500 ppm"));
  CHECK(has_line(page, "root delay 0.012500 s  root dispersion 0.034000 s"));
  CHECK(has_line(page, "last update 12 s ago  steps 1  updates 30"));
  CHECK(has_line(page, "time 2026-12-15T10:20:30.123Z (NTP, stratum 2)"));
}

TEST_CASE("time page: each source's reach, poll, offset, delay, jitter, kisses and state in "
          "columns") {
  char out[web::time_page_max];
  const std::string_view page = web::format_status(sample_status(), out);
  CHECK(has_line(page, "source                  state       reach  poll    stratum offset (s)   "
                       "delay (s)  jitter (s) kisses added"));
  CHECK(has_line(page, "192.0.2.1:123           selected    377    1024 s  1       +0.000100    "
                       "0.010000   0.000010   1      120 s ago"));
  CHECK(has_line(page, "192.0.2.2:123           pending     000    64 s    0       -            "
                       "-          -          0      3 s ago"));
}

TEST_CASE("time page: every source and replacement fits, at their widest") {
  web::time_status st = sample_status();
  // The longest endpoint text, and every number at its widest.
  const auto widest = vtr::io::ipv6_address::from_groups(0xffff, 0xffff, 0xffff, 0xffff, 0xffff,
                                                         0xffff, 0xffff, 0xffff);
  constexpr std::uint64_t most = ~std::uint64_t{0};
  for (auto& row : st.sources)
    row = {.server = vtr::io::ipv6_endpoint(widest, 65535),
           .state = {.state = ntp::source_state::unreachable,
                     .reach = 0377,
                     .stratum = 255,
                     .poll = 17,
                     .has_sample = true,
                     .offset = -9.2e9,
                     .delay = 9.2e9,
                     .jitter = 9.2e9,
                     .kisses = most},
           .since_added = 9.2e18};
  st.source_count = st.sources.size();
  for (auto& row : st.replaced)
    row = {.server = vtr::io::ipv6_endpoint(widest, 65535),
           .ago = 9.2e18,
           .why = ntp::replace_reason::unreachable};
  st.replaced_count = st.replaced.size();
  st.pool = {.lookups = most,
             .lookup_failures = most,
             .added = most,
             .replaced_unreachable = most,
             .replaced_refused = most,
             .replaced_unselected = most,
             .duplicates = most,
             .held_out = most,
             .short_answers = most};
  char out[web::time_page_max];
  const std::string_view page = web::format_status(st, out);
  // Not cut: the last line, the counters', is there.
  CHECK(page.ends_with("  short answers 18446744073709551615\n"));
}

TEST_CASE("time page: the replacements and the pool's counters") {
  char out[web::time_page_max];
  const std::string_view page = web::format_status(sample_status(), out);
  CHECK(has_line(page, "replaced"));
  CHECK(has_line(page, "192.0.2.9:123           refused     300 s ago"));
  CHECK(has_line(page, "lookups 3  failed 1  added 3  replaced 0 unreachable, 1 refused, "
                       "0 unselected"));
  CHECK(has_line(page, "duplicates 2  held out 1  short answers 1"));
}

TEST_CASE("time page: a page that does not fit ends at its last whole line; no service") {
  char out[60];
  const std::string_view page = web::format_status(sample_status(), out);
  CHECK_EQ(page, "pool pool.ntp.org: 2 of 4 sources\n");
  char tiny[10];
  CHECK(web::format_status(sample_status(), tiny).empty());
  char room[64];
  CHECK_EQ(web::format_status(web::time_status{}, room), "no NTP service\n");
  web::time_status unset = sample_status();
  unset.now.reset();
  unset.system.since_update.reset();
  char page_out[web::time_page_max];
  const std::string_view text = web::format_status(unset, page_out);
  CHECK(has_line(text, "time not set"));
  CHECK(has_line(text, "last update none  steps 1  updates 30"));
}

TEST_CASE("time page: the handler writes the clock's status into the arena") {
  struct raw {
    static std::int64_t read(const void*) noexcept { return 0; }
  };
  const vtr::timebase::leap_table leaps = vtr::timebase::leap_table::builtin();
  web::wall_clock clock(&raw::read, nullptr, leaps, 60);
  static constexpr web::wall_clock::service_hooks hooks{
      .status = [](const void*, web::time_status& out) noexcept { out = sample_status(); },
      .next_poll_s = [](const void*) noexcept -> std::uint32_t { return 1; }};
  clock.set_service(&hooks, nullptr);
  alignas(16) std::byte bytes[web::time_page_max + 64]{};
  vtr::alloc::span_arena region{bytes};
  web::arena handle{vtr::alloc::arena_ref(region)};
  const std::string_view page = web::time_status_page(clock, handle);
  CHECK(has_line(page, "pool pool.ntp.org: 2 of 4 sources"));
  CHECK(page.data() >= reinterpret_cast<const char*>(bytes) &&
        page.data() < reinterpret_cast<const char*>(bytes + sizeof bytes));
  CHECK_EQ(web::format_time(web::wall_time{}, handle),
           "1970-01-01T00:00:00.000Z (RTC, not synchronized)\n");
}

TEST_CASE("time page: a full arena is a thrown out_of_space, not an empty page") {
  struct raw {
    static std::int64_t read(const void*) noexcept { return 0; }
  };
  const vtr::timebase::leap_table leaps = vtr::timebase::leap_table::builtin();
  web::wall_clock clock(&raw::read, nullptr, leaps, 60);
  alignas(16) std::byte bytes[16]{};
  vtr::alloc::span_arena region{bytes};
  web::arena handle{vtr::alloc::arena_ref(region)};
  using page_fn = std::string_view (*)(web::wall_clock&, web::arena&);
  volatile page_fn page = &web::time_status_page;
  bool page_threw = false;
  try {
    (void)page(clock, handle);
  } catch (const vtr::out_of_space& e) {
    page_threw = e.is(vtr::errc::no_space);
  }
  CHECK(page_threw);
  using time_fn = std::string_view (*)(const web::wall_time&, web::arena&);
  volatile time_fn time = &web::format_time;
  bool time_threw = false;
  try {
    (void)time(web::wall_time{}, handle);
  } catch (const vtr::out_of_space& e) {
    time_threw = e.is(vtr::errc::no_space);
  }
  CHECK(time_threw);
}

TEST_CASE("time page: once a step set the clock, the page says synchronized with the clock's "
          "stratum before the system's first update") {
  web::time_status st = sample_status();
  st.system.synchronized = false; // a step, no update yet: the system has no stratum
  st.system.stratum = 0;
  st.system.leap = 3;
  st.system.updates = 0;
  st.now->stratum = 3; // the stratum the service gave the clock at the step
  st.now->leap = 0;
  char out[web::time_page_max];
  CHECK(has_line(web::format_status(st, out), "synchronized yes  stratum 3  leap 0  poll 64 s"));
  // No time: no answer from /now, and the page says so with the system's values.
  st.now.reset();
  CHECK(has_line(web::format_status(st, out), "synchronized no  stratum 0  leap 3  poll 64 s"));
  // An update: the system's own.
  st.system.synchronized = true;
  st.system.stratum = 2;
  st.system.leap = 0;
  st.now = web::wall_time{.stratum = 9, .leap = 1, .quality = web::time_quality::synchronized};
  CHECK(has_line(web::format_status(st, out), "synchronized yes  stratum 2  leap 0  poll 64 s"));
}

TEST_CASE("time page: the RTC's time is not synchronized, and past the holdover says so") {
  web::time_status st = sample_status();
  st.system.synchronized = false;
  st.system.stratum = 0;
  st.system.leap = 3;
  st.now = web::wall_time{.unix_ns = 1797330030 * s}; // the RTC's: stratum 16, leap 3
  char out[web::time_page_max];
  std::string_view page = web::format_status(st, out);
  CHECK(has_line(page, "synchronized no  stratum 0  leap 3  poll 64 s"));
  CHECK(has_line(page, "time 2026-12-15T10:20:30.000Z (RTC, not synchronized)"));
  st.system.synchronized = true;
  st.system.stratum = 2;
  st.system.leap = 0;
  st.now = web::wall_time{.unix_ns = 1797330030 * s,
                          .stratum = 2,
                          .leap = 0,
                          .quality = web::time_quality::past_holdover};
  page = web::format_status(st, out);
  CHECK(has_line(page, "synchronized no, past holdover  stratum 2  leap 0  poll 64 s"));
  CHECK(has_line(page, "time 2026-12-15T10:20:30.000Z (NTP, past holdover)"));
}
