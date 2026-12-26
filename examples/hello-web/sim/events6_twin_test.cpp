// The fetcher with web::ipv6 on the simulated host (hello_web_events6_twin): events_app.cpp
// built with HELLO_EVENTS_IPV6, whose /fetch takes web::fetcher6. A router advertises the
// twin's prefix for SLAAC, host 1 serves DNS on a dual-stack socket and answers DHCPv6
// Information-requests with its DNS server (ipv6_link.hpp), host 2 is the application, host 3
// the upstream (upstream.test, on a dual-stack listener: a 200 with a Date and no body), host
// 4 the client. The fetcher asks AAAA as well as A and connects over the family the answer
// gives; on an IPv6-only segment it finds its DNS server through DHCPv6 alone.
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ipv6_option.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"
#include "ntp_servers.hpp"
#include "read_all.hpp"

using namespace vtr;
using namespace vtr::time;
using hello_twin::on_prefix;
using net::testing::addr;

namespace {

constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

// One upstream connection: the request read to its blank line, then a 200 with a Date and no
// body; the peer's address to `peer`. As events_twin.hpp's upstream_connection, over the
// dual-stack listener (mirrored there: change both).
task<void> upstream_connection(net::legacy::tcp6_stream s, buffer_pool& pool,
                               io::ipv6_address* peer, io::cancel_token stop) {
  *peer = s.peer_endpoint().address();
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

task<void> upstream(net::legacy::tcp6_listener& listener, buffer_pool& pool, exec::executor& ex,
                    io::ipv6_address* peer, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, peer, stop));
  }
}

// GET `path` from `to` (Connection: close), the response read to its end: the status code
// (0: no response) and the body. As twin_ipv6.cpp's get (mirrored there: change both).
task<void> get(net::stack& client, buffer_pool& pool, io::ipv6_endpoint to, std::string path,
               int* code, std::string* body) {
  net::legacy::tcp6_stream_source streams(net::tcp6_stream_source{&client});
  auto s = co_await streams.connect(to, {});
  if (!s)
    co_return;
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  if (!text.starts_with("HTTP/1.1 "))
    co_return;
  *code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  *body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

struct twin {
  // `v4`: the segment is dual-stack; otherwise IPv6-only (no DHCP lease's DNS server).
  // upstream.test's records: `a` (unspecified: none) and `aaaa` (likewise). `answers_dhcp6`
  // false: no DHCPv6 server, so the lease's server (mapped) is the resolver's only one.
  twin(bool v4, io::ipv4_address a, io::ipv6_address aaaa, bool answers_dhcp6 = true)
      : env(random::key{3, 6}), sim(3, {}), router(sim.seg) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host, v4);
    REQUIRE(sim.hosts[0]->net.add_ipv6_address(on_prefix(1)));
    REQUIRE(sim.hosts[2]->net.add_ipv6_address(on_prefix(3)));
    script.hosts[0] = {"upstream.test", a, 300, aaaa};
    dns_socket.emplace(sim.hosts[0]->net.udp6_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    if (answers_dhcp6)
      sim.ex.spawn(hello_twin::dhcp6_server(sim.hosts[0]->net, on_prefix(1), dhcp6, stop.token()));
    sim.ex.spawn(router.run(sim.ex, stop.token()));
    listener.emplace(*net::legacy::tcp6_listen(sim.hosts[2]->net, 80));
    sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, &peer, stop.token()));
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = v4 ? addr(1) : io::ipv4_address{};
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
    REQUIRE(started == 0);
    const unsigned servers6 = answers_dhcp6 ? 1 : 0;
    REQUIRE(sim.run_until(
        [&] { return env.ipv6->global() != io::ipv6_address{} && env.ipv6->dns_count == servers6; },
        seconds(30)));
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
    if (dns_socket)
      dns_socket->close();
  }
  // GET `path` from the client over the application's SLAAC address: the status and body.
  std::pair<int, std::string> request(std::string path) {
    int code = 0;
    std::string body;
    const io::ipv6_endpoint to{env.ipv6->global(), 80};
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, to, std::move(path), &code, &body),
                    seconds(120)));
    return {code, body};
  }
  // The recorded lines that start with `prefix`.
  std::vector<std::string> lines(std::string_view prefix) {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    std::vector<std::string> out;
    for (std::string& line : hello_twin::logged_lines(env.log))
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
    return out;
  }

  // The pools and the environment (which owns the application's) before the network.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> upstream_pool, client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim;
  hello_twin::ipv6_router router;
  hello_twin::dhcp6_server_stats dhcp6;
  std::optional<net::udp6_socket> dns_socket;
  std::optional<net::legacy::tcp6_listener> listener;
  dns::testing::server_script script;
  io::ipv6_address peer{}; // the upstream's last client
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web events6 twin: with web::ipv6 the fetcher asks AAAA and fetches over IPv6") {
  twin t(true, io::ipv4_address{}, on_prefix(3)); // upstream.test has an AAAA record alone
  const auto got = t.request("/fetch");
  CHECK_EQ(got.first, 200);
  CHECK_EQ(got.second, upstream_date);
  CHECK(t.peer == t.env.ipv6->global()); // from the application's SLAAC address
  CHECK_EQ(t.lines("I dns AAAA upstream.test → 2001:db8:76::3").size(), 1u);
}

TEST_CASE("hello-web events6 twin: both of a dual-stack fetch's lookups, AAAA and A, are the "
          "fetch's children") {
  twin t(true, addr(3), on_prefix(3));
  CHECK_EQ(t.request("/fetch").first, 200);
  (void)t.lines("");
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const auto find = [&](std::string_view line) -> const hello_twin::logged_op* {
    for (const hello_twin::logged_op& op : ops)
      if (op.what == vtr::log::kind::start && op.line.starts_with(line))
        return &op;
    return nullptr;
  };
  const auto* fetch = find("I http > GET upstream.test/");
  const auto* aaaa = find("I dns > AAAA upstream.test");
  const auto* a = find("I dns > A upstream.test");
  REQUIRE(fetch != nullptr);
  REQUIRE(aaaa != nullptr);
  REQUIRE(a != nullptr);
  CHECK(aaaa->id != a->id);
  CHECK_EQ(aaaa->parent, fetch->id);
  CHECK_EQ(a->parent, fetch->id);
}

TEST_CASE("hello-web events6 twin: the fetcher reaches a name with an A record alone over "
          "IPv4") {
  twin t(true, addr(3), io::ipv6_address{});
  const auto got = t.request("/fetch");
  CHECK_EQ(got.first, 200);
  CHECK_EQ(got.second, upstream_date);
  CHECK(t.peer == io::ipv6_address::mapped(addr(2)));
  CHECK_EQ(t.lines("I dns A upstream.test → 10.0.0.3").size(), 1u);
}

TEST_CASE("hello-web events6 twin: with no DHCPv6 server the fetcher asks the lease's DNS "
          "server over IPv4, mapped") {
  twin t(true, io::ipv4_address{}, on_prefix(3), false);
  const auto got = t.request("/fetch");
  CHECK_EQ(got.first, 200);
  CHECK_EQ(got.second, upstream_date);
  CHECK(t.peer == t.env.ipv6->global());
}

TEST_CASE("hello-web events6 twin: on an IPv6-only segment the fetcher asks DHCPv6's DNS "
          "server") {
  twin t(false, io::ipv4_address{}, on_prefix(3)); // no lease, so no IPv4 DNS server
  const auto got = t.request("/fetch");
  CHECK_EQ(got.first, 200);
  CHECK_EQ(got.second, upstream_date);
  CHECK(t.peer == t.env.ipv6->global());
}
