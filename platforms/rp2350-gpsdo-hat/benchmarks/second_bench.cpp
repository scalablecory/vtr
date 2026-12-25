// The firmware's cost per second on the host: the measurement core alone (a recorded
// second's 111 edges through the converter path, then the loop, the actuator and the
// ensemble), and one second of the whole composition on its twin (the drivers on the
// register models and simulated buses, the receiver's sentences, the host's messages,
// and the clock model behind them). On the RP2350 the loop runs at 1 Hz with doubles in
// software; its cycles there are item F5's (QEMU's Cortex-M33).
#include <cstdint>
#include <memory>
#include <vector>

#include "../tests/twin.hpp"
#include <vtr/bench/bench.hpp>

using namespace vtr::gpsdo_hat;

namespace {
struct recorded_edge {
  input in;
  vtr::gpsdo::tdc_raw raw;
  vtr::gpsdo::coarse_window w;
};

// One second's edges of the twin, recorded after 100 s of it.
std::vector<std::vector<recorded_edge>> record(int seconds) {
  vtr::clocksim::gpsdo_hat hat(vtr::clocksim::hat_defaults(), 5);
  std::vector<std::vector<recorded_edge>> out;
  for (int s = 0; s < seconds; ++s) {
    const auto& r = hat.step();
    std::vector<recorded_edge> v;
    for (const auto& e : r.events()) {
      const auto raw = vtr::gpsdo::decode_result(std::span<const std::uint8_t, 6>(e.result),
                                                 firmware_config{}.converter);
      if (raw)
        v.push_back({twin::input_of(e.input), *raw, {e.earliest, e.span}});
    }
    out.push_back(std::move(v));
  }
  return out;
}
} // namespace

BENCHMARK("gpsdo_hat: measurement core, one second", n) {
  static const auto seconds = record(64);
  auto m = std::make_unique<measurement>(firmware_config{});
  double sink = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    for (const auto& e : seconds[i % seconds.size()])
      m->edge(e.in, e.raw, e.w);
    sink += m->end_second(1e-9, 37.0).loop.phase;
  }
  vtr::bench::do_not_optimize(sink);
}

BENCHMARK("gpsdo_hat: one second of the composition on its twin", n) {
  const auto p = vtr::clocksim::hat_defaults();
  auto r = std::make_unique<twin::rig>(p, 7, firmware_config{});
  double sink = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    sink += r->step().loop.phase;
    if (r->b.text.size() > 4096) {
      r->b.text.clear();
      r->b.frames.clear();
    }
  }
  vtr::bench::do_not_optimize(sink);
}

// A clock of 100 kHz, a part in 10^5 fast, picked a hundred times a second.
BENCHMARK("gpsdo_hat: the Pi's clock counted, one second", n) {
  constexpr firmware_config c;
  pi_clock_counter counter(pi_clock_config(c), c.pi_clock_hz);
  vtr::gpsdo::ref_time edge{};
  std::int64_t sink = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const vtr::gpsdo::ref_time second{edge.period + 5'000'000, 0};
    counter.expect(second);
    for (int pick = 0; pick < 100; ++pick) {
      edge.period += 99'999; // 1000 cycles on
      counter.edge(edge);
    }
    if (const auto at = counter.at(second))
      sink += at->period;
  }
  vtr::bench::do_not_optimize(sink);
}

VTR_BENCH_MAIN
