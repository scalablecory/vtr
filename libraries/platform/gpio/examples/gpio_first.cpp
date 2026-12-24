// A lamp that is on while a door is open, on simulated pins.
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/sim.hpp>

namespace gpio = vtr::gpio;

// The switch in the door's frame pulls its pin low while the door is open.
vtr::task<void> light(gpio::edge_input auto& door, gpio::digital_output auto& lamp) {
  if (!door.arm(gpio::edge::both))
    co_return;
  do
    lamp.write(!door.read());
  while (co_await door.wait_edge()); // sleeps until the door moves
}

int main() {
  gpio::sim::bank<32> pins;
  auto door = pins.take_input(4, gpio::pull::up); // high unless something pulls it low
  auto lamp = pins.take_output(17, false);
  if (!door || !lamp)
    return 1;
  vtr::start_detached(light(*door, *lamp));
  std::printf("lamp %s\n", pins.level(17) ? "on" : "off");

  for (const bool open : {true, false, true}) {
    pins.drive(4, !open); // the bench moves the door
    pins.poll();          // and the task runs
    std::printf("door %s: lamp %s\n", open ? "open" : "closed", pins.level(17) ? "on" : "off");
  }
  door->disarm(); // ends the task's wait
  pins.poll();
}
