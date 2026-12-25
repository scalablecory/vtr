// Numbers that make no filter, and a sample that goes into none.
#include <cmath>
#include <cstdio>
#include <vtr/signal_filter/section.hpp>

namespace filter = vtr::signal_filter;

int main() {
  // guide: refused
  const auto show = [](const char* what, const auto& result) {
    std::printf("%s: %s\n", what, result ? "fine" : describe(result.error()));
  };
  show("the notch", filter::validate({0.940809, -1.522261, 0.940809, -1.522261, 0.881619}));
  show("with other signs", filter::validate({0.940809, -1.522261, 0.940809, 1.522261, -0.881619}));
  filter::section_state state;
  show("a sample of 1/0", filter::advance({}, state, INFINITY));
  show("the sample after it", filter::advance({}, state, 0.5));
  // guide: end
}
