// Plays a song dark and bright by turns, as somebody does who presses a button every two
// seconds, and no change clicks: change_first song.wav changed.wav
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <span>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) {
  if (argc != 3) {
    std::puts("usage: change_first FROM.wav TO.wav");
    return 1;
  }
  if (std::error_code none; std::filesystem::equivalent(argv[1], argv[2], none)) {
    std::printf("%s: %s\n", argv[2], describe(wav::file_error::same_file));
    return 1;
  }
  auto song = wav::load(argv[1]);
  if (!song || song->channels != 2) {
    std::printf("%s: %s\n", argv[1], song ? "not in stereo" : describe(song.error()));
    return 1;
  }
  const auto dark = vtr::filter_design::peaking(song->rate, 3000, 0.4, -18),
             bright = vtr::filter_design::peaking(song->rate, 3000, 0.4, 9);
  if (!dark || !bright) { // below 6000 samples a second there is no such pitch
    std::printf("%s: %s\n", argv[1], describe((dark ? bright : dark).error()));
    return 1;
  }

  vtr::audio_transition::switcher<1, 2> player;                      // one filter, two channels
  const auto block = 2 * static_cast<std::size_t>(song->rate / 100); // a hundredth of a second
  std::span<float> left = song->samples;
  for (int n = 0; !left.empty(); ++n) {
    if (n % 200 == 0) { // somebody presses the button
      const bool to_dark = n % 400 == 0;
      if (!player.play({to_dark ? *dark : *bright}))
        return 1;
      std::printf("%d s: %s\n", n / 100, to_dark ? "dark" : "bright");
    }
    const auto now = left.first(std::min(block, left.size()));
    if (!player.process(now))
      return 1;
    left = left.subspan(now.size());
  }

  const auto saved = wav::save(argv[2], *song, {.format = wav::pcm16});
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
}
