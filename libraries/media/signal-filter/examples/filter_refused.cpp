// Numbers that make no filter, and a sample that goes into none.
#include <cmath>
#include <cstdio>
#include <vtr/signal_filter/section.hpp>

namespace filter = vtr::signal_filter;

// guide: why
const char* why(filter::section_error e) {
  switch (e) {
  case filter::section_error::unstable_poles:
    return "it would grow louder without end; are the signs of a1 and a2 right?";
  case filter::section_error::nonfinite_coefficients:
    return "a coefficient is infinite, or not a number";
  case filter::section_error::nonfinite_input:
    return "the sample is infinite, or not a number";
  default:
    return "the numbers have grown too large";
  }
}
// guide: end

int main() {
  const auto show = [](const char* what, const auto& result) {
    std::printf("%s: %s\n", what, result ? "fine" : why(result.error()));
  };
  show("the notch", filter::validate({0.940809, -1.522261, 0.940809, -1.522261, 0.881619}));
  show("with other signs", filter::validate({0.940809, -1.522261, 0.940809, 1.522261, -0.881619}));
  filter::section_state state;
  show("a sample of 1/0", filter::advance({}, state, INFINITY));
  show("the sample after it", filter::advance({}, state, 0.5));
}
