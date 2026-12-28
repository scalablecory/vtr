// Shows how loud a simulated microphone is, ten times a second, and what can go wrong.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vtr/exec/run.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/i2s/stream.hpp>
#include <vtr/sim/world.hpp>

namespace i2s = vtr::i2s;
using vtr::time::milliseconds;

// guide: loudness
constexpr i2s::stream_config sound_form{.sample_bits = 24, .slot_bits = 32}; // 48 kHz, 2 channels
using sound_memory = std::array<std::byte, i2s::bytes_for(milliseconds(200), sound_form)>;

// Shows the loudest sample of either side, ten times a second, until the port is stopped or
// fails.
vtr::task<void> watch(i2s::port auto& port, sound_memory& memory) {
  const i2s::error end = co_await i2s::record(port, memory, [](i2s::heard block) {
    std::int64_t peak = 0;
    for (const auto [left, right] : block)
      peak = std::max({peak, std::abs(std::int64_t{left}), std::abs(std::int64_t{right})});
    std::printf("%3d %%%s\n", static_cast<int>(peak * 100 >> 31),
                block.after_gap() ? ", after a gap" : "");
  });
  std::puts(describe(end));
}
// guide: end

// guide: bench
struct microphone final : i2s::sim::source {
  void frame(std::span<std::int32_t> samples) noexcept override {
    up = !up;
    samples[0] = up ? level : -level;
    samples[1] = 0;
  }
  std::int32_t level = 0;
  bool up = false;
};
// guide: end

int main() {
  // guide: run
  sound_memory memory; // outlives the controller, which writes to it
  microphone mic;
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(nullptr, &mic);
  auto port = controller.open(sound_form);
  if (!port)
    return 1;
  // The microphone is asked when 100 ms are full, so each level is set before that.
  for (int at = 50; const int percent : {1, 40, 90}) {
    world.after(milliseconds(at), [&mic, percent] { mic.level = percent * (1 << 23) / 100 + 1; });
    at += 100;
  }
  // guide: end

  // guide: faults
  world.after(milliseconds(310), [&] { // as if the program had slept for 250 ms
    controller.advance_to(controller.now() + milliseconds(250));
  });
  world.after(milliseconds(700), [&] { port->stop(); });
  vtr::exec::run(time, watch(*port, memory), world, controller);

  port = {}; // closes it
  controller.no_clock = true;
  port = controller.open({.sample_bits = 24, .slot_bits = 32, .role = i2s::role::target});
  vtr::exec::run(time, watch(*port, memory), world, controller);
  // guide: end
}
