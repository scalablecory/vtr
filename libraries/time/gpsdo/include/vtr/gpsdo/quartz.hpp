// What a clock believes of its quartz (decision 0249): a kind by its name, or the numbers of
// its data sheet.
//
//   gpsdo::quartz::ovenized                       a quartz in an oven ("OCXO")
//   gpsdo::quartz::tcxo                           one whose electronics follow the temperature
//   gpsdo::quartz::data_sheet({.at_1_s = 1e-12,   the part's own Allan deviation, which data
//                              .at_1000_s = 1e-12})   sheets print as "short term stability"
//
// The kinds are what a cheap part of the name keeps. For a better one the clock then
// promises less than it holds; for a worse one it promises too much.
#pragma once

#include <vtr/core/panic.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::gpsdo {

// By how much the rate differs from one stretch of a length to the next, as a fraction.
struct steadiness_figures {
  timebase::required<double> at_1_s, at_1000_s;

  // Not zero or less, and not a quartz whose readings at 1000 s are better than its jitter at
  // 1 s allows (a thirtieth of it).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return *at_1_s > 0 && *at_1000_s > 0 && *at_1_s < 1e-3 && *at_1000_s < 1e-3 &&
           *at_1000_s * *at_1000_s > *at_1_s * *at_1_s / 1000;
  }
};

// How a quartz behaves, as far as its clock counts on it.
struct quartz {
  // How it wanders, in the filter's terms.
  estimation::clock_noise wanders{};
  // How far a kelvin may move its rate. Used if the clock is told the temperature.
  timebase::parts per_kelvin{};

  static const quartz ovenized, tcxo;

  // Figures that are not valid() stop the program.
  static constexpr quartz data_sheet(const steadiness_figures& figures) noexcept {
    VTR_ASSERT(figures.valid());
    return through(*figures.at_1_s, *figures.at_1000_s, 1000);
  }

private:
  // White noise of the rate that gives the first figure, and a walk of the rate that makes up
  // the other one with it. The walk of the ageing is that of a good part; how large the
  // ageing is the clock finds out.
  static constexpr quartz through(double at_1_s, double later, double seconds) noexcept {
    quartz made;
    made.wanders.q1 = at_1_s * at_1_s;
    made.wanders.q2 = 3 * (later * later - made.wanders.q1 / seconds) / seconds;
    made.wanders.q3 = 1e-38;
    return made;
  }
  static constexpr quartz with(quartz made, timebase::parts per_kelvin) noexcept {
    made.per_kelvin = per_kelvin;
    return made;
  }
};

// 5e-11 at 1 s: the specification of the OSC5A2B02 on the GPSDO HAT; 5e-12 at 1000 s: the
// HAT's budget (design/hardware/gpsdo-hat.md). Twice its 2e-11 for a kelvin.
inline constexpr quartz quartz::ovenized =
    with(through(5e-11, 5e-12, 1000), timebase::parts::from_fraction(4e-11));

// 1e-10 at 1 s, at most, for Connor-Winfield's TB series, and 8e-11 at 10 s, growing, for
// Rakon's RTN5032A (design/hardware/gpsdo-hat-research/r3-timing-silicon.md). Twice its
// 20 ppb for a kelvin.
inline constexpr quartz quartz::tcxo = with(through(1e-10, 8e-11, 10), timebase::per_billion(40));

} // namespace vtr::gpsdo
