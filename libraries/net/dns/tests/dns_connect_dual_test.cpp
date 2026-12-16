// dns::connector over dual-stack streams on a simulated segment of IPv6 hosts: AAAA then A
// asked of the scripted server (an IPv4 one, at its mapped address), the addresses tried
// with the families interleaved from IPv6's first, an IPv4 address reached mapped, and how
// a connect with no address ends.
#include <cstddef>
#include <optional>
#include <span>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

constexpr net::stack_limits v6_limits = [] {
  net::stack_limits l;
  l.ipv6_addresses = 4;
  l.ipv6_neighbors = 4;
  return l;
}();

using resolver_type = dns::resolver<net::legacy::udp6_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp6_stream_source, exec::executor>;
using connection_type = dns::connection<connector_type::stream_type, io::ipv6_endpoint>;

// Host 1 serves DNS over IPv4, host 2 asks, host 3 listens on port 80 in both families
// (one dual-stack listener), host 4 has nothing on it. Each host's link-local address is
// its IPv6 one (one interface: no zone).
struct lab {
  lab() {
    for (std::uint8_t i = 1; i <= 4; ++i)
      sim.add_host(i);
    VTR_ASSERT(sim.run_until(
        [&] {
          for (auto& h : sim.hosts)
            if (h->net.ipv6_link_local().is_any())
              return false;
          return true;
        },
        seconds(10)));
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener = sim.hosts[2]->net.tcp6_listen(80);
    sockets = net::legacy::udp6_socket_source(net::udp6_socket_source{&sim.hosts[1]->net});
    streams = net::legacy::tcp6_stream_source(net::tcp6_stream_source{&sim.hosts[1]->net});
    const io::ipv6_endpoint server{io::ipv6_address::mapped(addr(1)), dns::server_port};
    resolver.set_servers(std::span(&server, 1));
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  io::ipv6_address six(std::size_t host) { return sim.hosts[host - 1]->net.ipv6_link_local(); }
  connection_type connect(const char* host, io::cancel_token token = {}) {
    connection_type out;
    REQUIRE(sim.run(run_connect(*this, host, token, &out), seconds(120)));
    return out;
  }
  static task<void> run_connect(lab& self, const char* host, io::cancel_token token,
                                connection_type* out) {
    *out = co_await self.connector.connect(host, 80, token);
  }

  net::testing::basic_sim_network<v6_limits> sim;
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  std::optional<net::udp_socket> dns_socket;
  dns::testing::server_script script;
  net::tcp6_listener listener;
  net::legacy::udp6_socket_source sockets{net::udp6_socket_source{nullptr}};
  net::legacy::tcp6_stream_source streams;
  io::cancel_source stop;
  resolver_type resolver{sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{7, 7}}};
  connector_type connector{resolver, streams, sim.ex};
};

} // namespace

TEST_CASE("dns connect dual: a name with AAAA and A records is connected to over IPv6, both "
          "asked, AAAA first") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300, t.six(3)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.stream.has_value());
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.script.queries, 2u);
  CHECK_EQ(t.resolver.stats().queries, 2u);
}

TEST_CASE("dns connect dual: a name with A records alone is connected to at the mapped "
          "address") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.script.queries, 2u);
}

TEST_CASE("dns connect dual: a name with AAAA records alone is connected to over IPv6") {
  lab t;
  t.script.hosts[0] = {"web.test", {}, 300, t.six(3)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
}

TEST_CASE("dns connect dual: an IPv6 address that refuses falls back to the IPv4 one") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300, t.six(4)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 2u);
  CHECK_EQ(t.connector.stats().attempt_failures, 1u);
}

TEST_CASE("dns connect dual: the families are interleaved, IPv6 first: AAAA, A, AAAA") {
  lab t;
  t.script.hosts[0] = {"web.test", {}, 300, t.six(4)}; // refuses
  t.script.hosts[1] = {"web.test", {}, 300, t.six(3)}; // listens
  t.script.hosts[2] = {"web.test", addr(4), 300};      // refuses
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(c.attempts, 3u);
}

TEST_CASE("dns connect dual: every address refusing is connect_failed after each was tried") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(4), 300, t.six(4)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK(!c.stream.has_value());
  CHECK_EQ(c.attempts, 2u);
}

TEST_CASE("dns connect dual: a name the server does not know is name_not_found, A not asked "
          "after AAAA's NXDOMAIN") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("nowhere.test");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK_EQ(c.attempts, 0u);
  CHECK_EQ(t.script.queries, 1u);
  CHECK_EQ(t.connector.stats().lookup_failures, 1u);
}

TEST_CASE("dns connect dual: a host name that is not valid is name_not_found without a query") {
  lab t;
  const auto c = t.connect("bad..name");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK_EQ(t.script.queries, 0u);
  CHECK_EQ(t.connector.stats().lookups, 1u);
}

TEST_CASE("dns connect dual: a server that never answers is resolver_timeout after both "
          "lookups") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_timeout);
  CHECK_EQ(t.script.queries, 4u); // two rounds of one server, for AAAA and then for A
}

TEST_CASE("dns connect dual: SERVFAIL for both lookups is resolver_failure, nothing tried") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::server_failure;
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_failure);
  CHECK_EQ(c.attempts, 0u);
}

namespace {
// Stops `src` `after` from now.
task<void> stop_after(exec::executor& ex, io::cancel_source& src, duration after) {
  (void)co_await ex.sleep_for(after);
  src.request_cancel();
}
} // namespace

TEST_CASE("dns connect dual: a stop during the AAAA lookup is canceled, A not asked") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, milliseconds(500)));
  const instant start = t.sim.ex.now();
  const auto c = t.connect("web.test", caller.token());
  CHECK(c.status == dns::connect_status::canceled);
  CHECK_EQ(t.script.queries, 1u);
  CHECK(t.sim.ex.now() - start < seconds(1));
}
