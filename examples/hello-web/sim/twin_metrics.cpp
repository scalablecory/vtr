// hello-web's twin: /metrics (decision 0116 amendments A1 and A3), the host's counters and memory
// gauges as JSON through the host view the simulated host binds for web::metrics, the pool registry
// they read, and the dashboard's panel script at /metrics.js, the log panel's at /log.js (amendment
// A2) and the operations panel's at /waterfall.js and /zones.js, and the display's busy share
// (<vtr/web_host/busy_meter.hpp>). The fixture is twin.hpp's.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <hello_web/dashboard.hpp>
#include <hello_web/log_js.hpp>
#include <hello_web/metrics_js.hpp>
#include <hello_web/waterfall_js.hpp>
#include <hello_web/zones_js.hpp>
#include <string>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/metrics.hpp>
#include <vtr/web/stability.hpp>
#include <vtr/web_host/busy_meter.hpp>

#include "twin.hpp"

using hello_twin::has;
using hello_twin::twin;
using namespace vtr::time;

namespace {

// The number after `"name":` in `body` (the first such member), or -1 when there is none.
double member(const std::string& body, const std::string& name) {
  const auto at = body.find("\"" + name + "\":");
  double value = -1;
  if (at == std::string::npos ||
      std::sscanf(body.c_str() + at + name.size() + 3, "%lf", &value) != 1)
    return -1;
  return value;
}

} // namespace

TEST_CASE("hello-web twin: /metrics answers the server's, the router's, the TLS part's and the "
          "stack's counters as JSON") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/").code, 200);
  CHECK_EQ(t.request("/no/such/route").code, 404);
  const auto doc = t.request("/metrics");
  CHECK_EQ(doc.code, 200);
  CHECK_EQ(doc.field("Content-Type"), "application/json");
  CHECK(has(doc.body, R"(^\{"uptime_s":[0-9.e+-]+,"http":\{"connections":\d+,"active":\d+,)"
                      R"("refused":0,"requests":\d+,"bad_requests":0,"timeouts":0,)"
                      R"("handler_failures":0,"no_buffer":0,"arena_refusals":0\},)"
                      R"("routes":\{"not_found":1,"method_not_allowed":0,"not_acceptable":0,)"
                      R"("bad_request":0,"refused":0,"failures":0\},)"
                      R"("requests":\{"http1":\{"1xx":0,"2xx":1,"3xx":0,"4xx":1,"5xx":0,)"
                      R"("bad_requests":0\},"http2":\{"1xx":0,"2xx":0,"3xx":0,"4xx":0,)"
                      R"("5xx":0,"bad_requests":0\},"http3":\{"1xx":0,"2xx":0,"3xx":0,)"
                      R"("4xx":0,"5xx":0,"bad_requests":0\},"unknown":\{"refused":0\}\},)"
                      R"("tls":\{"handshakes":0,"failures":0,"slot_refusals":0\},)"
                      R"("h3":\{"connections":0,"refused_connections":0,"refused_requests":0,)"
                      R"("slot_refusals":0,"no_datagram_buffer":0\},)"
                      R"("ip":\{"rx_frames":\d+,"tx_frames":\d+,"rx_dropped":\d+,)"
                      R"("tx_dropped":\d+,"bad_ip":0,"fragments_dropped":0,"icmp_echo":0\},)"
                      R"("tcp":\{"segments_in":\d+,"segments_out":\d+,"retransmissions":\d+,)"
                      R"("resets_sent":\d+,"closed":\d+,"timed_out":0,"reset_by_peer":\d+,)"
                      R"("syn_dropped":0\},)"
                      R"("mdns":\{"queries":\d+,"answered_multicast":\d+,)"
                      R"("answered_unicast":\d+,"probes":\d+,"announcements":\d+,)"
                      R"("conflicts":0,"malformed":0,"rate_limited":\d+,"send_failures":0\},)"
                      R"("memory":\{.*\}\}$)"));
  // The two requests before, and this one, which is being answered.
  CHECK(member(doc.body, "connections") >= 3);
  CHECK(member(doc.body, "requests") >= 3);
  CHECK(member(doc.body, "active") >= 1);
  CHECK(member(doc.body, "rx_frames") > 0);
  CHECK(member(doc.body, "tx_frames") > 0);
  CHECK(member(doc.body, "segments_in") > 0);
  CHECK(member(doc.body, "segments_out") > 0);
}

TEST_CASE("hello-web twin: /metrics answers the mDNS responder's counters as the part keeps "
          "them") {
  twin t;
  REQUIRE(t.started == 0);
  // Long enough for the responder to probe and announce its name.
  (void)t.sim.run_until([] { return false; }, seconds(10));
  const auto doc = t.request("/metrics");
  REQUIRE(t.env.mdns != nullptr);
  const vtr::mdns::responder_stats& kept = *t.env.mdns;
  REQUIRE(kept.probes > 0);
  REQUIRE(kept.announcements > 0);
  const auto at = doc.body.find("\"mdns\":");
  REQUIRE(at != std::string::npos);
  const std::string mdns = doc.body.substr(at);
  CHECK_EQ(member(mdns, "queries"), static_cast<double>(kept.queries));
  CHECK_EQ(member(mdns, "answered_multicast"), static_cast<double>(kept.answered_multicast));
  CHECK_EQ(member(mdns, "answered_unicast"), static_cast<double>(kept.answered_unicast));
  CHECK_EQ(member(mdns, "probes"), static_cast<double>(kept.probes));
  CHECK_EQ(member(mdns, "announcements"), static_cast<double>(kept.announcements));
  CHECK_EQ(member(mdns, "conflicts"), static_cast<double>(kept.conflicts));
  CHECK_EQ(member(mdns, "malformed"), static_cast<double>(kept.malformed));
  CHECK_EQ(member(mdns, "rate_limited"), static_cast<double>(kept.rate_limited));
  CHECK_EQ(member(mdns, "send_failures"), static_cast<double>(kept.send_failures));
}

TEST_CASE("hello-web twin: /metrics' dhcp object carries each DHCP client counter to its "
          "member") {
  // The twin runs no DHCP client (it sets the lease), so the UEFI host's fill is checked on
  // counters named as dhcp::client_stats names them, each a distinct value (the UEFI images
  // build the fill over the client's own type).
  struct {
    std::uint64_t discovers = 0, offers = 0, requests = 0, acks = 0, naks = 0, renewals = 0,
                  rebinds = 0, expirations = 0, addresses_lost = 0;
  } kept;
  kept.discovers = 1;
  kept.offers = 2;
  kept.requests = 3;
  kept.acks = 4;
  kept.naks = 5;
  kept.renewals = 6;
  kept.rebinds = 7;
  kept.expirations = 8;
  kept.addresses_lost = 9;
  vtr::web::server_metrics out;
  vtr::web_host::fill_dhcp(out, kept);
  REQUIRE(out.dhcp.has_value());
  CHECK_EQ(out.dhcp->discovers, 1u);
  CHECK_EQ(out.dhcp->offers, 2u);
  CHECK_EQ(out.dhcp->requests, 3u);
  CHECK_EQ(out.dhcp->acks, 4u);
  CHECK_EQ(out.dhcp->naks, 5u);
  CHECK_EQ(out.dhcp->renewals, 6u);
  CHECK_EQ(out.dhcp->rebinds, 7u);
  CHECK_EQ(out.dhcp->expirations, 8u);
  CHECK_EQ(out.dhcp->addresses_lost, 9u);
  CHECK(!out.mdns.has_value());
  char buf[256];
  vtr::json::writer writer{vtr::json::buffer_sink{buf}};
  vtr::json::write(writer, *out.dhcp);
  REQUIRE(writer.complete());
  CHECK_EQ(std::string(writer.out().view()),
           R"({"discovers":1,"offers":2,"requests":3,"acks":4,"naks":5,"renewals":6,)"
           R"("rebinds":7,"expirations":8,"addresses_lost":9})");
}

TEST_CASE("hello-web twin: /metrics' display object carries the paint task's frames, its "
          "longest frame and the mean of its frames' times") {
  // The twin has no display (its zoned_display part holds nothing), so the UEFI host's fill
  // is checked on counters named as canvas::zoned_stats names them.
  struct {
    std::uint64_t frames = 0, still = 0, frame_ns_max = 0, frame_ns_total = 0;
  } kept;
  vtr::web::server_metrics none;
  CHECK(!none.display.has_value()); // a host without a display gives no object
  vtr::web_host::fill_display(none, kept);
  REQUIRE(none.display.has_value());
  CHECK_EQ(none.display->frame_ns_mean, 0u); // no frame yet: no mean, not a division by 0
  kept.frames = 4;
  kept.still = 9;
  kept.frame_ns_max = 7000000;
  kept.frame_ns_total = 10000000;
  vtr::web::server_metrics out;
  vtr::web_host::fill_display(out, kept);
  REQUIRE(out.display.has_value());
  char buf[256];
  vtr::json::writer writer{vtr::json::buffer_sink{buf}};
  vtr::json::write(writer, *out.display);
  REQUIRE(writer.complete());
  CHECK_EQ(std::string(writer.out().view()),
           R"({"frames":4,"still":9,"frame_ns_max":7000000,"frame_ns_mean":2500000})");
}

TEST_CASE("hello-web twin: /metrics counts a route that throws as a 5xx answer") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/fail").code, 500);
  CHECK_EQ(t.request("/fail/plain").code, 500);
  CHECK_EQ(t.request("/items/2").code, 200);
  const auto doc = t.request("/metrics");
  CHECK(doc.body.find(R"("requests":{"http1":{"1xx":0,"2xx":1,"3xx":0,"4xx":0,"5xx":2,)"
                      R"("bad_requests":0},)") != std::string::npos);
}

TEST_CASE("hello-web twin: the request counter files each version and status class in its "
          "own cell") {
  vtr::web_host::request_counter<void> counter(nullptr);
  vtr::http::request_head head;
  const vtr::io::ipv6_address peer{};
  vtr::web_host::request_counter<void>::op_type op = counter.request_started(head, peer);
  const auto answer = [&](std::uint8_t version, std::uint16_t status) {
    head.version_major = version;
    counter.request(op, head, peer, status);
  };
  answer(1, 101);
  answer(1, 204);
  answer(1, 304);
  answer(1, 499);
  answer(1, 599);
  answer(2, 100);
  answer(2, 200);
  answer(2, 301);
  answer(3, 201); // HTTP/3's row
  answer(4, 503); // a later version counts as HTTP/3's
  answer(2, 404);
  answer(1, 99);  // under 100: 1xx
  answer(1, 600); // over 599: 5xx
  head.version_major = 2;
  counter.request_failed(op, head, peer);
  vtr::web::server_metrics out;
  vtr::web_host::fill_requests(out, counter.counts(), vtr::http::server_stats{});
  REQUIRE(out.requests.has_value());
  const auto& one = out.requests->http1;
  const auto& two = out.requests->http2;
  CHECK_EQ(one.c1xx, 2u);
  CHECK_EQ(one.c2xx, 1u);
  CHECK_EQ(one.c3xx, 1u);
  CHECK_EQ(one.c4xx, 1u);
  CHECK_EQ(one.c5xx, 2u);
  CHECK_EQ(two.c1xx, 1u);
  CHECK_EQ(two.c2xx, 1u);
  CHECK_EQ(two.c3xx, 1u);
  CHECK_EQ(two.c4xx, 1u);
  CHECK_EQ(two.c5xx, 1u);
  const auto& three = out.requests->http3;
  CHECK_EQ(three.c1xx, 0u);
  CHECK_EQ(three.c2xx, 1u);
  CHECK_EQ(three.c3xx, 0u);
  CHECK_EQ(three.c4xx, 0u);
  CHECK_EQ(three.c5xx, 1u);
}

TEST_CASE("hello-web twin: the requests the servers refused themselves are filed by version, "
          "and those before a version as unknown") {
  vtr::web_host::request_counter<void> counter(nullptr);
  vtr::http::server_stats server{};
  server.bad_requests = 7;
  server.rejected_connections = 3;
  server.frame_refusals = 11; // a refusal of memory, not of the request: in no row
  vtr::http2::server_stats h2{};
  h2.too_large = 2;
  h2.protocol.stream_errors = 5;
  h2.rejected_connections = 13; // the HTTP/2 server's own accept loop, which web-host never runs
  vtr::web::server_metrics with_h2;
  vtr::web_host::fill_requests(with_h2, counter.counts(), server, &h2);
  REQUIRE(with_h2.requests.has_value());
  CHECK_EQ(with_h2.requests->http1.bad_requests, 7u);
  CHECK_EQ(with_h2.requests->http2.bad_requests, 7u); // 431s and stream errors
  CHECK_EQ(with_h2.requests->unknown.refused, 3u);
  // Without web::h2 (no HTTP/2 server), HTTP/2's row refuses nothing.
  vtr::web::server_metrics without;
  vtr::web_host::fill_requests(without, counter.counts(), server);
  REQUIRE(without.requests.has_value());
  CHECK_EQ(without.requests->http1.bad_requests, 7u);
  CHECK_EQ(without.requests->http2.bad_requests, 0u);
  CHECK_EQ(without.requests->unknown.refused, 3u);
}

TEST_CASE("hello-web twin: /metrics' uptime counts the host's time since the server started") {
  twin t;
  REQUIRE(t.started == 0);
  // Each reading is taken while its request is served: between the client's start and end.
  const auto seconds_now = [&] { return static_cast<double>(t.sim.ex.now().ns) / 1e9; };
  const double before_first = seconds_now();
  const double first = member(t.request("/metrics").body, "uptime_s");
  const double after_first = seconds_now();
  (void)t.sim.run_until([] { return false; }, seconds(90));
  const double before_later = seconds_now();
  const double later = member(t.request("/metrics").body, "uptime_s");
  const double after_later = seconds_now();
  CHECK(first > 0);
  CHECK(first < 30);
  CHECK(later - first >= before_later - after_first);
  CHECK(later - first <= after_later - before_first);
  CHECK(before_later - after_first > 0);
}

TEST_CASE("hello-web twin: the metrics panel's script is served as JavaScript and the page "
          "loads it") {
  twin t;
  REQUIRE(t.started == 0);
  const auto js = t.request("/metrics.js");
  CHECK_EQ(js.code, 200);
  CHECK_EQ(js.field("Content-Type"), "text/javascript; charset=utf-8");
  CHECK_EQ(js.body, hello_web::metrics_js);
  CHECK(hello_web::metrics_js.find("get('/metrics')") != std::string_view::npos);
  CHECK(hello_web::dashboard.find(R"(<script src="/metrics.js">)") != std::string_view::npos);
}

TEST_CASE("hello-web twin: the log panel's script is served as JavaScript and the page "
          "loads it") {
  twin t;
  REQUIRE(t.started == 0);
  const auto js = t.request("/log.js");
  CHECK_EQ(js.code, 200);
  CHECK_EQ(js.field("Content-Type"), "text/javascript; charset=utf-8");
  CHECK_EQ(js.body, hello_web::log_js);
  // The stream asked for with the page's tag, which the page's first script defines.
  CHECK(hello_web::log_js.find("new EventSource('/log?you='+you)") != std::string_view::npos);
  const std::size_t tag = hello_web::dashboard.find("<script>const you=");
  const std::size_t script = hello_web::dashboard.find(R"(<script src="/log.js">)");
  REQUIRE(tag != std::string_view::npos);
  REQUIRE(script != std::string_view::npos);
  CHECK(tag < script);
  CHECK(hello_web::dashboard.find(R"(<pre id="l")") != std::string_view::npos);
}

TEST_CASE("hello-web twin: the operations panel's script is served as JavaScript and the "
          "page loads it after the log panel's") {
  twin t;
  REQUIRE(t.started == 0);
  const auto js = t.request("/waterfall.js");
  CHECK_EQ(js.code, 200);
  CHECK_EQ(js.field("Content-Type"), "text/javascript; charset=utf-8");
  CHECK_EQ(js.body, hello_web::waterfall_js);
  // It listens on the log panel's feed, so it loads after log.js.
  CHECK(hello_web::waterfall_js.find("feed.addEventListener") != std::string_view::npos);
  const std::size_t log = hello_web::dashboard.find(R"(<script src="/log.js">)");
  const std::size_t ops = hello_web::dashboard.find(R"(<script src="/waterfall.js">)");
  REQUIRE(log != std::string_view::npos);
  REQUIRE(ops != std::string_view::npos);
  CHECK(log < ops);
  CHECK(hello_web::dashboard.find(R"(<canvas id="wc")") != std::string_view::npos);
}

TEST_CASE("hello-web twin: a page's tag in the query is answered as the path alone, with the "
          "same header fields") {
  twin t;
  REQUIRE(t.started == 0);
  const auto plain = t.request("/zones.js");
  const auto tagged = t.request("/zones.js?you=q3t0z7a");
  CHECK_EQ(tagged.code, 200);
  CHECK_EQ(tagged.body, plain.body);
  // The head without its Date (the time of each answer): the same fields, none added.
  const auto undated = [](std::string head) {
    const std::size_t date = head.find("\r\nDate:");
    if (date != std::string::npos)
      head.erase(date, head.find("\r\n", date + 2) - date);
    return head;
  };
  CHECK_EQ(undated(tagged.head), undated(plain.head));
}

TEST_CASE("hello-web twin: the operations panel's zones script is served as JavaScript and "
          "the page loads it before the script that draws with it") {
  twin t;
  REQUIRE(t.started == 0);
  const auto js = t.request("/zones.js");
  CHECK_EQ(js.code, 200);
  CHECK_EQ(js.field("Content-Type"), "text/javascript; charset=utf-8");
  CHECK_EQ(js.body, hello_web::zones_js);
  // waterfall.js calls its wfZones as soon as it loads, so it comes first.
  CHECK(hello_web::zones_js.find("function wfZones(") != std::string_view::npos);
  CHECK(hello_web::waterfall_js.find("function wfZones(") == std::string_view::npos);
  const std::size_t zones = hello_web::dashboard.find(R"(<script src="/zones.js">)");
  const std::size_t ops = hello_web::dashboard.find(R"(<script src="/waterfall.js">)");
  REQUIRE(zones != std::string_view::npos);
  REQUIRE(ops != std::string_view::npos);
  CHECK(zones < ops);
}

namespace {
// The busy share's clock, which the stand-in idle source moves as it sleeps.
struct stepped_clock {
  instant at{};
  instant now() noexcept { return at; }
};
stepped_clock busy_clock;
// An idle source whose wait takes `sleep_ms` of busy_clock.
struct sleeping_idle {
  std::int64_t sleep_ms = 0;
  bool poll() noexcept { return false; }
  void wait(instant /*deadline*/) noexcept {
    busy_clock.at = busy_clock.at + milliseconds(sleep_ms);
  }
};
} // namespace

TEST_CASE("hello-web twin: the display's busy share is the time outside the run loop's idle "
          "waits, rounded, unknown until a timed loop runs") {
  vtr::web_host::busy_meter meter;
  vtr::web_host::busy_share share;
  CHECK(!share.read(meter, busy_clock.at)); // no timed loop: unknown, never 0
  vtr::web_host::timed_idle<sleeping_idle> idle({.sleep_ms = 150}, meter, clock_ref(busy_clock));
  CHECK(meter.started);
  // The first reading of a started meter has nothing before it: the one without a loop
  // was no baseline, though a second has passed since.
  busy_clock.at = busy_clock.at + seconds(1);
  CHECK(!share.read(meter, busy_clock.at));
  // A second: two waits of 150 ms, the rest busy.
  busy_clock.at = busy_clock.at + milliseconds(700);
  idle.wait(busy_clock.at);
  idle.wait(busy_clock.at);
  CHECK_EQ(meter.idle_ns, 300'000'000u);
  auto busy = share.read(meter, busy_clock.at);
  REQUIRE(busy.has_value());
  CHECK_EQ(int(*busy), 70);
  // 5 ms busy of a second rounds to 1%; 4 ms, to 0%.
  vtr::web_host::timed_idle<sleeping_idle> rest({.sleep_ms = 995}, meter, clock_ref(busy_clock));
  busy_clock.at = busy_clock.at + milliseconds(5);
  rest.wait(busy_clock.at);
  busy = share.read(meter, busy_clock.at);
  REQUIRE(busy.has_value());
  CHECK_EQ(int(*busy), 1);
  vtr::web_host::timed_idle<sleeping_idle> more({.sleep_ms = 996}, meter, clock_ref(busy_clock));
  busy_clock.at = busy_clock.at + milliseconds(4);
  more.wait(busy_clock.at);
  busy = share.read(meter, busy_clock.at);
  REQUIRE(busy.has_value());
  CHECK_EQ(int(*busy), 0);
  // Idle longer than the reading's span (two clocks a little apart): 0%, not a wrap (which
  // would read 35 here).
  vtr::web_host::timed_idle<sleeping_idle> over({.sleep_ms = 1100}, meter, clock_ref(busy_clock));
  over.wait(busy_clock.at);
  busy = share.read(meter, busy_clock.at - milliseconds(70));
  REQUIRE(busy.has_value());
  CHECK_EQ(int(*busy), 0);
  // No time since the last reading: unknown.
  CHECK(!share.read(meter, busy_clock.at - milliseconds(70)));
}

namespace {

// The object of the pool named `name` in `body`'s memory gauges (from its `{"name":` to
// its `}`), or empty when there is none.
std::string pool_of(const std::string& body, const std::string& name) {
  const auto at = body.find("{\"name\":\"" + name + "\",");
  if (at == std::string::npos)
    return {};
  return body.substr(at, body.find('}', at) - at + 1);
}

// The memory object of `body` (from `"memory":` on), or empty.
std::string memory_of(const std::string& body) {
  const auto at = body.find("\"memory\":");
  return at == std::string::npos ? std::string{} : body.substr(at);
}

// A GET / on its own connection from `client`, its head's last line sent `gap` after the
// rest, so the connection holds its buffer that long; `code` its status once read.
vtr::task<void> held_get(vtr::net::stack& client, vtr::exec::executor& ex, vtr::buffer_pool& pool,
                         duration gap, int* code) {
  vtr::net::legacy::tcp_stream_source streams(vtr::net::tcp_stream_source{&client});
  auto s = co_await streams.connect({vtr::net::testing::addr(2), 80}, {});
  if (!s)
    co_return;
  const std::string_view first = "GET / HTTP/1.1\r\nHost: hello\r\n";
  const std::string_view rest = "Connection: close\r\n\r\n";
  for (const std::string_view part : {first, rest}) {
    if (part == rest)
      co_await vtr::io::pause_until(ex, ex.now() + gap, {});
    vtr::lease out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(part.size())).data(), part.data(),
                part.size());
    if (!(co_await vtr::io::write_all(*s, std::move(out), {}, vtr::io::write_option::flush)).status)
      co_return;
  }
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  if (text.starts_with("HTTP/1.1 "))
    *code = std::stoi(text.substr(9, 3));
}

// Sends `text` as is on a new connection from host 3 and reads the answer to its end.
vtr::task<void> raw_exchange(vtr::net::stack& client, vtr::buffer_pool& pool, std::string_view text,
                             std::string* reply) {
  vtr::net::legacy::tcp_stream_source streams(vtr::net::tcp_stream_source{&client});
  auto s = co_await streams.connect({vtr::net::testing::addr(2), 80}, {});
  if (!s)
    co_return;
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  if (!(co_await vtr::io::write_all(*s, std::move(out), {}, vtr::io::write_option::flush)).status)
    co_return;
  co_await hello_twin::read_all(*s, pool, reply);
}

} // namespace

TEST_CASE("hello-web twin: a request the parser refuses counts in HTTP/1.1's bad_requests") {
  twin t;
  REQUIRE(t.started == 0);
  const std::string before = t.request("/metrics").body;
  CHECK(has(before, R"("requests":\{"http1":\{[^{}]*"bad_requests":0\},)"));
  std::string reply;
  // A field line without a colon (RFC 9112 5): the parser's refusal, answered 400.
  REQUIRE(t.sim.run(raw_exchange(t.sim.hosts[2]->net, t.client_pool,
                                 "GET / HTTP/1.1\r\nHost: hello\r\nno colon here\r\n\r\n", &reply),
                    seconds(10)));
  CHECK(reply.starts_with("HTTP/1.1 400 "));
  const std::string after = t.request("/metrics").body;
  CHECK(has(after, R"("requests":\{"http1":\{[^{}]*"bad_requests":1\},"http2":\{[^{}]*)"
                   R"("bad_requests":0\},"http3":\{[^{}]*"bad_requests":0\},)"
                   R"("unknown":\{"refused":0\}\},)"));
  CHECK_EQ(member(after, "bad_requests"), 1.0); // the http object's total, the same refusal
}

TEST_CASE("hello-web twin: /metrics' memory object gives the page heap, the default pool, "
          "each of the host's pools and the request arenas") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/").code, 200);
  const auto doc = t.request("/metrics");
  CHECK_EQ(doc.code, 200);
  const std::string memory = memory_of(doc.body);
  // The page heap's gauge where the build's pages are the system page heap's; none under
  // the sanitizers' ::operator new.
#if !VTR_ALLOC_PAGES_FROM_NEW && VTR_ALLOC_PAGE_CHUNK_BYTES > 0
  CHECK(has(memory, R"(^"memory":\{"page_heap":\{"page_bytes":4096,"taken":[1-9]\d*,)"
                    R"("held":[1-9]\d*,"free":\d+\},"default_pool":)"));
  CHECK(member(memory, "taken") >= member(memory, "held") + member(memory, "free"));
#else
  CHECK(has(memory, R"(^"memory":\{"default_pool":)"));
#endif
  // The bundle's two pools, then each part's in the options' order (NTP's resolver and
  // client, mDNS, DHCPv6); the request arenas over pages of the twin's size.
  CHECK(has(memory, R"("default_pool":\{"chunks":[1-9]\d*,"given_back":\d+\},"pools":\[)"
                    R"(\{"name":"conn","buffer_bytes":16384,"buffers":[1-9]\d*,"leased":\d+,)"
                    R"("bytes":\d+,"failures":0\},)"
                    R"(\{"name":"resp","buffer_bytes":4096,"buffers":\d+,"leased":\d+,)"
                    R"("bytes":\d+,"failures":0\},)"
                    R"(\{"name":"ntp dns","buffer_bytes":2048,"buffers":4,"leased":\d+,)"
                    R"("bytes":8192,"failures":0\},)"
                    R"(\{"name":"ntp","buffer_bytes":128,"buffers":\d+,"leased":\d+,)"
                    R"("bytes":\d+,"failures":0\},)"
                    R"(\{"name":"mdns","buffer_bytes":2048,"buffers":[1-9]\d*,"leased":\d+,)"
                    R"("bytes":\d+,"failures":0\},)"
                    R"(\{"name":"dhcp6","buffer_bytes":2048,"buffers":\d+,"leased":\d+,)"
                    R"("bytes":\d+,"failures":0\}\],"pools_unlisted":0,)"
                    R"("arenas":\{"page_bytes":4096,"pages":\d+,"runs":\d+,)"
                    R"("spare":(true|false),"refusals":0,"peak_used":[1-9]\d*,)"
                    R"("peak_held":[1-9]\d*\}\}\}$)"));
  // A growing pool's bytes are its buffers' strides (2048, 16384 and 4096 are their own).
  const std::string mdns = pool_of(memory, "mdns");
  CHECK_EQ(member(mdns, "bytes"), member(mdns, "buffers") * 2048);
  const std::string conn = pool_of(memory, "conn");
  CHECK_EQ(member(conn, "bytes"), member(conn, "buffers") * 16384);
  const std::string resp = pool_of(memory, "resp");
  CHECK_EQ(member(resp, "bytes"), member(resp, "buffers") * 4096);
  // This request's connection holds its input buffer while it is answered.
  CHECK(member(pool_of(memory, "conn"), "leased") >= 1);
  CHECK(member(memory, "peak_held") >= member(memory, "peak_used"));
}

TEST_CASE("hello-web twin: /metrics' memory gauges follow the connections a load holds") {
  twin t;
  REQUIRE(t.started == 0);
  const double idle = member(pool_of(memory_of(t.request("/metrics").body), "conn"), "leased");
  CHECK_EQ(idle, 1.0); // the /metrics request's own connection
  // Five connections, each holding its input buffer for 2 s mid-request.
  int held[5] = {};
  for (int& code : held)
    t.sim.ex.spawn(held_get(t.sim.hosts[2]->net, t.sim.ex, t.client_pool, seconds(2), &code));
  REQUIRE(t.sim.run_until([&] { return t.env.server->active == 5; }, seconds(1)));
  const std::string loaded = memory_of(t.request("/metrics").body);
  CHECK_EQ(member(pool_of(loaded, "conn"), "leased"), 6.0);
  REQUIRE(t.sim.run_until(
      [&] {
        for (const int code : held)
          if (code == 0)
            return false;
        return true;
      },
      seconds(10)));
  for (const int code : held)
    CHECK_EQ(code, 200);
  const std::string after = memory_of(t.request("/metrics").body);
  CHECK_EQ(member(pool_of(after, "conn"), "leased"), 1.0);
  // The requests' arenas went back: none but this request's holds a page or a run.
  CHECK(member(after, "pages") <= 1);
  CHECK_EQ(member(after, "runs"), 0.0);
}

TEST_CASE("hello-web twin: the pool registry lists more pools than its first page holds, in "
          "order") {
  vtr::fixed_buffer_pool<64, 1> pool;
  vtr::web_host::pool_registry registry;
  constexpr std::size_t listed = 100;
  // Past the first page's entries, so the registry grows once at least.
  REQUIRE(listed > vtr::alloc::page_bytes / sizeof(vtr::web_host::pool_gauge));
  static const std::string names[] = {"first", "middle", "last"};
  for (std::size_t i = 0; i < listed; ++i)
    registry.add(i == 0 ? names[0] : (i + 1 == listed ? names[2] : names[1]), pool);
  const auto lease = pool.try_acquire();
  const auto gauges = registry.read();
  REQUIRE(gauges.size() == listed);
  CHECK_EQ(registry.unlisted(), 0u);
  CHECK_EQ(gauges.front().name, "first");
  CHECK_EQ(gauges.back().name, "last");
  CHECK_EQ(gauges[listed / 2].name, "middle");
  CHECK_EQ(gauges.back().buffers, 1u);
  CHECK_EQ(gauges.back().leased, 1u);
  CHECK_EQ(gauges.back().buffer_bytes, 64u);
  CHECK_EQ(gauges.back().bytes, 64u);
  CHECK_EQ(gauges.front().leased, 1u); // read refreshed every entry, the first included
}

// A page source for the registry that grants `grants` allocations, then refuses, from
// alloc::pages; it counts what is out so a test sees every run given back.
struct rationed_pages {
  static inline int grants = 0;
  static inline std::size_t bytes_out = 0;
  static void* allocate(std::size_t bytes) noexcept {
    if (grants == 0)
      return nullptr;
    --grants;
    void* run = vtr::alloc::pages::allocate(bytes);
    if (run != nullptr)
      bytes_out += bytes;
    return run;
  }
  static void deallocate(void* run, std::size_t bytes) noexcept {
    if (run == nullptr)
      return;
    bytes_out -= bytes;
    vtr::alloc::pages::deallocate(run, bytes);
  }
};

TEST_CASE("hello-web twin: a join the page source refuses leaves the pool out, counts it in "
          "pools_unlisted and keeps the pools listed") {
  vtr::fixed_buffer_pool<64, 1> pool;
  constexpr std::size_t first_page = vtr::alloc::page_bytes / sizeof(vtr::web_host::pool_gauge);
  rationed_pages::bytes_out = 0;
  {
    vtr::web_host::basic_pool_registry<rationed_pages> registry;
    rationed_pages::grants = 0; // the first page refused
    registry.add("refused", pool);
    CHECK(registry.read().empty());
    CHECK_EQ(registry.unlisted(), 1u);
    rationed_pages::grants = 1; // the first page granted, the doubling refused
    for (std::size_t i = 0; i < first_page + 2; ++i)
      registry.add(i == 0 ? "first" : "later", pool);
    const auto gauges = registry.read();
    REQUIRE(gauges.size() == first_page);
    CHECK_EQ(gauges.front().name, "first");
    CHECK_EQ(gauges.back().name, "later");
    CHECK_EQ(gauges.back().buffer_bytes, 64u);
    CHECK_EQ(registry.unlisted(), 3u); // the first add and the two past the page
    vtr::alloc::arena_memory arenas{.page_bytes = 8192};
    vtr::web::server_metrics out;
    registry.fill_memory(out, arenas);
    REQUIRE(out.memory.has_value());
    CHECK_EQ(out.memory->pools.size(), first_page);
    CHECK_EQ(out.memory->pools_unlisted, 3u);
    rationed_pages::grants = 1; // room again: the next join doubles and lists
    registry.add("after", pool);
    REQUIRE(registry.read().size() == first_page + 1);
    CHECK_EQ(registry.read().back().name, "after");
    CHECK_EQ(registry.read().front().name, "first"); // the copy kept the old entries
    CHECK_EQ(registry.unlisted(), 3u);
  }
  CHECK_EQ(rationed_pages::bytes_out, 0u); // the old room and the last went back
}

TEST_CASE("hello-web twin: the arenas' gauge is the pages and runs held now, with the "
          "memory's refusals and peaks") {
  vtr::alloc::arena_memory arenas{.page_bytes = 8192};
  arenas.stats = {.pages_taken = 9,
                  .pages_given = 4,
                  .runs_taken = 7,
                  .runs_given = 2,
                  .refusals = 3,
                  .peak_used = 100,
                  .peak_held = 200};
  const vtr::web_host::pool_registry registry;
  vtr::web::server_metrics out;
  registry.fill_memory(out, arenas);
  REQUIRE(out.memory.has_value());
  const vtr::web::arena_metrics& got = out.memory->arenas;
  CHECK_EQ(got.page_bytes, 8192u);
  CHECK_EQ(got.pages, 5u);
  CHECK_EQ(got.runs, 5u);
  CHECK(!got.spare); // no page kept
  CHECK_EQ(got.refusals, 3u);
  CHECK_EQ(got.peak_used, 100u);
  CHECK_EQ(got.peak_held, 200u);
  CHECK(out.memory->pools.empty());
  CHECK_EQ(out.memory->pools_unlisted, 0u);
}

TEST_CASE("hello-web twin: a pool's gauge counts its buffers' bytes as their strides") {
  vtr::fixed_buffer_pool<100, 3> pool; // each buffer's stride rounded up to the alignment
  REQUIRE(100 % vtr::buffer_pool::alignment != 0);
  vtr::web_host::pool_registry registry;
  registry.add("odd", pool);
  const auto gauges = registry.read();
  REQUIRE(gauges.size() == 1);
  CHECK_EQ(gauges[0].buffer_bytes, 100u);
  CHECK_EQ(gauges[0].buffers, 3u);
  CHECK_EQ(gauges[0].leased, 0u);
  CHECK_EQ(gauges[0].bytes, 3u * 128u);
}

TEST_CASE("hello-web twin: a host view with no hooks set answers 404 for /metrics and "
          "/stability") {
  // What a host without web::metrics or web::stability gives the handlers.
  vtr::web::host_view view;
  vtr::web::server_metrics counters;
  counters.uptime_s = 7;
  CHECK(!view.metrics(counters));
  CHECK_EQ(counters.uptime_s, 7.0);
  vtr::web::clock_stability record;
  CHECK(!view.stability(record));
  CHECK(!vtr::web::metrics_json(view).has_value());
  CHECK(!vtr::web::stability_json(view).has_value());
}
