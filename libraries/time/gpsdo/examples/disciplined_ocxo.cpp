// Standalone example: a GPSDO from a cold start, against its simulated hardware. Each
// second the OCXO runs on a dithered 20-bit EFC code, the GNSS receiver emits a PPS edge,
// a 240 MHz counter captures it, pps_phase turns the capture (and the receiver's qErr)
// into a phase sample, and the disciplining loop estimates, screens and steers. The mode
// moves from warm-up through acquire to lock; the example prints each change and the
// output's true error over the third hour.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/servo/actuator.hpp>

using namespace vtr;
using namespace vtr::gpsdo;

namespace {
constexpr std::uint64_t capture_hz = 240'000'000;
constexpr std::int64_t code_max = (1 << 20) - 1;

const char* name(mode m) {
  switch (m) {
  case mode::warmup:
    return "warm-up";
  case mode::acquire:
    return "acquire";
  case mode::lock:
    return "lock";
  case mode::holdover:
    return "holdover";
  case mode::recovery:
    return "recovery";
  }
  return "?";
}
} // namespace

int main() {
  // The hardware (illustrative values of the profile's part classes).
  clocksim::oscillator_params op;
  op.y0 = 3e-8;
  op.drift = 1e-15;
  op.noise = {0.0, 1e-24, 1e-30, 0.0};
  op.flicker_fm = 5e-13;
  op.warmup_amplitude = 2e-7;
  op.warmup_time = 300.0;
  op.efc1 = 1e-7;
  op.code_max = code_max;
  clocksim::oscillator osc(op, 7);
  clocksim::receiver_params rp;
  rp.noise = 3e-9;
  rp.qerr_noise = 0.5e-9;
  clocksim::gnss_receiver rx(rp, 8);

  // The loop's configuration: the OCXO model and the measurement's variance.
  discipline_config c;
  c.ocxo = {0.0, 1e-24, 1e-27, 1e-36};
  const double q = 1.0 / static_cast<double>(capture_hz);
  c.measurement_variance = 9e-18 + 0.25e-18 + q * q / 12;
  c.max_steer = 1e-7;
  c.monitor.bias_allowance = q / 2;
  discipline loop(c);
  pps_phase<32> pps(pps_config{capture_hz, 0.0, 1e-4});
  servo::efc_model efc(0, code_max, 1e-7);
  servo::sigma_delta<2> sd(0, code_max, 16);

  double code = (1 << 19);
  double anchor = 0; // the truth the output is measured against (its first edge)
  mode last = mode::warmup;
  double err2 = 0;
  int locked_seconds = 0;
  for (std::int64_t k = 0; k < 3 * 3600; ++k) {
    const double dac =
        static_cast<double>(sd.next(static_cast<std::int64_t>(std::llround(code * 65536.0))));
    osc.step(1.0, 25.0, dac);
    const auto edge = rx.pps(k);
    const auto raw = clocksim::capture_count(static_cast<double>(k) + edge.error, osc.phase(),
                                             static_cast<double>(capture_hz), 32);
    const phase_sample s = pps.add(raw, k, edge.qerr);
    if (k == 0)
      anchor = osc.phase() + edge.error;
    const auto out = loop.update(s);
    // Steer through the EFC model; tell the loop what was realized.
    const double gain = efc.gain_per_code(code);
    double next = code + (gain != 0 ? out.request / gain : 0.0);
    next = next < 0 ? 0 : (next > code_max ? code_max : next);
    loop.applied(efc.frequency(next) - efc.frequency(code));
    code = next;
    if (out.m != last) {
      std::printf("t %5lld s: %s -> %s\n", static_cast<long long>(k), name(last), name(out.m));
      last = out.m;
    }
    if (out.m == mode::lock && k >= 2 * 3600) {
      const double e = osc.phase() - anchor + loop.output_offset();
      err2 += e * e;
      ++locked_seconds;
    }
  }
  if (locked_seconds == 0)
    return 1;
  const double rms = std::sqrt(err2 / locked_seconds);
  std::printf("third hour: locked %d s, output error %.2f ns rms\n", locked_seconds, rms * 1e9);
  return locked_seconds == 3600 && rms < 6e-9 ? 0 : 1;
}
