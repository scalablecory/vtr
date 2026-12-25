// The filters by name, all at 1 kHz, and what is left of a tone at nine pitches.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000;
  // guide: shapes
  const auto low = design::low_pass(rate, {.hz = 1000});
  const auto high = design::high_pass(rate, {.hz = 1000});
  const auto whistle = design::notch(rate, {.hz = 1000, .q = 10});
  const auto band = design::band_pass(rate, {.hz = 1000, .q = 2});
  const auto bright = design::high_shelf(rate, {.hz = 1000, .db = 6});
  const auto steep = design::butterworth_low_pass<4>(rate, 1000); // two sections
  // guide: end
  if (!low || !high || !whistle || !band || !bright || !steep)
    return 1;

  std::puts("             low    high   notch    band   shelf   steep");
  for (const double hz : {125, 250, 500, 900, 1000, 1100, 2000, 4000, 8000}) {
    std::printf("%5.0f Hz", hz);
    for (const std::span<const design::section> filter :
         {std::span(&*low, 1), std::span(&*high, 1), std::span(&*whistle, 1), std::span(&*band, 1),
          std::span(&*bright, 1), std::span<const design::section>(*steep)}) {
      const double db = std::max(design::response_db(filter, rate, hz), -100.0);
      std::printf("  %6d", int(std::lround(db)));
    }
    std::puts("");
  }
}
