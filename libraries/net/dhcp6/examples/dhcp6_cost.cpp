// What a DHCPv6 client costs in memory: itself, its coroutine frames and its buffers, through two
// hours in which it gets an address and renews it.
#include "small_office6.hpp"

#include <algorithm>
#include <cstdio>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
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

using client_type = dhcp6::client<vtr::net::legacy::udp6_socket, vtr::exec::executor,
                                  vtr::net::dhcp6_host_adapter, my_frames>;

// guide: yours
// Your coroutine, which runs the client.
vtr::task<void> yours(std::allocator_arg_t, my_frames&, client_type& client,
                      io::cancel_token stop) {
  co_await client.run(stop);
}
// guide: end

vtr::task<void> end_after_two_hours(vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await loop.sleep_for(vtr::time::seconds(7200));
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office6& office) {
  auto socket = vtr::net::legacy::udp6_bind(office.machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::fixed_buffer_pool<2048, 4> buffers;
  vtr::net::dhcp6_host_adapter host(office.machine);
  // guide: frames
  my_frames frames;
  client_type client(*socket, office.loop, host, office.machine.mac(), buffers,
                     {.seed = vtr::random::key{1, 2}}, frames);
  // guide: end
  vtr::net::report_router_flags(office.machine, client);
  io::cancel_source stop;
  // Made before it is awaited: Clang would otherwise put its frame into this one, uncounted.
  vtr::task<void> running = yours(std::allocator_arg, frames, client, stop.token());
  co_await vtr::when_all(std::move(running), end_after_two_hours(office.loop, stop));
  office.machine.set_router_flags_hook(nullptr, nullptr);

  std::printf("the client: %zu bytes\n", sizeof client);
  std::printf("frames:     at most %zu bytes at once\n", frames.peak);
  std::printf("buffers:    at most %zu of 2048 bytes at once\n",
              buffers.stats().high_water_live / 2048);
  std::printf("renewals:   %llu\n", static_cast<unsigned long long>(client.stats().renews));
}

} // namespace

int main() {
  small_office6 office;
  return office.run(machine_life(office)) ? 0 : 1;
}
