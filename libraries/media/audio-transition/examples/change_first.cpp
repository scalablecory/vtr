// Plays a song through two sounds by turns, a dark and a bright one, two seconds each, as if
// somebody pressed a button: change_first song.wav changed.wav
#include <algorithm>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) try {
  if (argc != 3) {
    std::puts("usage: change_first FROM.wav TO.wav");
    return 1;
  }
  auto song = wav::open(argv[1]);
  if (!song || song->channels() != 2) {
    std::printf("%s: %s\n", argv[1], song ? "not in stereo" : describe(song.error()));
    return 1;
  }
  const auto dark = vtr::filter_design::peaking(song->rate(), 3000, 0.4, -18),
             bright = vtr::filter_design::peaking(song->rate(), 3000, 0.4, 9);
  if (!dark || !bright) { // below 6000 samples a second there is no such pitch
    std::printf("%s: %s\n", argv[1], describe((dark ? bright : dark).error()));
    return 1;
  }

  vtr::audio_transition::switcher<1, 2> player; // one filter, two channels
  const auto two_seconds = 2 * 2 * static_cast<std::size_t>(song->rate());
  std::size_t until_press = 0; // samples
  int presses = 0;
  const auto change = [&](std::span<float> block) {
    while (!block.empty()) {
      if (until_press == 0) { // somebody presses the button
        const bool to_dark = presses % 2 == 0;
        if (const auto done = player.play({to_dark ? *dark : *bright}); !done)
          throw std::runtime_error(describe(done.error()));
        std::printf("%d s: %s\n", 2 * presses++, to_dark ? "dark" : "bright");
        until_press = two_seconds;
      }
      const auto now = block.first(std::min(until_press, block.size()));
      if (const auto done = player.process(now); !done)
        throw std::runtime_error(describe(done.error().code));
      until_press -= now.size();
      block = block.subspan(now.size());
    }
  };

  const auto saved = wav::save(argv[2], *song, {.format = song->info().encoding}, change);
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
  if (saved->cut_off) {
    std::printf("%s ends too early: this is only its beginning\n", argv[1]);
    return 1;
  }
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
