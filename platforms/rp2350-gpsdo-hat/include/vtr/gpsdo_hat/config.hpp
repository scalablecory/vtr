// The GPSDO HAT firmware's configuration (plan/adhoc/gpsdo-hat.md item F3): the design
// values the measurement loop assumes, from the hardware profile
// (design/hardware/gpsdo-hat.md), the parts' notes (hardware/gpsdo-hat/design/) and the
// findings of the twin (item L8), each where it is set. A unit's own calibration (the
// stored coarse centre, the PPS channel's delay) overrides the design value.
#pragma once

#include <cstddef>
#include <cstdint>

#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/servo/two_dac.hpp>

namespace vtr::gpsdo_hat {

// The inputs the converters measure, and where (TDC and channel, 1-based: the profile's
// "Measurement channels" table and hardware/gpsdo-hat/design/interfaces.md).
enum class input : std::uint8_t {
  gnss_pps,     // TDC1.1: the LC99T's 1PPS
  ensemble_pps, // TDC1.2: the ensemble PPS read-back (item L6)
  clk_out,      // TDC1.3: the receiver's CLK_OUT, by an edge picker
  tcxo,         // TDC1.4: the 12 MHz TCXO, by an edge picker
  pi_clock,     // TDC2.1: the Pi's GPCLK, by an edge picker
  ensemble_10m, // TDC2.2: the Si5340's OUT2 read-back, by an edge picker (item L6)
  marker,       // TDC2.3: the Pi's marker edges
  ocxo_pps,     // TDC2.4: the OCXO PPS read-back
};
inline constexpr std::size_t input_count = 8;

struct channel {
  std::uint8_t tdc = 0;     // 1 or 2
  std::uint8_t channel = 0; // 1 to 4
};
constexpr channel channel_of(input i) noexcept {
  const auto n = static_cast<std::uint8_t>(i);
  return {static_cast<std::uint8_t>(1 + n / 4), static_cast<std::uint8_t>(1 + n % 4)};
}
constexpr input input_at(unsigned tdc, unsigned ch) noexcept {
  return static_cast<input>((tdc - 1) * 4 + (ch - 1));
}

// The firmware's design values.
struct firmware_config {
  std::uint64_t reference_hz = 10'000'000; // the converters' REFCLK: the OCXO
  std::uint64_t system_hz = 150'000'000;   // PIO and timers, on the OCXO by XIN and PLL
  std::uint64_t tcxo_hz = 12'000'000;
  // The converters: 1 ps LSB at 10 MHz, a 24-bit REFID, 15 PIO ticks per reference period,
  // and the PIO count of the reference edge that starts index 0 (the RSTIDX release).
  gpsdo::converter_config converter{100'000, 24, 15, 0};
  // The TCXO edges train each converter's code-density table. A table needs about
  // 2.5e7 uncorrelated edges to beat no table (capture.hpp); 2^24 (1.7e7) here, so at the
  // picker's 100 arms a second it trains in about 46 hours, the L8 finding.
  gpsdo::density_config density{100'000, std::uint64_t{1} << 24, std::uint64_t{1} << 28};
  std::uint32_t density_update_every = 60; // s between table rebuilds

  // The PPS channel's delay (cable, receiver and buffer, and TDC1.1's own): subtracted
  // from each edge. The design value is the profile's 50 ns plus the channel's 300 ps; a
  // unit's calibration replaces it (hatproto config_key::cable_delay).
  double pps_delay = 50e-9 + 300e-12;

  // The receiver after qErr (13.6 ns, the profile's budget), qErr's own error (0.5 ns)
  // and the converter's (20 ps): the filter's measurement variance.
  double receiver_noise = 13.6e-9;
  double qerr_noise = 0.5e-9;
  double tdc_noise = 20e-12;
  // The OCXO (OSC5A2B02 as budgeted): white FM 9e-22 s, flicker floor 5e-12.
  double ocxo_q1 = 9e-22;
  double ocxo_flicker = 5e-12;
  // The TCXO (SiT5356): white FM 9e-22 s, flicker floor 1.2e-11.
  double tcxo_q1 = 9e-22;
  double tcxo_flicker = 1.2e-11;
  // The TCXO channel's white PM while its table trains: the L8 twin measured the pair's
  // 1 s AVAR at 6.5e-21 untrained against 3.0e-21 trained, 1.2e-21 s^2 more of white PM
  // (about 34 ps): 40 ps covers it, so the ensemble does not over-trust the TCXO.
  double tcxo_untrained_noise = 40e-12;

  // The two-DAC control (hardware/gpsdo-hat/design/notes_ocxo.md): DAC8830s on a 4.096 V
  // reference summed through 1 k and 100 k, the EFC gain assumed 1 ppm/V.
  double efc_gain = 1e-6;
  double vref = 4.096;
  double coarse_weight = 100.0 / 101.0;
  // The stored centre: the coarse code that puts the pin at the factory's EFC voltage with
  // the fine DAC at mid-scale (2.2 V: 35224 at the design weights). From flash on a unit.
  std::int64_t coarse_centre = 35224;
  // Seconds after power-on of the deliberate coarse step that teaches the actuator its
  // ratio from a clean record, late in the warm-up (the L8 loop: its decay nearly gone).
  std::int64_t ratio_calibration_after = 1800;

  // The loop's time constant in lock, s.
  double tc_lock = 1000.0;

  // The clock that the Pi puts on its pin (gpsdo-hat-protocol.md: GPCLK0 at 100 kHz, from
  // its crystal by a whole divider): a divisor of reference_hz. 0 to measure none.
  std::uint64_t pi_clock_hz = 100'000;

  // How often $PVTRS goes out regardless of change, s.
  std::uint32_t status_every = 10;
};

// The PPS measurement's variance, s^2: the filter's r.
constexpr double measurement_variance(const firmware_config& c) noexcept {
  const double tdc = c.tdc_noise;
  return c.receiver_noise * c.receiver_noise + c.qerr_noise * c.qerr_noise + tdc * tdc;
}

// The disciplining loop's configuration.
constexpr gpsdo::discipline_config loop_config(const firmware_config& c) noexcept {
  gpsdo::discipline_config d;
  d.tc_lock = c.tc_lock;
  // The OCXO's white FM, and a random walk FM matching its flicker floor at the loop's
  // time constant (AVAR: q2 tau / 3 = f^2).
  d.ocxo = {0.0, c.ocxo_q1, 3 * c.ocxo_flicker * c.ocxo_flicker / c.tc_lock, 1e-36};
  d.measurement_variance = measurement_variance(c);
  d.tc_acquire = 30.0;
  d.max_steer = 1e-6;
  // Biases that do not average: the converter's INL and gain error (50 ps).
  d.monitor.bias_allowance = 50e-12;
  // The OCXO and the reference move with temperature (2e-11/K and 4.4e-12/K at 2.2 V):
  // about twice their sum (decision 0055).
  d.tempco_bound = 5e-11;
  return d;
}

// The two-DAC actuator: fine gain K vref / 2^16 (1 - a), ratio a / (1 - a). Both paths
// share the RC filter, so a coarse step and its fine compensation arrive together.
constexpr servo::two_dac_config actuator_config(const firmware_config& c) noexcept {
  servo::two_dac_config a;
  a.coarse_min = 0;
  a.coarse_max = 65535;
  a.coarse_start = c.coarse_centre;
  a.fine_min = 0;
  a.fine_max = 65535;
  const double w = c.coarse_weight;
  a.fine_gain = c.efc_gain * c.vref / 65536.0 * (1 - w);
  a.fine_gain_uncertainty = 0.3; // the OCXO's EFC gain is a bench figure (salvaged units)
  a.ratio = w / (1 - w);
  a.ratio_sigma = 0.5; // 0.1 % resistors and the DACs' gain errors
  a.tau_coarse = 0.0;
  a.margin = 0.25;
  a.excursion_bound = 1e-11;
  a.window = 60.0;
  a.max_coarse_step = 64;
  return a;
}

// The PPS path: edges in reference periods, extended by the converter.
constexpr gpsdo::pps_config pps_config(const firmware_config& c) noexcept {
  return {c.reference_hz, c.pps_delay, 1e-4};
}

// The TCXO's unwrap: 12 MHz on 10 MHz is a period of 5/6 reference periods; it is 120 ppb
// off nominal (SiT5356 initial tolerance), so 2e-6 bounds it.
constexpr gpsdo::frequency_config tcxo_config(const firmware_config& c) noexcept {
  gpsdo::frequency_config f;
  f.reference_hz = c.reference_hz;
  f.period_num = static_cast<std::uint32_t>(c.reference_hz / 2'000'000);
  f.period_den = static_cast<std::uint32_t>(c.tcxo_hz / 2'000'000);
  f.max_offset = 2e-6;
  f.noise = 1e-9;
  return f;
}

// The Pi's clock: a crystal of the cheap kind, up to 100 ppm off with its temperature and
// its age. At 100 kHz a cycle is 10 us, so a gap of 40 ms between two edges is still counted
// across without doubt; the picker is armed every 10 ms.
constexpr gpsdo::frequency_config pi_clock_config(const firmware_config& config) noexcept {
  gpsdo::frequency_config f;
  f.reference_hz = config.reference_hz;
  if (config.pi_clock_hz > 0)
    f.period_num = static_cast<std::uint32_t>(config.reference_hz / config.pi_clock_hz);
  f.max_offset = 1e-4;
  f.noise = 10e-9;
  return f;
}

// The ensemble alongside the loop: GNSS a calibrated reference, the TCXO an oscillator,
// against the OCXO (the local clock).
constexpr gpsdo::clock_ensemble_config<2> ensemble_config(const firmware_config& c) noexcept {
  const gpsdo::discipline_config d = loop_config(c);
  gpsdo::clock_ensemble_config<2> e;
  e.local = d.ocxo;
  e.members[0].role = gpsdo::member_role::reference;
  e.members[0].variance = d.measurement_variance;
  e.members[1].role = gpsdo::member_role::oscillator;
  e.members[1].variance = c.tcxo_untrained_noise * c.tcxo_untrained_noise;
  e.members[1].noise = {0.0, c.tcxo_q1, 3 * c.tcxo_flicker * c.tcxo_flicker / c.tc_lock, 0.0};
  e.members[1].frequency_variance = 1e-12;
  e.monitor = d.monitor;
  return e;
}

} // namespace vtr::gpsdo_hat
