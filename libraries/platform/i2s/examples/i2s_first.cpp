// Plays a tone of 440 Hz for a second on a simulated port, and counts what the far end hears.
#include "i2s_tone.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/sim/world.hpp>

namespace i2s = vtr::i2s;

struct listener final : i2s::sim::sink {
  void frame(std::span<const std::int32_t> samples) noexcept override {
    periods += before < 0 && samples[0] >= 0 ? 1 : 0;
    before = samples[0];
    ++frames;
  }
  std::int32_t before = 0;
  int periods = 0, frames = 0;
};

int main() {
  std::array<std::byte, sound_bytes> memory; // outlives the controller, which reads it
  listener ear;
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(&ear, nullptr);
  auto port = controller.open(sound_form);
  if (!port)
    return 1;

  int gaps = 0;
  world.after(vtr::time::milliseconds(1001), [&] { port->stop(); }); // after the hundredth block
  const i2s::error end = vtr::exec::run(time, play_a440(*port, memory, gaps), world, controller);
  std::printf("%d frames, %d periods, %d gaps\n", ear.frames, ear.periods, gaps);
  std::puts(describe(end));
}
