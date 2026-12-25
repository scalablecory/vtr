// What one second of disciplining costs the MCU (estimation, integrity, mode, control),
// and what one captured edge costs (decode, calibrate, extend, phase).
#include <array>
#include <cstdint>
#include <memory>

#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/characterize.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/ensemble.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>

using namespace vtr::gpsdo;

namespace {

// A table trained on a uniform sweep of codes (its contents do not change the cost).
const code_density<1024>& bench_table() {
  static const code_density<1024> cal = [] {
    code_density<1024> c(density_config{100'000, 1 << 16, 1 << 20});
    for (std::uint32_t i = 0; i < (1u << 17); ++i)
      c.add((i * 7919u) % 100'000u);
    c.update();
    return c;
  }();
  return cal;
}

} // namespace

BENCHMARK("gpsdo: capture one edge (decode, calibrate, extend, window check)", n) {
  const tdc_converter conv(converter_config{100'000, 24, 15, 0});
  const auto& cal = bench_table();
  std::array<std::uint8_t, 6> bytes{};
  std::int64_t period = 1'000'000;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto stop = static_cast<std::uint32_t>((i * 7919u) % 100'000u);
    const auto id = static_cast<std::uint32_t>(period) & 0xFF'FFFFu;
    bytes = {static_cast<std::uint8_t>(id >> 16),  static_cast<std::uint8_t>(id >> 8),
             static_cast<std::uint8_t>(id),        static_cast<std::uint8_t>(stop >> 16),
             static_cast<std::uint8_t>(stop >> 8), static_cast<std::uint8_t>(stop)};
    vtr::bench::do_not_optimize(bytes);
    const auto raw = decode_result(bytes, conv.config());
    const auto t = conv.convert(*raw, {period * 15 + (stop * 15) / 100'000 - 2, 5}, cal);
    vtr::bench::do_not_optimize(t);
    period += 33'333;
  }
}

BENCHMARK("gpsdo: clock-rate input sample (frequency unwrap)", n) {
  frequency_config c;
  c.period_num = 5;
  c.period_den = 6;
  c.max_offset = 1e-6;
  c.noise = 1e-9;
  frequency_phase fp(c);
  ref_time t{1000, 0};
  for (std::uint64_t i = 0; i < n; ++i) {
    t = t + ref_time{33'335, 0x0012'3456u}; // 40002 input periods and 2.8e-4 of a period
    const auto s = fp.add(t);
    vtr::bench::do_not_optimize(s);
  }
}

BENCHMARK("gpsdo: code-density add (one uncorrelated edge)", n) {
  static code_density<1024> c(density_config{100'000, 1 << 20, 1 << 28});
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(c.add(static_cast<std::uint32_t>((i * 7919u) % 100'000u)));
}

BENCHMARK("gpsdo: discipline update (one PPS second)", n) {
  discipline_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.measurement_variance = 9e-18;
  discipline d(c);
  double phase = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto out = d.update(phase_sample{true, static_cast<std::int64_t>(i), phase});
    d.applied(out.request);
    phase += 1e-12;
    vtr::bench::do_not_optimize(out);
  }
}

BENCHMARK("gpsdo: ensemble update (two measurements)", n) {
  ensemble_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.tcxo = {0.0, 1e-20, 1e-26, 1e-40};
  c.gnss_variance = 9e-18;
  c.capture_variance = 3e-19;
  ensemble e(c);
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    auto out = e.update(phase_sample{true, k, 1e-9}, phase_sample{true, k, 2e-9});
    vtr::bench::do_not_optimize(out);
  }
}

namespace {
// The HAT's layout (plan/adhoc/gpsdo-hat.md): GNSS PPS and an external PPS (references,
// one correlation group), the receiver's CLK_OUT, the TCXO, the Pi's clock and an
// external 10 MHz (oscillators), the ensemble PPS read back (derived).
clock_ensemble_config<7, 1> hat_config() {
  clock_ensemble_config<7, 1> c;
  c.local = {0.0, 1e-24, 1e-30, 1e-44};
  c.members[0].role = c.members[1].role = member_role::reference;
  c.members[0].variance = c.members[1].variance = 9e-18;
  c.members[0].group = c.members[1].group = 0;
  c.groups[0] = {4e-18, 0.9};
  for (std::size_t i = 2; i < 6; ++i) {
    c.members[i].variance = 1e-22;
    c.members[i].noise = {0.0, 1e-20, 1e-26, 0.0};
  }
  c.members[6].role = member_role::derived;
  c.members[6].variance = 1e-20;
  return c;
}
} // namespace

BENCHMARK("gpsdo: clock_ensemble update (7 members, 1 group, 25 states)", n) {
  auto e = std::make_unique<clock_ensemble<7, 1>>(hat_config());
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    std::array<phase_sample, 7> z{};
    for (std::size_t m = 0; m < 7; ++m)
      z[m] = {true, k, 1e-9 * static_cast<double>(m)};
    auto out = e->update(z);
    vtr::bench::do_not_optimize(out);
  }
}

BENCHMARK("gpsdo: characterizer add (7 members, 28 pairs, 8 taus)", n) {
  auto c = std::make_unique<characterizer<7, 8>>();
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    std::array<phase_sample, 7> z{};
    for (std::size_t m = 0; m < 7; ++m)
      z[m] = {true, k, 1e-12 * static_cast<double>((i * 2654435761u + m) % 1000)};
    c->add(z);
    vtr::bench::do_not_optimize(c->epochs());
  }
}

namespace {
namespace timebase = vtr::timebase;

// A board of which the clock has the lock: the quartz runs as the DAC pulls it, and every
// pulse is caught a count or two off.
class locked_board {
public:
  locked_board() {
    for (int i = 0; i < 4000; ++i)
      clock_.second(next(), [this](std::int64_t code) { dac_ = code; });
    VTR_ASSERT(clock_.status().mode == mode::lock);
  }
  clock_reading next() {
    const double pull = (static_cast<double>(dac_) - 32767.5) / 32767.5 * 1e-7;
    counts_ += 240e6 * (1 + pull + 2e-8); // the quartz itself is 20 parts in 10^9 fast
    ++second_;
    return {.caught = caught(0), .name = timebase::instant::from_seconds(second_)};
  }
  // The count at a member's pulse of this second.
  std::uint64_t caught(std::int64_t member) const {
    const std::int64_t off = (second_ * 7 + member * 3) % 5 - 2;
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(counts_) + off) & 0xffff'ffff;
  }
  void run(const clock_reading& seen) {
    clock_.second(seen, [this](std::int64_t code) { dac_ = code; });
  }
  const vtr::gpsdo::clock& own() const { return clock_; }

private:
  vtr::gpsdo::clock clock_{
      {.quartz = quartz::ovenized,
       .receiver = {.jitter = timebase::ns(5)},
       .timer_hz = 240'000'000,
       .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}}};
  std::int64_t dac_ = 32768;
  double counts_ = 0;
  std::int64_t second_ = 1'000'000;
};
} // namespace

BENCHMARK("gpsdo: clock, one second", n) {
  static locked_board board;
  for (std::uint64_t i = 0; i < n; ++i)
    board.run(board.next());
  vtr::bench::do_not_optimize(board.own().status());
}

BENCHMARK("gpsdo: clock and ensemble_clock of 3 receivers, one second", n) {
  static locked_board board;
  static ensemble_clock<3> all(
      {.members = {receiver{.jitter = timebase::ns(5)}, receiver{.jitter = timebase::ns(6)},
                   receiver{.jitter = timebase::ns(20)}}});
  for (std::uint64_t i = 0; i < n; ++i) {
    const clock_reading first = board.next();
    board.run(first);
    all.second(board.own(), {first, {.caught = board.caught(1)}, {.caught = board.caught(2)}});
  }
  vtr::bench::do_not_optimize(all.times());
}

VTR_BENCH_MAIN
