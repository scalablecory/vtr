// hello-web's simulated twin: hello.cpp, unchanged, on the simulated web host
// (platforms/web-host/sim) over the native stack, with a scripted DNS server
// (vtr/dns/testing/server.hpp), simulated NTP servers named "pool.ntp.org" (ntp_servers.hpp)
// for /now and /ntp, and a client, on one segment with fixed seeds; the link faults (loss,
// duplication, reordering) in their own cases. Host 1 serves DNS, 2 the application, 4 is
// the client, 10 and up are the NTP servers. hello.cpp passes web::event_log: the host's
// events are in the environment's recording.
#include "../colors.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <expected>
#include <hello_web/dashboard.hpp>
#include <hello_web/dashboard_js.hpp>
#include <limits>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web/stability.hpp>
#include <vtr/web_host/clock_stability.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/status_line.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"
#include "now_json.hpp"
#include "ntp_servers.hpp"
#include "twin.hpp"

using namespace vtr;
using namespace vtr::time;
using hello_twin::ntp_role;
using hello_twin::quality_of;
using hello_twin::reading_of;
using hello_twin::unix_ms_of;
using net::testing::addr;
using std::string_view_literals::operator""sv;

using hello_twin::converse;
using hello_twin::four;
using hello_twin::has;
using hello_twin::reply;
using hello_twin::reply_mode;
using hello_twin::rtc_reading;
using hello_twin::twin;

namespace {

// /fail's page as hello_web_qemu checks it (examples/hello-web/tests/hello_qemu_test.py,
// page_named: change both), named and classed by the name table appended to the test
// binary (vtr_trace_names). The layout (fail_layout) shades the application's take() and
// ship(), each with its place and source line, and fail's coroutine, which awaits them. Then
// the text: first fail()'s own order_failed, thrown with std::throw_with_nested, whose trace
// ends with the coroutines it left: fail's (the application's), then the router's through to
// the detached task that runs the connection (the platform's). Then the failure that it was
// thrown while handling, the root cause: vtr::raise's frame first (the platform's), the
// application's take() and ship() starred; after the machine frames, the coroutine it left
// first, ship's, then one line for those the trace above holds too. With VTR_ASYNC_FRAMES
// (coro's full tier) fail's coroutine waits at its await of ship, whose line it shows, in the
// layout and after ship's in the text; without it, the place fail begins at.
constexpr const char* fail_layout =
    R"(<div class="app"><b>take\(\.\.\.\)</b> at <b>hello\.cpp:\d+</b><code>)"
    R"(vtr::raise&lt;vtr::state_conflict&gt;\(vtr::errc::out_of_range\);</code></div>\n)"
    R"(<div class="app"><b>ship\(\.\.\.\)</b> at <b>hello\.cpp:\d+</b><code>)"
    R"(take\(db, 9\);</code></div>\n<p class="by">awaited by</p>\n)"
#if VTR_ASYNC_FRAMES
    R"(<div class="app"><b>fail\(\.\.\.\)</b>, waiting at <b>hello\.cpp:\d+</b>)"
    R"(<code>co_await ship\(db\);</code></div>\n)";
#else
    R"(<div class="app"><b>fail\(\.\.\.\)</b>, which begins at <b>hello\.cpp:\d+</b></div>\n)";
#endif
constexpr const char* fail_outer =
    R"(^  #\d+ \* 0x[0-9a-f]+ fail\(\.\.\.\), which begins at hello\.cpp:\d+ \(awaited\)\n)"
    R"(  #\d+ 0x[0-9a-f]+ vtr::web::router&lt;\.\.\.&gt;::pull_body&lt;\.\.\.&gt;\(\.\.\.\) \(awaited\)\n)"
    R"((?:  #\d+ 0x[0-9a-f]+ .* \(awaited\)\n)*)"
    R"(  #\d+ 0x[0-9a-f]+ vtr::detail::run_detached\(\.\.\.\) \(awaited\)\n)"
    R"(\nthrown while handling this, the root cause:\nexception: vtr::state_conflict\n)"
    R"(what: out of range\ncode: out of range\nthrown from: take\(\.\.\.\) at hello\.cpp:)";
constexpr const char* fail_raise = R"(^  #0 0x[0-9a-f]+ )"
                                   R"(vtr::raise&lt;\.\.\.&gt;\(\.\.\.\)\+0x[0-9a-f]+$)";
constexpr const char* fail_take =
    R"(^  #1 \* 0x[0-9a-f]+ take\(\.\.\.\) at hello\.cpp:\d+\n)"
    R"(       vtr::raise&lt;vtr::state_conflict&gt;\(vtr::errc::out_of_range\);$)";
constexpr const char* fail_ship = R"(^  #2 \* 0x[0-9a-f]+ ship\(\.\.\.\) at hello\.cpp:\d+\n)"
                                  R"(       take\(db, 9\);$)";
constexpr const char* fail_awaited =
    R"(^  #\d+ \* 0x[0-9a-f]+ ship\(\.\.\.\), which begins at hello\.cpp:\d+ \(awaited\)\n)"
#if VTR_ASYNC_FRAMES
    R"(  #\d+ \* 0x[0-9a-f]+ fail\(\.\.\.\), waiting at hello\.cpp:\d+ \(awaited\)\n)"
    R"(       co_await ship\(db\);\n)"
#endif
    R"(  \(from here the same [1-9]\d* coroutines as above\)$)";

// Whether vtr::raise's frame on the page (fail_raise) gives the offset from its start that
// the dynamic symbol table gives for its address (it is exported): the table's start and the
// page's `+0x` agree.
bool raise_offset_is_dladdrs(const std::string& page) {
  std::smatch found;
  if (!std::regex_search(
          page, found,
          std::regex(R"(#0 0x([0-9a-f]+) vtr::raise&lt;\.\.\.&gt;\(\.\.\.\)\+0x([0-9a-f]+))")))
    return false;
  const auto pc = static_cast<std::uintptr_t>(std::stoull(found[1].str(), nullptr, 16));
  const auto offset = static_cast<std::uintptr_t>(std::stoull(found[2].str(), nullptr, 16));
  Dl_info info{};
  return dladdr(reinterpret_cast<void*>(pc - 1), &info) != 0 && info.dli_saddr != nullptr &&
         pc - reinterpret_cast<std::uintptr_t>(info.dli_saddr) == offset;
}

// The offset a status line shows ("-1.234 ms"), between "offset " and "  synced"; empty when
// it shows none.
std::string status_offset(const std::string& line) {
  const auto from = line.find("  offset ");
  const auto to = line.find("  synced ");
  if (from == std::string::npos || to == std::string::npos || to < from + 9)
    return {};
  return line.substr(from + 9, to - from - 9);
}

// The status line's UTC ("vtr  10.0.0.2  10:20:30 UTC  requests ...") as seconds of the
// day; -1 when it shows none.
std::int64_t status_utc_s(const std::string& line) {
  const auto at = line.find(" UTC  requests ");
  int hour = 0, minute = 0, second = 0;
  if (at == std::string::npos || at < 8 ||
      std::sscanf(line.c_str() + at - 8, "%2d:%2d:%2d", &hour, &minute, &second) != 3)
    return -1;
  return (hour * 60 + minute) * 60 + second;
}

// The address of the source NTP selected (the system peer), as the status line shows it;
// empty when none is.
std::string selected_server(const web::time_status& st) {
  for (std::size_t i = 0; i < st.source_count; ++i)
    if (st.sources[i].state.state == ntp::source_state::selected) {
      char text[16];
      return {text, io::format(st.sources[i].server.v4().address(), text)};
    }
  return {};
}

} // namespace

TEST_CASE("hello-web twin: web::ntp takes a host name and refuses empty, long or hyphen-ended "
          "labels") {
  using web_host::pool_name_problem;
  CHECK(pool_name_problem("pool.ntp.org") == nullptr);
  CHECK(pool_name_problem("a") == nullptr);
  CHECK(pool_name_problem("0.de.pool.ntp.org") == nullptr);
  CHECK(pool_name_problem("time-a.example") == nullptr);
  const std::string label63(63, 'a');
  CHECK(pool_name_problem((label63 + ".org").c_str()) == nullptr);
  CHECK(pool_name_problem((label63 + "a.org").c_str()) != nullptr); // 64 bytes
  CHECK(pool_name_problem("") != nullptr);
  CHECK(pool_name_problem("a..b") != nullptr);
  CHECK(pool_name_problem(".a") != nullptr);
  CHECK(pool_name_problem("a.") != nullptr);
  CHECK(pool_name_problem("-a.org") != nullptr);
  CHECK(pool_name_problem("a-.org") != nullptr);
  CHECK(pool_name_problem("a.org-") != nullptr);
  CHECK(pool_name_problem("a_b.org") != nullptr);
  std::string long_name;
  for (int i = 0; i < 64; ++i)
    long_name += "abc.";
  long_name += "a"; // 257 bytes of valid labels
  CHECK(pool_name_problem(long_name.c_str()) != nullptr);
  CHECK(pool_name_problem(long_name.substr(4).c_str()) == nullptr); // 253
}

TEST_CASE("hello-web twin: the greeting and the items answer, an unknown item is 404") {
  twin t;
  REQUIRE(t.started == 0);
  const auto hi = t.request("/");
  CHECK_EQ(hi.code, 200);
  CHECK_EQ(hi.body, "Hello from vtr!\n"sv);
  const auto one = t.request("/items/1");
  CHECK_EQ(one.code, 200);
  CHECK_EQ(one.body, R"({"id":1,"name":"serve"})"sv);
  CHECK_EQ(t.request("/items/7").code, 404);
  CHECK_EQ(t.request("/nowhere").code, 404);
  CHECK(t.env.fetches == nullptr); // no route takes a fetcher
}

TEST_CASE("hello-web twin: the local chrony name and pool form one four-source ensemble") {
  twin t(1, {}, hello_twin::four);
  t.script.hosts[0].name = "time.home.arpa";
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until(
      [&] {
        const auto status = t.status();
        if (status.source_count != 4)
          return false;
        for (std::size_t i = 0; i < status.source_count; ++i)
          if (status.sources[i].state.accepted == 0)
            return false;
        return true;
      },
      seconds(120)));
  const auto status = t.status();
  CHECK(status.sources[0].server.v4().address() == addr(10));
  CHECK_EQ(status.pool.added, 4u);
  CHECK(status.system.synchronized);
}

TEST_CASE("hello-web twin: local chrony can supply time when the pool name is missing") {
  twin t(1, {}, {ntp_role::answer});
  t.script.hosts[0].name = "time.home.arpa";
  REQUIRE(t.synchronize());
  const auto status = t.status();
  CHECK_EQ(status.source_count, 1u);
  CHECK(status.sources[0].server.v4().address() == addr(10));
  CHECK_EQ(t.request("/now").code, 200);
}

TEST_CASE("hello-web twin: / is the dashboard for a client that prefers HTML, the greeting for "
          "one that asks for text, any type or none") {
  twin t;
  REQUIRE(t.started == 0);
  for (const char* accept : {"", "*/*", "text/plain", "text/html;q=0.5, text/plain"}) {
    const auto hi = t.request_accepting("/", accept);
    CHECK_EQ(hi.code, 200);
    CHECK(hi.field("Content-Type").starts_with("text/plain"));
    CHECK_EQ(hi.field("Vary"), "Accept");
    CHECK_EQ(hi.body, "Hello from vtr!\n"sv);
  }
  for (const char* accept :
       {"text/html", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"}) {
    const auto page = t.request_accepting("/", accept);
    CHECK_EQ(page.code, 200);
    CHECK_EQ(page.field("Content-Type"), "text/html; charset=utf-8");
    CHECK_EQ(page.field("Vary"), "Accept");
    CHECK_EQ(page.body, hello_web::dashboard);
  }
  // The page reads the routes it names.
  const auto script = t.request("/dashboard.js");
  CHECK_EQ(script.code, 200);
  CHECK_EQ(script.field("Content-Type"), "text/javascript; charset=utf-8");
  CHECK_EQ(script.body, hello_web::dashboard_js);
  CHECK(hello_web::dashboard_js.find("get('/ntp')") != std::string_view::npos);
  CHECK(hello_web::dashboard_js.find("get('/stability')") != std::string_view::npos);
  CHECK_EQ(t.request_accepting("/", "image/png").code, 406);
}

TEST_CASE("hello-web twin: the dashboard's style sheet is the theme's, light and dark, at "
          "/theme.css") {
  twin host;
  REQUIRE(host.started == 0);
  // colors.cpp writes it: the properties, light and dark, then the page's rules on them.
  CHECK(hello_web::dashboard.find(R"(<link rel="stylesheet" href="/theme.css">)") !=
        std::string_view::npos);
  const auto sheet = host.request("/theme.css");
  CHECK_EQ(sheet.code, 200);
  CHECK_EQ(sheet.field("Content-Type"), "text/css; charset=utf-8");
  CHECK_EQ(sheet.body, hello_web::theme_css);
  CHECK(sheet.body.starts_with(":root{color-scheme:light dark;--ground:#"));
  CHECK(sheet.body.find("@media(prefers-color-scheme:dark){:root{--ground:#") !=
        std::string_view::npos);
  CHECK(sheet.body.find("body{margin:0;background:var(--ground)") != std::string_view::npos);
  // What log.js colours a line's parts with (its logLevel, logMark and lanes).
  for (std::string_view property :
       {"--text:", "--text-soft:", "--text-faint:", "--info-text:", "--warning-text:",
        "--danger-text:", "--success-text:", "--lane-0:", "--lane-6:"})
    CHECK_EQ(sheet.body.find(property) != std::string_view::npos ? "" : property, "");
}

TEST_CASE("hello-web twin: the stability record's ADEV, MDEV and TDEV are the series' exact "
          "values; a step, a new poll interval or a bad offset starts or skips as it says") {
  web_host::clock_stability_record record;
  web::clock_stability empty;
  record.fill(empty);
  CHECK_EQ(empty.series, 0u);
  CHECK_EQ(empty.samples, 0u);
  CHECK(!empty.tau0_s.has_value());
  CHECK(empty.points.empty());
  // A phase alternating +-1 us at a 64 s poll: every ADEV term at m = 1 is +-4 us, so
  // AVAR(64 s) = (4e-6)^2 / (2 * 64^2); MDEV at m = 1 is ADEV; TDEV(m = 1) = tau MDEV / sqrt 3.
  // The offsets are 0.4 ns short of a microsecond: rounded to whole nanoseconds, +-1000.
  for (int i = 0; i < 9; ++i)
    record.slewed(i % 2 == 0 ? 0.9999996e-6 : -0.9999996e-6, 6, instant{} + seconds(i * 64));
  web::clock_stability out;
  record.fill(out);
  CHECK_EQ(out.series, 1u);
  CHECK_EQ(out.samples, 9u);
  REQUIRE(out.tau0_s.has_value());
  CHECK_EQ(*out.tau0_s, 64.0);
  REQUIRE(out.points.size() == web::clock_stability::factors);
  const double adev = 4e-6 / std::sqrt(2.0 * 64.0 * 64.0);
  CHECK_EQ(out.points[0].tau_s, 64.0);
  CHECK_EQ(out.points[0].terms, 7u);
  REQUIRE(out.points[0].adev.has_value());
  CHECK(std::abs(*out.points[0].adev - adev) < adev * 1e-12);
  REQUIRE(out.points[0].mdev.has_value());
  CHECK(std::abs(*out.points[0].mdev - adev) < adev * 1e-12);
  REQUIRE(out.points[0].tdev_s.has_value());
  const double tdev = 64.0 * adev / std::sqrt(3.0);
  CHECK(std::abs(*out.points[0].tdev_s - tdev) < tdev * 1e-12);
  CHECK_EQ(out.points[7].tau_s, 64.0 * 128);
  CHECK(!out.points[7].adev.has_value()); // 9 samples: no term at m = 128
  CHECK_EQ(out.points[7].terms, 0u);
  // An offset that is not a phase sample is dropped.
  record.slewed(std::numeric_limits<double>::quiet_NaN(), 6, instant{} + seconds(576));
  record.slewed(1e6, 6, instant{} + seconds(576));
  record.slewed(1e-6, 18, instant{} + seconds(576));
  web::clock_stability same;
  record.fill(same);
  CHECK_EQ(same.samples, 9u);
  // A new poll interval starts a series at its tau0.
  record.slewed(0.0, 7, instant{} + seconds(576));
  web::clock_stability polled;
  record.fill(polled);
  CHECK_EQ(polled.series, 2u);
  CHECK_EQ(polled.samples, 1u);
  CHECK_EQ(*polled.tau0_s, 128.0);
  CHECK(!polled.points[0].adev.has_value());
  // A step: the next slew starts a series, at the same interval too.
  record.stepped();
  web::clock_stability stepped;
  record.fill(stepped);
  CHECK_EQ(stepped.samples, 0u);
  record.slewed(0.0, 7, instant{} + seconds(704));
  record.fill(stepped);
  CHECK_EQ(stepped.series, 3u);
  CHECK_EQ(stepped.samples, 1u);
}

TEST_CASE("hello-web twin: /stability answers the record as JSON, empty before the first slew, "
          "then with ADEV, MDEV and TDEV once the series has terms") {
  twin t(1, {}, four);
  REQUIRE(t.started == 0);
  const auto before = t.request("/stability");
  CHECK_EQ(before.code, 200);
  CHECK_EQ(before.field("Content-Type"), "application/json");
  CHECK_EQ(before.body, R"({"samples":0,"series":0,"points":[]})"sv);
  REQUIRE(t.synchronize());
  reply doc;
  for (int i = 0; i < 60; ++i) {
    (void)t.sim.run_until([] { return false; }, seconds(64));
    doc = t.request("/stability");
    if (doc.body.find("\"tdev_s\"") != std::string::npos)
      break;
  }
  CHECK_EQ(doc.code, 200);
  CHECK(has(doc.body, R"(^\{"tau0_s":\d+,"samples":\d+,"series":\d+,"points":\[)"
                      R"(\{"tau_s":\d+,"adev":[-0-9.e]+,"mdev":[-0-9.e]+,"tdev_s":[-0-9.e]+,)"
                      R"("terms":\d+\},)"));
  // The longest averaging time has no term yet: its deviations are absent.
  CHECK(has(doc.body, R"(\{"tau_s":\d+,"terms":0\}\]\}$)"));
}

TEST_CASE("hello-web twin: stability cadence rejects bursts and concurrent source updates, "
          "restarts after missing polls or backwards time") {
  web_host::clock_stability_record record;
  record.slewed(1e-6, 6, instant{});
  for (int i = 1; i < 32; ++i)
    record.slewed(2e-6, 6, instant{} + seconds(i * 2));
  // Four sources arrive in a tight group: only the first supplies a new phase sample.
  for (int i = 0; i < 4; ++i)
    record.slewed(-1e-6, 6, instant{} + seconds(64) + milliseconds(i * 10));
  web::clock_stability burst;
  record.fill(burst);
  CHECK_EQ(burst.samples, 2u);
  CHECK_EQ(burst.series, 1u);
  CHECK(!burst.points[0].adev.has_value());
  // Sub-percent arrival jitter is accepted with the declared nominal tau0.
  record.slewed(1e-6, 6, instant{} + seconds(128) + milliseconds(500));
  web::clock_stability regular;
  record.fill(regular);
  CHECK_EQ(regular.samples, 3u);
  CHECK_EQ(regular.series, 1u);
  CHECK(regular.points[0].adev.has_value());
  // A missing interval cannot be silently treated as one 64-second sample.
  record.slewed(0.0, 6, instant{} + seconds(257));
  web::clock_stability missed;
  record.fill(missed);
  CHECK_EQ(missed.samples, 1u);
  CHECK_EQ(missed.series, 2u);
  CHECK(!missed.points[0].adev.has_value());
  record.slewed(0.0, 6, instant{} + seconds(256));
  web::clock_stability backwards;
  record.fill(backwards);
  CHECK_EQ(backwards.samples, 1u);
  CHECK_EQ(backwards.series, 3u);
}

TEST_CASE("hello-web twin: the request arenas take pages of the host's size and give them all "
          "back") {
  // /ntp's page text is larger than a 4 KiB page (hello_web_memory: 4,160 bytes): a heap
  // run beside the request's page by default, within one page of 8 KiB.
  for (const auto& [page, runs] :
       {std::pair{web_host::default_arena_page_bytes, 1u}, std::pair{std::uint32_t{8192}, 0u}}) {
    twin t(1, {}, {}, std::nullopt, true, page);
    REQUIRE(t.started == 0);
    REQUIRE(t.env.arenas != nullptr);
    CHECK_EQ(t.request("/ntp").code, 200);
    (void)t.sim.run_until([&] { return t.env.server->active == 0; }, seconds(10));
    const alloc::arena_stats& s = t.env.arenas->stats;
    CHECK(s.pages_taken >= 1u);
    CHECK_EQ(s.runs_taken, std::size_t{runs});
    CHECK_EQ(s.pages_given, s.pages_taken);
    CHECK_EQ(s.runs_given, s.runs_taken);
    CHECK_EQ(s.refusals, 0u);
    // One page kept between requests, of the host's size; nothing held for the idle
    // connection.
    CHECK(t.env.arenas->spare.page != nullptr);
    CHECK_EQ(t.env.arenas->spare.bytes, std::size_t{page});
  }
}

namespace {
void* refuse_pages(void*, std::size_t, std::size_t) noexcept { return nullptr; }
} // namespace

TEST_CASE("hello-web twin: a page source that refuses is a 503, and the next request after it "
          "gives way is served") {
  twin t;
  REQUIRE(t.started == 0);
  REQUIRE(t.env.arenas != nullptr);
  CHECK_EQ(t.request("/items/0").code, 200);
  alloc::arena_memory& memory = *t.env.arenas;
  memory.spare.drain(); // no page in hand: the next request's page comes from the source
  memory.take = &refuse_pages;
  const reply refused = t.request("/items/0");
  CHECK_EQ(refused.code, 503);
  CHECK(memory.stats.refusals >= 1u);
  CHECK(memory.spare.page == nullptr);
  memory.take = &alloc::default_take;
  CHECK_EQ(t.request("/items/0").code, 200);
  (void)t.sim.run_until([&] { return t.env.server->active == 0; }, seconds(10));
  CHECK_EQ(memory.stats.pages_given, memory.stats.pages_taken);
}

TEST_CASE("hello-web twin: /fail is the error page with the failure, its trace and the "
          "coroutines it left, and the server serves the next request on the same and on a "
          "new connection") {
  twin t;
  std::string text;
  REQUIRE(t.sim.run(converse(t.sim.hosts[2]->net, t.client_pool,
                             "GET /fail HTTP/1.1\r\nHost: hello\r\n\r\n"
                             "GET /items/0 HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n",
                             &text),
                    seconds(120)));
  CHECK(text.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(text.find("Content-Type: text/html; charset=utf-8\r\n") != std::string::npos);
  CHECK(text.find("<title>500 Internal Server Error</title>") != std::string::npos);
  CHECK(text.find("exception: order_failed\nwhat: the order could not ship\n") !=
        std::string::npos);
  CHECK(has(text, R"(<h1>the order could not ship</h1>\n<p><b>order_failed</b> <i>thrown from)"));
  CHECK(has(text, fail_layout));
  // Every frame named and classed (fail_outer to fail_awaited), the cause's after its
  // wrapper's.
  CHECK(has(text, fail_outer));
  CHECK(has(text, fail_raise));
  CHECK(has(text, fail_take));
  CHECK(raise_offset_is_dladdrs(text));
  CHECK(has(text, fail_ship));
  CHECK(has(text, fail_awaited));
  CHECK(text.ends_with(R"({"id":0,"name":"boot"})")); // the next request, on the same connection
  CHECK_EQ(t.request("/items/2").body, R"({"id":2,"name":"ship"})"sv); // and on a new one
  CHECK_EQ(t.env.router->failures, 1u);
}

TEST_CASE("hello-web twin: /fail/plain shows the application's exception, escaped, and the "
          "trace of its throw, as text when asked") {
  twin t;
  std::string text;
  REQUIRE(t.sim.run(converse(t.sim.hosts[2]->net, t.client_pool,
                             "GET /fail/plain HTTP/1.1\r\nHost: hello\r\nAccept: text/plain\r\n"
                             "Connection: close\r\n\r\n",
                             &text),
                    seconds(120)));
  CHECK(text.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(text.find("Content-Type: text/plain; charset=utf-8\r\n") != std::string::npos);
  CHECK(text.find("exception: oops\n") != std::string::npos);
  CHECK(text.find("what: <oops> & \"why\"\n") != std::string::npos);
  // The application's own throw, by name: the handler that threw it is the first frame,
  // starred as the application's, with its place and source line, under what the star says.
  CHECK(has(text,
            R"(^calls, the latest first \(\*: the application's own code\):\n)"
            R"(  #0 \* 0x[0-9a-f]+ fail_plain\(\) at hello\.cpp:\d+\n       throw oops\{\};$)"));
  std::string html;
  REQUIRE(t.sim.run(converse(t.sim.hosts[2]->net, t.client_pool,
                             "GET /fail/plain HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n",
                             &html),
                    seconds(120)));
  CHECK(html.find("what: &lt;oops&gt; &amp; &quot;why&quot;\n") != std::string::npos);
  CHECK(html.find("<oops>") == std::string::npos);
}

TEST_CASE("hello-web twin: /now is 503 with Retry-After and no Date until the clock is set, then "
          "the servers' time with Date") {
  twin t(1, {}, four);
  const auto early = t.request("/now");
  CHECK_EQ(early.code, 503);
  REQUIRE(early.has_field("Retry-After"));
  CHECK(std::stoi(early.field("Retry-After")) >= 1);
  CHECK(!early.has_field("Date"));
  REQUIRE(t.synchronize());
  const auto now = t.request("/now");
  CHECK_EQ(now.code, 200);
  const std::int64_t got = unix_ms_of(now.body);
  REQUIRE(got > 0);
  CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
  CHECK_EQ(quality_of(now.body), "synchronized stratum 2");
  CHECK(now.field("Date").starts_with("Tue, 15 Dec 2026 10:"));
  CHECK(t.request("/").has_field("Date")); // every response carries it now
  // As JSON: the time, its quality, and the last adjustment's stratum, offset and age (the
  // offset left after the step, as the status line shows it: under a millisecond).
  CHECK_EQ(now.field("Content-Type"), "application/json");
  CHECK(has(now.body, R"(^\{"time":"2026-12-15T10:\d\d:\d\d\.\d{3}Z","quality":"synchronized",)"
                      R"("stratum":2,"offset_s":[-0-9.e]+,"since_sync_s":[0-9.e+-]+\}$)"));
  const auto reading = reading_of(now.body);
  REQUIRE(reading.has_value());
  REQUIRE(reading->offset_s.has_value());
  CHECK(*reading->offset_s < 0.001);
  CHECK(*reading->offset_s > -0.001);
  REQUIRE(t.env.clock->now().has_value());
  CHECK_EQ(*reading->offset_s, t.env.clock->now()->offset); // the clock's, no adjustment since
  REQUIRE(reading->since_sync_s.has_value());
  CHECK(*reading->since_sync_s >= 0.0);
  CHECK(*reading->since_sync_s < 120.0);
  // The environment shows the host's clock to the twin: the one /now read.
  REQUIRE(t.env.clock != nullptr);
  CHECK(t.env.clock->now().has_value());
}

TEST_CASE("hello-web twin: /now stays 503 while the pool's name does not resolve") {
  twin t; // no NTP servers: "pool.ntp.org" is NXDOMAIN
  REQUIRE(t.sim.run_until([&] { return t.status().pool.lookup_failures >= 2; }, seconds(300)));
  const auto now = t.request("/now");
  CHECK_EQ(now.code, 503);
  // Retry-After is the pool's next lookup, two failures into its backoff (min_retry, 64 s,
  // then 128 s; rounded up to a power of two): not a poll a second.
  const int retry = std::stoi(now.field("Retry-After"));
  CHECK(retry >= 64);
  CHECK(retry <= 128);
  CHECK_EQ(t.status().source_count, 0u);
  // The failed lookups wait min_retry and then twice that: not a spin.
  CHECK(t.script.queries <= 12u); // two names, both backed off with the pool
}

TEST_CASE("hello-web twin: /ntp shows the system and four distinct sources from a rotating "
          "pool of six") {
  twin t(1, {},
         {ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return t.status().system.updates >= 2; }, seconds(600)));
  const auto page = t.request("/ntp");
  CHECK_EQ(page.code, 200);
  CHECK(page.body.find("pool pool.ntp.org: 4 of 4 sources\n") != std::string::npos);
  CHECK(page.body.find("synchronized yes  stratum 2  leap 0") != std::string::npos);
  CHECK(page.body.find("\noffset ") != std::string::npos);
  CHECK(page.body.find(" s  jitter ") != std::string::npos);
  CHECK(page.body.find(" ppm\nroot delay ") != std::string::npos);
  CHECK(page.body.find(" selected ") != std::string::npos);
  CHECK(page.body.find("  reach  poll    stratum ") != std::string::npos);
  CHECK(page.body.find(" kisses added\n") != std::string::npos);
  // Four rows, four addresses: no address polled twice.
  const auto st = t.status();
  REQUIRE(st.source_count == 4);
  // Each row shows its own poll (column 43) and kisses (column 94), none yet.
  for (std::size_t i = 0; i < st.source_count; ++i) {
    const std::string row_start =
        "\n10.0.0." + std::to_string(st.sources[i].server.v4().address().value & 0xff) + ":123 ";
    const std::size_t at = page.body.find(row_start);
    REQUIRE(at != std::string::npos);
    const std::string row = page.body.substr(at + 1, page.body.find('\n', at + 1) - at - 1);
    const std::string poll = std::to_string(1u << st.sources[i].state.poll) + " s ";
    CHECK_EQ(row.substr(43, poll.size()), poll);
    CHECK_EQ(row.substr(94, 2), std::string("0 "));
  }
  for (std::size_t i = 0; i < st.source_count; ++i)
    for (std::size_t j = i + 1; j < st.source_count; ++j)
      CHECK(!(st.sources[i].server == st.sources[j].server));
  CHECK(st.now.has_value());
}

TEST_CASE("hello-web twin: /ntp is the text page unless JSON is preferred, then the status as "
          "JSON, each with Vary: Accept, and 406 when neither is acceptable") {
  twin t(1, {},
         {ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return t.status().system.updates >= 2; }, seconds(600)));
  // No Accept, curl's and a browser's: the text, first among equals.
  for (const char* accept :
       {"", "*/*", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"}) {
    const auto page = t.request_accepting("/ntp", accept);
    CHECK_EQ(page.code, 200);
    CHECK(page.field("Content-Type").starts_with("text/plain"));
    CHECK_EQ(page.field("Vary"), "Accept");
    CHECK(page.body.starts_with("pool pool.ntp.org: 4 of 4 sources\n"));
  }
  const std::uint64_t updates = t.status().system.updates;
  const auto doc = t.request_accepting("/ntp", "text/plain;q=0.5, application/json");
  CHECK_EQ(doc.code, 200);
  CHECK_EQ(doc.field("Content-Type"), "application/json");
  CHECK_EQ(doc.field("Vary"), "Accept");
  const auto st = t.status();
  REQUIRE(st.system.updates == updates); // no update while answering: the values compare
  CHECK(has(doc.body, R"(^\{"name":"pool\.ntp\.org","wanted":4,"time":\{"time":"2026-12-15T10:)"
                      R"(\d\d:\d\d\.\d{3}Z","quality":"synchronized","stratum":2,"offset_s":)"));
  CHECK(has(doc.body, R"(\},"system":\{"synchronized":true,"stratum":2,"leap":0,"poll_log2_s":)"
                      R"(\d+,"offset_s":[-0-9.e]+,"jitter_s":[0-9.e-]+,"frequency_ppm":)"));
  CHECK(has(doc.body, R"("root_dispersion_s":[0-9.e-]+,"since_update_s":[0-9.e-]+,)"
                      R"("system_peer":\d,"sources":4,"steps":)"));
  // The frequency in ppm, the poll as its exponent, the counts as the status has them.
  std::smatch found;
  REQUIRE(std::regex_search(doc.body, found, std::regex(R"("frequency_ppm":([-0-9.e]+),)")));
  CHECK(st.system.frequency != 0.0);
  CHECK_EQ(std::stod(found[1].str()), st.system.frequency * 1e6); // the shortest text reads back
  CHECK(doc.body.find("\"poll_log2_s\":" + std::to_string(st.system.poll) + ",") !=
        std::string::npos);
  CHECK(doc.body.find(",\"updates\":" + std::to_string(updates) + "},\"sources\":[{") !=
        std::string::npos);
  // Four sources, each its server, state and sample: one the system peer, none replaced.
  const std::regex source(R"x(\{"server":"10\.0\.0\.1\d:123","state":"(selected|combined)",)x"
                          R"("reach":\d+,"stratum":1,"leap":0,"poll_log2_s":\d+,"offset_s":)"
                          R"([-0-9.e]+,"delay_s":[0-9.e-]+,"dispersion_s":[0-9.e-]+,)"
                          R"("jitter_s":[0-9.e-]+,"root_delay_s":0,"root_dispersion_s":)"
                          R"([0-9.e-]+,"sent":\d+,"accepted":\d+,"kisses":0,)"
                          R"("since_added_s":[0-9.e-]+\})");
  CHECK_EQ(std::distance(std::sregex_iterator(doc.body.begin(), doc.body.end(), source),
                         std::sregex_iterator()),
           4);
  CHECK(doc.body.find("\"state\":\"selected\"") != std::string::npos);
  CHECK(has(doc.body, R"(\],"replaced":\[\],"pool":\{"lookups":\d+,"lookup_failures":0,)"
                      R"("added":4,"replaced_unreachable":0,"replaced_refused":0,)"
                      R"("replaced_unselected":0,"duplicates":\d+,"held_out":0,)"
                      R"("short_answers":0,"unheld":0,"blocked":0\}\}$)"));
  // Neither type acceptable: 406, which varies with Accept too.
  const auto refused = t.request_accepting("/ntp", "image/png");
  CHECK_EQ(refused.code, 406);
  CHECK_EQ(refused.field("Vary"), "Accept");
  // A route no Accept chooses has no Vary.
  CHECK(!t.request("/items/1").has_field("Vary"));
}

TEST_CASE("hello-web twin: a source that answers DENY or RSTR is replaced from the pool") {
  twin t(1, {},
         {ntp_role::deny, ntp_role::answer, ntp_role::restrict, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.sim.run_until([&] { return t.status().pool.replaced_refused >= 2; }, seconds(900)));
  CHECK(t.servers->kisses() >= 2);
  CHECK(t.env.ntp->kisses >= 2);
  REQUIRE(t.synchronize(seconds(300)));
  const auto page = t.request("/ntp");
  CHECK(page.body.find("\nreplaced\n10.0.0.10:123") != std::string::npos ||
        page.body.find("\n10.0.0.10:123           refused") != std::string::npos);
  CHECK(page.body.find("refused     ") != std::string::npos);
  const auto st = t.status();
  for (std::size_t i = 0; i < st.source_count; ++i) {
    CHECK(!(st.sources[i].server.v4().address() == addr(10)));
    CHECK(!(st.sources[i].server.v4().address() == addr(12)));
  }
}

TEST_CASE("hello-web twin: a RATE kiss slows its source's polls, which the server then answers; "
          "the source is kept, the kiss logged as a warning and counted on /ntp") {
  twin t(1, {},
         {ntp_role::rate_limited, ntp_role::answer, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.synchronize());
  const ntp::server_stats& limited = t.servers->stats(0);
  REQUIRE(t.sim.run_until([&] { return limited.kisses >= 1; }, seconds(60)));
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->kisses >= 1; }, seconds(10)));
  // Inspect the bounded log while the kiss is recent; an hour of actual query reports
  // can legitimately evict it from the recording ring.
  // The kiss ends the query it answered (the line then has the query's time).
  CHECK(t.logged_line("W ntp 10.0.0.10 ").starts_with("W ntp 10.0.0.10 sent the kiss RATE "));
  std::size_t kiss_lines = 0;
  for (const std::string& line : t.logged())
    kiss_lines += line.find(" sent the kiss ") != std::string::npos ? 1 : 0;
  CHECK_EQ(kiss_lines, 1u);
  // RFC 5905 7.4: the client reduces its rate. The kiss ends the burst: only the
  // kissed request is over the limit, none after. An hour on, the server answers every
  // poll.
  const std::uint64_t replies = limited.replies;
  (void)t.sim.run_until([] { return false; }, seconds(3600));
  CHECK_EQ(limited.limited, 1u);
  CHECK_EQ(limited.kisses, 1u);
  CHECK(limited.replies >= replies + 3);
  // Kept, not refused: the kiss slowed it, and it is still polled.
  const auto st = t.status();
  CHECK_EQ(st.pool.replaced_refused, 0u);
  CHECK_EQ(st.replaced_count, 0u);
  const web::time_source* source = nullptr;
  std::int8_t others_poll = 0;
  for (std::size_t i = 0; i < st.source_count; ++i) {
    if (st.sources[i].server.v4().address() == addr(10))
      source = &st.sources[i];
    else
      others_poll = std::max(others_poll, st.sources[i].state.poll);
  }
  REQUIRE(source != nullptr);
  CHECK_EQ(source->state.kisses, 1u);
  CHECK(source->state.state != ntp::source_state::refused);
  CHECK(source->state.reach != 0);
  CHECK(source->state.poll > others_poll); // its floor is a step above the system's poll
  // There was no replacement.
  CHECK(t.logged_line("N ntp ").empty());
  // /ntp shows the source with its kiss, as text and as JSON.
  const auto page = t.request("/ntp");
  CHECK(has(page.body, R"(^10\.0\.0\.10:123 )"));
  // Its row has its own, longer poll (column 43) and its kiss (column 94), so the text
  // shows why it is polled less than the rest.
  const std::size_t row_at = page.body.find("\n10.0.0.10:123 ");
  REQUIRE(row_at != std::string::npos);
  const std::string row =
      page.body.substr(row_at + 1, page.body.find('\n', row_at + 1) - row_at - 1);
  const std::string poll = std::to_string(1u << source->state.poll) + " s ";
  CHECK_EQ(row.substr(43, poll.size()), poll);
  CHECK_EQ(row.substr(94, 2), "1 "sv);
  const auto doc = t.request_accepting("/ntp", "application/json");
  CHECK(has(doc.body, R"(\{"server":"10\.0\.0\.10:123","state":"[a-z]+","reach":[1-9]\d*,)"
                      R"([^}]*"kisses":1,)"));
  CHECK(t.status().system.synchronized);
}

TEST_CASE("hello-web twin: an unreachable source is replaced from the pool") {
  twin t(
      1, {},
      {ntp_role::silent, ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer});
  REQUIRE(
      t.sim.run_until([&] { return t.status().pool.replaced_unreachable >= 1; }, seconds(3600)));
  const auto st = t.status();
  CHECK_EQ(st.replaced_count, 1u);
  CHECK(st.replaced[0].server.v4().address() == addr(10));
  CHECK(st.replaced[0].why == ntp::replace_reason::unreachable);
  CHECK(t.request("/ntp").body.find("unreachable") != std::string::npos);
  CHECK(t.status().system.synchronized);
}

TEST_CASE("hello-web twin: a falseticker is replaced, and the clock keeps the truechimers' time") {
  twin t(1, {},
         {ntp_role::falseticker, ntp_role::answer, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.sim.run_until([&] { return t.status().pool.replaced_unselected >= 1; }, seconds(3600)));
  const auto st = t.status();
  CHECK(st.replaced[0].server.v4().address() == addr(10));
  CHECK(st.replaced[0].why == ntp::replace_reason::unselected);
  const auto now = t.request("/now");
  REQUIRE(now.code == 200);
  const std::int64_t got = unix_ms_of(now.body);
  CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
}

TEST_CASE("hello-web twin: after the first steps the clock is slewed, not stepped") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= 3; }, seconds(1800)));
  CHECK(t.env.ntp->steps <= 3u);
  CHECK(t.status().system.steps == t.env.ntp->steps);
}

TEST_CASE("hello-web twin: on a lossy, duplicating, reordering link every request is answered "
          "and the clock is set") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin t(seed, faults, four);
    CHECK_EQ(t.request("/").code, 200);
    REQUIRE(t.synchronize(seconds(300)));
    const auto now = t.request("/now");
    CHECK_EQ(now.code, 200);
    const std::int64_t got = unix_ms_of(now.body);
    CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
  }
}

TEST_CASE("hello-web twin: a stop ends the NTP service with the server") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  t.stop.request_cancel();
  CHECK(t.sim.run_until([&] { return t.sim.ex.stats().live_tasks == 0; }, seconds(10)));
}

TEST_CASE("hello-web twin: before its lease NTP takes no timer wakeups, starts the pool in the "
          "lease's turn, and keeps the clock through a lease given up and bound again") {
  twin t(1, {}, four, std::nullopt, /*leased=*/false);
  REQUIRE(t.started == 0);
  // The other parts' timers (the stack's IPv6, DHCPv6's retries with no server, mDNS's
  // probes) fire 41 in these 30 s; a 250 ms poll for the lease would add 120, the NTP
  // client's one-second wait for a server 30.
  CHECK(t.timers_fired_in(seconds(30)) < 50u + hello_twin::adapter_timers_in_30_s);
  CHECK_EQ(t.status().pool.lookups, 0u);
  t.lease();
  // The hook ends the part's wait: the pool's first lookup in the same millisecond.
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  CHECK(t.status().pool.lookups >= 1u);
  REQUIRE(t.synchronize());
  const std::uint64_t steps = t.env.ntp->steps;
  t.give_up();
  (void)t.sim.run_until([] { return false; }, seconds(30));
  t.lease();
  CHECK_EQ(t.request("/now").code, 200);
  CHECK_EQ(t.env.ntp->steps, steps); // the clock kept, not set again
}

TEST_CASE("hello-web twin: mDNS logs every address it advertises after each change, with the "
          "address added or lost, before it probes and announces again") {
  twin t;
  REQUIRE(t.sim.run_until([&] { return !t.logged_line("I mdns vtr.local serving").empty(); },
                          seconds(10)));
  t.give_up();
  (void)t.sim.run_until([] { return false; }, seconds(5));
  t.lease(addr(3));
  (void)t.sim.run_until([] { return false; }, seconds(5));
  // The host's link-local address, as the net line named it.
  const std::string ll = t.logged_line("I net IPv6 address fe80:").substr(19);
  REQUIRE(!ll.empty());
  std::string seen;
  for (const std::string& line : t.logged())
    if (line.starts_with("I mdns vtr.local serving ")) // its time since the claim cut off
      seen += "I mdns vtr.local serving\n";
    else if (line.find(" mdns ") == 1)
      seen += line + "\n";
  // Each change before the probing it causes, as the whole set, a line per address: the
  // lease's address, then the link-local one beside it; the link-local address keeps the
  // name served while there is no IPv4 one, so the loss alone is probed and announced too.
  // Each probing is a claim of the name (an operation): its probes and announcing, then
  // serving; a change while it runs cancels it, and the next claim begins.
  // Each probe waits the probe interval for the next step (decision 0244 amendment A4),
  // which the next line ends.
  const std::string waits = "I mdns = timer, 250 ms left\n";
  const std::string round = "I mdns > claim vtr.local\nI mdns ~ probe 1 of 3\n" + waits +
                            "I mdns ~ probe 2 of 3\n" + waits + "I mdns ~ probe 3 of 3\n" + waits +
                            "I mdns ~ announcing\n";
  const std::string served = round + "I mdns vtr.local serving\n";
  CHECK_EQ(seen, "I mdns vtr.local advertises 10.0.0.2 (1 of 1, added)\n" + round +
                     "I mdns vtr.local advertises 10.0.0.2 (1 of 2)\n"
                     "I mdns vtr.local advertises " +
                     ll + " (2 of 2, added)\nI mdns < cancelled\n" + served +
                     "W mdns vtr.local advertises " + ll +
                     " (1 of 1)\n"
                     "W mdns vtr.local no longer advertises 10.0.0.2\n" +
                     served +
                     "I mdns vtr.local advertises 10.0.0.3 (1 of 2, added)\n"
                     "I mdns vtr.local advertises " +
                     ll + " (2 of 2)\n" + served);
}

TEST_CASE("hello-web twin: the event log records each request, its level by its status") {
  twin t;
  CHECK_EQ(t.request("/").code, 200);
  CHECK_EQ(t.request("/items/9").code, 404);
  const std::string ok = t.logged_line("I http 10.0.0.4 GET / HTTP/1.1 200 ");
  const std::string missing = t.logged_line("N http 10.0.0.4 GET /items/9 HTTP/1.1 404 ");
  CHECK(!ok.empty());
  CHECK(!missing.empty());
  CHECK(ok.ends_with(" us") || ok.ends_with(" ms") || ok.ends_with(" ns")); // the duration
}

TEST_CASE("hello-web twin: a handler's throw is logged as an error, and later requests as "
          "before") {
  twin t;
  CHECK_EQ(t.request("/fail").code, 500);
  CHECK_EQ(t.request("/items/0").code, 200);
  CHECK(!t.logged_line("E http 10.0.0.4 GET /fail HTTP/1.1 threw: 500 ").empty());
  CHECK(!t.logged_line("I http 10.0.0.4 GET /items/0 HTTP/1.1 200 ").empty());
}

TEST_CASE("hello-web twin: a request line's long method is cut to its width, the path kept") {
  twin t;
  std::string text;
  // A token of 26 letters is a method (RFC 9110 9.1); the router does not implement it.
  REQUIRE(t.sim.run(converse(t.sim.hosts[2]->net, t.client_pool,
                             "ABCDEFGHIJKLMNOPQRSTUVWXYZ /items/0 HTTP/1.1\r\nHost: hello\r\n"
                             "Connection: close\r\n\r\n",
                             &text),
                    seconds(120)));
  CHECK_EQ(text.substr(0, 13), "HTTP/1.1 501 ");
  const std::string line = t.logged_line("W http 10.0.0.4 ");
  CHECK_EQ(line.substr(0, line.find(" 501 ")),
           "W http 10.0.0.4 ABCDEFGHIJKLM... /items/0 HTTP/1.1"); // 13 letters, "...": 16 columns
}

TEST_CASE("hello-web twin: the NTP pool's lookup is logged with the address it found") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  // With web::ipv6 the pool asks AAAA first: the names have none (no data, an answer), then A.
  // Each lookup an operation: its start, then its answer as its end (with its time).
  CHECK(!t.logged_line("I dns > AAAA pool.ntp.org").empty());
  CHECK(!t.logged_line("I dns > A pool.ntp.org").empty());
  CHECK(t.logged_line("I dns AAAA pool.ntp.org: ")
            .starts_with("I dns AAAA pool.ntp.org: no records of the type "));
  CHECK(t.logged_line("I dns A pool.ntp.org → ").starts_with("I dns A pool.ntp.org → 10.0.0.10 "));
  // Each lookup waits for the server's answer (decision 0244 amendment A4), the deadline
  // the resolver armed: its first round's 2 s from the query's leaving; the server's mapped
  // address (the resolver's dual-stack socket) as IPv4. The local name's lookups first.
  std::string lookups;
  for (const std::string& line : t.logged())
    if (line.starts_with("I dns > ") || line.starts_with("I dns = "))
      lookups += line + "\n";
  const std::string wait = "I dns = answer from 10.0.0.1, 2.0 s left\n";
  CHECK_EQ(lookups, "I dns > AAAA time.home.arpa\n" + wait + "I dns > A time.home.arpa\n" + wait +
                        "I dns > AAAA pool.ntp.org\n" + wait + "I dns > A pool.ntp.org\n" + wait);
  CHECK_EQ(t.request("/now").code, 200);
  CHECK(!t.logged_line("I http 10.0.0.4 GET /now HTTP/1.1 200 ").empty());
  CHECK(t.logged_line("E http ").empty());
}

TEST_CASE("hello-web twin: on a link that loses frames each lookup's waits are its rounds', "
          "each told once with its own round's deadline, and the lookup then ends") {
  // 20 % loss both ways, fixed seeds. A lost query or answer ends its round at the
  // resolver's deadline, and the next round waits twice as long (dns::config::timeout,
  // doubled; three rounds, dns::config::attempts): "2.0 s left", then "4.0 s left" twice,
  // never a fourth, and each wait once.
  const std::string first = "I dns = answer from 10.0.0.1, 2.0 s left";
  const std::string second = "I dns = answer from 10.0.0.1, 4.0 s left";
  int retried = 0;
  for (const std::uint64_t seed : {1u, 2u, 3u, 4u, 5u, 6u}) {
    twin t(seed, sim::link_config{.loss = 0.2}, four);
    (void)t.sim.run_until([] { return false; }, seconds(30));
    (void)t.logged();
    const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
    for (const hello_twin::logged_op& start : ops) {
      if (start.what != log::kind::start || !start.line.starts_with("I dns > "))
        continue;
      std::vector<std::string> waits;
      bool ended = false;
      for (const hello_twin::logged_op& op : ops) {
        if (op.id != start.id || &op == &start)
          continue;
        if (op.what == log::kind::progress && op.line.starts_with("I dns = ")) {
          CHECK(!ended); // no wait after the lookup's end
          waits.push_back(op.line);
        } else if (op.what == log::kind::done || op.what == log::kind::failed) {
          ended = true;
        }
      }
      CHECK(ended);
      REQUIRE(!waits.empty());
      CHECK(waits.size() <= 3u);
      CHECK_EQ(waits[0], first);
      if (waits.size() >= 2u) {
        CHECK_EQ(waits[1], second);
        ++retried;
      }
      if (waits.size() == 3u)
        CHECK_EQ(waits[2], second);
    }
  }
  CHECK(retried > 0); // the control: the loss made some lookup take its second round
}

TEST_CASE("hello-web twin: a failed lookup is logged as a warning with its answer") {
  twin t; // no NTP servers: "pool.ntp.org" is NXDOMAIN
  CHECK_EQ(t.request("/now").code, 503);
  REQUIRE(t.sim.run_until([&] { return t.status().pool.lookup_failures >= 1; }, seconds(60)));
  CHECK(t.logged_line("W dns A pool.ntp.org:").starts_with("W dns A pool.ntp.org: no such name "));
  CHECK(t.logged_line("W dns A time.home.arpa:")
            .starts_with("W dns A time.home.arpa: no such name "));
  CHECK(!t.logged_line("W http 10.0.0.4 GET /now HTTP/1.1 503 ").empty());
}

TEST_CASE("hello-web twin: the NTP pool's sources, the step and the selection are logged") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  CHECK_EQ(t.logged_line("I ntp 10.0.0.10 added"), "I ntp 10.0.0.10 added from the pool"sv);
  CHECK_EQ(t.logged_line("I ntp 10.0.0.13 added"), "I ntp 10.0.0.13 added from the pool"sv);
  // The first step sets the clock from the epoch: seconds, three decimals.
  const std::string stepped = t.logged_line("I ntp clock stepped by ");
  CHECK(stepped.ends_with(".000 s"));
  // After the step, at the next polls: one source is the system peer, the others combined;
  // a slew is debug, which hello.cpp's event log starts NTP at (a run-time level).
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= 1; }, seconds(600)));
  std::size_t selected = 0, combined = 0;
  for (const std::string& line : t.logged()) {
    selected += line.starts_with("I ntp 10.0.0.1") && line.ends_with(" → selected") ? 1 : 0;
    combined += line.starts_with("I ntp 10.0.0.1") && line.ends_with(" → combined") ? 1 : 0;
  }
  CHECK(selected >= 1u); // the system peer can change as measurements arrive
  CHECK(combined >= 1u);
  CHECK(t.logged_line("D ntp clock slewed, offset ").size() > 0u);
  CHECK(t.logged_line("W ntp ").empty()); // every source answers
}

TEST_CASE("hello-web twin: NTP's level changed while the host runs takes its debug lines out "
          "of the log, and back") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  REQUIRE(t.env.set_level != nullptr); // hello.cpp's event log has run-time levels
  // The records written since the `mark`th: the debug lines among them, and all of them
  // (the recording keeps the last ones only, so counts are of what came after a mark).
  const auto since = [&](std::uint64_t mark, std::size_t* all) {
    const std::vector<std::string> lines = t.logged();
    const std::uint64_t first = t.env.log->total() - lines.size();
    std::size_t debug = 0;
    *all = 0;
    for (std::size_t i = 0; i < lines.size(); ++i)
      if (first + i >= mark) {
        ++*all;
        debug += lines[i].starts_with("D ntp ") ? 1 : 0;
      }
    return debug;
  };
  std::size_t all = 0;
  REQUIRE(t.sim.run_until([&] { return since(0, &all) >= 1; }, seconds(600)));
  (void)t.logged();
  REQUIRE(t.env.set_level(t.env.level_part, vtr::log::cat::ntp, vtr::log::level::info));
  const std::uint64_t at_info = t.env.log->total();
  const std::uint64_t slews = t.env.ntp->slews;
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= slews + 2; }, seconds(1200)));
  CHECK_EQ(since(at_info, &all), 0u); // slews went on, unlogged
  CHECK(all > 0u);                    // while the info lines went on
  REQUIRE(t.env.set_level(t.env.level_part, vtr::log::cat::ntp, vtr::log::level::debug));
  const std::uint64_t at_debug = t.env.log->total();
  const std::uint64_t again = t.env.ntp->slews;
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= again + 1; }, seconds(1200)));
  CHECK(since(at_debug, &all) >= 1u);
}

TEST_CASE("hello-web twin: the event log's ring drops nothing through the boot, the NTP "
          "ensemble and requests that come at once") {
  constexpr std::size_t ring_records = vtr::log::config::ring_records; // the host's
  for (const std::size_t at_once : {1u, 4u, 8u}) {
    twin t(1, {}, four);
    REQUIRE(t.env.log_peak != nullptr);
    std::vector<reply> got(at_once);
    for (reply& out : got)
      t.sim.ex.spawn(get(t.sim.hosts[2]->net, t.client_pool, "/", &out));
    REQUIRE(t.synchronize());
    REQUIRE(t.sim.run_until(
        [&] { return std::ranges::all_of(got, [](const reply& r) { return r.code != 0; }); },
        seconds(120)));
    (void)t.sim.run_until([] { return false; }, seconds(600)); // the ensemble refines
    for (const reply& r : got)
      CHECK_EQ(r.code, 200);
    CHECK_EQ(t.env.log_dropped(t.env.log_part), 0u);
    CHECK(t.logged_line("W log dropped").empty());
    // Half the ring stays free: a burst twice the largest seen (18 records, the boot with
    // eight at once) still fits. The peak is a burst's, not the last write's: the boot's
    // lines wait (14 records with one request).
    CHECK(*t.env.log_peak <= ring_records / 2);
    CHECK(*t.env.log_peak >= 8u);
  }
}

TEST_CASE("hello-web twin: plain requests at once, up to the plain port's limit, are served "
          "together and all complete within 100 ms") {
  // The default limit of 32 keeps a quarter for HTTPS: 24 on the plain port. The server's
  // pools grow by pages as an image's do, so none of them is refused for a buffer. The
  // client has spoken to the server before: a cold neighbour cache holds back a burst's
  // SYNs until ARP answers, and drops those past its queue for their retransmission.
  for (const std::size_t at_once : {10u, 24u}) {
    twin t(1, {}, four);
    REQUIRE(t.synchronize());
    REQUIRE(t.env.https_budget != nullptr);
    REQUIRE(at_once <= t.env.https_budget->total - t.env.https_budget->reserve);
    REQUIRE(t.request("/").code == 200);
    const std::uint64_t syn_dropped = t.sim.hosts[1]->net.stats().tcp_syn_dropped;
    std::vector<reply> got(at_once);
    for (reply& out : got)
      t.sim.ex.spawn(get(t.sim.hosts[2]->net, t.client_pool, "/", &out));
    CHECK(t.sim.run_until(
        [&] { return std::ranges::all_of(got, [](const reply& r) { return r.code != 0; }); },
        milliseconds(100)));
    for (const reply& r : got)
      CHECK_EQ(r.code, 200);
    CHECK_EQ(t.env.server->no_buffer, 0u);
    CHECK_EQ(t.env.server->requests, at_once + 1);
    // Served at once, not one after another.
    CHECK_EQ(t.env.https_budget->peak[0], at_once);
    CHECK_EQ(t.sim.hosts[1]->net.stats().tcp_syn_dropped, syn_dropped);
  }
}

TEST_CASE("hello-web twin: DNS answers, actual queries and later ensemble refinement are logged") {
  twin t(1, {}, four);
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return !t.logged_line("I ntp ensemble acquired:").empty(); },
                          seconds(120)));
  for (int i = 10; i <= 13; ++i) {
    const std::string address = "10.0.0." + std::to_string(i);
    // The first address the lookup's end ("A pool.ntp.org → ..."), the others lines of their own.
    CHECK((!t.logged_line("I dns A pool.ntp.org → " + address).empty() ||
           !t.logged_line("I dns pool.ntp.org → " + address).empty()));
    CHECK(!t.logged_line("I ntp > query " + address).empty());
  }
  const auto acquired_at = t.sim.ex.now();
  const auto updates = t.status().system.updates;
  REQUIRE(t.sim.run_until([&] { return !t.logged_line("I ntp ensemble refined:").empty(); },
                          seconds(600)));
  CHECK(t.sim.ex.now() - acquired_at >= seconds(64) - milliseconds(10)); // log drain's delay
  CHECK(t.status().system.updates > updates);
  CHECK(has(t.logged_line("I ntp ensemble refined:"),
            R"(ensemble refined: [2-4] sources, offset .+, -?\d+ ppb)"));
  std::size_t acquired = 0, refined = 0;
  for (const auto& line : t.logged()) {
    acquired += line.starts_with("I ntp ensemble acquired:") ? 1 : 0;
    refined += line.starts_with("I ntp ensemble refined:") ? 1 : 0;
  }
  CHECK_EQ(acquired, 1u);
  CHECK_EQ(refined, 1u);
}

TEST_CASE("hello-web twin: a DENY kiss and its replacement are logged as warning and notice") {
  twin t(1, {},
         {ntp_role::deny, ntp_role::answer, ntp_role::answer, ntp_role::answer, ntp_role::answer});
  REQUIRE(t.sim.run_until([&] { return t.status().pool.replaced_refused >= 1; }, seconds(900)));
  CHECK(t.logged_line("W ntp 10.0.0.10 sent").starts_with("W ntp 10.0.0.10 sent the kiss DENY "));
  CHECK(t.logged_line("W ntp 10.0.0.10 ").starts_with("W ntp 10.0.0.10 sent the kiss DENY "));
  CHECK_EQ(t.logged_line("N ntp "), "N ntp 10.0.0.10 replaced: refused"sv);
}

TEST_CASE("hello-web twin: the status line shows the NTP state, unsynchronized and then the "
          "last adjustment") {
  twin t(1, {}, four);
  REQUIRE(t.env.status_line != nullptr);
  std::array<char, 128> out{};
  const std::string before(t.env.status_line(t.env.status_part, out));
  CHECK(before.starts_with("vtr  10.0.0.2  up 0:00:0"));
  CHECK(before.ends_with("  requests 0  ntp not synchronized"));
  // The step: the clock's offset after it, under a millisecond (the step's size, the time
  // since the epoch, is in its log line only), and the stratum at once (the step moved the
  // kept samples with the clock, so the sources are selected in the same instant). The
  // time is the clock's UTC now, the servers' to a second, no longer the uptime.
  REQUIRE(t.synchronize());
  const std::string stepped(t.env.status_line(t.env.status_part, out));
  CHECK(stepped.starts_with("vtr  10.0.0.2  "));
  CHECK(stepped.find("  up ") == std::string::npos);
  const std::int64_t shown = status_utc_s(stepped);
  const std::int64_t servers_s = t.servers_ms() / 1000 % 86'400;
  CHECK(shown >= 0);
  CHECK(shown - servers_s <= 1 && servers_s - shown <= 1);
  CHECK(stepped.find(" UTC  requests 0  ntp stratum 2  offset ") != std::string::npos);
  // The server the step was made from: the system peer, one of the four.
  const std::string peer = selected_server(t.status());
  CHECK(peer.starts_with("10.0.0.1"));
  CHECK(stepped.ends_with("  synced 0 s ago from " + peer));
  const std::string offset = status_offset(stepped);
  CHECK(offset.ends_with(" ns") || offset.ends_with(" us"));
  CHECK(t.logged_line("I ntp clock stepped by ").ends_with(".000 s"));
  // Its age counts on while no other adjustment comes.
  const instant stepped_at = t.sim.ex.now();
  const std::uint64_t slews_at_step = t.env.ntp->slews;
  REQUIRE(t.sim.run_until([&] { return t.sim.ex.now() - stepped_at >= seconds(2); }, seconds(60)));
  REQUIRE(t.env.ntp->steps == 1u);
  REQUIRE(t.env.ntp->slews == slews_at_step);
  const std::string later(t.env.status_line(t.env.status_part, out));
  const std::int64_t age = (t.sim.ex.now() - stepped_at).ns / 1'000'000'000;
  CHECK(later.ends_with("  synced " + std::to_string(age) + " s ago from " + peer));
  // The time counts on with the clock: the servers' still.
  const std::int64_t later_shown = status_utc_s(later);
  const std::int64_t later_servers = t.servers_ms() / 1000 % 86'400;
  CHECK(later_shown - later_servers <= 1 && later_servers - later_shown <= 1);
  CHECK(later_shown != shown);
  // The next slew: the combined offset, below a second, the stratum, the age.
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews > slews_at_step; }, seconds(600)));
  CHECK_EQ(t.request("/").code, 200);
  const std::string slewed(t.env.status_line(t.env.status_part, out));
  CHECK(slewed.find("  requests 1  ntp stratum 2  offset ") != std::string::npos);
  CHECK(slewed.find(" s  synced") == std::string::npos);
  CHECK(slewed.ends_with("  synced 0 s ago from " + selected_server(t.status())));
  // No RTC: nothing said about one, and the first step is a step, not a move from its time.
  CHECK(t.logged_line("I ntp time from the RTC").empty());
  CHECK(t.logged_line("I ntp clock moved").empty());
  CHECK(t.logged_line("W ntp ").empty());
}

TEST_CASE("hello-web twin: the status line shows a lone source's DENY kiss while not "
          "synchronized") {
  twin t(1, {}, {ntp_role::deny});
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->kisses >= 1; }, seconds(120)));
  CHECK(t.status_line().ends_with("  requests 0  ntp not synchronized  kiss DENY from 10.0.0.10"));
  // No other source, so no adjustment: it stays.
  (void)t.sim.run_until([] { return false; }, seconds(600));
  CHECK_EQ(t.env.ntp->steps, 0u);
  CHECK(t.status_line().ends_with("  ntp not synchronized  kiss DENY from 10.0.0.10"));
}

TEST_CASE("hello-web twin: the status line shows a RATE kiss for a while after it came, "
          "though the clock is synchronized") {
  twin t(1, {},
         {ntp_role::rate_limited, ntp_role::answer, ntp_role::answer, ntp_role::answer,
          ntp_role::answer});
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->kisses >= 1; }, seconds(60)));
  const instant kissed_at = t.sim.ex.now();
  // A display wide enough for the server and the kiss whatever the offset's digits.
  const std::string kissed = t.status_line(true);
  CHECK(kissed.find(" s ago from 10.0.0.1") != std::string::npos);
  CHECK(kissed.ends_with("  kiss RATE from 10.0.0.10"));
  // Still there half of status_kiss_shown on, with adjustments made since; gone after it.
  // (The simulator runs from event to event, so "just before" is not a time it stops at.)
  const std::uint64_t slews = t.env.ntp->slews;
  REQUIRE(t.sim.run_until(
      [&] { return t.sim.ex.now() - kissed_at >= web_host::status_kiss_shown / 2; }, seconds(900)));
  REQUIRE(t.sim.ex.now() - kissed_at < web_host::status_kiss_shown);
  CHECK(t.env.ntp->slews > slews);
  CHECK(t.status_line(true).ends_with("  kiss RATE from 10.0.0.10"));
  REQUIRE(t.sim.run_until([&] { return t.sim.ex.now() - kissed_at >= web_host::status_kiss_shown; },
                          seconds(900)));
  const std::string after = t.status_line(true);
  CHECK(after.find(" kiss ") == std::string::npos);
  CHECK(after.ends_with(" s ago from " + selected_server(t.status())));
}

TEST_CASE("hello-web twin: the status line leaves out a server or a kiss its columns cannot "
          "hold, and shows a kiss code's unprintable bytes as ?") {
  std::array<char, 160> out{};
  web_host::ntp_sync sync{
      .synchronized = true, .stratum = 2, .offset = milliseconds(1), .ago = seconds(5)};
  const auto line = [&](const web_host::ntp_marks& marks,
                        std::size_t columns = web_host::status_columns) {
    return std::string(
        web_host::format_status(out, addr(2), seconds(5), 0, sync, {}, marks, columns));
  };
  const auto v4 = [](std::uint8_t host) { return io::ipv6_address::mapped(addr(host)); };
  const std::string plain = line({});
  CHECK_EQ(plain, "vtr  10.0.0.2  up 0:00:05  requests 0  ntp stratum 2  offset 1.000 ms  "
                  "synced 5 s ago"sv);
  CHECK_EQ(plain.size(), 85u);
  // " from 10.0.0.10" ends the line at the 100th column: shown; one column more is not.
  CHECK_EQ(line({.server = v4(10)}), plain + " from 10.0.0.10");
  CHECK_EQ(line({.server = v4(100)}), plain);
  CHECK_EQ(line({.server = v4(100)}, 101), plain + " from 10.0.0.100");
  // The output buffer bounds it too: never a cut address.
  CHECK_EQ(std::string(web_host::format_status(std::span(out).first(100), addr(2), seconds(5), 0,
                                               sync, {}, {.server = v4(100)}, 200)),
           plain);
  // A long IPv6 server (38 columns) needs 129.
  const auto v6 =
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0xaaaa, 0xbbbb, 0xcccc, 0xdddd, 0xeeee, 0xffff);
  CHECK_EQ(line({.server = v6}), plain);
  CHECK_EQ(line({.server = v6}, 128), plain);
  CHECK_EQ(line({.server = v6}, 129), plain + " from 2001:db8:aaaa:bbbb:cccc:dddd:eeee:ffff");
  // A kiss with the server, when both fit; a code's unprintable bytes as "?".
  const std::string both =
      line({.server = v4(10), .kiss_code = 0x52017aff, .kiss_from = v4(11)}, 128);
  CHECK_EQ(both, plain + " from 10.0.0.10  kiss R?z? from 10.0.0.11");
  CHECK_EQ(line({.server = v4(10), .kiss_code = 0x52415445, .kiss_from = v4(11)}),
           plain + " from 10.0.0.10");
  // Not synchronized: the kiss after the state, if the columns hold all of it.
  sync = {};
  const std::string unsynced = line({.kiss_code = 0x44454e59, .kiss_from = v4(11)});
  CHECK_EQ(unsynced, "vtr  10.0.0.2  up 0:00:05  requests 0  ntp not synchronized  kiss DENY "
                     "from 10.0.0.11"sv);
  CHECK_EQ(line({.kiss_code = 0x44454e59, .kiss_from = v4(11)}, unsynced.size()), unsynced);
  CHECK_EQ(line({.kiss_code = 0x44454e59, .kiss_from = v4(11)}, unsynced.size() - 1),
           "vtr  10.0.0.2  up 0:00:05  requests 0  ntp not synchronized"sv);
  // Past the holdover: the kiss after it, no server.
  sync.synchronized = true;
  CHECK(
      line({.past_holdover = true, .server = v4(10), .kiss_code = 0x52415445, .kiss_from = v4(11)})
          .ends_with("  past holdover  kiss RATE from 10.0.0.11"));
}

TEST_CASE("hello-web twin: an RTC two seconds slow gives its time, not synchronized and with no "
          "Date, until NTP's, whose step is the two seconds") {
  twin t(1, {}, four, rtc_reading(hello_twin::start_unix - 2));
  CHECK_EQ(t.logged_line("I ntp time from the RTC"),
           "I ntp time from the RTC: 2026-12-15T10:20:28Z, not synchronized"sv);
  // The RTC's time at once, two seconds behind the servers', and no Date: nothing checked it.
  const auto early = t.request("/now");
  CHECK_EQ(early.code, 200);
  CHECK_EQ(quality_of(early.body), "rtc");
  // No stratum, offset or age: nothing synchronized it.
  CHECK(has(early.body, R"(^\{"time":"2026-12-15T10:20:\d\d\.\d{3}Z","quality":"rtc"\}$)"));
  const std::int64_t rtc_ms = unix_ms_of(early.body);
  CHECK(t.servers_ms() - rtc_ms > 1900 && t.servers_ms() - rtc_ms < 2100);
  CHECK(!early.has_field("Date"));
  CHECK(!t.request("/").has_field("Date"));
  // The status line shows that time, marked, and NTP not synchronized.
  const std::string before = t.status_line();
  CHECK(before.starts_with("vtr  10.0.0.2  ~"));
  const std::int64_t shown = status_utc_s(before);
  const std::int64_t rtc_s = rtc_ms / 1000 % 86'400;
  CHECK(shown - rtc_s <= 1 && rtc_s - shown <= 1);
  CHECK(before.ends_with("  ntp not synchronized"));
  REQUIRE(t.synchronize());
  // NTP's first adjustment says the clock moved from the RTC's time, by the RTC's error;
  // no "stepped" line for it.
  const std::string moved = t.logged_line("I ntp clock moved from the RTC's time to NTP's by ");
  CHECK(moved.ends_with(" s"));
  CHECK(moved.find(" by 2.0") != std::string::npos || moved.find(" by 1.9") != std::string::npos);
  CHECK(t.logged_line("I ntp clock stepped by ").empty());
  const auto now = t.request("/now");
  REQUIRE(now.code == 200);
  CHECK_EQ(quality_of(now.body), "synchronized stratum 2");
  const std::int64_t got = unix_ms_of(now.body);
  CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
  CHECK(now.has_field("Date"));
  // The offset is the last adjustment's, the clock's: what is left after the move from the
  // RTC's time, not its two seconds.
  const auto reading = reading_of(now.body);
  REQUIRE(reading.has_value());
  REQUIRE(reading->offset_s.has_value());
  CHECK(*reading->offset_s < 0.001);
  CHECK(*reading->offset_s > -0.001);
  REQUIRE(t.env.clock->now().has_value());
  CHECK_EQ(*reading->offset_s, t.env.clock->now()->offset);
  // The status line's time is NTP's now, unmarked.
  const std::string after = t.status_line();
  CHECK(after.find("~") == std::string::npos);
  CHECK(after.find(" UTC  requests ") != std::string::npos);
}

TEST_CASE("hello-web twin: past the holdover with no adjustment the time is still NTP's, with "
          "Date, and /now, /ntp and the status line say so") {
  twin t(1, {}, four, rtc_reading(hello_twin::start_unix - 2));
  REQUIRE(t.synchronize());
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= 1; }, seconds(600)));
  t.silence_servers();
  // A day (web::ntp's default holdover) and a minute on, with every source unreachable.
  (void)t.sim.run_until([] { return false; }, seconds(86'400 + 60));
  const auto now = t.request("/now");
  CHECK_EQ(now.code, 200);
  CHECK_EQ(quality_of(now.body), "past_holdover stratum 2");
  const std::int64_t got = unix_ms_of(now.body);
  CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
  CHECK(now.has_field("Date"));
  // Its age is past the holdover: the last adjustment was over a day ago.
  const auto reading = reading_of(now.body);
  REQUIRE(reading.has_value());
  REQUIRE(reading->since_sync_s.has_value());
  CHECK(*reading->since_sync_s > 86'400.0);
  CHECK(t.request("/ntp").body.find("\nsynchronized no, past holdover  ") != std::string::npos);
  const std::string line = t.status_line();
  CHECK(line.find("~") == std::string::npos);
  CHECK(line.ends_with("  past holdover"));
}

TEST_CASE("hello-web twin: from the first step /now answers and /ntp says synchronized, with "
          "the clock's stratum one more than its source's") {
  for (const std::optional<rtc_reading>& rtc :
       {std::optional<rtc_reading>{}, std::optional<rtc_reading>(hello_twin::start_unix - 2)}) {
    twin t(1, {}, four, rtc);
    REQUIRE(t.synchronize());
    // The step, before the discipline's first update, gave the clock its system peer's
    // stratum plus one (the slew that follows in the same instant gives the same).
    CHECK_EQ(t.env.ntp->stepped_stratum, 2);
    REQUIRE(t.env.clock != nullptr);
    const auto wall = t.env.clock->now();
    REQUIRE(wall.has_value());
    CHECK_EQ(wall->stratum, 2); // the servers' 1, plus one: never 1, the default status's
    CHECK_EQ(t.request("/now").code, 200);
    const auto page = t.request("/ntp");
    CHECK(page.body.find("synchronized yes  stratum 2  leap 0") != std::string::npos);
  }
}

TEST_CASE("hello-web twin: as on the Linux host, right after a first step from no time /now's "
          "offset is what the step left and /ntp's JSON says synchronized") {
  // One server, no RTC (the Linux host's case): the step comes before any slew, and before
  // the discipline's first update, which waits for the next poll.
  twin t(1, {}, {ntp_role::answer});
  REQUIRE(t.synchronize());
  REQUIRE(t.status().system.updates == 0u);
  CHECK(t.logged_line("I ntp clock stepped by ").starts_with("I ntp clock stepped by 31"));
  const auto now = t.request("/now");
  REQUIRE(now.code == 200);
  REQUIRE(t.status().system.updates == 0u); // still before it while answering
  CHECK_EQ(quality_of(now.body), "synchronized stratum 2");
  // Decision 0108 amendment A5: not the step of years, which no clock was off by.
  const auto reading = reading_of(now.body);
  REQUIRE(reading.has_value());
  REQUIRE(reading->offset_s.has_value());
  CHECK(*reading->offset_s < 0.001);
  CHECK(*reading->offset_s > -0.001);
  const auto doc = t.request_accepting("/ntp", "application/json");
  CHECK_EQ(doc.code, 200);
  CHECK(has(doc.body, R"(\},"system":\{"synchronized":true,"stratum":2,"leap":0,)"));
  CHECK(has(doc.body, R"("steps":1,"updates":0\},)"));
  CHECK(t.request("/ntp").body.find("\nsynchronized yes  stratum 2  leap 0") != std::string::npos);
}

TEST_CASE("hello-web twin: an RTC on the servers' time gives its time, and NTP takes over with a "
          "slew, no step") {
  twin t(1, {}, four, rtc_reading(hello_twin::start_unix));
  CHECK(!t.logged_line("I ntp time from the RTC").empty());
  const auto early = t.request("/now");
  CHECK_EQ(early.code, 200);
  CHECK_EQ(quality_of(early.body), "rtc");
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->slews >= 1; }, seconds(120)));
  CHECK_EQ(t.env.ntp->steps, 0u);
  CHECK(t.logged_line("I ntp clock stepped").empty());
  // The slew's line is debug, below the level; the move from the RTC's time is info, by the
  // slew's offset: under a second.
  const std::string moved = t.logged_line("I ntp clock moved from the RTC's time to NTP's by ");
  CHECK(!moved.empty());
  CHECK(!moved.ends_with(" s") || moved.find(" by 0.") != std::string::npos);
  const auto now = t.request("/now");
  REQUIRE(now.code == 200);
  CHECK_EQ(quality_of(now.body), "synchronized stratum 2");
  const std::int64_t got = unix_ms_of(now.body);
  CHECK(got - t.servers_ms() < 1000 && t.servers_ms() - got < 1000);
}

TEST_CASE("hello-web twin: an RTC that fails is logged as a warning, there is no time until NTP's, "
          "and the clock is set from its epoch as without one") {
  twin t(1, {}, four, rtc_reading(std::unexpected("the real-time clock failed"sv)));
  CHECK_EQ(t.logged_line("W ntp "),
           "W ntp no time from the RTC (the real-time clock failed): no time until NTP's"sv);
  CHECK_EQ(t.request("/now").code, 503);
  CHECK(t.status_line().find("  up ") != std::string::npos);
  REQUIRE(t.synchronize());
  // The step is the years since the leap table's last change.
  CHECK(t.logged_line("I ntp clock stepped by ").starts_with("I ntp clock stepped by 31"));
  CHECK(t.logged_line("I ntp clock moved").empty());
  CHECK_EQ(t.request("/now").code, 200);
}

TEST_CASE("hello-web twin: an RTC before the leap table's last change is implausible: logged, "
          "and there is no time until NTP's") {
  twin t(1, {}, four, rtc_reading(946684800)); // 2000-01-01: a clock whose battery ran out
  CHECK_EQ(t.logged_line("W ntp "),
           "W ntp the RTC's 2000-01-01T00:00:00Z is implausible: no time until NTP's"sv);
  CHECK(t.logged_line("I ntp time from the RTC").empty());
  CHECK_EQ(t.request("/now").code, 503);
  CHECK(t.status_line().find("  up ") != std::string::npos);
  REQUIRE(t.synchronize());
  CHECK(t.logged_line("I ntp clock stepped by ").starts_with("I ntp clock stepped by 31"));
  CHECK(t.logged_line("I ntp clock moved").empty());
}
