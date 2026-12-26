// The events twin's site (events_twin_test.cpp, live_log_twin_test.cpp): hello_web_events
// (tests/events_app.cpp) on the simulated web host. Host 1 serves DNS (upstream.test is
// host 3), 2 the application, 3 the upstream (a 200 with a Date and no body), 4 is the
// client; one segment, fixed seeds.
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"
#include "logged.hpp"
#include "tls_client.hpp"

namespace hello_events {

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

inline constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

// One upstream connection: the request read to its blank line, then a 200 with a Date
// field and no body; then the connection held until the client closes it. Mirrored over
// IPv6 in events6_twin_test.cpp: change both.
inline task<void> upstream_connection(net::legacy::tcp_stream s, buffer_pool& pool,
                                      io::cancel_token stop) {
  std::string seen;
  vtr::lease in = pool.try_acquire();
  while (seen.find("\r\n\r\n") == std::string::npos) {
    auto c = co_await s.read(std::move(in), stop);
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    seen.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
    in.clear();
  }
  std::string text = "HTTP/1.1 200 OK\r\nDate: ";
  text.append(upstream_date).append("\r\nContent-Length: 0\r\n\r\n");
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(out), stop, io::write_option::flush);
  (void)co_await s.read(std::move(in), stop);
}

inline task<void> upstream(net::legacy::tcp_listener& listener, buffer_pool& pool,
                           exec::executor& ex, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, stop));
  }
}

using hello_tls::get;
using hello_tls::get_secure;
using hello_tls::read_all;
using hello_tls::reply;
using hello_tls::request_of;
using authenticator = tls::x509_authenticator<hello_tls::provider::schemes>;

// Wall time in the simulation: a fixed start plus the virtual time, inside the test
// certificates' validity.
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};

// The test root, the client's one trust anchor: parsed once, alive to the program's end.
inline std::span<const x509::certificate> test_root() {
  static const x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  return anchors;
}

// The client's TLS (tls_client.hpp): the test root, the wall clock.
using client_tls = hello_tls::client_tls<authenticator, virtual_wall_clock>;

// The application booted on host 2 with the DNS server and the upstream running, torn down
// in order: every task before the pools their leases come from.
// With `acks`, the host's receive loop calls the network's input tap, which its event log
// listens to (the acknowledgments: delivery.hpp); without, the host has none, as a Linux
// host has none.
struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {}, bool acks = false)
      : env(random::key{seed, 2}), sim(seed, link) {
    if (acks)
      env.input = &sim.input_hook;
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    script.hosts[0] = {"upstream.test", addr(3), 300};
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener.emplace(*net::legacy::tcp_listen(sim.hosts[2]->net, 80));
    sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, stop.token()));
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the servers, their connections, the DNS server, the upstream) ends
    // before the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    return out;
  }
  reply request_secure(std::string path) {
    reply out;
    REQUIRE(sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side,
                               io::ipv4_endpoint{addr(2), 443}, std::move(path), &out),
                    seconds(120)));
    return out;
  }
  // What the event log recorded so far (the drain given a millisecond to run), each as
  // "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    return hello_twin::logged_lines(env.log);
  }
  // The recorded lines that start with `prefix`.
  std::vector<std::string> lines(std::string_view prefix) {
    std::vector<std::string> out;
    for (std::string& line : logged())
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
    return out;
  }

  // The pools and the environment (which owns the application's pools) before the
  // network: its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> upstream_pool, client_pool;
  web::sim_host::environment env;
  net::testing::basic_sim_network<net::stack_protocols{}, web_host::input_tap> sim;
  std::optional<client_tls> tls_side{std::in_place, sim.ex, authenticator{test_root()}};
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listener;
  dns::testing::server_script script;
  io::cancel_source stop;
  int started = -1;
};

} // namespace hello_events
