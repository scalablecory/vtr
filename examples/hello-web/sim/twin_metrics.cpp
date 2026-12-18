// hello-web's twin: /metrics (decision 0116 amendment A1), the host's counters as JSON
// through the host view the simulated host binds for web::metrics, and the dashboard's
// panel script at /metrics.js, and the log panel's at /log.js (amendment A2). The fixture is
// twin.hpp's.
#include <cstdint>
#include <cstdio>
#include <hello_web/dashboard.hpp>
#include <hello_web/log_js.hpp>
#include <hello_web/metrics_js.hpp>
#include <string>
#include <string_view>
#include <vtr/json/bind.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/metrics.hpp>
#include <vtr/web/stability.hpp>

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
                      R"("requests":\{"http1":\{"1xx":0,"2xx":1,"3xx":0,"4xx":1,"5xx":0\},)"
                      R"("http2":\{"1xx":0,"2xx":0,"3xx":0,"4xx":0,"5xx":0\}\},)"
                      R"("tls":\{"handshakes":0,"failures":0,"slot_refusals":0\},)"
                      R"("ip":\{"rx_frames":\d+,"tx_frames":\d+,"rx_dropped":\d+,)"
                      R"("tx_dropped":\d+,"bad_ip":0,"fragments_dropped":0,"icmp_echo":0\},)"
                      R"("tcp":\{"segments_in":\d+,"segments_out":\d+,"retransmissions":\d+,)"
                      R"("resets_sent":\d+,"closed":\d+,"timed_out":0,"reset_by_peer":\d+,)"
                      R"("syn_dropped":0\},)"
                      R"("mdns":\{"queries":\d+,"answered_multicast":\d+,)"
                      R"("answered_unicast":\d+,"probes":\d+,"announcements":\d+,)"
                      R"("conflicts":0,"malformed":0,"rate_limited":\d+,"send_failures":0\}\}$)"));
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

TEST_CASE("hello-web twin: /metrics counts a route that throws as a 5xx answer") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/fail").code, 500);
  CHECK_EQ(t.request("/fail/plain").code, 500);
  CHECK_EQ(t.request("/items/2").code, 200);
  const auto doc = t.request("/metrics");
  CHECK(doc.body.find(R"("requests":{"http1":{"1xx":0,"2xx":1,"3xx":0,"4xx":0,"5xx":2},)") !=
        std::string::npos);
}

TEST_CASE("hello-web twin: the request counter files each version and status class in its "
          "own cell") {
  vtr::web_host::request_counter<void> counter(nullptr);
  vtr::http::request_head head;
  const vtr::io::ipv6_address peer{};
  const auto answer = [&](std::uint8_t version, std::uint16_t status) {
    head.version_major = version;
    counter.request(head, peer, status, {});
  };
  answer(1, 101);
  answer(1, 204);
  answer(1, 304);
  answer(1, 499);
  answer(1, 599);
  answer(2, 100);
  answer(2, 200);
  answer(3, 301); // a later version counts as HTTP/2's row
  answer(2, 404);
  answer(1, 99);  // under 100: 1xx
  answer(1, 600); // over 599: 5xx
  head.version_major = 2;
  counter.request_failed(head, peer, {});
  vtr::web::server_metrics out;
  vtr::web_host::fill_requests(out, counter.counts());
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
  CHECK(hello_web::log_js.find("new EventSource('/log')") != std::string_view::npos);
  CHECK(hello_web::dashboard.find(R"(<script src="/log.js">)") != std::string_view::npos);
  CHECK(hello_web::dashboard.find(R"(<pre id="l")") != std::string_view::npos);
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
