// Shows how loud a simulated microphone is, ten times a second, and what can go wrong.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/i2s/sim.hpp>

namespace i2s = vtr::i2s;

const char* say(i2s::error why) {
  switch (why) {
  case i2s::error::stopped:
    return "stopped";
  case i2s::error::timeout:
    return "no clock comes";
  default:
    return "the port failed";
  }
}

// guide: loudness
constexpr std::uint32_t frames = 4800; // 100 ms at 48 kHz
using sound_memory = std::array<std::byte, frames * 2 * 4>;

// Shows the loudest sample of either side. Run two of these, so that one buffer waits while the
// other is looked at.
vtr::task<void> watch(i2s::port auto& port, sound_memory& memory) {
  const std::uint8_t bits = port.config().sample_bits;
  const std::uint32_t samples = frames * port.config().channels;
  for (;;) {
    const auto got = co_await port.read(vtr::lease::borrow(memory), frames);
    if (!got.status) {
      std::puts(say(got.status.error()));
      co_return;
    }
    std::int64_t peak = 0;
    for (std::uint32_t i = 0; i < samples; ++i)
      peak = std::max(peak, std::abs(std::int64_t{i2s::load_sample(got.buffer.bytes(), i, bits)}));
    std::printf("%3d %%%s\n", static_cast<int>(peak * 100 >> (bits - 1)),
                got.discontinuity ? ", after a gap" : "");
  }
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
  i2s::sim::controller<> controller;
  controller.connect(nullptr, &mic);
  auto port = controller.open({.sample_bits = 24, .slot_bits = 32});
  if (!port)
    return 1;
  vtr::start_detached(watch(*port, one));
  vtr::start_detached(watch(*port, two));
  controller.poll(); // the first read begins
  for (const int percent : {1, 40, 90}) {
    mic.level = percent * (1 << 23) / 100 + 1;
    controller.advance_to(controller.next_due());
    controller.poll();
  }
  // guide: end

  // guide: faults
  controller.advance_to(controller.now() + vtr::time::milliseconds(250)); // the loop slept
  controller.poll();
  controller.advance_to(controller.next_due());
  controller.poll();
  port->stop();
  controller.poll();

  port = {}; // closes it
  controller.no_clock = true;
  port = controller.open({.sample_bits = 24, .slot_bits = 32, .role = i2s::role::target});
  vtr::start_detached(watch(*port, one));
  while (controller.next_due() != vtr::time::instant::max()) {
    controller.advance_to(controller.next_due());
    controller.poll();
  }
  // guide: end
}
