// Turns down the one note of a recording that booms, wherever it is too loud, and writes 16 bits:
// band_first song.wav better.wav 73
#include <cstdio>
#include <cstdlib>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;

int main(int argc, char** argv) {
  if (argc != 4) {
    std::puts("usage: band_first FROM.wav TO.wav 73 (the note, in Hz: 73 is a bass's low D)");
    return 1;
  }
  char* rest = nullptr;
  const audio::hertz note{std::strtod(argv[3], &rest)};
  if (*rest != '\0') { // "73,5"
    std::printf("%s: not a number\n", argv[3]);
    return 1;
  }
  if (wav::replaces(argv[2], argv[1])) {
    std::printf("%s: %s\n", argv[2], describe(wav::file_error::same_file));
    return 1;
  }
  auto song = wav::load(argv[1]);
  if (!song) {
    std::printf("%s: %s\n", argv[1], describe(song.error()));
    return 1;
  }

  // Of what the note has above -24 dB, a tenth stays.
  const auto held =
      audio::apply(*song, audio::hold_back(note, {.q = 1.5, .threshold = -24_dB, .ratio = 10}));
  if (!held) {
    std::printf("%s Hz: %s\n", argv[3], describe(held.error()));
    return 1;
  }

  const auto saved = wav::save(argv[2], *song, {.format = wav::pcm16});
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  std::printf("%s: %.1f seconds\n", argv[2], song->seconds());
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
}
