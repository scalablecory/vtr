// hello-web's twin under a connection limit (decision 0113 item 15): hello.cpp on the
// simulated web host with a small limit passed (environment::connections, as the Linux
// host's flags replace an option), so a client can fill it: the connections past it are
// answered 503 and closed, and served again once one ends. Then the limit's arithmetic the
// hosts share: web::connection_limit among the options or the default, the native stack's
// limits for it, and the memory the UEFI host reports at boot. Host 2 serves the
// application, 4 is the client.
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/test_services.hpp>
#include <vtr/web_host/limits_report.hpp>

#include "ipv6_link.hpp"
#include "read_all.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

// A GET / on its own connection: its head sent in two parts `gap` apart, so the connection
// is held that long, then read to its end. `code`: the status, 0 when nothing answered.
task<void> slow_get(net::stack& client, exec::executor& ex, buffer_pool& pool, duration gap,
                    int* code) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  const std::string_view first = "GET / HTTP/1.1\r\nHost: hello\r\n";
  const std::string_view rest = "Connection: close\r\n\r\n";
  for (const std::string_view part : {first, rest}) {
    if (part == rest && gap > duration{})
      co_await io::pause_until(ex, ex.now() + gap, {});
    vtr::lease out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(part.size())).data(), part.data(),
                part.size());
    if (!(co_await io::write_all(*s, std::move(out), {}, io::write_option::flush)).status)
      co_return;
  }
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  if (text.starts_with("HTTP/1.1 "))
    *code = std::stoi(text.substr(9, 3));
  if (*code == 503 && text.find("\r\nRetry-After: 1\r\n") == std::string::npos)
    *code = -503; // a 503 without Retry-After
}

// GET `path` on its own connection, the whole answer (head and body) into `text`.
task<void> get_text(net::stack& client, buffer_pool& pool, std::string_view path,
                    std::string* text) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  const std::string request =
      "GET " + std::string(path) + " HTTP/1.1\r\nHost: hello\r\nConnection: close\r\n\r\n";
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(out), {}, io::write_option::flush)).status)
    co_return;
  co_await hello_twin::read_all(*s, pool, text);
}

struct twin {
  // `connections`: the limit the twin passes (0: the application's, the default).
  explicit twin(unsigned connections) : env(random::key{1, 2}), sim(1, sim::link_config{}) {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    sim.add_host(4);
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    env.connections = connections;
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }

  // The pools and the environment (which owns the application's) before the network.
  fixed_buffer_pool<4096, 16> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim; // IPv6 on every host (hello.cpp passes web::ipv6), no router
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web limits twin: under a limit of 4 a fourth plain connection is answered 503 "
          "with Retry-After and closed, and served once one ends") {
  twin t(4);
  REQUIRE(t.started == 0);
  REQUIRE(t.env.https_budget != nullptr);
  // hello.cpp serves HTTPS too: a quarter of the limit is kept for its port.
  CHECK_EQ(t.env.https_budget->total, 4u);
  CHECK_EQ(t.env.https_budget->reserve, 1u);
  net::stack& client = t.sim.hosts[3]->net;
  int held[3] = {};
  for (int& code : held)
    t.sim.ex.spawn(slow_get(client, t.sim.ex, t.client_pool, seconds(2), &code));
  REQUIRE(t.sim.run_until([&] { return t.env.https_budget->active[0] == 3; }, seconds(1)));
  int over = 0;
  REQUIRE(t.sim.run(slow_get(client, t.sim.ex, t.client_pool, {}, &over), seconds(1)));
  CHECK_EQ(over, 503);
  CHECK_EQ(t.env.https_budget->refused[0], 1u);
  CHECK_EQ(t.env.https_budget->active[0], 3u); // the three held, still served
  REQUIRE(
      t.sim.run_until([&] { return held[0] != 0 && held[1] != 0 && held[2] != 0; }, seconds(10)));
  for (const int code : held)
    CHECK_EQ(code, 200);
  int after = 0;
  REQUIRE(t.sim.run(slow_get(client, t.sim.ex, t.client_pool, {}, &after), seconds(5)));
  CHECK_EQ(after, 200);
  CHECK_EQ(t.env.https_budget->peak[0], 3u);
  CHECK_EQ(t.env.https_budget->refused[0], 1u);
  // /metrics files the refusal under no version (decision 0116 amendment A5): it came before
  // a byte of the request was read.
  std::string metrics;
  REQUIRE(t.sim.run(get_text(client, t.client_pool, "/metrics", &metrics), seconds(5)));
  CHECK(metrics.starts_with("HTTP/1.1 200 "));
  CHECK(metrics.find(R"("unknown":{"refused":1})") != std::string::npos);
  CHECK(metrics.find(R"("refused":1,"requests":)") != std::string::npos); // http's total
}

TEST_CASE("hello-web limits twin: a connection that finds the connection pool dry is answered "
          "503 at once, counted in no_buffer, and the next is served once one ends") {
  // The simulated host's connection pool grows by pages, each connection holding a buffer
  // from its start; with its pages limited to 8 buffers' (a run of a buffer's pages each)
  // and a limit of 16, which leaves the plain port 12, the pool runs dry first.
  twin t(16);
  REQUIRE(t.started == 0);
  t.env.conn_pages.page_limit = 8 * (web::sim_host::conn_buffer_bytes / alloc::page_bytes);
  REQUIRE(t.env.server != nullptr);
  net::stack& client = t.sim.hosts[3]->net;
  int held[8] = {};
  for (int& code : held)
    t.sim.ex.spawn(slow_get(client, t.sim.ex, t.client_pool, seconds(2), &code));
  REQUIRE(t.sim.run_until([&] { return t.env.https_budget->active[0] == 8; }, seconds(1)));
  const auto no_buffer = t.env.server->no_buffer;
  const instant start = t.sim.ex.now();
  int over = 0;
  REQUIRE(t.sim.run(slow_get(client, t.sim.ex, t.client_pool, {}, &over), seconds(1)));
  CHECK_EQ(over, -503); // http's no-buffer 503 has no Retry-After (slow_get's -503)
  CHECK(t.sim.ex.now() - start < milliseconds(100)); // refused, not waited out
  CHECK_EQ(t.env.server->no_buffer, no_buffer + 1);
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
  int after = 0;
  REQUIRE(t.sim.run(slow_get(client, t.sim.ex, t.client_pool, {}, &after), seconds(5)));
  CHECK_EQ(after, 200);
}

TEST_CASE("hello-web limits twin: without a limit passed the host serves its default") {
  twin t(0);
  REQUIRE(t.started == 0);
  REQUIRE(t.env.https_budget != nullptr);
  CHECK_EQ(t.env.https_budget->total, web_host::default_connection_limit);
  CHECK_EQ(t.env.https_budget->reserve, web_host::listener_reserve);
}

TEST_CASE("hello-web limits twin: web::connection_limit among the options is the limit, the "
          "default without it, and 0 panics") {
  const web::connection_limit seven{7};
  const web::mdns name("vtr");
  CHECK_EQ(web_host::connection_limit_of(
               std::tuple<const web::mdns&, const web::connection_limit&>(name, seven)),
           7u);
  CHECK_EQ(web_host::connection_limit_of(std::tuple<const web::mdns&>(name)),
           web_host::default_connection_limit);
  CHECK_EQ(web_host::connection_limit_of(std::tuple<>()), web_host::default_connection_limit);
  CHECK(testing::panics([] {
    const web::connection_limit none{0};
    unsigned (*volatile limit_of)(std::tuple<const web::connection_limit&>) =
        &web_host::connection_limit_of<web::connection_limit>;
    (void)limit_of(std::tuple<const web::connection_limit&>(none));
  }));
  // Its reserve for each port: a quarter of a small limit, listener_reserve past that.
  CHECK_EQ(web_host::reserve_for(3), 0u);
  CHECK_EQ(web_host::reserve_for(4), 1u);
  CHECK_EQ(web_host::reserve_for(web_host::default_connection_limit), web_host::listener_reserve);
  CHECK_EQ(web_host::reserve_for(1000), web_host::listener_reserve);
}

// The UEFI host sizes its stack this way (uefi_services.hpp): the limit and each option's own
// connections, its other tables its own plus each option's sockets, so they always bind.
TEST_CASE("hello-web limits twin: a native host's stack holds the limit and each option's "
          "connections and sockets") {
  const net::stack_limits base{.connections = 32, .listeners = 4, .udp_sockets = 4};
  const auto sized = web_host::stack_limits_for<web::mdns, web::test_services>(base, 100);
  constexpr auto needs = web_host::needs_of<web::mdns, web::test_services>;
  CHECK_EQ(sized.connections, 100u + needs.connections);
  CHECK_EQ(sized.listeners, base.listeners + needs.listeners);
  CHECK_EQ(sized.udp_sockets, base.udp_sockets + needs.udp_sockets);
  CHECK_EQ(sized.arp_pending, base.arp_pending);
  const auto alone = web_host::stack_limits_for<web::connection_limit>(base, 5);
  CHECK_EQ(alone.connections, 5u);
  CHECK_EQ(alone.listeners, base.listeners);
}

TEST_CASE("hello-web limits twin: the memory a host's limits imply at worst is each table's, "
          "and it is flagged past the RAM present") {
  constexpr net::stack_protocols v4{};
  const web_host::memory_inputs in{.stack = {.connections = 48},
                                   .connections = 32,
                                   .head_bytes = 8192,
                                   .tcp_rx = 131072,
                                   .tcp_tx = 16384,
                                   .input_buffer = 16384,
                                   .response_buffer = 4096,
                                   .body_bytes = web_host::pulled_body_bytes(65536),
                                   .tls_connections = 24,
                                   .tls_slot = 30000,
                                   .present = 256u << 20};
  const web_host::limits_report r = web_host::report_limits<v4>(in);
  CHECK_EQ(r.connections, 32u);
  CHECK_EQ(r.tcp_connections, 48u);
  CHECK_EQ(r.head_bytes, 8192u);
  CHECK_EQ(r.tables, net::stack::bytes_at_limit<v4>(in.stack));
  CHECK_EQ(r.tcp_buffers, 48u * (131072u + 16384u));
  CHECK_EQ(r.http, 32u * (16384u + 4096u + 8192u));
  CHECK_EQ(r.bodies, 32u * 4u * 65536u);
  CHECK_EQ(r.tls, 24u * 30000u);
  CHECK_EQ(r.total(), r.tables + r.tcp_buffers + r.http + r.bodies + r.tls);
  CHECK(!r.overcommitted());
  // A page source that holds each run in whole pages.
  std::size_t (*pages)(std::size_t) = [](std::size_t bytes) -> std::size_t {
    return (bytes + 4095) / 4096 * 4096;
  };
  CHECK_EQ(web_host::report_limits<v4>(in, pages).tables,
           net::stack::bytes_at_limit<v4>(in.stack, pages));
  web_host::memory_inputs big = in;
  big.stack.connections = 100000;
  big.connections = 100000;
  const web_host::limits_report over = web_host::report_limits<v4>(big);
  CHECK(over.total() > over.present);
  CHECK(over.overcommitted());
  big.present = 0; // unknown: never flagged
  CHECK(!web_host::report_limits<v4>(big).overcommitted());
}
