// Standalone example: the control path from a phase error to hardware settings. A PI
// controller steers out a 50 ns phase error of a clock that runs 1e-8 fast; its frequency
// correction is realized two ways: through a 20-bit EFC DAC (inverting the EFC model and
// dithering the code by second-order sigma-delta, so the average code has 16 more bits)
// and through a 32-bit NCO addend.
#include <cmath>
#include <cstdint>
#include <cstdio>

#include <vtr/servo/actuator.hpp>
#include <vtr/servo/pi.hpp>

using namespace vtr::servo;

int main() {
  constexpr std::int64_t code_max = (1 << 20) - 1;
  pi_controller pi(pi_gains::from_time_constant(30.0), -1e-6, 1e-6, 1e-7);
  const efc_model efc(0, code_max, 1e-7); // 1e-7 pull over the DAC range
  sigma_delta<2> sd(0, code_max, 16);
  nco_actuator nco(0x40000000u);
  double phase = 50e-9;       // s
  const double offset = 1e-8; // the clock's own frequency error
  double code_sum = 0;
  for (int k = 0; k < 600; ++k) {
    const double y = pi.update(-phase, 1.0); // frequency correction for this second
    // EFC: the code that gives y, dithered to the DAC's integer codes.
    const double code = efc.inverse(y);
    const auto dac = sd.next(static_cast<std::int64_t>(std::llround(code * 65536.0)));
    code_sum += static_cast<double>(dac);
    // NCO: the addend for y (the realized value is exact).
    nco.addend(y);
    phase += offset + y;
    if (k % 100 == 0 || k == 599)
      std::printf("t %3d s: phase %+8.3f ns, steer %+.4e, EFC code %7lld, NCO %+.4e\n", k,
                  phase * 1e9, y, static_cast<long long>(dac), nco.realized());
  }
  // Locked: the phase is back near zero and the controller holds -offset.
  std::printf("mean DAC code %.3f; NCO resolution %.3g\n", code_sum / 600, nco.resolution());
  return std::fabs(phase) < 1e-9 && std::fabs(pi.output() + offset) < 1e-11 ? 0 : 1;
}
