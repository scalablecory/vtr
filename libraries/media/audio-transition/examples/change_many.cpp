// A radio with four sounds, and somebody who presses all the buttons, one right after the
// other: what waits is replaced, so the last press is the one that is heard.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>

int main() {
  const int rate = 48000;
  const struct {
    const char* name;
    double hz, db;
  } buttons[]{{"flat", 1000, 0}, {"warm", 200, 6}, {"voice", 2500, 8}, {"soft", 2500, -12}};

  // guide: press
  vtr::audio_transition::switcher<1, 1> radio;
  const auto press = [&](int button) {
    const auto& [name, hz, db] = buttons[button];
    const auto filter = vtr::filter_design::peaking(rate, hz, 0.7, db);
    return filter && radio.play({*filter});
  };
  // guide: end

  std::array<float, 240> block; // 5 milliseconds
  for (int count = 0; count < 12; ++count) {
    if (count < 4 && !press(count))
      return 1;
    for (int i = 0; i < std::ssize(block); ++i)
      block[i] = float(0.1 * std::sin(6.283185307 * 2500 * (count * 240 + i) / rate));
    if (!radio.process(block))
      return 1;
    const float peak = *std::ranges::max_element(block);
    std::printf("%2d ms %-6s %5.1f dB%s\n", 5 * count, count < 4 ? buttons[count].name : "",
                20 * std::log10(peak / 0.1) + 0.0, radio.changing() ? "  changing" : "");
  }
}
