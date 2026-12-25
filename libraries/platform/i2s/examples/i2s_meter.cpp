// Shows how loud a simulated microphone is, ten times a second, and what can go wrong.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/sim/world.hpp>

namespace i2s = vtr::i2s;
using vtr::time::milliseconds;

// guide: loudness
constexpr std::uint32_t frames = 4800; // 100 ms at 48 kHz
using sound_memory = std::array<std::byte, frames * 2 * 4>;

// Shows the loudest sample of either side, until the port is stopped or fails.
vtr::task<void> watch_into(sound_memory& memory, i2s::port auto& port) {
  const std::uint8_t bits = port.config().sample_bits;
  const std::uint32_t samples = frames * port.config().channels;
  for (;;) {
    const auto got = co_await port.read(vtr::lease::borrow(memory), frames);
    if (!got.status) {
      std::puts(describe(got.status.error()));
      co_return;
    }
    std::int64_t peak = 0;
    for (std::uint32_t i = 0; i < samples; ++i)
      peak = std::max(peak, std::abs(std::int64_t{i2s::load_sample(got.buffer.bytes(), i, bits)}));
    std::printf("%3d %%%s\n", static_cast<int>(peak * 100 >> (bits - 1)),
                got.discontinuity ? ", after a gap" : "");
  }
}

// With two memories in turn: one waits for sound while the other is looked at.
vtr::task<void> watch(i2s::port auto& port, sound_memory& one, sound_memory& two) {
  co_await vtr::when_all(watch_into(one, port), watch_into(two, port));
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
  sound_memory one, two; // outlive the controller that writes to them
  microphone mic;
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(nullptr, &mic);
  auto port = controller.open({.sample_bits = 24, .slot_bits = 32});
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
  vtr::exec::run(time, watch(*port, one, two), world, controller);

  port = {}; // closes it
  controller.no_clock = true;
  port = controller.open({.sample_bits = 24, .slot_bits = 32, .role = i2s::role::target});
  vtr::exec::run(time, watch(*port, one, two), world, controller);
  // guide: end
}
