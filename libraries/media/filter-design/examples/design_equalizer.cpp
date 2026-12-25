// An equalizer of three filters that people ask for by name, and its curve.
#include <array>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000;
  const auto rumble = design::high_pass(rate, {.hz = 40});
  const auto warmth = design::low_shelf(rate, {.hz = 200, .db = 4});
  const auto boom = design::peaking(rate, {.hz = 100, .q = 2, .db = -6});
  if (!rumble || !warmth || !boom) {
    std::puts("a filter that this sample rate cannot have");
    return 1;
  }
  const std::array equalizer{*rumble, *warmth, *boom};
  for (const double hz : {20, 40, 60, 100, 200, 400})
    std::printf("%4.0f Hz %5.1f dB\n", hz, design::response_db(equalizer, rate, hz));
}
