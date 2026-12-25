// The GPSDO HAT's simulated twin (design/hardware/gpsdo-hat.md; plan/adhoc/gpsdo-hat.md
// item L8): the board's clocks, converters, control voltage chain and temperatures, driven
// one second at a time by the firmware's loop (or a test standing in for it), with faults.
//
//   as6500_channel   one AS6500 stop channel: an edge at a time in reference periods gains
//                    the channel's delay and timing noise, falls in the period REFID counts,
//                    and its fraction is coded through (1 + gain) f + INL(f), floored to an
//                    LSB of period / divisions (the model the capture tests use)
//   efc_chain        two DAC8830 codes on one REF7040 reference (initial error, tempco,
//                    aging, noise), summed through 1 k / 100 k (with the resistors'
//                    tempcos), through the RC low-pass (exact first-order: the step's
//                    average and end value), plus the output buffer's offset and noise
//   board_thermal    the ambient (a level, a sinusoidal swing and steps) and three board
//                    nodes (OCXO flank, TCXO, reference and DACs), each a first-order lag
//                    toward the ambient plus its self-heating rise
//   tmp117_read      a TMP117 register reading: offset, noise, 7.8125 m°C LSB
//   gpsdo_hat        all of it: the OCXO (EFC from the chain, tempco at its node), the
//                    12 MHz TCXO, the GNSS receiver (sawtooth, qErr, outages, time jumps),
//                    its CLK_OUT, the two AS6500s and the PIO's coarse windows; step()
//                    returns the second's converter results as SPI bytes, the qErr and the
//                    sensor registers, plus the truth for tests
//
// Time. Simulation time t is GNSS (true) time in seconds. The OCXO's time is t + x_o(t);
// the converters' reference index 0 starts at OCXO time 0 (RSTIDX released then), and the
// PIO's 150 MHz coarse count is 0 there too, so a converter_config with coarse_at_zero = 0
// places every result. Within a second the oscillators' phases are linear (their frequency
// is held over the step). Times are split into whole seconds and a double offset, so a
// result is exact to far below the converter's LSB however long the run.
//
// What the firmware sees each second (hat_second): the events of the second (each input's
// six result bytes, CHANNELn's layout, and its coarse window in PIO ticks), the GNSS PPS of
// the second that just ended (if the receiver emitted it) with the qErr its
// $PSTMPPSDATA reported, and the three TMP117 registers. What it does: write_dacs() before
// the next step(). Faults: GNSS outages and time jumps (receiver()), a stuck or empty
// converter, an OCXO frequency step, ambient steps (thermal()).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::clocksim {

namespace hat_detail {
// floor for |x| < 2^62.
constexpr double floor(double x) noexcept {
  const double f = static_cast<double>(static_cast<std::int64_t>(x));
  return f > x ? f - 1.0 : f;
}
// An independent seed per part from one seed (splitmix64 of seed and index).
constexpr std::uint64_t seed_of(std::uint64_t seed, std::uint64_t part) noexcept {
  normal_source s(seed ^ (part * 0xd1b54a32d192ed03ull));
  return s.bits();
}
} // namespace hat_detail

// ---- The AS6500 ------------------------------------------------------------------------

// One stop result: the reference index (as many bits as the SPI read carries) and the stop
// time in LSBs.
struct tdc_result {
  std::uint32_t refid = 0;
  std::uint32_t stop = 0;
  friend constexpr bool operator==(const tdc_result&, const tdc_result&) = default;
};

struct as6500_params {
  std::uint32_t divisions = 100'000; // REFCLK_DIVISIONS: 1 ps LSB at 10 MHz
  unsigned refid_bits = 24;
  double gain = 0.0;   // the codes span divisions (1 + gain) per reference period
  double inl1 = 0.0;   // amplitude of a one-cycle INL, reference periods
  double inl64 = 0.0;  // amplitude of a 64-cycle INL (delay-line structure), periods
  double noise = 0.0;  // single-shot timing noise, rms, periods
  double offset = 0.0; // the channel's fixed delay (buffer, edge picker), periods
};

class as6500_channel {
public:
  constexpr explicit as6500_channel(const as6500_params& p) noexcept : p_(p) {}

  [[nodiscard]] constexpr const as6500_params& params() const noexcept { return p_; }
  [[nodiscard]] constexpr double inl(double f) const noexcept {
    const double w = 2 * fmath::pi * f;
    return p_.inl1 * fmath::sin(w) + p_.inl64 * fmath::sin(64 * w);
  }
  // The code of an edge at fraction f of its period: floor(((1 + gain) f + inl(f)) N),
  // clamped to [0, N).
  [[nodiscard]] constexpr std::uint32_t code(double f) const noexcept {
    const double n = static_cast<double>(p_.divisions);
    const double c = hat_detail::floor(((1 + p_.gain) * f + inl(f)) * n);
    return c < 0 ? 0u : (c >= n ? p_.divisions - 1 : static_cast<std::uint32_t>(c));
  }
  // The result for an edge at period + frac (frac in [0, 1)) of the reference timescale.
  constexpr tdc_result capture(std::int64_t period, double frac,
                               normal_source& rng) const noexcept {
    double f = frac + p_.offset + (p_.noise > 0 ? p_.noise * rng.normal() : 0.0);
    const double w = hat_detail::floor(f);
    f -= w;
    const std::int64_t p = period + static_cast<std::int64_t>(w);
    const std::uint64_t mask = (std::uint64_t{1} << p_.refid_bits) - 1;
    return {static_cast<std::uint32_t>(static_cast<std::uint64_t>(p) & mask), code(f)};
  }
  // CHANNELn's six bytes: REFID then TSTOP, three bytes each, most significant first.
  static constexpr std::array<std::uint8_t, 6> bytes(tdc_result r) noexcept {
    return {static_cast<std::uint8_t>(r.refid >> 16), static_cast<std::uint8_t>(r.refid >> 8),
            static_cast<std::uint8_t>(r.refid),       static_cast<std::uint8_t>(r.stop >> 16),
            static_cast<std::uint8_t>(r.stop >> 8),   static_cast<std::uint8_t>(r.stop)};
  }
  // What an empty FIFO reads (all ones).
  static constexpr std::array<std::uint8_t, 6> empty_bytes() noexcept {
    return {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  }

private:
  as6500_params p_;
};

// ---- The EFC chain ---------------------------------------------------------------------

// Defaults: the HAT's values (hardware/gpsdo-hat/design/notes_ocxo.md, "Control voltage";
// design/hardware/gpsdo-hat-research/r5-analog-power.md). Noise is white per step, its
// rms for a 1 s average (from the 0.1 to 10 Hz p-p figures, p-p = 6.6 rms).
struct efc_chain_params {
  double vref = 4.096;               // REF7040 nominal output, V
  double vref_error = 0.0;           // its initial error, fraction
  double vref_tempco = 2e-6;         // per K about temp_ref (r5)
  double vref_aging = 37e-6 / 3.6e6; // per s (37 ppm / 1000 h, r5)
  double vref_noise = 0.23e-6 / 6.6; // rms fraction (0.23 ppm p-p, ratiometric)
  double temp_ref = 25.0;            // where the tempcos are zero, degrees C
  double coarse_gain = 0.0;          // DAC gain errors, fraction
  double fine_gain = 0.0;
  double dac_inl = 0.0;                  // LSB: a bow of this height mid-scale (DAC8830: 1)
  double r_coarse = 1e3, r_fine = 100e3; // summing resistors, ohm
  double r_tempco_coarse = 0.0, r_tempco_fine = 0.0; // per K (their mismatch matters)
  double r_filter = 47e3, c_filter = 440e-9;         // the low-pass, ohm and F
  double offset = 7e-6;                              // V: the output buffer's bias current x 47 k
  double noise = 0.57e-6 / 6.6; // V rms at the pin, every source but the reference
  double v_max = 4.0;           // the OCXO's EFC input limit, V
};

class efc_chain {
public:
  static constexpr double full_scale = 65536.0; // DAC8830: Vout = Vref code / 2^16

  constexpr efc_chain(const efc_chain_params& p, std::uint64_t seed) noexcept : p_(p), rng_(seed) {}

  // The coarse DAC's summing weight a = Rf / (Rc + Rf) at temperature temp.
  [[nodiscard]] constexpr double weight(double temp) const noexcept {
    const double dt = temp - p_.temp_ref;
    const double rc = p_.r_coarse * (1 + p_.r_tempco_coarse * dt);
    const double rf = p_.r_fine * (1 + p_.r_tempco_fine * dt);
    return rf / (rc + rf);
  }
  // The filter's time constant: the 47 k plus the summing node's source resistance.
  [[nodiscard]] constexpr double tau() const noexcept {
    const double rs = p_.r_coarse * p_.r_fine / (p_.r_coarse + p_.r_fine);
    return (p_.r_filter + rs) * p_.c_filter;
  }
  // The settled pin voltage for two codes with the reference at vref, noise-free.
  [[nodiscard]] constexpr double settled(std::uint16_t coarse, std::uint16_t fine, double vref,
                                         double temp) const noexcept {
    const double a = weight(temp);
    return a * dac(vref, coarse, p_.coarse_gain) + (1 - a) * dac(vref, fine, p_.fine_gain) +
           p_.offset;
  }
  // The same at the nominal reference and temp_ref: what the firmware's design values give.
  [[nodiscard]] constexpr double nominal(std::uint16_t coarse, std::uint16_t fine) const noexcept {
    return settled(coarse, fine, p_.vref, p_.temp_ref);
  }

  // Advances dt seconds with the codes held and the reference (and resistors) at
  // temperature temp; returns the pin voltage averaged over the step.
  constexpr double step(double dt, std::uint16_t coarse, std::uint16_t fine, double temp) noexcept {
    const double t_mid = t_ + 0.5 * dt;
    t_ += dt;
    const double scale = 1.0 / fmath::sqrt(dt); // white noise averaged over dt
    const double vr =
        p_.vref *
        (1 + p_.vref_error + p_.vref_tempco * (temp - p_.temp_ref) + p_.vref_aging * t_mid) *
        (1 + p_.vref_noise * scale * rng_.normal());
    const double target = settled(coarse, fine, vr, temp) - p_.offset;
    const double q = dt / tau();
    const double e = fmath::exp(-q);
    const double w = -fmath::expm1(-q) / q;
    const double avg = target + (v_ - target) * w;
    v_ = target + (v_ - target) * e;
    double out = avg + p_.offset + p_.noise * scale * rng_.normal();
    out = out < 0 ? 0 : (out > p_.v_max ? p_.v_max : out);
    last_ = out;
    return out;
  }
  [[nodiscard]] constexpr double voltage() const noexcept { return last_; }
  [[nodiscard]] constexpr const efc_chain_params& params() const noexcept { return p_; }

private:
  [[nodiscard]] constexpr double dac(double vref, std::uint16_t code, double gain) const noexcept {
    const double c = static_cast<double>(code);
    const double bow = p_.dac_inl * fmath::sin(fmath::pi * c / full_scale);
    return vref * (c + bow) / full_scale * (1 + gain);
  }

  efc_chain_params p_;
  normal_source rng_;
  double v_ = 0.0; // the filter capacitor: 0 V at power-up (both DACs reset to code 0)
  double last_ = 0.0;
  double t_ = 0.0;
};

// ---- Temperature -----------------------------------------------------------------------

struct thermal_node {
  double rise = 0.0;  // settled self-heating above the ambient, K
  double tau = 600.0; // first-order time constant, s
};

struct thermal_params {
  double ambient = 25.0;
  double swing = 0.0;            // a sinusoidal room: amplitude, K
  double swing_period = 86400.0; // s
  // The sensors' places (TMP117 0x48, 0x49, 0x4A). Illustrative: the OCXO's flank warms
  // with its oven, the TCXO sits near the synthesizer and converters.
  thermal_node ocxo{12.0, 900.0};
  thermal_node tcxo{6.0, 300.0};
  thermal_node reference{4.0, 300.0};
};

enum class hat_sensor : std::uint8_t { ocxo = 0, tcxo = 1, reference = 2 };

class board_thermal {
public:
  constexpr explicit board_thermal(const thermal_params& p) noexcept : p_(p) {
    for (double& n : node_)
      n = ambient(0.0); // a cold board
  }
  // From time t on the ambient is dT higher (at most 8 steps; returns whether kept).
  constexpr bool add_step(double t, double dT) noexcept {
    if (steps_ >= 8)
      return false;
    step_[steps_++] = {t, dT};
    return true;
  }
  [[nodiscard]] constexpr double ambient(double t) const noexcept {
    double a = p_.ambient;
    if (p_.swing != 0.0)
      a += p_.swing * fmath::sin(2 * fmath::pi * reduce(t / p_.swing_period));
    for (std::size_t i = 0; i < steps_; ++i)
      if (t >= step_[i].t)
        a += step_[i].dT;
    return a;
  }
  // Advances dt seconds: each node relaxes toward the ambient at the step's end plus rise.
  constexpr void step(double dt) noexcept {
    t_ += dt;
    const double amb = ambient(t_);
    const thermal_node* nodes[3] = {&p_.ocxo, &p_.tcxo, &p_.reference};
    for (std::size_t i = 0; i < 3; ++i) {
      const double target = amb + nodes[i]->rise;
      node_[i] = target + (node_[i] - target) * fmath::exp(-dt / nodes[i]->tau);
    }
  }
  [[nodiscard]] constexpr double temperature(hat_sensor s) const noexcept {
    return node_[static_cast<std::size_t>(s)];
  }
  [[nodiscard]] constexpr double time() const noexcept { return t_; }
  [[nodiscard]] constexpr const thermal_params& params() const noexcept { return p_; }

private:
  static constexpr double reduce(double cycles) noexcept { // to [0, 1)
    return cycles - hat_detail::floor(cycles);
  }
  thermal_params p_;
  double node_[3]{};
  double t_ = 0.0;
  struct ambient_step {
    double t, dT;
  } step_[8]{};
  std::size_t steps_ = 0;
};

// TMP117 (TI SNOSD82D): 16-bit two's complement, 7.8125 m°C per LSB; accuracy +/-0.1 °C
// (-20 to 50 °C) is the offset, the conversion noise the noise.
struct tmp117_params {
  double offset = 0.0; // K
  double noise = 0.0;  // K rms per reading
};
inline constexpr double tmp117_lsb = 0.0078125;

constexpr std::int16_t tmp117_read(const tmp117_params& p, double celsius,
                                   normal_source& rng) noexcept {
  const double v = (celsius + p.offset + (p.noise > 0 ? p.noise * rng.normal() : 0.0)) / tmp117_lsb;
  const double r = hat_detail::floor(v + 0.5);
  return static_cast<std::int16_t>(r < -32768.0 ? -32768.0 : (r > 32767.0 ? 32767.0 : r));
}
constexpr double tmp117_celsius(std::int16_t reg) noexcept {
  return static_cast<double>(reg) * tmp117_lsb;
}

// ---- The HAT ---------------------------------------------------------------------------

// The inputs the twin models, and where they are measured (TDC, channel; 1-based, as the
// profile's "Measurement channels" table). The ensemble outputs' read-backs and the Pi's
// marker are not modelled.
enum class hat_input : std::uint8_t {
  gnss_pps = 0,
  clk_out = 1,
  tcxo = 2,
  ocxo_pps = 3,
  pi_clock = 4
};
inline constexpr std::size_t hat_inputs = 5;

struct hat_channel {
  std::uint8_t tdc;
  std::uint8_t channel;
};
constexpr hat_channel channel_of(hat_input i) noexcept {
  switch (i) {
  case hat_input::gnss_pps:
    return {1, 1};
  case hat_input::clk_out:
    return {1, 3};
  case hat_input::tcxo:
    return {1, 4};
  case hat_input::ocxo_pps:
    return {2, 4};
  case hat_input::pi_clock:
    return {2, 1};
  }
  return {0, 0};
}

enum class converter_fault : std::uint8_t {
  none,
  stuck, // every channel of the converter repeats its last result
  empty, // every read finds the FIFO empty
};

struct hat_event {
  hat_input input{};
  std::array<std::uint8_t, 6> result{}; // CHANNELn's bytes as read over SPI
  // The PIO's coarse window, in ticks of its clock since OCXO time 0: the edge came no
  // earlier than `earliest` and no later than `earliest + span`.
  std::int64_t earliest = 0;
  std::int64_t span = 0;
};

struct hat_truth {
  double ocxo_phase = 0.0;     // x_o at the second's end (OCXO time minus true time), s
  double ocxo_frequency = 0.0; // its mean fractional frequency over the second
  double tcxo_phase = 0.0;     // the TCXO's, likewise
  double tcxo_frequency = 0.0;
  double pi_phase = 0.0; // the Pi's crystal's, likewise
  double pi_frequency = 0.0;
  double pps_error = 0.0;   // the GNSS edge's emitted time minus the true second, s
  double efc_voltage = 0.0; // the pin voltage averaged over the second
  double ambient = 0.0;
  std::array<double, 3> temperature{}; // the three nodes, degrees C
};

inline constexpr std::size_t hat_max_events = 256;

struct hat_second {
  std::int64_t second = 0; // the true time at the second's end; its GNSS PPS is this second's
  bool pps = false;        // the receiver emitted that edge (its event is in events())
  bool qerr_valid = false; // its $PSTMPPSDATA reported a quantization error
  double qerr = 0.0;       // s: add to the edge's time to correct it
  std::array<std::int16_t, 3> tmp117{}; // 0x48 (OCXO), 0x49 (TCXO), 0x4A (reference)
  hat_truth truth{};
  std::size_t count = 0;
  std::array<hat_event, hat_max_events> event{};
  [[nodiscard]] constexpr std::span<const hat_event> events() const noexcept {
    return {event.data(), count};
  }
};

struct hat_params {
  // The OCXO (CTI OSC5A2B02): its free-running model, then the EFC: y += k1 (V - v0) +
  // k2 (V - v0)^2, v0 the pin voltage at which the warm unit at its temp_ref, unaged, is on
  // frequency.
  oscillator_params ocxo{};
  double efc_gain = 1e-6; // per V (r5: about 1 ppm/V; each unit is a bench figure)
  double efc_gain2 = 0.0; // per V^2
  double efc_nominal = 2.2;
  oscillator_params tcxo{};
  std::uint64_t tcxo_hz = 12'000'000;
  receiver_params receiver{};
  oscillator_params clk_out{}; // the receiver's CLK_OUT against true time
  double clk_out_jitter = 0.0; // white PM per edge, s rms
  std::uint64_t clk_out_hz = 10'000'000;
  // The Pi's crystal, against true time, and the clock that the Pi makes of it on its pin:
  // cycle 0 begins at the crystal's time 0. 0 Hz is no clock there.
  oscillator_params pi_crystal{};
  double pi_clock_jitter = 0.0; // white PM per edge, s rms
  std::uint64_t pi_clock_hz = 0;
  efc_chain_params efc{};
  thermal_params thermal{};
  std::array<tmp117_params, 3> sensors{};
  std::array<as6500_params, hat_inputs> tdc{}; // per input, in hat_input order
  std::uint64_t reference_hz = 10'000'000;     // the converters' reference: the OCXO
  std::uint64_t pio_hz = 150'000'000;          // the coarse count (PIO on the system clock)
  std::uint32_t tcxo_picks = 100;              // edge-picker arms per second (<= 120 each)
  std::uint32_t clk_out_picks = 10;
  std::uint32_t pi_clock_picks = 100;
  bool ocxo_pps = true; // the OCXO PPS read-back (TDC2.ch4)
};

// The HAT as designed, with illustrative values where the parts' figures are bench items
// (each named; the README lists the sources).
constexpr hat_params hat_defaults() noexcept {
  hat_params p;
  // OCXO: ADEV(1 s) 3e-11 (the profile's specification is <= 5e-11), flicker floor 5e-12,
  // aging 5e-10/day, a warm-up of 2e-7 decaying over 300 s, 2e-11/K at its flank sensor
  // (whose settled temperature is the reference), EFC 1 ppm/V with a little curvature.
  p.ocxo.y0 = 0.0;
  p.ocxo.drift = 5e-10 / 86400.0;
  p.ocxo.noise = {0.0, 9e-22, 1e-30, 0.0};
  p.ocxo.flicker_fm = 5e-12;
  p.ocxo.warmup_amplitude = 2e-7;
  p.ocxo.warmup_time = 300.0;
  p.ocxo.temp_coeff = 2e-11;
  p.ocxo.temp_ref = 37.0; // 25 °C ambient plus the flank's 12 K rise
  p.efc_gain = 1e-6;
  p.efc_gain2 = 2e-8;
  p.efc_nominal = 2.2;
  // TCXO (SiTime SiT5356, r3): 120 ppb off, ADEV 3e-11 at 1 s and 1.5e-11 at 10 s, 0.9 ppb/K
  // typical slope, 1 ppb/day aging.
  p.tcxo.y0 = 1.2e-7;
  p.tcxo.drift = 1e-9 / 86400.0;
  p.tcxo.noise = {0.0, 9e-22, 0.0, 0.0};
  p.tcxo.flicker_fm = 1.2e-11;
  p.tcxo.temp_coeff = 0.9e-9;
  p.tcxo.temp_ref = 31.0;
  // Receiver (Quectel LC99T, r1): the PPS grid is 64 f0 = 65.472 MHz; its clock advances
  // 0.16 of a period a second (PPS_ClockFreq 65473971.84 Hz in the protocol spec's
  // example); 13.6 ns rms after the sawtooth correction (the profile's budget bound);
  // qErr reported to 0.5 ns (bench); 50 ns of cable, receiver and buffer delay; L1 + L5
  // removes the ionosphere.
  p.receiver.clock_period = 1.0 / 65.472e6;
  p.receiver.clock_y = 0.16 / 65.472e6;
  p.receiver.noise = 13.6e-9;
  p.receiver.bias = 50e-9;
  p.receiver.qerr_noise = 0.5e-9;
  p.receiver.reports_qerr = true;
  // CLK_OUT: steered to GNSS, its jitter and wander unpublished (bench).
  p.clk_out.noise = {0.0, 1e-20, 1e-26, 0.0};
  p.clk_out_jitter = 1e-9;
  // The Pi's crystal, a cheap one: 12 ppm off, moving with the board's load (bench). Its
  // clock is off until a scenario gives it a frequency.
  p.pi_crystal.y0 = 1.2e-5;
  p.pi_crystal.noise = {0.0, 1e-20, 1e-20, 0.0};
  p.pi_clock_jitter = 0.5e-9;
  // AS6500 (DS000640): 20 ps rms single shot, INL within 20 ps, a residual gain error after
  // its own calibration; the channels' fixed delays (buffer, picker) of a few ns.
  constexpr double ps = 1e-12 * 1e7; // a picosecond in 10 MHz periods
  for (auto& t : p.tdc) {
    t.gain = -5e-4;
    t.inl1 = 15 * ps;
    t.inl64 = 5 * ps;
    t.noise = 20 * ps;
  }
  p.tdc[static_cast<std::size_t>(hat_input::gnss_pps)].offset = 3000 * ps;
  p.tdc[static_cast<std::size_t>(hat_input::clk_out)].offset = 2000 * ps;
  p.tdc[static_cast<std::size_t>(hat_input::tcxo)].offset = 2000 * ps;
  p.tdc[static_cast<std::size_t>(hat_input::ocxo_pps)].offset = 4000 * ps;
  p.tdc[static_cast<std::size_t>(hat_input::pi_clock)].offset = 2000 * ps;
  // The summing resistors: 0.1 % parts, their tempcos within 25 ppm/K of each other.
  p.efc.r_coarse = 1000.6;
  p.efc.r_fine = 99'950.0;
  p.efc.r_tempco_coarse = 15e-6;
  p.efc.r_tempco_fine = -10e-6;
  p.efc.vref_error = 2e-4;
  p.efc.coarse_gain = 3e-4;
  p.efc.fine_gain = -2e-4;
  p.efc.dac_inl = 1.0;
  // TMP117: within its +/-0.1 °C accuracy, about one LSB of noise.
  p.sensors[0] = {0.05, 0.004};
  p.sensors[1] = {-0.08, 0.004};
  p.sensors[2] = {0.03, 0.004};
  return p;
}

class gpsdo_hat {
public:
  constexpr gpsdo_hat(const hat_params& p, std::uint64_t seed) noexcept
      : p_(p), ocxo_(p.ocxo, hat_detail::seed_of(seed, 1)),
        tcxo_(p.tcxo, hat_detail::seed_of(seed, 2)), rx_(p.receiver, hat_detail::seed_of(seed, 3)),
        clk_(p.clk_out, hat_detail::seed_of(seed, 4)),
        pi_(p.pi_crystal, hat_detail::seed_of(seed, 8)), efc_(p.efc, hat_detail::seed_of(seed, 5)),
        thermal_(p.thermal),
        tdc_{as6500_channel(p.tdc[0]), as6500_channel(p.tdc[1]), as6500_channel(p.tdc[2]),
             as6500_channel(p.tdc[3]), as6500_channel(p.tdc[4])},
        rng_(hat_detail::seed_of(seed, 6)), sensor_rng_(hat_detail::seed_of(seed, 7)) {
    for (auto& l : last_)
      l = as6500_channel::empty_bytes();
  }

  // The two DAC8830s' codes from now on (both reset to 0 at power-up).
  constexpr void write_dacs(std::uint16_t coarse, std::uint16_t fine) noexcept {
    coarse_ = coarse;
    fine_ = fine;
  }
  [[nodiscard]] constexpr std::uint16_t coarse_code() const noexcept { return coarse_; }
  [[nodiscard]] constexpr std::uint16_t fine_code() const noexcept { return fine_; }

  // One second, [k, k + 1) of true time; the returned record (valid until the next step)
  // ends with the GNSS PPS of second k + 1.
  constexpr const hat_second& step() noexcept {
    const std::int64_t k = k_;
    thermal_.step(1.0);
    const double t_ocxo = thermal_.temperature(hat_sensor::ocxo);
    const double t_tcxo = thermal_.temperature(hat_sensor::tcxo);
    const double t_ref = thermal_.temperature(hat_sensor::reference);
    const double v = efc_.step(1.0, coarse_, fine_, t_ref);
    const double dv = v - p_.efc_nominal;
    const double y_efc = p_.efc_gain * dv + p_.efc_gain2 * dv * dv;
    const double xo0 = ocxo_.phase(), xt0 = tcxo_.phase(), xc0 = clk_.phase();
    ocxo_.step(1.0, t_ocxo, 0.0, y_efc);
    tcxo_.step(1.0, t_tcxo);
    clk_.step(1.0);
    const double xp0 = pi_.phase();
    pi_.step(1.0);
    const double yo = ocxo_.phase() - xo0, yt = tcxo_.phase() - xt0, yc = clk_.phase() - xc0;
    const double yp = pi_.phase() - xp0;

    out_.count = 0;
    const auto pio = static_cast<double>(p_.pio_hz);
    // Every edge picker is armed together: the TCXO's arms, and CLK_OUT's on a subset.
    const std::uint32_t nt = p_.tcxo_picks, nc = p_.clk_out_picks;
    for (std::uint32_t j = 0; j < nt; ++j)
      pick(hat_input::tcxo, k, (j + 0.5) / nt, xo0, yo, xt0, yt, p_.tcxo_hz, 0.0);
    for (std::uint32_t j = 0; j < nc; ++j)
      pick(hat_input::clk_out, k, (j + 0.5) / nc, xo0, yo, xc0, yc, p_.clk_out_hz,
           p_.clk_out_jitter);
    if (p_.pi_clock_hz > 0)
      for (std::uint32_t j = 0; j < p_.pi_clock_picks; ++j)
        pick(hat_input::pi_clock, k, (j + 0.5) / p_.pi_clock_picks, xo0, yo, xp0, yp,
             p_.pi_clock_hz, p_.pi_clock_jitter);
    // The OCXO PPS: the PIO's pulse retimed on the OCXO edge of its second k + 1.
    if (p_.ocxo_pps) {
      const std::int64_t tick = (k + 1) * static_cast<std::int64_t>(p_.pio_hz);
      capture(hat_input::ocxo_pps, k + 1, 0.0, tick - 2, 5);
    }
    // The GNSS PPS of second k + 1, captured on a GPIO (two-tick synchronizer) and TDC1.ch1.
    const pps_edge e = rx_.pps(k + 1);
    out_.pps = e.valid;
    out_.qerr_valid = e.valid && p_.receiver.reports_qerr;
    out_.qerr = out_.qerr_valid ? e.qerr : 0.0;
    if (e.valid) {
      const double d = e.error + ocxo_.phase() + yo * e.error; // OCXO time less k + 1
      const std::int64_t tick = (k + 1) * static_cast<std::int64_t>(p_.pio_hz) +
                                static_cast<std::int64_t>(hat_detail::floor(d * pio));
      capture(hat_input::gnss_pps, k + 1, d, tick - 2, 5);
    }
    for (std::size_t i = 0; i < 3; ++i)
      out_.tmp117[i] =
          tmp117_read(p_.sensors[i], thermal_.temperature(static_cast<hat_sensor>(i)), sensor_rng_);
    out_.truth.ocxo_phase = ocxo_.phase();
    out_.truth.ocxo_frequency = yo;
    out_.truth.tcxo_phase = tcxo_.phase();
    out_.truth.tcxo_frequency = yt;
    out_.truth.pi_phase = pi_.phase();
    out_.truth.pi_frequency = yp;
    out_.truth.pps_error = e.valid ? e.error : 0.0;
    out_.truth.efc_voltage = v;
    out_.truth.ambient = thermal_.ambient(thermal_.time());
    out_.truth.temperature = {t_ocxo, t_tcxo, t_ref};
    ++k_;
    out_.second = k_;
    return out_;
  }

  // Faults and scenario controls.
  constexpr gnss_receiver& receiver() noexcept { return rx_; }
  constexpr board_thermal& thermal() noexcept { return thermal_; }
  constexpr void set_converter_fault(std::uint8_t tdc, converter_fault f) noexcept {
    if (tdc == 1 || tdc == 2)
      fault_[tdc - 1] = f;
  }
  constexpr void ocxo_frequency_step(double dy) noexcept { ocxo_.jump_frequency(dy); }
  // The Pi's clock from the next second on, 0 for none. The crystal goes on meanwhile.
  constexpr void set_pi_clock(std::uint64_t hz) noexcept { p_.pi_clock_hz = hz; }

  // Truth, for tests.
  [[nodiscard]] constexpr std::int64_t now() const noexcept { return k_; }
  [[nodiscard]] constexpr const oscillator& ocxo() const noexcept { return ocxo_; }
  [[nodiscard]] constexpr const oscillator& tcxo() const noexcept { return tcxo_; }
  [[nodiscard]] constexpr const efc_chain& efc() const noexcept { return efc_; }
  [[nodiscard]] constexpr const hat_params& params() const noexcept { return p_; }
  [[nodiscard]] constexpr const hat_second& last() const noexcept { return out_; }

private:
  // A result on `input` for an edge at OCXO time s + d (s whole seconds, d small).
  constexpr void capture(hat_input input, std::int64_t s, double d, std::int64_t earliest,
                         std::int64_t span) noexcept {
    if (out_.count >= hat_max_events)
      return;
    const auto i = static_cast<std::size_t>(input);
    const double pd = d * static_cast<double>(p_.reference_hz);
    const double w = hat_detail::floor(pd);
    const std::int64_t period =
        s * static_cast<std::int64_t>(p_.reference_hz) + static_cast<std::int64_t>(w);
    const tdc_result r = tdc_[i].capture(period, pd - w, rng_);
    hat_event& ev = out_.event[out_.count++];
    ev.input = input;
    ev.earliest = earliest;
    ev.span = span;
    switch (fault_[channel_of(input).tdc - 1]) {
    case converter_fault::none:
      last_[i] = as6500_channel::bytes(r);
      ev.result = last_[i];
      break;
    case converter_fault::stuck:
      ev.result = last_[i];
      break;
    case converter_fault::empty:
      ev.result = as6500_channel::empty_bytes();
      break;
    }
  }

  // An edge picker armed at the first PIO tick after true time k + u passes the first
  // edge of an input (phase x0 + y u against true time at k + u, frequency hz) after it.
  constexpr void pick(hat_input input, std::int64_t k, double u, double xo0, double yo, double x0,
                      double y, std::uint64_t hz, double jitter) noexcept {
    const auto pio = static_cast<double>(p_.pio_hz);
    const double a_rel = hat_detail::floor((u + xo0 + yo * u) * pio) + 1; // ticks after OCXO k
    const double u_a = (a_rel / pio - xo0) / (1 + yo);                    // its true time
    const double c = (u_a + x0 + y * u_a) * static_cast<double>(hz);      // input cycles
    const double ahead = hat_detail::floor(c) + 1 - c;                    // (0, 1]
    double u_e = u_a + ahead / static_cast<double>(hz) / (1 + y);
    if (jitter > 0)
      u_e += jitter * rng_.normal();
    const double d = u_e + xo0 + yo * u_e;
    const std::int64_t earliest =
        k * static_cast<std::int64_t>(p_.pio_hz) + static_cast<std::int64_t>(a_rel);
    const auto per = static_cast<std::int64_t>(p_.pio_hz / hz) + 1; // ticks per input period
    capture(input, k, d, earliest, per + 3);
  }

  hat_params p_;
  oscillator ocxo_, tcxo_;
  gnss_receiver rx_;
  oscillator clk_, pi_;
  efc_chain efc_;
  board_thermal thermal_;
  std::array<as6500_channel, hat_inputs> tdc_;
  normal_source rng_, sensor_rng_;
  std::array<std::array<std::uint8_t, 6>, hat_inputs> last_{};
  converter_fault fault_[2]{converter_fault::none, converter_fault::none};
  std::uint16_t coarse_ = 0, fine_ = 0;
  std::int64_t k_ = 0;
  hat_second out_{};
};

} // namespace vtr::clocksim
