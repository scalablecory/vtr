// The listener contract (vtr/io/testing/listener_contract.hpp) over the native stack's
// `net::tcp_listener` in the simulator: a listener on one host, clients from another host's
// `net::tcp_stream_source`. uring's plain and multishot listeners run the same cases
// (uring_multishot_test).
#include "ipv4_test.hpp"

#include <cstdio>
#include <vtr/io/testing/listener_contract.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>

namespace {

struct native_listener_fixture {
  using source_type = net::tcp_stream_source;
  sim_network network;
  fixed_buffer_pool<2048, 16> pool;
  source_type src{nullptr};
  net::tcp_listener under_test;
  native_listener_fixture() {
    network.add_host(1);
    network.add_host(2);
    src.s = &network.hosts[1]->net;
    under_test = network.hosts[0]->net.tcp_listen(4000);
  }
  source_type& source() { return src; }
  net::tcp_listener& listener() { return under_test; }
  io::ipv4_endpoint listener_endpoint() const { return {net::testing::addr(1), 4000}; }
  lease buffer() { return pool.try_acquire(); }
  // Long enough for the last handshake's ACK to reach the listener's host.
  auto settle() { return io::pause_until(network.ex, network.ex.now() + milliseconds(50), {}); }
  static task<void> mark_done(task<void> t, bool* done) {
    co_await std::move(t);
    *done = true;
  }
  bool run(task<void> t) {
    bool done = false;
    network.ex.spawn(mark_done(std::move(t), &done));
    return network.run_until([&] { return done; }, seconds(10));
  }
};

bool native_listener_case(const char* name) {
  native_listener_fixture f;
  const auto report = io::testing::run_listener_case(f, name);
  if (!report.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", report.suite_case,
                 report.expr, report.line);
  return report.ok();
}

} // namespace

TEST_CASE("netstack-ipv4: listener contract: connections no accept waits for are accepted in "
          "order") {
  CHECK(native_listener_case("queued_in_order"));
}
TEST_CASE("netstack-ipv4: listener contract: a canceled accept ends canceled and loses no "
          "connection") {
  CHECK(native_listener_case("cancels"));
}
