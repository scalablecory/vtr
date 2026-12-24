// Averages an input that carries the hum of the mains, and shows what can go wrong.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/adc/sim.hpp>
#include <vtr/coro/detached.hpp>

namespace adc = vtr::adc;

// guide: average
// 100 ms are 5 whole periods of 50 Hz and 6 of 60 Hz: over them the hum adds up to nothing.
constexpr std::uint32_t samples = 100, rate_hz = 1000;
using sample_memory = std::array<std::byte, samples * adc::sample_bytes>;

// The mean in microvolts. `memory` outlives the converter, which writes to it.
vtr::task<adc::result<std::uint64_t>> average(adc::channel auto& input, sample_memory& memory) {
  const auto got = co_await input.capture(vtr::lease::borrow(memory), samples, rate_hz);
  if (!got.status)
    co_return std::unexpected(got.status.error());
  if (got.discontinuity) // samples were lost, so these are not 100 ms
    co_return std::unexpected(adc::error::fault);
  std::uint64_t sum = 0;
  const auto bytes = got.buffer.bytes(); // two for each sample, the low one first
  for (std::size_t i = 0; i < bytes.size(); i += 2)
    sum += adc::to_microvolts(std::to_integer<std::uint32_t>(bytes[i]) |
                                  std::to_integer<std::uint32_t>(bytes[i + 1]) << 8,
                              input.bits(), input.reference_uv());
  co_return sum / samples;
}
// guide: end

const char* say(adc::error why) {
  switch (why) {
  case adc::error::timeout:
    return "the converter does not answer";
  case adc::error::conversion:
    return "the converter says that a conversion failed";
  case adc::error::fault:
    return "samples were lost, or the controller failed";
  case adc::error::unsupported:
    return "too fast for this converter";
  default:
    return "refused";
  }
}

vtr::task<void> show(adc::channel auto& input, sample_memory& memory) {
  const auto once = co_await input.read();
  const auto mean = co_await average(input, memory);
  if (once && mean)
    std::printf(
        "once %u mV, on average %u mV\n",
        static_cast<unsigned>(adc::to_microvolts(*once, input.bits(), input.reference_uv()) / 1000),
        static_cast<unsigned>(*mean / 1000));
  else
    std::puts(say(once ? mean.error() : once.error()));
}

int main() {
  // guide: bench
  sample_memory memory;
  adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  if (!input)
    return 1;
  // 1.2 V with 100 mV of 50 Hz on it. `late` is by how much each poll misses its time.
  const auto run = [&](vtr::time::duration late = {}) {
    while (converter.next_due() != vtr::time::instant::max()) {
      converter.advance_to(converter.next_due() + late);
      const double t = static_cast<double>(converter.now().ns) * 1e-9;
      converter.set_input(0, static_cast<std::uint64_t>(
                                 1'200'000 + 100'000 * std::cos(2 * std::numbers::pi * 50 * t)));
      converter.poll();
    }
  };
  vtr::start_detached(show(*input, memory));
  run();
  // guide: end

  // guide: faults
  vtr::start_detached(show(*input, memory));
  run(vtr::time::milliseconds(6)); // the converter holds 4 samples, and 7 came
  converter.fail_next(adc::error::timeout);
  vtr::start_detached(show(*input, memory));
  run();
  converter.fail_next(adc::error::conversion);
  vtr::start_detached(show(*input, memory));
  run();
  // guide: end
}
