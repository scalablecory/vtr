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
  std::array<std::byte, 480 * 4> one, two; // 10 ms each; they outlive what reads them
  listener ear;
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(&ear, nullptr);
  auto port = controller.open({.frame_rate = 48'000, .channels = 2, .sample_bits = 16});
  if (!port)
    return 1;

  tone a440(440, port->frame_rate());
  world.after(vtr::time::milliseconds(1001), [&] { port->stop(); }); // after the hundredth buffer
  const i2s::error end = vtr::exec::run(time, play(*port, a440, one, two), world, controller);
  std::printf("%d frames, %d periods, %u gaps\n", ear.frames, ear.periods, a440.gaps);
  std::puts(describe(end));
}
