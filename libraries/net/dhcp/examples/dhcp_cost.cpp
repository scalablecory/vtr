// What a DHCP client costs in memory: itself, its coroutine frames and its buffers, through an
// hour in which it gets an address and renews it.
#include "small_server.hpp"

#include <algorithm>
#include <cstdio>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// Counts the bytes of the frames too: now, and the most there were at once.
struct my_frames : vtr::testing::counting_frames {
  std::size_t now = 0, peak = 0;
  void* allocate(std::size_t size, std::size_t align = vtr::alloc::natural) noexcept {
    now += size;
    peak = std::max(peak, now);
    return counting_frames::allocate(size, align);
  }
  void deallocate(void* memory, std::size_t size,
                  std::size_t align = vtr::alloc::natural) noexcept {
    now -= size;
    counting_frames::deallocate(memory, size, align);
  }
};

vtr::task<void> end_after_an_hour(vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await loop.sleep_for(vtr::time::seconds(3600));
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop) {
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::net::dhcp_host_adapter host(machine);
  // guide: frames
  my_frames frames;
  dhcp::client client(*socket, loop, host, machine.mac(), buffers,
                      {.seed = vtr::random::key{1, 2}}, dhcp::no_lease_store{}, frames);
  // guide: end

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), end_after_an_hour(loop, stop));

  std::printf("the client:     %zu bytes\n", sizeof client);
  std::printf("its frames:     at most %zu bytes at once\n", frames.peak);
  std::printf("buffers at once: %zu of 2048 bytes\n", buffers.stats().high_water_live / 2048);
  std::printf("renewals:       %llu\n",
              static_cast<unsigned long long>(client.stats().renewals));
}

} // namespace

int main() {
  vtr::net::testing::sim_network net;
  small_server server;
  io::cancel_source close;
  net.ex.spawn(server.run(net.add_host(1).net, close.token()));
  const bool ran = net.run(machine_life(net.add_host(2, false).net, net.ex),
                           vtr::time::seconds(10'000));
  close.request_cancel();
  return ran && net.run_until([&] { return net.ex.stats().live_tasks == 0; }) ? 0 : 1;
}
