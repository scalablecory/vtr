// What a responder costs in memory, messages and wakeups: a day in a house where a laptop asks
// for the machine once an hour.
#include "small_house.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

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

// Counts how often the responder looks for the machine's address.
struct looked_up {
  vtr::net::stack* machine;
  unsigned long long times = 0;
  static io::ipv4_address address(void* self) noexcept {
    ++static_cast<looked_up*>(self)->times;
    return static_cast<looked_up*>(self)->machine->interface().address;
  }
};

// guide: type
template <std::size_t Services>
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor,
                                  mdns::no_observer, my_frames, Services>;
// guide: end

// guide: yours
// Your coroutine, which runs the responder.
template <class Responder>
vtr::task<void> yours(std::allocator_arg_t, my_frames&, Responder& names, io::cancel_token stop) {
  co_await names.run(stop);
}
// guide: end

vtr::task<void> a_day(small_house& house, io::cancel_source& stop) {
  for (int hour = 0; hour < 23; ++hour) {
    co_await house.loop.sleep_for(vtr::time::seconds(3600));
    (void)co_await house.laptop.find_host("coffee.local", {});
  }
  stop.request_cancel();
}

template <std::size_t Services>
vtr::task<void> machine_life(small_house& house, vtr::time::duration address_poll) {
  auto socket = vtr::net::legacy::udp_bind(house.machine, mdns::port);
  if (!socket || !house.machine.join_group(mdns::group))
    co_return;
  vtr::fixed_buffer_pool<2048, 4> buffers;
  my_frames frames;
  looked_up looks{&house.machine};
  responder<Services> names(
      *socket, house.loop, buffers, &looked_up::address, &looks,
      {.seed = vtr::random::key{1, 2}, .hostname = "coffee", .address_poll = address_poll}, {},
      frames);
  if constexpr (Services != 0) {
    static constexpr mdns::service web_page[] = {
        {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
    if (!names.set_services(web_page))
      co_return;
  }
  io::cancel_source stop;
  // Made before it is awaited: Clang would otherwise put its frame into this one, uncounted.
  vtr::task<void> running = yours(std::allocator_arg, frames, names, stop.token());
  co_await vtr::exec::when_all(stop, std::move(running), a_day(house, stop));

  const auto& s = names.stats();
  std::printf("the responder: %zu bytes\n", sizeof names);
  std::printf("frames:        at most %zu bytes at once\n", frames.peak);
  std::printf("buffers:       at most %zu of 2048 bytes at once\n",
              buffers.stats().high_water_live / 2048);
  std::printf("messages sent: %llu, for %llu questions\n",
              static_cast<unsigned long long>(s.probes + s.announcements + s.goodbyes +
                                              s.answered_multicast + s.answered_unicast +
                                              s.legacy_unicast),
              static_cast<unsigned long long>(s.queries));
  std::printf("wakeups:       %llu\n", looks.times);
}

template <std::size_t Services>
bool in_a_house(const char* what, vtr::time::duration address_poll) {
  std::puts(what);
  small_house house;
  return house.run(machine_life<Services>(house, address_poll));
}

// How long may the titles of four services be, all of one length, for messages of 2048 bytes?
void longest_titles(const char* hostname) {
  small_house house;
  vtr::net::legacy::udp_socket socket(house.machine.udp_bind(mdns::port));
  vtr::fixed_buffer_pool<2048, 1> buffers;
  mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, mdns::no_observer,
                  vtr::alloc::default_pool, 4>
      names(socket, house.loop, buffers, &vtr::net::interface_address, &house.machine,
            {.seed = vtr::random::key{1, 2}, .hostname = hostname});
  std::size_t longest = 0;
  for (std::string title = "x"; title.size() < 64; title += 'x') {
    const mdns::service four[] = {
        {.instance = title.c_str(), .type = "_http._tcp", .port = 80},
        {.instance = title.c_str(), .type = "_https._tcp", .port = 443},
        {.instance = title.c_str(), .type = "_ipp._tcp", .port = 631},
        {.instance = title.c_str(), .type = "_ssh._tcp", .port = 22},
    };
    if (names.set_services(four))
      longest = title.size();
  }
  std::printf("four services of %s: titles of up to %zu letters each\n", hostname, longest);
}

} // namespace

int main() {
  bool ran = in_a_house<0>("a name", vtr::time::seconds(1));
  ran &= in_a_house<1>("a name and a service", vtr::time::seconds(1));
  ran &= in_a_house<1>("the same, with .address_poll = zero", vtr::time::duration::zero());
  longest_titles("box");
  longest_titles("coffee-machine");
  return ran ? 0 : 1;
}
