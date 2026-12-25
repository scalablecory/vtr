// Kinds of quartz by their names, for the simulated oscillator (decision 0249):
// quartz::watch_crystal, plain_crystal, tcxo and ocxo, each a `quartz` whose fields are
// what data sheets print. Copy one and change a field for a better or a worse one:
//
//   auto cheap = clocksim::quartz::ocxo;
//   cheap.floor = 2e-11;
//
// Each number says where it is from. One that no data sheet gives is an order of
// magnitude and says so. These are the quartzes that a test runs against; what a clock
// believes of its quartz is another set of numbers (gpsdo::quartz), so that the test can
// tell when the two disagree.
#pragma once

#include <cstdint>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::clocksim {

// What `oscillator` computes with: seconds, squares and fractions.
struct oscillator_params {
  double y0 = 0.0;                 // initial fractional frequency offset
  double drift = 0.0;              // aging, 1/s
  estimation::clock_noise noise{}; // r is unused here (that is measurement noise)
  double flicker_fm = 0.0;         // flicker FM Allan deviation floor
  double warmup_amplitude = 0.0;   // y(t) includes A exp(-t / T)
  double warmup_time = 600.0;
  double temp_coeff = 0.0;  // per kelvin, about temp_ref
  double temp_coeff2 = 0.0; // per kelvin^2
  double temp_ref = 25.0;
  // EFC: y += e0 + e1 u + e2 u^2, u = code normalized to [-1, 1] over the DAC range.
  double efc0 = 0.0, efc1 = 0.0, efc2 = 0.0;
  std::int64_t code_min = 0, code_max = 1;
};

// A kind of quartz, in the words of a data sheet. What is left out is perfect.
struct quartz {
  // The kinds; their numbers are below.
  static const quartz watch_crystal, plain_crystal, tcxo, ocxo;

  const char* name = "a quartz";
  timebase::rate runs{};     // how wrong all of them run when new
  timebase::parts box{};     // and how far one differs from the next (one standard deviation)
  timebase::rate ages{};     // what a day adds to its rate
  double at_1_s = 0.0;       // the Allan deviation at one second
  double floor = 0.0;        // the lowest that it gets, over some minutes
  timebase::parts wanders{}; // how far its rate walks away in a day (one standard deviation)
  timebase::parts per_kelvin{};
  timebase::parts per_kelvin_squared{};
  double steady_at = 25.0;    // where the two are measured from, degrees C
  timebase::parts warms_up{}; // how much too fast it is when switched on
  timebase::fine_duration warms_up_in = timebase::s(600); // less by 2.7 each time
  timebase::parts pull{}; // what the DAC does to its rate, from the middle to either end
  std::int64_t lowest = 0, highest = 65535; // the DAC's range

  // The same in the oscillator's terms, for the one that is so many `box` faster than most.
  [[nodiscard]] constexpr oscillator_params picked_by(double one_of_the_box) const noexcept {
    constexpr double day = 86400.0;
    oscillator_params p;
    p.y0 = runs.fast().fraction() + one_of_the_box * box.fraction();
    p.drift = ages.fast().fraction() / day;
    p.noise.q1 = at_1_s * at_1_s;
    p.noise.q2 = wanders.fraction() * wanders.fraction() / day;
    p.flicker_fm = floor;
    p.warmup_amplitude = warms_up.fraction();
    p.warmup_time = warms_up_in.seconds();
    p.temp_coeff = per_kelvin.fraction();
    p.temp_coeff2 = per_kelvin_squared.fraction();
    p.temp_ref = steady_at;
    p.efc1 = pull.fraction();
    p.code_min = lowest;
    p.code_max = highest;
    return p;
  }
};

// The 32,768 Hz tuning fork of a watch or a microcontroller's RTC. 20 ppm, 3 ppm in the
// first year at most and the curve of 0.034 ppm/K^2 about 25 C are what such parts' data
// sheets print. Its jitter and its wander are on none: orders of magnitude.
inline constexpr quartz quartz::watch_crystal{
    .name = "watch crystal",
    .box = timebase::per_million(10),
    .ages = timebase::fast(timebase::per_billion(3)),
    .at_1_s = 1e-9,
    .wanders = timebase::per_billion(30),
    .per_kelvin_squared = timebase::per_billion(-34),
};

// The crystal beside a processor. 20 ppm new and 3 ppm a year are what data sheets print;
// they give 30 ppm over all temperatures, of which 0.3 ppm/K near 25 C is a rough share.
// Jitter and wander: orders of magnitude.
inline constexpr quartz quartz::plain_crystal{
    .name = "plain crystal",
    .box = timebase::per_million(10),
    .ages = timebase::fast(timebase::per_billion(8)),
    .at_1_s = 3e-10,
    .wanders = timebase::per_billion(50),
    .per_kelvin = timebase::per_million(0.3),
};

// A crystal whose electronics take the temperature out. 4e-11 at 1 s and 20 ppb/K: Rakon's
// RTN5032A (design/hardware/gpsdo-hat-research/r3-timing-silicon.md). 1 ppm when new and in
// a year is the usual line of a data sheet. The floor and the wander: orders of magnitude.
inline constexpr quartz quartz::tcxo{
    .name = "TCXO",
    .box = timebase::per_million(0.5),
    .ages = timebase::fast(timebase::per_billion(3)),
    .at_1_s = 4e-11,
    .floor = 3e-11,
    .wanders = timebase::per_billion(2),
    .per_kelvin = timebase::per_billion(20),
    .pull = timebase::per_million(5),
};

// A crystal in an oven, as the GPSDO HAT's: 3e-11 at 1 s where its specification promises
// 5e-11, 5e-10 a day, and 2e-7 too fast until it is warm. The floor, 2e-11/K, the box and
// the wander: orders of magnitude (design/hardware/gpsdo-hat.md). The DAC is one that uses
// its whole range for a tenth of a ppm to each side.
inline constexpr quartz quartz::ocxo{
    .name = "OCXO",
    .box = timebase::per_billion(20),
    .ages = timebase::fast(timebase::per_billion(0.5)),
    .at_1_s = 3e-11,
    .floor = 5e-12,
    .wanders = timebase::per_billion(0.05),
    .per_kelvin = timebase::per_billion(0.02),
    .warms_up = timebase::per_billion(200),
    .warms_up_in = timebase::s(300),
    .pull = timebase::per_million(0.1),
};

} // namespace vtr::clocksim
