// An equalizer for a dull recording of a voice, and what it does at each pitch.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vtr/filter_design/design.hpp>

using namespace vtr::filter_design;

// How much louder a section makes a tone of `hz`, in dB.
double response(const section& s, double rate, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  return 20 * std::log10(std::abs((s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2))));
}

int main() {
  const double rate = 48000; // samples a second
  const std::array bands{
      peaking(rate, 100, 0.7, -6), // less rumble: 6 dB down at 100 Hz, over a wide band
      peaking(rate, 350, 1.2, -4), // less mud
      peaking(rate, 3500, 0.9, 5), // more consonants
  };

  for (const double hz : {50, 100, 200, 350, 700, 1400, 3500, 7000, 14000}) {
    double db = 0;
    for (const auto& band : bands) {
      if (!band)
        return 1;
      db += response(*band, rate, hz);
    }
    std::printf("%5.0f Hz %+5.1f dB\n", hz, db);
  }
}
