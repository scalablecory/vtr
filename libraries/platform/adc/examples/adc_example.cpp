// Reading a battery's voltage through a 2:1 divider on a simulated 12-bit, 3.3 V ADC: one
// conversion, then 32 samples at 1 kHz averaged, each turned back into millivolts.
#include <cstdint>
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace adc = vtr::adc;

namespace {
using conv = adc::sim::converter<1>;

vtr::task<void> measure(conv::channel& ch, vtr::fixed_buffer_pool<64, 1>& pool,
                        std::uint64_t& out_once_uv, std::uint64_t& out_mean_uv, bool& out_ok) {
  const auto once = co_await ch.read();
  out_ok = once.has_value();
  if (once)
    out_once_uv = adc::to_microvolts(*once, ch.bits(), ch.reference_uv());
  auto c = co_await ch.capture(pool.try_acquire(), 32, 1'000);
  out_ok = out_ok && c.status.has_value() && !c.discontinuity;
  std::uint64_t sum = 0;
  const auto b = c.buffer.bytes();
  for (std::size_t i = 0; i + 1 < b.size(); i += 2)
    sum += adc::to_microvolts(std::to_integer<std::uint32_t>(b[i]) |
                                  (std::to_integer<std::uint32_t>(b[i + 1]) << 8),
                              ch.bits(), ch.reference_uv());
  out_mean_uv = sum / 32;
}
} // namespace

int main() {
  conv ctl;
  vtr::fixed_buffer_pool<64, 1> pool;
  auto ch = ctl.attach(0);
  if (!ch)
    return 1;
  ctl.set_input(0, 3'700'000 / 2); // a 3.7 V cell behind the divider
  std::uint64_t once = 0, mean = 0;
  bool ok = false;
  vtr::start_detached(measure(*ch, pool, once, mean, ok));
  for (int i = 0; i < 1000; ++i)
    if (!ctl.poll()) {
      if (ctl.next_due() == vtr::time::instant::max())
        break;
      ctl.advance_to(ctl.next_due());
    }
  std::printf("battery %llu mV once, %llu mV averaged over 32 samples\n",
              static_cast<unsigned long long>(2 * once / 1000),
              static_cast<unsigned long long>(2 * mean / 1000));
  return ok && mean / 1000 == 1'850 ? 0 : 1;
}
