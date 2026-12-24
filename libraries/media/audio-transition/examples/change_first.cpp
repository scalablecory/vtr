// A listener switches from a dark sound to a bright one, in the middle of a note. The
// change takes a hundredth of a second, and does not click.
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/filter_design/design.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;

// An effect that can take part in a change: it hands out doubles.
using bank = audio::basic_cascade<audio::no_stage, double>;

int main() {
  const int rate = 48000; // samples a second
  const auto less = vtr::filter_design::peaking(rate, 3000, 0.4, -18),
             more = vtr::filter_design::peaking(rate, 3000, 0.4, 9);
  if (!less || !more)
    return 1;

  bank dark, bright;
  std::array<audio::section_state, 1> dark_state, bright_state;
  std::array<double, 1> dark_scratch, bright_scratch;
  if (!dark.bind({&*less, 1}, 1, {dark_state, dark_scratch}) ||
      !bright.bind({&*more, 1}, 1, {bright_state, bright_scratch}))
    return 1;

  change::processor<bank> player;
  std::array<double, 1> from, to; // a sample for each channel
  if (!player.bind(dark, 1, {from, to}))
    return 1;

  std::vector<float> note(rate / 2);
  for (int i = 0; i < std::ssize(note); ++i)
    note[i] = float(0.2 * std::sin(0.03 * i) + 0.1 * std::sin(0.42 * i));

  for (std::size_t at = 0; at < note.size(); at += 1000) {
    const auto block = std::span(note).subspan(at, 1000);
    if (at == 12000) { // the listener presses the button
      if (!player.transition_to(bright, {.fade_frames = 480, .warmup_frames = 480}))
        return 1;
      std::puts("0.25 s: changing");
    }
    if (player.process(block, block).why == audio::reason::failed)
      return 1;
    if (at == 12000 && player.active_bank() == &bright)
      std::printf("%.2f s: bright\n", double(at + 1000) / rate);
  }
}
