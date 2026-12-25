// How far the two knobs go, for a program that draws them, and what they do at each pitch.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/contour/enhancer.hpp>
#include <vtr/filter_design/response.hpp>

namespace contour = vtr::contour;

int main() {
  // guide: range
  for (const int rate : {16000, 44100, 48000, 96000})
    if (const auto knobs = contour::range(rate))
      std::printf("%5d Hz: bass %+5.1f to %+.1f dB, treble %+.1f to %+.1f dB\n", rate,
                  knobs->bass_db.least, knobs->bass_db.most, knobs->treble_db.least,
                  knobs->treble_db.most);
  // guide: end

  std::puts("\nbass treble   30 Hz  60 Hz 120 Hz 400 Hz  1 kHz  3 kHz  8 kHz 16 kHz");
  for (const auto [bass, treble] :
       {std::array{-10, 0}, {-5, 0}, {0, 0}, {3, 0}, {5, 0}, {0, 2}, {0, 4}, {0, 6}, {5, 4}}) {
    const auto knobs = contour::knobs_for(48000, bass, treble);
    if (!knobs)
      return 1;
    const auto filters = contour::prepare(48000, *knobs);
    if (!filters)
      return 1;
    const auto at = [&](double hz) {
      return vtr::filter_design::response_db(
          std::span<const vtr::signal_filter::section_coefficients>(*filters), 48000, hz);
    };
    std::printf("%4d %6d ", bass, treble);
    for (const double hz : {30, 60, 120, 400, 1000, 3000, 8000, 16000})
      std::printf(" %+6.1f", std::round(10 * (at(hz) - at(1000))) / 10 + 0.0);
    std::puts("");
  }
}
