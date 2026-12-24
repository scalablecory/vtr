// Settings that make no curve, and levels that have no answer.
#include <cstdio>
#include <vtr/gain_curve/compression.hpp>

namespace curve = vtr::gain_curve;

int main() {
  const auto show = [](const char* what, const auto& result) {
    if (result)
      std::printf("%-26s takes off %.1f dB\n", what, *result);
    else
      std::printf("%-26s %s\n", what,
                  result.error() == curve::error::invalid_parameter ? "refused: the settings"
                                                                    : "refused: the level");
  };
  // guide: mistakes
  show("the defaults, at 0 dB", curve::reduction({}, 0));
  show("  without their 6 dB limit", curve::reduction({.range_db = 60}, 0));
  show("a ratio of 0.5", curve::reduction({.ratio = 0.5}, 0));
  show("the level of silence", curve::reduction({}, -1.0 / 0.0));
  // guide: end
}
