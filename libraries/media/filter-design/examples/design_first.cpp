// An equalizer for a dull recording of a voice, and what it does at each pitch.
#include <array>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000; // samples a second
  const auto rumble = design::peaking(rate, {.hz = 100, .q = 0.7, .db = -6});
  const auto mud = design::peaking(rate, {.hz = 350, .q = 1.2, .db = -4});
  const auto consonants = design::peaking(rate, {.hz = 3500, .q = 0.9, .db = 5});
  if (!rumble || !mud || !consonants) {
    std::puts("a filter that this sample rate cannot have");
    return 1;
  }

  const std::array equalizer{*rumble, *mud, *consonants};
  for (const double hz : {50, 100, 200, 350, 700, 1400, 3500, 7000, 14000})
    std::printf("%5.0f Hz %+5.1f dB\n", hz, design::response_db(equalizer, rate, hz));
}
