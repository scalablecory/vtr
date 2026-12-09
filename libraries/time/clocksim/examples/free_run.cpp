// Standalone example: the simulated hardware the GPSDO's twin tests run against. An OCXO
// and a TCXO free-run for an hour (random-walk and flicker frequency noise, aging, a
// warm-up transient), while a GNSS receiver emits PPS edges quantized to its 8 ns clock;
// correcting each edge by the receiver's reported qErr removes the sawtooth.
#include <cmath>
#include <cstdint>
#include <cstdio>

#include <vtr/clocksim/clocksim.hpp>

using namespace vtr;
using namespace vtr::clocksim;

int main() {
  oscillator_params ocxo;
  ocxo.y0 = 3e-8;
  ocxo.drift = 1e-15;
  ocxo.noise = {0.0, 1e-24, 1e-30, 0.0};
  ocxo.flicker_fm = 5e-13;
  ocxo.warmup_amplitude = 2e-7;
  ocxo.warmup_time = 300.0;
  oscillator_params tcxo;
  tcxo.y0 = -4e-7;
  tcxo.noise = {0.0, 1e-20, 1e-26, 0.0};
  tcxo.flicker_fm = 1e-10;
  tcxo.temp_coeff = 2e-8; // per kelvin
  oscillator a(ocxo, 1), b(tcxo, 2);
  receiver_params rp; // 8 ns PPS clock, 2 ns noise, qErr reported to 0.3 ns
  gnss_receiver rx(rp, 3);
  double raw2 = 0, corrected2 = 0;
  for (std::int64_t k = 0; k < 3600; ++k) {
    const double temp = 25.0 + 0.5 * std::sin(static_cast<double>(k) / 600.0); // slow drift
    a.step(1.0);
    b.step(1.0, temp);
    const pps_edge e = rx.pps(k);
    raw2 += e.error * e.error;
    corrected2 += (e.error + e.qerr) * (e.error + e.qerr);
    if (k % 900 == 0 || k == 3599)
      std::printf("t %4lld s: OCXO phase %+.3e s, y %+.3e; TCXO phase %+.3e s, y %+.3e\n",
                  static_cast<long long>(k), a.phase(), a.frequency(), b.phase(), b.frequency());
  }
  const double raw = std::sqrt(raw2 / 3600), corrected = std::sqrt(corrected2 / 3600);
  std::printf("PPS error rms: %.2f ns raw, %.2f ns after qErr\n", raw * 1e9, corrected * 1e9);
  // The sawtooth (edges 0 to 8 ns late: 4.6 ns rms) is gone; the 2 ns white noise remains.
  return corrected < raw && corrected < 2.5e-9 ? 0 : 1;
}
