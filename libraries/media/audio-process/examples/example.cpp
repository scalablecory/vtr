#include <array>
#include <vtr/audio_process/cascade.hpp>
int main() {
  std::array<vtr::signal_filter::section_state, 1> s{};
  std::array<double, 1> w{};
  std::array<float, 1> x{.25f}, y{};
  vtr::audio_process::cascade c;
  return c.bind({}, 1, {s, w}) && c.process(x, y).produced == 1 && y == x ? 0 : 1;
}
