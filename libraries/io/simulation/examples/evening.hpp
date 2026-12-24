// One evening of a pizza shop, on a simulated radio.
#pragma once

#include "pizza.hpp"

#include <cstdint>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

// guide: evening
inline task<void> customer(exec::executor& ex, sim::datagram_socket& radio, auto& papers,
                           io::ipv4_endpoint shop, io::cancel_source& closing) {
  if (!co_await order_pizza(ex, radio, papers, shop))
    tell(ex, "customer: then I will cook");
  co_await ex.sleep_for(time::seconds(5)); // what is still on its way arrives
  closing.request_cancel();
}

// How many pizzas are baked for one order. `loss` is the share of messages that get lost.
inline int evening(std::uint64_t seed, double loss, bool careful) {
  sim::world world(seed); // the same seed, the same evening
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  sim::datagram_network air(devices, {.latency = time::milliseconds(80), .loss = loss});

  const io::ipv4_endpoint shop{io::ipv4_address::from_octets(10, 0, 0, 1), 7000};
  const io::ipv4_endpoint home{io::ipv4_address::from_octets(10, 0, 0, 2), 7000};
  auto shop_radio = sim::datagram_socket::bind(air, shop);
  auto home_radio = sim::datagram_socket::bind(air, home);

  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  kitchen oven{.careful = careful};
  io::cancel_source closing;
  exec::executor ex{time::clock_ref(clock)};
  if (ex.spawn(run_shop(ex, shop_radio, papers, oven, closing.token()), "shop"))
    exec::run(ex, customer(ex, home_radio, papers, shop, closing), world);
  exec::drain(ex, world);
  return oven.pizzas;
}
// guide: end
