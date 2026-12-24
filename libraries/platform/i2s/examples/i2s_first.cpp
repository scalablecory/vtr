// Plays a tone of 440 Hz for a second on a simulated port, and counts what the far end hears.
#include "i2s_tone.hpp"

#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/i2s/sim.hpp>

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
  i2s::sim::controller<> controller;
  controller.connect(&ear, nullptr);
  auto port = controller.open({.frame_rate = 48'000, .channels = 2, .sample_bits = 16});
  if (!port)
    return 1;

  tone a440(440, port->frame_rate());
  i2s::error end_one{}, end_two{};
  vtr::start_detached(play(*port, a440, one, end_one));
  vtr::start_detached(play(*port, a440, two, end_two));

  const auto second = vtr::time::instant{} + vtr::time::seconds(1);
  for (; controller.next_due() <= second; controller.poll())
    controller.advance_to(controller.next_due()); // simulated time
  port->stop();
  controller.poll(); // both tasks end, with the error `stopped`
  std::printf("%d frames, %d periods, %u gaps\n", ear.frames, ear.periods, a440.gaps);
  std::puts(end_one == i2s::error::stopped && end_two == i2s::error::stopped ? "stopped" : "?");
}
