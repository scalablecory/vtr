// A network that exists only in the program, for tests: your program's host, and two hosts
// that can be name servers. Its time is a number, so a wait of six seconds takes none.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/dns/resolver.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

struct test_network {
  using udp_sockets = vtr::net::legacy::udp_socket_source;
  using resolver_type = vtr::dns::resolver<udp_sockets, vtr::exec::executor>;

  vtr::net::testing::sim_network net;
  vtr::net::stack& client = net.add_host(1).net;
  std::array<vtr::net::stack*, 2> servers{&net.add_host(2).net, &net.add_host(3).net};
  vtr::exec::executor& loop = net.ex;
  vtr::paged_buffer_pool<> buffers{2048};
  udp_sockets sockets{vtr::net::udp_socket_source{&client}};
  // The seed of a test may be any number: the same one each time, for the same run each time.
  resolver_type resolver{sockets, loop, buffers, {.seed = vtr::random::key{1, 2}}};
  vtr::io::cancel_source stop; // ends the servers

  test_network() { use_servers(1); }
  ~test_network() {
    stop.request_cancel();
    (void)net.run_until([&] { return loop.stats().live_tasks == 0; });
  }
  // The resolver asks the first `count` servers. Without a program on it, a server's host
  // answers nothing.
  void use_servers(std::size_t count) {
    const std::array<vtr::io::ipv4_endpoint, 2> endpoints{
        {{vtr::net::testing::addr(2), 53}, {vtr::net::testing::addr(3), 53}}};
    resolver.set_servers(std::span(endpoints).first(count));
  }
  [[nodiscard]] double seconds() { return static_cast<double>(loop.now().ns) * 1e-9; }
};
