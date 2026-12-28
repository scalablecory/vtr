// A scale at a simulated UART: it sends a weight each second, and its cable is not the best.
#include "serial_port_scale.hpp"

#include <cstdio>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>

namespace serial = vtr::serial;
using vtr::time::milliseconds;
using vtr::time::seconds;

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  serial::testing::sim_receiver scale; // the UART, and the scale on its wire
  serial::port<serial::testing::sim_receiver&> port(time, scale);

  world.after(milliseconds(5), [&] { scale.sends(world, "2.5 kg\r\n"); }); // it was sending already
  world.after(seconds(1), [&] { scale.sends(world, "12.5 kg\r\n"); });
  world.after(seconds(2), [&] {
    scale.sends(world, "1");
    scale.sends(world, "2", serial::flaw::damaged); // a spark
    scale.sends(world, ".5 kg\r\n");
  });
  world.after(seconds(3), [&] { scale.sends(world, "13.0 kg\r\n"); });
  vtr::io::cancel_source stop;
  world.after(seconds(4), [&] { stop.request_cancel(); });

  port.start();
  vtr::exec::run(time, show_weights(port, stop.token()), world, port);
  const serial::line_stats& all = port.stats();
  std::printf("%llu weights; dropped: %llu cut, %llu damaged\n",
              static_cast<unsigned long long>(all.lines), static_cast<unsigned long long>(all.cut),
              static_cast<unsigned long long>(all.damaged));
}
