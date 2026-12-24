// Settings that Contour refuses.
#include <cstdio>
#include <vtr/contour/model.hpp>

namespace contour = vtr::contour;

int main() {
  const auto show = [](const char* what, const auto& filters) {
    std::printf("%-24s %s\n", what,
                filters                                              ? "fine"
                : filters.error() == contour::error::invalid_rate    ? "invalid_rate"
                : filters.error() == contour::error::invalid_control ? "invalid_control"
                                                                     : "unrepresentable");
  };
  // guide: settings
  show("44100 samples a second", contour::prepare(44100));
  show("8000, as on a telephone", contour::prepare(8000));
  show("a bass of 11", contour::prepare(48000, {.bass = 11}));
  // guide: end
}
