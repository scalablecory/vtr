// A listener switches from a dark sound to a bright one, in the middle of a note. The
// change takes a hundredth of a second, and does not click.
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>

int main() {
  const int rate = 48000; // samples a second
  const auto dark = vtr::filter_design::peaking(rate, 3000, 0.4, -18),
             bright = vtr::filter_design::peaking(rate, 3000, 0.4, 9);
  if (!dark || !bright)
    return 1;

  vtr::audio_transition::switcher<1, 1> player; // one filter, one channel
  if (!player.play({*dark}))
    return 1;

  std::vector<float> note(rate / 2);
  for (int i = 0; i < std::ssize(note); ++i)
    note[i] = float(0.2 * std::sin(0.03 * i) + 0.1 * std::sin(0.42 * i));

  for (std::size_t at = 0; at < note.size(); at += 1000) {
    if (at == 12000) { // the listener presses the button
      if (!player.play({*bright}))
        return 1;
      std::puts("0.25 s: changing");
    }
    if (!player.process(std::span(note).subspan(at, 1000)))
      return 1;
    if (at == 12000 && !player.changing())
      std::printf("%.2f s: bright\n", double(at + 1000) / rate);
  }
}
