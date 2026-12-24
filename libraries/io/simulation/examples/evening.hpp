// One evening of a pizza shop, on a simulated radio.
#pragma once

#include "pizza.hpp"

#include <cstdint>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

struct outcome {
  int pizzas = 0;
  bool thanked = false; // the customer has had an answer
};

inline task<void> customer(exec::executor& ex, sim::datagram_socket& radio, auto& papers,
                           io::ipv4_endpoint shop, bool& thanked, io::cancel_source& closing) {
  thanked = co_await order_pizza(ex, radio, papers, shop, "pizza, order 17");
  if (!thanked)
    tell(ex, "customer: then I will cook");
  co_await ex.sleep_for(time::seconds(5)); // what is still on its way arrives
  closing.request_cancel();
}

inline outcome evening(std::uint64_t seed, sim::datagram_config weather, bool careful) {
  sim::world world(seed); // the same seed, the same evening
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  sim::datagram_network air(devices, weather);
  world.after(time::seconds(3600), [seed] { // no evening lasts an hour
    std::printf("evening %d never ends\n", static_cast<int>(seed));
    std::exit(1);
  });

  const io::ipv4_endpoint shop{io::ipv4_address::from_octets(10, 0, 0, 1), 7000};
  const io::ipv4_endpoint home{io::ipv4_address::from_octets(10, 0, 0, 2), 7000};
  auto shop_radio = sim::datagram_socket::bind(air, shop);
  auto home_radio = sim::datagram_socket::bind(air, home);

  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  kitchen oven{.careful = careful};
  bool thanked = false;
  io::cancel_source closing;
  exec::executor ex{time::clock_ref(clock)};
  if (ex.spawn(run_shop(ex, shop_radio, papers, oven, closing.token()), "shop"))
    exec::run(ex, customer(ex, home_radio, papers, shop, thanked, closing), world);
  exec::drain(ex, world);
  return {oven.pizzas, thanked};
}
