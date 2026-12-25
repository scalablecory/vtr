// Averages an input that carries the hum of the mains, and shows what can go wrong.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>

namespace adc = vtr::adc;

// guide: average
// 100 ms are 5 whole periods of 50 Hz and 6 of 60 Hz: over them the hum adds up to nothing.
// `memory` outlives the converter, which writes to it.
vtr::task<adc::result<float>> average(adc::channel auto& input, adc::samples<100>& memory) {
  const auto got = co_await adc::measure(input, memory, 1000); // a thousand a second
  if (!got)
    co_return std::unexpected(got.error());
  float sum = 0;
  for (const float volts : *got)
    sum += volts;
  co_return sum / 100;
}
// guide: end

vtr::task<void> show(adc::channel auto& input, adc::samples<100>& memory) {
  const auto once = co_await adc::read_volts(input);
  const auto mean = co_await average(input, memory);
  if (once && mean)
    std::printf("once %.2f V, on average %.2f V\n", double{*once}, double{*mean});
  else
    std::puts(describe(once ? mean.error() : once.error()));
}

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  adc::samples<100> memory; // before the converter, which writes to it
  adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  if (!input)
    return 1;
  // 1.2 V with 100 mV of 50 Hz on it, a new value each half millisecond.
  for (int i = 0; i < 1000; ++i)
    world.after(vtr::time::microseconds(500 * i), [&converter, i] {
      const double wave = std::cos(2 * std::numbers::pi * 50 * i * 0.0005);
      converter.set_input(0, static_cast<std::uint64_t>(1'200'000 + 100'000 * wave));
    });
  vtr::exec::run(time, show(*input, memory), world, converter);
  // guide: end

  // guide: faults
  using enum adc::error;
  for (const adc::error fault : {samples_lost, timeout, conversion}) {
    converter.fail_next(fault);
    vtr::exec::run(time, show(*input, memory), world, converter);
  }
  // guide: end
}
