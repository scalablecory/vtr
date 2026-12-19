// IPv4-only NTP host wiring: DHCP's DNS hook without the IPv6 listed resolver.
#include <optional>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/web/ntp.hpp>

#include "ntp_servers.hpp"

namespace {
using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

std::string_view greeting() { return "ready"; }
using api = web::routes<web::get<"/", greeting>>;

// Two independent DNS servers let the test distinguish following a lease from keeping
// the first server. Neither IPv6 nor a fetcher can supply the NTP resolver's updates.
struct ntp4_twin {
  ntp4_twin() : env(random::key{1, 2}), sim(1) {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    first.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    second.emplace(sim.hosts[2]->net.udp_bind(dns::server_port));
    servers.emplace(sim, scripts[0], 10,
                    std::initializer_list<hello_twin::ntp_role>{hello_twin::ntp_role::answer},
                    stop.token(), 1);
    scripts[1].hosts = scripts[0].hosts;
    sim.ex.spawn(dns::testing::serve(*first, pools[0], scripts[0], stop.token()));
    sim.ex.spawn(dns::testing::serve(*second, pools[1], scripts[1], stop.token()));
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = web::run<api>(web::ntp("pool.ntp.org"));
    web::sim_host::current = nullptr;
  }
  ~ntp4_twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  void lease(io::ipv4_address dns) {
    env.dns_server = dns;
    env.address_changed();
  }
  void advance(duration span) {
    (void)sim.run_until([] { return false; }, span);
  }

  web::sim_host::environment env;
  net::testing::sim_network sim;
  io::cancel_source stop;
  fixed_buffer_pool<2048, 4> pools[2];
  dns::testing::server_script scripts[2];
  std::optional<net::legacy::udp_socket> first;
  std::optional<net::legacy::udp_socket> second;
  std::optional<hello_twin::basic_ntp_servers<>> servers;
  int started = -1;
};
} // namespace

TEST_CASE("hello-web IPv4 NTP: waits for a lease without polling and follows its DNS hook") {
  ntp4_twin t;
  REQUIRE(t.started == 0);
  // Drain initial executor work before counting the idle interval.
  t.advance(milliseconds(1));
  const auto timers = t.sim.ex.stats().timers_fired;
  t.advance(seconds(30));
  CHECK_EQ(t.sim.ex.stats().timers_fired, timers);
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.scripts[1].queries, 0u);
  t.lease(addr(1));
  t.advance(milliseconds(1));
  CHECK(t.env.clock->status().pool.lookups > 0u);
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->steps > 0; }, seconds(120)));
  CHECK(t.scripts[0].queries > 0u);
  CHECK_EQ(t.scripts[1].queries, 0u);
  const auto steps = t.env.ntp->steps;
  // Let any pending lookup finish before changing the server.
  t.advance(seconds(5));
  t.lease({});
  t.advance(seconds(120));
  const auto old_queries = t.scripts[0].queries;
  t.advance(seconds(120));
  CHECK_EQ(t.scripts[0].queries, old_queries);
  t.lease(addr(3));
  REQUIRE(t.sim.run_until([&] { return t.scripts[1].queries > 0; }, seconds(300)));
  CHECK_EQ(t.scripts[0].queries, old_queries);
  CHECK_EQ(t.env.ntp->steps, steps);
}
