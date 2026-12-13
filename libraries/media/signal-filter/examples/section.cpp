#include <vtr/signal_filter/section.hpp>

int main() {
  const vtr::signal_filter::section_coefficients coefficients{.5, .25, 0, -.25, 0};
  vtr::signal_filter::section_state state{};
  const auto result = vtr::signal_filter::advance(coefficients, state, 1);
  return result && *result == .5 ? 0 : 1;
}
