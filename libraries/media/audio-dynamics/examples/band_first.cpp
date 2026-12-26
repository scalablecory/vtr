// Turns down the one note of a recording that booms, wherever it is too loud:
// band_first song.wav better.wav 73
#include <cstdio>
#include <cstdlib>
#include <filesystem>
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
  if (std::error_code none; std::filesystem::equivalent(argv[1], argv[2], none)) {
    std::printf("%s: %s\n", argv[2], describe(wav::file_error::same_file));
    return 1;
  }
  auto song = wav::load(argv[1]);
  if (!song) {
    std::printf("%s: %s\n", argv[1], describe(song.error()));
    return 1;
  }

  // Of what the note has above -24 dB, a tenth stays.
  const audio::hertz note{std::atof(argv[3])};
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
