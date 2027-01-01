// http's suite of rooms (vtr/http/testing/rooms.hpp, decision 0294) over HTTP/1.1: on simulated
// streams that may take a part of a write, and on the native TCP stack, with loss too.
#include "rooms_over.hpp"
#include <cstdint>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

struct simulated {
  explicit simulated(std::uint64_t seed) : network(seed, {}) {}
  net::testing::sim_network network; // for its clock and its world: no host is in it
  // A stream without a limit takes a page that never ends before any time passes.
  sim::legacy::stream_config config{.capacity = 65536};
  exec::executor& timers() { return network.ex; }
  void spawn(task<void> work) { network.ex.spawn(std::move(work)); }
  task<std::pair<sim::legacy::stream, sim::legacy::stream>> connect() {
    co_return sim::legacy::make_stream_pair(network.b, config);
  }
};

struct native {
  native(std::uint64_t seed, sim::link_config link) : network(seed, link) {
    network.add_host(1);
    network.add_host(2);
  }
  net::testing::sim_network network;
  std::uint16_t port = 7000;
  exec::executor& timers() { return network.ex; }
  void spawn(task<void> work) { network.ex.spawn(std::move(work)); }
  static task<void> accept(net::tcp_listener& at, net::tcp_stream* out) {
    auto got = co_await at.accept();
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  static task<void> dial(net::stack& from, io::ipv4_endpoint to, net::tcp_stream* out) {
    auto got = co_await from.tcp_connect(to);
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  using stream = io::legacy_stream<net::tcp_stream>;
  task<std::pair<stream, stream>> connect() {
    auto listener = network.hosts[1]->net.tcp_listen(++port);
    net::tcp_stream near, far;
    co_await when_all(accept(listener, &far),
                      dial(network.hosts[0]->net, {net::testing::addr(2), port}, &near));
    co_return std::pair<stream, stream>(std::move(near), std::move(far));
  }
};

} // namespace

TEST_CASE("http rooms: the shared suite passes over HTTP/1.1 on simulated streams") {
  for (const double part : {0.0, 0.3}) {
    simulated net(3);
    net.config.partial_write = part;
    rooms_over all(net);
    io::testing::report results;
    REQUIRE(net.network.run(all.run(&results)));
    CHECK(passed(results));
  }
}

TEST_CASE("http rooms: the shared suite passes over HTTP/1.1 on the native TCP stack, with loss "
          "too") {
  for (const double loss : {0.0, 0.02}) {
    sim::link_config link;
    link.loss = loss;
    native net(5, link);
    rooms_over all(net);
    io::testing::report results;
    REQUIRE(net.network.run(all.run(&results)));
    CHECK(passed(results));
  }
}
