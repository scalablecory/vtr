// An effect with two knobs, on a recording: audio_effect_first song.wav warm.wav 6
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace audio_effect = vtr::audio_effect;
using namespace vtr::audio::literals;

struct warm {
  static constexpr audio_effect::about about{
      .id = "5a0d5c38-6d4e-4c39-8f7e-0a4f7a3f9b52", .name = "Warm", .maker = "Example"};
  double bass = 6; // decibels
  bool gentle = true;
  static constexpr auto knobs =
      audio_effect::knobs(&warm::bass, "bass", 0, 12, &warm::gentle, "gentle");

  auto effects() const {
    return std::tuple{audio::low_shelf(150_Hz, audio::decibels(bass)),
                      audio::compressor{.threshold = -20_dB, .ratio = gentle ? 2.0 : 6.0}};
  }
};

int main(int argc, char** argv) {
  char* end = nullptr;
  const double bass = argc == 4 ? std::strtod(argv[3], &end) : 0;
  if (argc != 4 || end == argv[3] || *end != '\0' || !std::isfinite(bass)) {
    std::puts("usage: audio_effect_first FROM.wav TO.wav 6 (more bass, from 0 to 12 dB)");
    return 1;
  }
  auto song = vtr::wav::open(argv[1]);
  if (!song) {
    std::printf("%s: %s\n", argv[1], describe(song.error()));
    return 1;
  }

  audio_effect::running<warm> effect(song->form(), {.knobs = {.bass = bass}});
  if (const auto* why = effect.refused()) {
    std::printf("%s: %s\n", argv[1], describe(*why));
    return 1;
  }
  const auto saved = vtr::wav::save(argv[2], *song, {.format = song->info().encoding},
                                    [&](std::span<float> block) { effect.process(block); });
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
}
