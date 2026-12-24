// Filters that cannot be, and one that can.
#include <cstdio>
#include <vtr/filter_design/design.hpp>

namespace design = vtr::filter_design;

int main() {
  const auto show = [](const char* what, const auto& result) {
    std::printf("%-34s %s\n", what,
                result                                                     ? "fine"
                : result.error() == design::error::invalid_parameter ? "invalid_parameter"
                                                                     : "unrepresentable");
  };
  // guide: mistakes
  show("5 kHz at 48000 samples a second", design::peaking(48000, 5000, 1, 3));
  show("5 kHz at 8000 samples a second", design::peaking(8000, 5000, 1, 3));
  show("a circuit that oscillates", design::bilinear({1, 0, 0}, {1, -1e-3, 1e-6}, 48000));
  // guide: end
}
