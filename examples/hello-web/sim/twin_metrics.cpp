// hello-web's twin: /metrics (decision 0116 amendment A1), the host's counters as JSON
// through the host view the simulated host binds for web::metrics, and the dashboard's
// panel script at /metrics.js. The fixture is twin.hpp's.
#include <cstdint>
#include <cstdio>
#include <hello_web/dashboard.hpp>
#include <hello_web/metrics_js.hpp>
#include <string>
#include <string_view>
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
                      R"("tls":\{"handshakes":0,"failures":0,"slot_refusals":0\},)"
                      R"("ip":\{"rx_frames":\d+,"tx_frames":\d+,"rx_dropped":\d+,)"
                      R"("tx_dropped":\d+,"bad_ip":0,"fragments_dropped":0,"icmp_echo":0\},)"
                      R"("tcp":\{"segments_in":\d+,"segments_out":\d+,"retransmissions":\d+,)"
                      R"("resets_sent":\d+,"closed":\d+,"timed_out":0,"reset_by_peer":\d+,)"
                      R"("syn_dropped":0\}\}$)"));
  // The two requests before, and this one, which is being answered.
  CHECK(member(doc.body, "connections") >= 3);
  CHECK(member(doc.body, "requests") >= 3);
  CHECK(member(doc.body, "active") >= 1);
  CHECK(member(doc.body, "rx_frames") > 0);
  CHECK(member(doc.body, "tx_frames") > 0);
  CHECK(member(doc.body, "segments_in") > 0);
  CHECK(member(doc.body, "segments_out") > 0);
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
