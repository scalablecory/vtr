// The customer has no memory left, and three seconds later there is some again.
#include "pizza.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/sim/world.hpp>

namespace {

task<void> customer(exec::executor& ex, sim::datagram_socket& radio, auto& papers,
                    io::ipv4_endpoint shop, io::cancel_source& closing) {
  if (!co_await order_pizza(ex, radio, papers, shop, "pizza, order 17"))
    tell(ex, "customer: then I will cook");
  closing.request_cancel();
}

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  sim::datagram_network air(devices);

  const io::ipv4_endpoint shop{io::ipv4_address::from_octets(10, 0, 0, 1), 7000};
  const io::ipv4_endpoint home{io::ipv4_address::from_octets(10, 0, 0, 2), 7000};
  auto shop_radio = sim::datagram_socket::bind(air, shop);
  auto home_radio = sim::datagram_socket::bind(air, home);

  // guide: memory
  sim::faulty_allocator<> memory(/*seed=*/1);
  paged_buffer_pool<alloc::allocator_ref<sim::faulty_allocator<>>> papers(100, memory);
  memory.fail_after = 0; // the pool finds none for its first message
  world.after(time::milliseconds(2500), [&] { memory.recover(); });
  // guide: end

  kitchen oven;
  io::cancel_source closing;
  exec::executor ex{time::clock_ref(clock)};
  if (ex.spawn(run_shop(ex, shop_radio, papers, oven, closing.token()), "shop"))
    exec::run(ex, customer(ex, home_radio, papers, shop, closing), world);
  exec::drain(ex, world);
  std::printf("pizzas: %d, refused: %s\n", oven.pizzas, memory.refusals() > 0 ? "yes" : "no");
}
